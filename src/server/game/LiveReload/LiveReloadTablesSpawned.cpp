/*
 * This file is part of the TrinityCore Project. See AUTHORS file for Copyright information
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#include "LiveReloadTablesDetail.h"
#include "Creature.h"
#include "CreatureAI.h"
#include "DBCStructure.h"
#include "GameObject.h"
#include "GameObjectAI.h"
#include "LiveReloadTables.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "TemporarySummon.h"
#include "Vehicle.h"
#include <algorithm>

namespace LiveReload
{
namespace Tables
{
namespace
{
    bool HasPlayerPassenger(Creature const* creature)
    {
        Vehicle const* vehicle = creature->GetVehicleKit();
        return vehicle && std::ranges::any_of(vehicle->Seats, [](auto const& seat) { return seat.second.Passenger.Guid.IsPlayer(); });
    }

    bool IsWaitingForPassengers(Unit const* unit)
    {
        Vehicle const* vehicle = unit ? unit->GetVehicleKit() : nullptr;
        return vehicle && vehicle->HasPendingPassengers();
    }

    bool IsBusy(Creature const* creature)
    {
        // the end of its events would despawn a rider that has not boarded yet
        TempSummon const* summon = creature->ToTempSummon();
        if (IsWaitingForPassengers(creature) || (summon && IsWaitingForPassengers(summon->GetSummonerUnit())))
            return true;

        return !creature->IsAlive() || creature->IsInCombat() || creature->IsEngaged() || creature->IsInEvadeMode() || creature->IsCharmed()
            || HasPlayerPassenger(creature);
    }

    bool IsModelOf(CreatureTemplate const* creatureTemplate, uint32 displayId)
    {
        return displayId && (displayId == creatureTemplate->Modelid1 || displayId == creatureTemplate->Modelid2
            || displayId == creatureTemplate->Modelid3 || displayId == creatureTemplate->Modelid4);
    }

    bool IsUsable(Creature const* creature) { return creature->IsInWorld() && creature->IsAlive(); }

    /// What auras and vehicle seats did to a creature. Creature::UpdateEntry clears it like for a new spawn,
    /// but the auras stay and do not apply it again. The flags kept here are those a template must not have.
    class ActiveEffects
    {
    public:
        explicit ActiveEffects(Creature const* creature)
            : _unitFlags(creature->GetUnitFlags() & UNIT_FLAG_DISALLOWED & ~UNIT_FLAG_IN_COMBAT)
            , _unitFlags2(creature->GetUnitFlags2() & UNIT_FLAG2_DISALLOWED)
            , _dynamicFlags(creature->GetDynamicFlags())
            , _shapeshiftForm(creature->GetShapeshiftForm()) { }

        void Restore(Creature* creature) const
        {
            creature->SetUnitFlag(_unitFlags);
            creature->SetUnitFlag2(_unitFlags2);
            creature->SetDynamicFlag(_dynamicFlags);
            if (_shapeshiftForm != FORM_NONE)
                creature->SetShapeshiftForm(_shapeshiftForm);
            if (creature->HasAuraType(SPELL_AURA_MOD_STEALTH))
                creature->SetVisFlag(UNIT_VIS_FLAGS_CREEP);
            if (creature->HasAuraType(SPELL_AURA_UNTRACKABLE))
                creature->SetVisFlag(UNIT_VIS_FLAGS_UNTRACKABLE);
            if (creature->HasUnitFlag2(UNIT_FLAG2_FEIGN_DEATH))
                creature->SetReactState(REACT_PASSIVE);

            RestoreVehicleFlags(creature);
        }

    private:
        static void RestoreVehicleFlags(Creature* creature)
        {
            if (Vehicle const* vehicle = creature->GetVehicle())
                if (VehicleSeatEntry const* seat = vehicle->GetSeatForPassenger(creature); seat && seat->HasFlag(VEHICLE_SEAT_FLAG_PASSENGER_NOT_SELECTABLE))
                    creature->SetUnitFlag(UNIT_FLAG_UNINTERACTIBLE);

            Vehicle const* vehicleKit = creature->GetVehicleKit();
            if (!vehicleKit)
                return;

            // like the constructor of the vehicle, whatever the template says
            if (std::ranges::any_of(vehicleKit->Seats, [](auto const& seat) { return seat.second.IsEmpty() && seat.second.SeatInfo->CanEnterOrExit(); }))
                creature->SetNpcFlag(UNIT_NPC_FLAG_SPELLCLICK);
            else
                creature->RemoveNpcFlag(UNIT_NPC_FLAG_SPELLCLICK);
        }

        UnitFlags _unitFlags;
        UnitFlags2 _unitFlags2;
        uint32 _dynamicFlags;
        ShapeshiftForm _shapeshiftForm;
    };

    void CopyTemplate(Creature* creature)
    {
        CreatureTemplate const* creatureTemplate = creature->GetCreatureTemplate();
        uint32 const nativeDisplayId = creature->GetNativeDisplayId();
        uint32 const waypointPath = creature->GetWaypointPath();
        MovementGeneratorType const movementType = creature->GetDefaultMovementType();
        bool const wasFullHealth = creature->IsFullHealth();
        bool const isLevelValid = creature->GetLevel() >= creatureTemplate->minlevel && creature->GetLevel() <= creatureTemplate->maxlevel;

        // a script may have turned it into another creature than the one of its spawn
        CreatureData const* data = creature->GetEntry() == creature->GetOriginalEntry() ? creature->GetCreatureData() : nullptr;
        ActiveEffects const effects(creature);
        uint32 const faction = creature->GetFaction();
        if (!creature->UpdateEntry(creature->GetEntry(), data, !isLevelValid))
            return;

        effects.Restore(creature);
        if (TempSummon* summon = creature->ToTempSummon())
        {
            summon->InitSummonerValues();
            summon->SetFaction(faction);                    // often comes from the summoner, long after the spawn
        }

        // it picked one of the models at random again
        if (!(data && data->displayid) && IsModelOf(creatureTemplate, nativeDisplayId))
            creature->SetNativeDisplayId(nativeDisplayId);
        creature->RestoreDisplayId();
        creature->RecalculateObjectScale();

        // auras and the addon were not taken into account
        for (UnitMoveType type : { MOVE_WALK, MOVE_RUN, MOVE_SWIM, MOVE_FLIGHT })
            creature->UpdateSpeed(type);

        if (wasFullHealth)
            creature->SetFullHealth();

        creature->SetDefaultMovementType(movementType);
        if (movementType == WAYPOINT_MOTION_TYPE && waypointPath != creature->GetWaypointPath())
            creature->Motion_Initialize();
    }

    /// Undoes what the old AI did, together with CopyTemplate.
    void ResetAI(Creature* creature)
    {
        if (creature->IsAIEnabled())
            creature->AI()->Reset();

        // UpdateEntry sets an emote only if there is one in the addon
        creature->SetEmoteState(EMOTE_ONESHOT_NONE);
    }

    /// A vehicle summons its riders again for a new AI, but it only despawns those that are minions.
    void DespawnRiders(Creature* creature)
    {
        Vehicle const* vehicle = creature->GetVehicleKit();
        if (!vehicle)
            return;

        // seats change when a rider despawns
        std::vector<ObjectGuid> riders;
        for (auto const& [seatId, seat] : vehicle->Seats)
            riders.push_back(seat.Passenger.Guid);

        for (ObjectGuid const& guid : riders)
        {
            Creature* rider = ObjectAccessor::GetCreature(*creature, guid);
            TempSummon* summon = rider ? rider->ToTempSummon() : nullptr;
            if (summon && !summon->HasUnitTypeMask(UNIT_MASK_ACCESSORY) && summon->GetSummonerGUID() == creature->GetGUID())
                summon->UnSummon();
        }
    }

    void ReplaceAI(Creature* creature)
    {
        DespawnRiders(creature);
        // events of the old AI may point to it, and so may its movement
        creature->m_Events.KillAllEvents(false);
        if (!IsUsable(creature))
            return;

        creature->GetMotionMaster()->Initialize();
        creature->AIM_Destroy();
        creature->ClearUnitState(UNIT_STATE_EVADE);
        creature->LastUsedScriptID = creature->GetScriptId();
        creature->AIM_Initialize();

        if (TempSummon* summon = creature->ToTempSummon())
            if (WorldObject* summoner = summon->GetSummoner())
                creature->AI()->IsSummonedBy(summoner);

        if (IsUsable(creature))
            creature->AI()->JustAppeared();
    }

    uint8 FindFlags(std::unordered_map<uint32, uint8> const& flags, uint32 id)
    {
        auto itr = flags.find(id);
        return itr != flags.end() ? itr->second : 0;
    }

    /// Flags for the template in use, which is another one than the entry on higher difficulties.
    uint8 FindEntryFlags(std::unordered_map<uint32, uint8> const& entries, Creature const* creature)
    {
        return FindFlags(entries, creature->GetEntry()) | FindFlags(entries, creature->GetCreatureTemplate()->Entry);
    }

    uint8 FindEntryFlags(std::unordered_map<uint32, uint8> const& entries, GameObject const* object)
    {
        return FindFlags(entries, object->GetEntry());
    }

    bool CanBeRefreshed(Creature const* creature)
    {
        // totems and guardians get their stats and AI from the owner
        return !creature->HasUnitTypeMask(UNIT_MASK_MINION | UNIT_MASK_GUARDIAN | UNIT_MASK_TOTEM | UNIT_MASK_PET);
    }

    bool CanBeRefreshed(GameObject const* object)
    {
        return object->GetGoType() != GAMEOBJECT_TYPE_TRANSPORT && object->GetGoType() != GAMEOBJECT_TYPE_MAP_OBJ_TRANSPORT;
    }

    bool UsesPath(Creature const* creature, std::unordered_set<uint32> const& paths)
    {
        return creature->GetDefaultMovementType() == WAYPOINT_MOTION_TYPE && paths.contains(creature->GetWaypointPath());
    }

    bool UsesPath(GameObject const*, std::unordered_set<uint32> const&) { return false; }
}

RefreshResult RefreshCreature(Creature* creature, uint8 flags)
{
    if (IsBusy(creature))
        return RefreshResult::Later;

    // the hooks of an AI and the auras of the template can do anything, so look again after each step
    if (flags & REFRESH_AI)
        ResetAI(creature);

    // a new AI expects the flags and the faction of a new spawn, an escort for example takes the npcflags
    if ((flags & (REFRESH_TEMPLATE | REFRESH_AI)) && IsUsable(creature))
        CopyTemplate(creature);

    if (!IsUsable(creature))
        return RefreshResult::Done;

    if (flags & REFRESH_AI)
        ReplaceAI(creature);
    else if (flags & REFRESH_PATH)
        creature->Motion_Initialize();

    if ((flags & REFRESH_NAME) && creature->IsInWorld())
    {
        creature->DestroyForNearbyPlayers();
        creature->UpdateObjectVisibility(true);
    }

    return RefreshResult::Done;
}

RefreshResult RefreshGameObject(GameObject* object, uint8 flags)
{
    GameObjectTemplate const* objectTemplate = object->GetGOInfo();
    // the damage state of a building decides about its display
    if ((flags & REFRESH_MODEL) && object->GetGoType() != GAMEOBJECT_TYPE_DESTRUCTIBLE_BUILDING)
    {
        object->SetName(objectTemplate->name);
        object->SetObjectScale(objectTemplate->size);
        object->SetDisplayId(objectTemplate->displayId);
        // the new model blocks the way, also for an open door
        object->EnableCollision(object->GetGoType() == GAMEOBJECT_TYPE_CHEST ? object->getLootState() == GO_READY : object->GetGoState() == GO_STATE_READY);
    }

    if (flags & REFRESH_FLAGS)
    {
        // there may have been no row when it spawned
        object->UpdateTemplateAddon();
        if (GameObjectOverride const* values = object->GetGameObjectOverride())
        {
            object->SetFaction(values->Faction);
            object->ReplaceAllFlags(GameObjectFlags(values->Flags | (object->GetUInt32Value(GAMEOBJECT_FLAGS) & GO_FLAG_IN_USE)));
        }
    }

    if (flags & REFRESH_AI)
    {
        // events of the old AI may point to it
        object->m_Events.KillAllEvents(false);
        if (object->AI())
            object->AI()->Reset();
        if (!object->IsInWorld())
            return RefreshResult::Done;

        object->LastUsedScriptID = objectTemplate->ScriptId;
        object->AIM_Initialize();
    }

    return RefreshResult::Done;
}
}

template<typename ObjectType>
std::size_t TableReload::QueueSpawned(std::unordered_map<uint32, uint8> const& entries, std::unordered_map<uint32, uint8> const& spawnIds,
    std::unordered_set<uint32> const& waypointPaths)
{
    if (entries.empty() && spawnIds.empty() && waypointPaths.empty())
        return 0;

    std::size_t count = 0;
    Tables::ForEachSpawned<ObjectType>([&](ObjectType const* object)
    {
        uint8 flags = Tables::FindEntryFlags(entries, object);
        if (object->GetSpawnId())
            flags |= Tables::FindFlags(spawnIds, object->GetSpawnId());
        if (Tables::UsesPath(object, waypointPaths))
            flags |= Tables::REFRESH_PATH;
        if (!flags || !Tables::CanBeRefreshed(object))
            return;

        ObjectKey const key(object->GetMapId(), object->GetInstanceId(), object->GetGUID());
        auto [itr, isNew] = _pending.try_emplace(key, flags);
        if (isNew)
            _pendingOrder.push_back(key);
        else
            itr->second |= flags;

        ++count;
    });

    return count;
}

template std::size_t TableReload::QueueSpawned<Creature>(std::unordered_map<uint32, uint8> const&, std::unordered_map<uint32, uint8> const&, std::unordered_set<uint32> const&);
template std::size_t TableReload::QueueSpawned<GameObject>(std::unordered_map<uint32, uint8> const&, std::unordered_map<uint32, uint8> const&, std::unordered_set<uint32> const&);

void TableReload::UpdateSpawned()
{
    constexpr std::size_t MAX_EXAMINED = 200;
    constexpr std::size_t MAX_REFRESHED = 50;

    std::size_t refreshed = 0;
    for (std::size_t left = std::min(_pendingOrder.size(), MAX_EXAMINED); left && refreshed < MAX_REFRESHED; --left)
    {
        ObjectKey const key = _pendingOrder.front();
        _pendingOrder.pop_front();

        auto itr = _pending.find(key);
        if (itr == _pending.end())
            continue;

        auto const& [mapId, instanceId, guid] = key;
        uint8 const flags = itr->second;
        Map* map = sMapMgr->FindMap(mapId, instanceId);
        Tables::RefreshResult result = Tables::RefreshResult::Done;
        if (Creature* creature = map && guid.IsCreatureOrVehicle() ? map->GetCreature(guid) : nullptr)
        {
            if (creature->IsInWorld())
                result = Tables::RefreshCreature(creature, flags);
        }
        else if (GameObject* object = map && guid.IsGameObject() ? map->GetGameObject(guid) : nullptr)
        {
            if (object->IsInWorld())
                result = Tables::RefreshGameObject(object, flags);
        }

        if (result == Tables::RefreshResult::Later)
        {
            _pendingOrder.push_back(key);
            continue;
        }

        _pending.erase(itr);
        ++refreshed;
    }
}
}

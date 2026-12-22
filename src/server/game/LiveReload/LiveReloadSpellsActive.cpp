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

#include "LiveReloadSpellsDetail.h"
#include "Creature.h"
#include "CreatureData.h"
#include "DynamicObject.h"
#include "Map.h"
#include "MapManager.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "Player.h"
#include "Spell.h"
#include "SpellAuras.h"
#include "SpellInfo.h"
#include "Totem.h"
#include "TypeContainerVisitor.h"
#include <algorithm>
#include <shared_mutex>
#include <utility>

namespace LiveReload::Spells
{
namespace
{
    // The end of one aura can start another one
    constexpr uint32 MAX_PASSES = 10;

    struct SpellUserVisitor
    {
        SpellUsers& Users;

        void Visit(std::unordered_map<ObjectGuid, Creature*>& creatures) { AddUnits(creatures); }
        void Visit(std::unordered_map<ObjectGuid, Pet*>& pets) { AddUnits(pets); }

        void Visit(std::unordered_map<ObjectGuid, DynamicObject*>& dynamicObjects)
        {
            for (auto const& [guid, dynamicObject] : dynamicObjects)
                Users.DynamicObjects.push_back(dynamicObject);
        }

        template<typename OtherType>
        void Visit(std::unordered_map<ObjectGuid, OtherType*>&) { }

        template<typename UnitType>
        void AddUnits(std::unordered_map<ObjectGuid, UnitType*> const& units)
        {
            for (auto const& [guid, unit] : units)
                Users.Units.push_back(unit);
        }
    };

    /// The end of an aura that gives pets more talent points resets a pet that has spent them. The aura comes
    /// back with the passive spells of the owner, so for that time the pet has no spent points.
    class PetTalentPointsPause
    {
    public:
        explicit PetTalentPointsPause(std::vector<Player*> const& players)
        {
            for (Player* player : players)
                if (player->HasAuraType(SPELL_AURA_MOD_PET_TALENT_POINTS))
                    if (Pet* pet = player->GetPet())
                        _usedPoints.emplace_back(pet, std::exchange(pet->m_usedTalentCount, 0));
        }

        ~PetTalentPointsPause()
        {
            for (auto const& [pet, points] : _usedPoints)
                pet->m_usedTalentCount = points;
        }

        PetTalentPointsPause(PetTalentPointsPause const&) = delete;
        PetTalentPointsPause& operator=(PetTalentPointsPause const&) = delete;

    private:
        std::vector<std::pair<Pet*, uint32>> _usedPoints;
    };
}

std::vector<Player*> GetPlayers()
{
    std::vector<Player*> players;

    // removing auras takes this lock again, so it can not be held any longer
    std::shared_lock<std::shared_mutex> lock(*HashMapHolder<Player>::GetLock());
    for (auto const& [guid, player] : ObjectAccessor::GetPlayers())
        players.push_back(player);

    return players;
}

SpellUsers SpellUsers::Collect()
{
    SpellUsers users;
    users.Players = GetPlayers();
    users.Units.assign(users.Players.begin(), users.Players.end());

    sMapMgr->DoForAllMaps([&users](Map* map)
    {
        SpellUserVisitor visitor{ users };
        TypeContainerVisitor<SpellUserVisitor, MapStoredObjectTypesContainer> containerVisitor(visitor);
        containerVisitor.Visit(map->GetObjectsStore());
    });

    return users;
}

bool ActiveSpellRemover::Run()
{
    if (_spells.empty())
        return true;

    PetTalentPointsPause pause(GetPlayers());
    for (uint32 pass = 0; pass < MAX_PASSES; ++pass)
    {
        bool foundAny = false;
        SpellUsers const users = SpellUsers::Collect();

        for (DynamicObject* dynamicObject : users.DynamicObjects)
        {
            if (!dynamicObject->IsInWorld() || !_spells.contains(dynamicObject->GetSpellId()))
                continue;

            dynamicObject->Remove();
            foundAny = true;
        }

        for (Unit* unit : users.Units)
            if (unit->IsInWorld() || unit->GetTypeId() == TYPEID_PLAYER)
                foundAny |= RemoveFrom(unit);

        if (!foundAny)
            return true;
    }

    return false;
}

bool ActiveSpellRemover::RemoveFrom(Unit* unit)
{
    bool foundAny = InterruptCasts(unit);
    foundAny |= RemoveOwnedAuras(unit);
    foundAny |= RemoveAppliedAuras(unit);
    return foundAny;
}

bool ActiveSpellRemover::InterruptCasts(Unit* unit) const
{
    bool foundAny = false;
    for (uint32 i = CURRENT_FIRST_NON_MELEE_SPELL; i < CURRENT_MAX_SPELL; ++i)
    {
        Spell const* spell = unit->GetCurrentSpell(i);
        if (!spell || !_spells.contains(spell->GetSpellInfo()->Id))
            continue;

        unit->InterruptSpell(CurrentSpellTypes(i));
        foundAny = true;
    }

    return foundAny;
}

bool ActiveSpellRemover::RemoveOwnedAuras(Unit* unit)
{
    // Removed auras stay allocated until the next update of the unit. A list, because removing an aura while
    // searching never ends when that aura applies itself again.
    std::vector<Aura*> auras;
    for (auto const& [spellId, aura] : unit->GetOwnedAuras())
        if (_spells.contains(spellId))
            auras.push_back(aura);

    for (Aura* aura : auras)
        unit->RemoveOwnedAura(aura);

    _removedAuras += auras.size();
    if (!auras.empty())
        if (Creature* creature = unit->ToCreature())
            _creatures.insert(creature);

    return !auras.empty();
}

// Their owner is no longer on the map, or it is a dynamic object
bool ActiveSpellRemover::RemoveAppliedAuras(Unit* unit) const
{
    auto isActive = [&](auto const& entry) { return _spells.contains(entry.first) && !entry.second->GetRemoveMode(); };

    // An aura may free removed applications at any time, so search again after each one. New ones wait for the next pass.
    auto count = std::ranges::count_if(unit->GetAppliedAuras(), isActive);
    bool const foundAny = count > 0;
    for (; count > 0; --count)
    {
        auto itr = std::ranges::find_if(unit->GetAppliedAuras(), isActive);
        if (itr == unit->GetAppliedAuras().end())
            break;

        unit->RemoveAura(itr->second);
    }

    return foundAny;
}

void ActiveSpellRemover::RestoreCreatureAuras() const
{
    for (Creature* creature : _creatures)
    {
        if (!creature->IsInWorld() || !creature->IsAlive())
            continue;

        if (Totem* totem = creature->ToTotem())
        {
            for (uint8 slot = 0; slot < 2; ++slot)
                if (uint32 const spellId = totem->GetSpell(slot); _spells.contains(spellId) && (slot || totem->GetTotemType() == TOTEM_PASSIVE))
                    totem->CastSpell(totem, spellId, true);
            continue;
        }

        if (CreatureAddon const* addon = creature->GetCreatureAddon())
            for (uint32 spellId : addon->auras)
                if (_spells.contains(spellId) && !creature->HasAura(spellId))
                    creature->AddAura(spellId, creature);
    }
}
}

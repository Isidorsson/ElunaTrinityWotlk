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
#include "GameObject.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "SmartScriptMgr.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <type_traits>

namespace LiveReload::Tables
{
using PacketHashes = std::unordered_map<uint32 /*id*/, std::array<uint64, TOTAL_LOCALES>>;

/// What a refresh gives to a spawned creature, but never takes away.
enum class Addition : uint8
{
    TauntImmunity,
    Root,
    Aura,
    Mount,
    Emote,
    Path,
    VisibilityDistance
};

struct TemplateHashes
{
    uint64 Fields = 0;          // everything in the template
    // The rest is known for templates with spawned objects only
    uint64 Copied = 0;          // what an object copies when it spawns
    uint64 Override = 0;        // gameobjects: faction and flags
    uint64 AI = 0;
    uint64 Fixed = 0;           // creatures: what a refresh cannot change
    std::set<std::pair<Addition, uint32 /*spell for auras*/>> Additions;
    uint32 Faction = 0;         // creatures
    uint32 DisplayId = 0;       // gameobjects
};

struct SpawnHashes
{
    uint64 Override = 0;
    uint64 AI = 0;
};

struct TemplateSnapshotData
{
    std::unordered_map<uint32 /*entry*/, TemplateHashes> Creatures;
    std::unordered_map<uint32 /*spawnId*/, SpawnHashes> CreatureSpawns;
    std::unordered_map<uint32 /*entry*/, TemplateHashes> GameObjects;
    std::unordered_map<uint32 /*spawnId*/, SpawnHashes> GameObjectSpawns;

    PacketHashes CreaturePackets;
    PacketHashes GameObjectPackets;
    PacketHashes ItemPackets;
    PacketHashes QuestPackets;
};

namespace
{
    // A change of a whole table is not worth flooding the clients
    constexpr std::size_t MAX_SENT_PACKETS = 1000;
    constexpr int8 MAX_EQUIPMENT_ID = 10;

    /// Good enough to tell two versions of the same row apart.
    class Fingerprint
    {
    public:
        template<typename T>
        Fingerprint& Add(T const& value) requires (std::is_arithmetic_v<T> || std::is_enum_v<T>)
        {
            uint64 bits = 0;
            std::memcpy(&bits, &value, sizeof(T));
            Mix(bits);
            return *this;
        }

        template<typename T, std::size_t Size>
        Fingerprint& Add(T const (&values)[Size])
        {
            for (T const& value : values)
                Add(value);

            return *this;
        }

        Fingerprint& Add(std::string const& value) { return AddBytes(value.data(), value.size()); }

        Fingerprint& AddBytes(void const* data, std::size_t size)
        {
            Mix(size);
            uint8 const* position = static_cast<uint8 const*>(data);
            while (size)
            {
                std::size_t const length = std::min(size, sizeof(uint64));
                uint64 bits = 0;
                std::memcpy(&bits, position, length);
                Mix(bits);
                position += length;
                size -= length;
            }

            return *this;
        }

        uint64 Get() const { return _value; }

    private:
        void Mix(uint64 bits)
        {
            _value = (_value ^ bits) * 0x9E3779B97F4A7C15;
            _value ^= _value >> 32;
        }

        uint64 _value = 0xCBF29CE484222325;
    };

    bool HasAny(StepSet const& steps, std::initializer_list<Step> wanted)
    {
        return std::ranges::any_of(wanted, [&steps](Step step) { return steps.test(std::size_t(step)); });
    }

    void AddCopiedFields(Fingerprint& print, CreatureTemplate const& t)
    {
        print.Add(t.Modelid1).Add(t.Modelid2).Add(t.Modelid3).Add(t.Modelid4).Add(t.Name).Add(t.minlevel).Add(t.maxlevel).Add(t.expansion)
            .Add(t.faction).Add(t.npcflag).Add(t.speed_walk).Add(t.speed_run).Add(t.scale).Add(t.rank).Add(t.dmgschool).Add(t.BaseAttackTime)
            .Add(t.RangeAttackTime).Add(t.unit_class).Add(t.unit_flags).Add(t.unit_flags2).Add(t.dynamicflags).Add(t.resistance).Add(t.spells)
            .Add(t.HoverHeight).Add(t.ModHealth).Add(t.ModMana).Add(t.ModArmor).Add(t.ModDamage).Add(t.BaseVariance).Add(t.RangeVariance)
            .Add(t.RegenHealth).Add(t.MechanicImmuneMask).Add(t.SpellSchoolImmuneMask).Add(t.flags_extra);
        print.Add(t.Movement.Ground).Add(t.Movement.Flight).Add(t.Movement.Swim).Add(t.Movement.Rooted);
    }

    void AddOtherFields(Fingerprint& print, CreatureTemplate const& t)
    {
        print.Add(t.DifficultyEntry).Add(t.KillCredit).Add(t.Title).Add(t.IconName).Add(t.GossipMenuId).Add(t.family).Add(t.type).Add(t.type_flags)
            .Add(t.lootid).Add(t.pickpocketLootId).Add(t.SkinLootId).Add(t.PetSpellDataId).Add(t.VehicleId).Add(t.mingold).Add(t.maxgold)
            .Add(t.AIName).Add(t.MovementType).Add(t.ModExperience).Add(t.RacialLeader).Add(t.movementId).Add(t.ScriptID).Add(t.StringId);
        print.Add(t.Movement.Chase).Add(t.Movement.Random).Add(t.Movement.InteractionPauseTimer);
    }

    /// What a creature copies from the tables around its template.
    void AddSatellites(Fingerprint& print, CreatureTemplate const& t)
    {
        for (uint32 modelId : { t.Modelid1, t.Modelid2, t.Modelid3, t.Modelid4 })
            if (CreatureModelInfo const* model = modelId ? sObjectMgr->GetCreatureModelInfo(modelId) : nullptr)
                print.Add(model->bounding_radius).Add(model->combat_reach).Add(model->gender).Add(model->displayId_other_gender);

        if (CreatureAddon const* addon = sObjectMgr->GetCreatureTemplateAddon(t.Entry))
        {
            print.Add(addon->path_id).Add(addon->mount).Add(addon->standState).Add(addon->animTier).Add(addon->sheathState)
                .Add(addon->pvpFlags).Add(addon->visFlags).Add(addon->emote).Add(addon->visibilityDistanceType);
            for (uint32 aura : addon->auras)
                print.Add(aura);
        }

        for (int8 id = 1; id <= MAX_EQUIPMENT_ID; ++id)
            if (EquipmentInfo const* equipment = sObjectMgr->GetEquipmentInfo(t.Entry, id))
                print.Add(id).Add(equipment->ItemEntry);

        for (uint32 level = t.minlevel; level <= t.maxlevel; ++level)
            print.AddBytes(sObjectMgr->GetCreatureBaseStats(level, t.unit_class), sizeof(CreatureBaseStats));
    }

    void FindAdditions(std::set<std::pair<Addition, uint32>>& additions, CreatureTemplate const& t)
    {
        auto addIf = [&additions](bool isSet, Addition addition) { if (isSet) additions.emplace(addition, 0); };
        addIf(t.flags_extra & CREATURE_FLAG_EXTRA_NO_TAUNT, Addition::TauntImmunity);
        addIf(t.Movement.IsRooted(), Addition::Root);

        CreatureAddon const* addon = sObjectMgr->GetCreatureTemplateAddon(t.Entry);
        if (!addon)
            return;

        addIf(addon->mount, Addition::Mount);
        addIf(addon->emote, Addition::Emote);
        addIf(addon->path_id, Addition::Path);
        addIf(addon->visibilityDistanceType != VisibilityDistanceType::Normal, Addition::VisibilityDistance);
        for (uint32 aura : addon->auras)
            additions.emplace(Addition::Aura, aura);
    }

    void AddFields(Fingerprint& print, GameObjectTemplate const& t)
    {
        print.Add(t.type).Add(t.displayId).Add(t.name).Add(t.IconName).Add(t.castBarCaption).Add(t.unk1).Add(t.size).Add(t.raw.data)
            .Add(t.AIName).Add(t.ScriptId).Add(t.StringId);
    }

    uint64 HashOverride(GameObjectOverride const* values)
    {
        return values ? Fingerprint().Add(values->Faction).Add(values->Flags).Get() : 0;
    }

    void AddSmartScript(Fingerprint& print, int32 entryOrSpawnId, SmartScriptType type)
    {
        for (SmartScriptHolder const& line : sSmartScriptMgr->GetScript(entryOrSpawnId, type))
            print.Add(line.event_id).Add(line.link).AddBytes(&line.event, sizeof(line.event)).AddBytes(&line.action, sizeof(line.action))
                .AddBytes(&line.target, sizeof(line.target));
    }

    void HashCreatures(TemplateSnapshotData& data)
    {
        for (auto const& [entry, t] : sObjectMgr->GetCreatureTemplates())
        {
            Fingerprint print;
            AddCopiedFields(print, t);
            AddOtherFields(print, t);
            data.Creatures[entry].Fields = print.Get();
        }

        std::set<uint32> spawnedEntries;
        ForEachSpawned<Creature>([&](Creature const* creature)
        {
            spawnedEntries.insert(creature->GetEntry());
            spawnedEntries.insert(creature->GetCreatureTemplate()->Entry);
            if (creature->GetSpawnId())
                data.CreatureSpawns.try_emplace(creature->GetSpawnId());
        });

        for (uint32 entry : spawnedEntries)
        {
            CreatureTemplate const* t = sObjectMgr->GetCreatureTemplate(entry);
            if (!t)
                continue;

            TemplateHashes& hashes = data.Creatures[entry];
            hashes.Faction = t->faction;
            Fingerprint copied;
            AddCopiedFields(copied, *t);
            AddSatellites(copied, *t);
            hashes.Copied = copied.Get();

            Fingerprint ai;
            ai.Add(t->AIName).Add(t->ScriptID);
            if (t->AIName == "SmartAI")
                AddSmartScript(ai, int32(entry), SMART_SCRIPT_TYPE_CREATURE);

            hashes.AI = ai.Get();
            hashes.Fixed = Fingerprint().Add(t->VehicleId).Add(t->DifficultyEntry).Get();
            FindAdditions(hashes.Additions, *t);
        }

        for (auto& [spawnId, hashes] : data.CreatureSpawns)
        {
            Fingerprint ai;
            AddSmartScript(ai, -int32(spawnId), SMART_SCRIPT_TYPE_CREATURE);
            hashes.AI = ai.Get();
        }
    }

    void HashGameObjects(TemplateSnapshotData& data)
    {
        for (auto const& [entry, t] : sObjectMgr->GetGameObjectTemplates())
        {
            Fingerprint print;
            AddFields(print, t);
            data.GameObjects[entry].Fields = print.Get();
        }

        std::set<uint32> spawnedEntries;
        ForEachSpawned<GameObject>([&](GameObject const* object)
        {
            spawnedEntries.insert(object->GetEntry());
            if (object->GetSpawnId())
                data.GameObjectSpawns.try_emplace(object->GetSpawnId());
        });

        for (uint32 entry : spawnedEntries)
        {
            GameObjectTemplate const* t = sObjectMgr->GetGameObjectTemplate(entry);
            if (!t)
                continue;

            TemplateHashes& hashes = data.GameObjects[entry];
            hashes.Copied = Fingerprint().Add(t->displayId).Add(t->size).Add(t->name).Get();
            hashes.Override = HashOverride(sObjectMgr->GetGameObjectTemplateAddon(entry));
            hashes.DisplayId = t->displayId;

            Fingerprint ai;
            ai.Add(t->AIName).Add(t->ScriptId);
            if (t->AIName == "SmartGameObjectAI")
                AddSmartScript(ai, int32(entry), SMART_SCRIPT_TYPE_GAMEOBJECT);

            hashes.AI = ai.Get();
        }

        for (auto& [spawnId, hashes] : data.GameObjectSpawns)
        {
            hashes.Override = HashOverride(sObjectMgr->GetGameObjectOverride(spawnId));

            Fingerprint ai;
            AddSmartScript(ai, -int32(spawnId), SMART_SCRIPT_TYPE_GAMEOBJECT);
            hashes.AI = ai.Get();
        }
    }

    std::vector<WorldSession*> GetSessionsInWorld()
    {
        std::vector<WorldSession*> sessions;
        for (auto const& [accountId, session] : sWorld->GetAllSessions())
            if (Player const* player = session ? session->GetPlayer() : nullptr)
                if (player->IsInWorld())
                    sessions.push_back(session);

        return sessions;
    }

    template<typename Template>
    Template const& Dereference(Template const& t) { return t; }

    Quest const& Dereference(Trinity::unique_trackable_ptr<Quest> const& quest) { return *quest; }

    // the client reads an answer without a title as the end of the quest
    bool CanBeSent(Quest const& quest) { return !quest.GetLogTitle().empty(); }

    template<typename Template>
    bool CanBeSent(Template const&) { return true; }

    /// Only for the languages somebody plays with, the packets of all languages are more than 50 MB.
    template<typename Container>
    void HashPackets(Container const& templates, std::set<LocaleConstant> const& locales, PacketHashes& hashes)
    {
        if (locales.empty())
            return;

        for (auto const& [id, storedTemplate] : templates)
        {
            auto const& t = Dereference(storedTemplate);
            std::array<uint64, TOTAL_LOCALES>& entryHashes = hashes[id];
            for (LocaleConstant locale : locales)
                if (WorldPacket const& packet = t.QueryData[locale]; !packet.empty())
                    entryHashes[locale] = Fingerprint().AddBytes(packet.contents(), packet.size()).Get();
        }
    }

    template<typename Container>
    std::vector<uint32> SendPackets(Container const& templates, PacketHashes const& before, PacketHashes const& after, std::size_t& unsentPackets)
    {
        std::vector<uint32> changedIds;
        for (auto const& [id, hashes] : after)
            if (auto itr = before.find(id); id && (itr == before.end() || itr->second != hashes))
                changedIds.push_back(id);

        if (changedIds.size() > MAX_SENT_PACKETS)
        {
            unsentPackets += changedIds.size();
            return {};
        }

        for (WorldSession* session : GetSessionsInWorld())
        {
            LocaleConstant const locale = session->GetSessionDbLocaleIndex();
            for (uint32 id : changedIds)
            {
                auto const& t = Dereference(templates.at(id));
                auto itr = before.find(id);
                // the client frees the strings of a creature with every answer, so send only what is really new
                if (itr != before.end() && itr->second[locale] == after.at(id)[locale])
                    continue;

                if (!t.QueryData[locale].empty() && CanBeSent(t))
                    session->SendPacket(&t.QueryData[locale]);
            }
        }

        return changedIds;
    }

    std::pair<uint32, uint32> CountChanges(std::unordered_map<uint32, TemplateHashes> const& before, std::unordered_map<uint32, TemplateHashes> const& after)
    {
        std::pair<uint32, uint32> counts;
        for (auto const& [entry, hashes] : after)
        {
            auto itr = before.find(entry);
            if (itr == before.end())
                ++counts.second;
            else if (itr->second.Fields != hashes.Fields)
                ++counts.first;
        }

        return counts;
    }

    void CompareSpawns(std::unordered_map<uint32, SpawnHashes> const& before, std::unordered_map<uint32, SpawnHashes> const& after, SpawnedChanges& changes)
    {
        for (auto const& [spawnId, current] : after)
        {
            auto itr = before.find(spawnId);
            if (itr == before.end())
                continue;

            uint8 flags = 0;
            if (itr->second.Override != current.Override)
                flags |= REFRESH_FLAGS;
            if (itr->second.AI != current.AI)
                flags |= REFRESH_AI;
            if (flags)
                changes.SpawnIds.emplace(spawnId, flags);
        }
    }

    /// @param copiedFlag what has to be refreshed when Copied differs
    void CompareEntries(std::unordered_map<uint32, TemplateHashes> const& before, std::unordered_map<uint32, TemplateHashes> const& after, RefreshFlags copiedFlag,
        SpawnedChanges& changes, TemplateChanges& allChanges)
    {
        for (auto const& [entry, current] : after)
        {
            auto itr = before.find(entry);
            // nothing is spawned of templates without these hashes
            if (itr == before.end() || !current.AI)
                continue;

            TemplateHashes const& previous = itr->second;
            uint8 flags = 0;
            if (previous.Copied != current.Copied)
                flags |= copiedFlag;
            if (previous.Override != current.Override)
                flags |= REFRESH_FLAGS;
            if (previous.AI != current.AI)
                flags |= REFRESH_AI;
            if (flags)
                changes.Entries.emplace(entry, flags);

            if (previous.Fixed != current.Fixed || !std::ranges::includes(current.Additions, previous.Additions))
                allChanges.RespawnEntries.push_back(entry);
            if (previous.Faction != current.Faction)
                allChanges.FactionEntries.push_back(entry);
            if (previous.DisplayId != current.DisplayId)
                allChanges.GameObjectModelEntries.push_back(entry);
        }
    }
}

TemplateSnapshot::TemplateSnapshot(StepSet const& steps) : _data(std::make_unique<TemplateSnapshotData>())
{
    if (HasAny(steps, { Step::CreatureModelInfo, Step::CreatureTemplates, Step::CreatureTemplateAddons, Step::CreatureEquipment, Step::CreatureClassLevelStats, Step::SmartScripts }))
        HashCreatures(*_data);

    if (HasAny(steps, { Step::GameObjectTemplates, Step::GameObjectTemplateAddons, Step::GameObjectOverrides, Step::SmartScripts }))
        HashGameObjects(*_data);

    std::set<LocaleConstant> locales;
    if (sWorld->getBoolConfig(CONFIG_CACHE_DATA_QUERIES))
        for (WorldSession const* session : GetSessionsInWorld())
            locales.insert(session->GetSessionDbLocaleIndex());

    if (HasAny(steps, { Step::CreatureQueries }))
        HashPackets(sObjectMgr->GetCreatureTemplates(), locales, _data->CreaturePackets);
    if (HasAny(steps, { Step::GameObjectQueries }))
        HashPackets(sObjectMgr->GetGameObjectTemplates(), locales, _data->GameObjectPackets);
    if (HasAny(steps, { Step::ItemQueries }))
        HashPackets(sObjectMgr->GetItemTemplateStore(), locales, _data->ItemPackets);
    if (HasAny(steps, { Step::QuestQueries }))
        HashPackets(sObjectMgr->GetQuestTemplates(), locales, _data->QuestPackets);
}

TemplateSnapshot::~TemplateSnapshot() = default;

TemplateChanges TemplateSnapshot::Compare(TemplateSnapshot const& after) const
{
    TemplateChanges changes;
    CompareEntries(_data->Creatures, after._data->Creatures, REFRESH_TEMPLATE, changes.Creatures, changes);
    CompareSpawns(_data->CreatureSpawns, after._data->CreatureSpawns, changes.Creatures);
    CompareEntries(_data->GameObjects, after._data->GameObjects, REFRESH_MODEL, changes.GameObjects, changes);
    CompareSpawns(_data->GameObjectSpawns, after._data->GameObjectSpawns, changes.GameObjects);
    changes.Counts["creature_template"] = CountChanges(_data->Creatures, after._data->Creatures);
    changes.Counts["gameobject_template"] = CountChanges(_data->GameObjects, after._data->GameObjects);
    return changes;
}

void TemplateSnapshot::SendChangedPackets(TemplateSnapshot const& after, TemplateChanges& changes) const
{
    for (uint32 entry : SendPackets(sObjectMgr->GetCreatureTemplates(), _data->CreaturePackets, after._data->CreaturePackets, changes.UnsentPackets))
        changes.Creatures.Entries[entry] |= REFRESH_NAME;

    SendPackets(sObjectMgr->GetGameObjectTemplates(), _data->GameObjectPackets, after._data->GameObjectPackets, changes.UnsentPackets);
    SendPackets(sObjectMgr->GetItemTemplateStore(), _data->ItemPackets, after._data->ItemPackets, changes.UnsentPackets);
    SendPackets(sObjectMgr->GetQuestTemplates(), _data->QuestPackets, after._data->QuestPackets, changes.UnsentPackets);
}
}

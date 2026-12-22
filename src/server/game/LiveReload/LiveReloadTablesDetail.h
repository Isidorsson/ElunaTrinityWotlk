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

#ifndef TRINITYCORE_LIVE_RELOAD_TABLES_DETAIL_H
#define TRINITYCORE_LIVE_RELOAD_TABLES_DETAIL_H

#include "LiveReload.h"
#include "Map.h"
#include "MapManager.h"
#include "ObjectGuid.h"
#include "TypeContainerVisitor.h"
#include <bitset>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class Creature;
class GameObject;

/// Shared by the LiveReloadTables*.cpp files only.
namespace LiveReload::Tables
{
    /// One loader call each, in the order they have to run.
    enum class Step : uint8
    {
        TrinityStrings,
        BroadcastTexts,
        PageTexts,
        PageTextLocales,
        NpcTexts,
        NpcTextLocales,
        ItemTemplates,              // done by ItemReload
        ItemLocales,
        ItemEnchantments,
        ItemSetNames,
        CreatureModelInfo,
        GameObjectTemplates,
        GameObjectTemplateAddons,
        GameObjectOverrides,
        GameObjectLocales,
        CreatureTemplates,
        CreatureTemplateAddons,
        CreatureLocales,
        CreatureEquipment,
        CreatureMovementOverrides,
        CreatureClassLevelStats,
        CreatureSummonGroups,
        ReputationRewardRates,
        ReputationOnKill,
        ReputationSpillover,
        PointsOfInterest,
        PointOfInterestLocales,
        GameObjectQuestItems,
        CreatureQuestItems,
        Weather,
        Disables,
        SpellRebuild,               // done by SpellReload
        SpellRequired,
        SpellLearnSpells,
        SpellGroups,
        SpellProcs,
        SpellBonuses,
        SpellThreats,
        SpellEnchantProcs,
        Quests,
        QuestPoi,
        QuestLocales,
        QuestOfferRewardLocales,
        QuestRequestItemsLocales,
        CreatureQuestRelations,
        GameObjectQuestRelations,
        QuestGreetings,
        QuestGreetingLocales,
        SpellClicks,
        VehicleTemplates,
        VehicleTemplateAccessories,
        VehicleAccessories,
        VehicleSeatAddons,
        SpellAreas,
        AreaTriggerTeleports,
        AccessRequirements,
        QuestAreaTriggers,
        TavernAreaTriggers,
        AreaTriggerScripts,
        LfgDungeons,
        InstanceTemplates,
        InstanceEncounters,
        LfgRewards,
        Graveyards,
        SpellTargetPositions,
        PlayerInfo,
        PlayerTotemModels,
        ExplorationXp,
        PetLevelStats,
        MailLevelRewards,
        LootCreature,
        LootFishing,
        LootGameObject,
        LootItem,
        LootMail,
        LootMilling,
        LootPickpocketing,
        LootSkinning,
        LootDisenchant,
        LootProspecting,
        LootSpell,
        LootReference,
        SkillDiscovery,
        SkillExtraItems,
        SkillPerfectItems,
        SkillFishing,
        AchievementCriteriaData,
        AchievementRewards,
        AchievementRewardLocales,
        GameObjectsForQuests,
        BattlegroundTemplates,
        BattleMasters,
        GameTeleports,
        Trainers,
        Vendors,
        Waypoints,                  // called by TableReload::Run, which needs the changed paths
        Conditions,                 // with gossip_menu and gossip_menu_option, their conditions are part of the menus
        GossipMenuOptionLocales,
        FactionChangeAchievements,
        FactionChangeItems,
        FactionChangeQuests,
        FactionChangeReputations,
        FactionChangeSpells,
        FactionChangeTitles,
        EventScripts,
        WaypointScripts,
        SpellScriptNames,
        CreatureTexts,
        CreatureTextLocales,
        SmartScripts,
        CreatureQueries,
        GameObjectQueries,
        ItemQueries,
        QuestQueries,
        QuestPoiQueries,

        Max
    };

    using StepSet = std::bitset<std::size_t(Step::Max)>;

    struct TableInfo
    {
        Step FirstStep;
        Kind Type;
    };

    std::map<std::string, TableInfo> const& GetRegistry();

    /// The loader of a table and all follow-ups, or nothing for unknown tables.
    StepSet GetSteps(std::string const& table);

    /// Null for the steps that are done elsewhere.
    using Loader = void (*)();
    Loader GetLoader(Step step);

    /// Loaders that refuse to run while a script of these tables is scheduled on a map.
    std::map<Step, std::string> const IdleScriptTables =
    {
        { Step::EventScripts,    "event_scripts" },
        { Step::WaypointScripts, "waypoint_scripts" }
    };

    /// Remembers which tables have a real amount of rows. The first call has to be made at startup.
    std::set<std::string> const& GetFilledTables();

    /// Tables that must not be loaded now, with the reason. A table is also refused for the
    /// broken rows of another one, if that one has to be loaded again along with it.
    /// @param isBeforeDbcCommit accept rows that need DBC records which may arrive with this reload
    std::map<std::string, std::string> FindRefusedTables(std::set<std::string> const& tables, bool isBeforeDbcCommit);

    void ReportUnknownScriptNames(std::set<std::string> const& tables, Report& report);

    template<typename ObjectType, typename Worker>
    struct SpawnedVisitor
    {
        Worker const& Work;

        void Visit(std::unordered_map<ObjectGuid, ObjectType*>& objects)
        {
            for (auto const& [guid, object] : objects)
                if (object && object->IsInWorld())
                    Work(object);
        }

        template<typename OtherType>
        void Visit(std::unordered_map<ObjectGuid, OtherType*>&) { }
    };

    /// Calls the worker for each creature or gameobject on all maps. Pets are not creatures here.
    /// The map list is locked meanwhile: the worker must not look for maps or change any object.
    template<typename ObjectType, typename Worker>
    void ForEachSpawned(Worker const& worker)
    {
        sMapMgr->DoForAllMaps([&worker](Map* map)
        {
            SpawnedVisitor<ObjectType, Worker> visitor{ worker };
            TypeContainerVisitor<SpawnedVisitor<ObjectType, Worker>, MapStoredObjectTypesContainer> containerVisitor(visitor);
            containerVisitor.Visit(map->GetObjectsStore());
        });
    }

    /// What has to be done to a spawned object, a bit mask.
    enum RefreshFlags : uint8
    {
        REFRESH_TEMPLATE    = 0x01, // values copied from the template when it spawned
        REFRESH_MODEL       = 0x02, // gameobjects: size and display id
        REFRESH_FLAGS       = 0x04, // gameobjects: faction and flags
        REFRESH_AI          = 0x08,
        REFRESH_NAME        = 0x10, // players keep the name they saw first until the object appears again
        REFRESH_PATH        = 0x20  // restart the waypoint movement
    };

    enum class RefreshResult
    {
        Done,
        Later           // busy, for example in combat
    };

    RefreshResult RefreshCreature(Creature* creature, uint8 flags);
    RefreshResult RefreshGameObject(GameObject* object, uint8 flags);

    struct SpawnedChanges
    {
        std::unordered_map<uint32 /*entry*/, uint8 /*RefreshFlags*/> Entries;
        std::unordered_map<uint32 /*spawnId*/, uint8 /*RefreshFlags*/> SpawnIds;
    };

    struct TemplateChanges
    {
        SpawnedChanges Creatures;
        SpawnedChanges GameObjects;
        std::vector<uint32> RespawnEntries;         // creatures: a part of the change waits for the next spawn
        std::vector<uint32> FactionEntries;         // creatures: summons keep their faction
        std::vector<uint32> GameObjectModelEntries; // display id was changed
        std::map<std::string /*table*/, std::pair<uint32 /*changed*/, uint32 /*new*/>> Counts;
        std::size_t UnsentPackets = 0;              // too many to send
    };

    struct TemplateSnapshotData;

    /// Fingerprints of all templates the steps can change, to find out what a reload really changed.
    class TemplateSnapshot
    {
    public:
        explicit TemplateSnapshot(StepSet const& steps);
        ~TemplateSnapshot();

        TemplateChanges Compare(TemplateSnapshot const& after) const;

        /// Sends the query packets that differ from this snapshot to all players. Clients never ask twice for an entry.
        /// Marks the names of the affected spawned creatures as outdated.
        void SendChangedPackets(TemplateSnapshot const& after, TemplateChanges& changes) const;

    private:
        std::unique_ptr<TemplateSnapshotData> _data;
    };
}

#endif // TRINITYCORE_LIVE_RELOAD_TABLES_DETAIL_H

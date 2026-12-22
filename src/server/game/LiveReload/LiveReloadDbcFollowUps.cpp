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

#include "LiveReloadDbcData.h"
#include "AchievementMgr.h"
#include "GameEventMgr.h"
#include "LiveReloadTables.h"
#include "M2Stores.h"
#include "MMapFactory.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "TransportMgr.h"
#include "VMapFactory.h"
#include "VMapManager2.h"
#include "World.h"
#include "WorldSession.h"
#include <algorithm>

using namespace LiveReload;

namespace
{
    enum class Trigger
    {
        AnyChange,
        NewIds
    };

    /// Tables whose loader copies values of a file or skips rows with ids the file does not have
    struct TableFollowUp
    {
        char const* File;
        Trigger When;
        std::vector<char const*> Tables;
    };

    std::vector<TableFollowUp> const TableFollowUps =
    {
        { "Achievement.dbc",         Trigger::AnyChange, { "achievement_criteria_data", "achievement_reward" } },
        { "Achievement.dbc",         Trigger::NewIds,    { "access_requirement", "player_factionchange_achievement" } },
        { "Achievement_Criteria.dbc",Trigger::AnyChange, { "achievement_criteria_data" } },
        { "AreaTable.dbc",           Trigger::NewIds,    { "graveyard_zone", "skill_fishing_base_level" } },
        { "AreaTrigger.dbc",         Trigger::NewIds,    { "areatrigger_involvedrelation", "areatrigger_scripts", "areatrigger_tavern", "areatrigger_teleport" } },
        { "BattlemasterList.dbc",    Trigger::AnyChange, { "battleground_template" } },
        { "BattlemasterList.dbc",    Trigger::NewIds,    { "battlemaster_entry" } },
        { "CharTitles.dbc",          Trigger::NewIds,    { "achievement_reward", "player_factionchange_titles", "quest_template" } },
        { "CreatureDisplayInfo.dbc", Trigger::AnyChange, { "creature_model_info", "creature_template" } },
        { "CreatureDisplayInfo.dbc", Trigger::NewIds,    { "creature_template_addon", "player_totem_model" } },
        { "CreatureFamily.dbc",      Trigger::NewIds,    { "creature_template" } },
        { "CreatureModelData.dbc",   Trigger::AnyChange, { "creature_model_info" } },
        { "CreatureSpellData.dbc",   Trigger::NewIds,    { "creature_template" } },
        { "CreatureType.dbc",        Trigger::NewIds,    { "creature_template" } },
        { "CurrencyTypes.dbc",       Trigger::NewIds,    { "item_template" } },
        { "DungeonEncounter.dbc",    Trigger::AnyChange, { "instance_encounters" } },
        { "Emotes.dbc",              Trigger::NewIds,    { "broadcast_text", "creature_template_addon", "creature_text", "quest_greeting" } },
        { "Faction.dbc",             Trigger::NewIds,    { "creature_onkill_reputation", "item_template", "player_factionchange_reputations", "quest_template", "reputation_reward_rate", "reputation_spillover_template" } },
        { "FactionTemplate.dbc",     Trigger::NewIds,    { "creature_template", "gameobject_overrides", "gameobject_template_addon" } },
        { "GameObjectArtKit.dbc",    Trigger::NewIds,    { "gameobject_template_addon" } },
        { "GemProperties.dbc",       Trigger::NewIds,    { "item_template" } },
        { "Holidays.dbc",            Trigger::NewIds,    { "item_template" } },
        { "Item.dbc",                Trigger::AnyChange, { "item_template" } },
        { "Item.dbc",                Trigger::NewIds,    { "creature_equip_template", "creature_questitem", "gameobject_questitem" } },
        { "ItemBagFamily.dbc",       Trigger::NewIds,    { "item_template" } },
        { "ItemExtendedCost.dbc",    Trigger::NewIds,    { "npc_vendor" } },
        { "ItemLimitCategory.dbc",   Trigger::NewIds,    { "item_template" } },
        { "ItemRandomProperties.dbc",Trigger::NewIds,    { "item_template" } },
        { "ItemRandomSuffix.dbc",    Trigger::NewIds,    { "item_template" } },
        { "ItemSet.dbc",             Trigger::AnyChange, { "item_set_names" } },
        { "ItemSet.dbc",             Trigger::NewIds,    { "item_template" } },
        { "LFGDungeonExpansion.dbc", Trigger::AnyChange, { "lfg_dungeon_template" } },
        { "LFGDungeons.dbc",         Trigger::AnyChange, { "instance_encounters", "lfg_dungeon_rewards", "lfg_dungeon_template" } },
        { "Lock.dbc",                Trigger::NewIds,    { "gameobject_template", "item_template" } },
        { "MailTemplate.dbc",        Trigger::NewIds,    { "achievement_reward", "mail_level_reward", "quest_template" } },
        { "Map.dbc",                 Trigger::NewIds,    { "access_requirement", "areatrigger_teleport", "instance_template" } },
        { "QuestSort.dbc",           Trigger::NewIds,    { "quest_template" } },
        { "SkillLine.dbc",           Trigger::NewIds,    { "item_template", "playercreateinfo_skills", "quest_template", "trainer" } },
        { "SoundEntries.dbc",        Trigger::NewIds,    { "broadcast_text", "creature_text" } },
        { "SpellFocusObject.dbc",    Trigger::NewIds,    { "gameobject_template" } },
        { "TotemCategory.dbc",       Trigger::NewIds,    { "item_template" } },
        { "Vehicle.dbc",             Trigger::NewIds,    { "creature_template" } },
        { "VehicleSeat.dbc",         Trigger::NewIds,    { "vehicle_seat_addon" } },
        { "WorldSafeLocs.dbc",       Trigger::AnyChange, { "battleground_template" } },
        { "WorldSafeLocs.dbc",       Trigger::NewIds,    { "graveyard_zone" } }
    };

    /// SpellInfo, its corrections and attributes are built from these. Talent and pet data in SpellMgr too.
    char const* const SpellSourceFiles[] =
    {
        "CreatureFamily.dbc", "LiquidType.dbc", "SkillLineAbility.dbc", "Spell.dbc", "SpellItemEnchantment.dbc", "SpellVisual.dbc",
        "Talent.dbc", "TalentTab.dbc"
    };

    /// SpellInfo points to these records and sees their changes. Only a missing one was stored as nullptr.
    char const* const SpellPointerFiles[] =
    {
        "SpellCastTimes.dbc", "SpellCategory.dbc", "SpellDuration.dbc", "SpellRadius.dbc", "SpellRange.dbc"
    };

    struct Limit
    {
        char const* File;
        Trigger When;
        char const* Text;
    };

    Limit const Limits[] =
    {
        { "ChrClasses.dbc",            Trigger::NewIds,    "a new class" },
        { "ChrRaces.dbc",              Trigger::NewIds,    "a new race" },
        { "GameObjectDisplayInfo.dbc", Trigger::NewIds,    "spawns the database already has with a new model, and the collision of that model" },
        { "Holidays.dbc",              Trigger::AnyChange, "the start times of events that belong to a changed holiday" },
        { "Map.dbc",                   Trigger::NewIds,    "spawns the database already has on a new map" },
        { "MapDifficulty.dbc",         Trigger::NewIds,    "the reset time of a new raid or heroic difficulty" }
    };

    bool IsTriggered(DbcStageData const& data, char const* file, Trigger when)
    {
        return when == Trigger::NewIds ? data.HasNewIds(file) : data.IsWritten(file);
    }

    template<std::size_t N>
    bool IsAnyWritten(DbcStageData const& data, char const* const (&files)[N])
    {
        return std::ranges::any_of(files, [&](char const* file) { return data.IsWritten(file); });
    }

    // Vmaps and mmaps refuse maps they were not told about
    void RegisterNewMaps(DbcStageData const& data)
    {
        if (!data.HasNewIds("Map.dbc"))
            return;

        std::vector<uint32> const& mapIds = data.Find("Map.dbc")->Changes.Added;
        VMAP::VMapFactory::createOrGetVMapManager()->InitializeThreadUnsafe(mapIds);
        MMAP::MMapFactory::createOrGetMMapManager()->InitializeThreadUnsafe(mapIds);
    }

    void ReportTaxiPaths(DbcStageData const& data, Report& report)
    {
        StagedFile const* file = data.Find("TaxiPathNode.dbc");
        if (!file)
            return;

        auto const& nodes = static_cast<DBCStorage<TaxiPathNodeEntry> const&>(*file->Info->Store);
        std::set<uint32> changedPaths;
        for (std::vector<uint32> const* ids : { &file->Changes.Changed, &file->Changes.Added, &file->Changes.Removed })
            for (uint32 id : *ids)
                changedPaths.insert(nodes.LookupEntry(id)->PathID);

        std::vector<uint32> scriptedPaths;
        for (uint32 path : changedPaths)
            if (path < sTaxiPathNodesByPath.size() && IsScriptedTaxiPath(sTaxiPathNodesByPath[path]))
                scriptedPaths.push_back(path);

        if (!scriptedPaths.empty())
            report.NeedsRestart("TaxiPathNode.dbc: a Lua script has replaced the nodes of path " + FormatIds(scriptedPaths));

        std::vector<uint32> transports;
        for (auto const& [entry, gameObject] : sObjectMgr->GetGameObjectTemplates())
            if (gameObject.type == GAMEOBJECT_TYPE_MAP_OBJ_TRANSPORT && changedPaths.contains(gameObject.moTransport.taxiPathId))
                transports.push_back(entry);

        if (!transports.empty())
            report.NeedsRestart("TaxiPathNode.dbc: the new route of transport " + FormatIds(transports));
    }

    // The database knows only what was saved
    void AddAchievementsOfOnlinePlayers()
    {
        for (AchievementEntry const* achievement : sAchievementStore)
            if (achievement->Flags & (ACHIEVEMENT_FLAG_REALM_FIRST_REACH | ACHIEVEMENT_FLAG_REALM_FIRST_KILL))
                for (auto const& [accountId, session] : sWorld->GetAllSessions())
                    if (Player const* player = session->GetPlayer(); player && player->HasAchieved(achievement->ID))
                        sAchievementMgr->SetRealmCompleted(achievement);
    }

    void ReportReputationIndexes(DbcStageData const& data, Report& report)
    {
        if (data.HasNewIds("Faction.dbc"))
            report.NeedsRestart("Faction.dbc: online players see a new faction after their next login");
    }
}

void LiveReload::PlanFollowUps(DbcStageData const& data, Plan& plan, Report& report)
{
    std::map<std::string, std::set<std::string>> startupTables;
    for (TableFollowUp const& followUp : TableFollowUps)
    {
        if (!IsTriggered(data, followUp.File, followUp.When))
            continue;

        for (char const* table : followUp.Tables)
        {
            if (TableReload::GetKind(table))
                plan.Tables.insert(table);
            else
                startupTables[followUp.File].insert(table);
        }
    }

    for (auto const& [file, tables] : startupTables)
        for (std::string const& table : tables)
            report.NeedsRestart(Trinity::StringFormat("{}: rows of {} that use its new records", file, table));

    bool const hasNewPointers = std::ranges::any_of(SpellPointerFiles, [&](char const* file) { return data.HasNewIds(file); });
    if (hasNewPointers || IsAnyWritten(data, SpellSourceFiles))
        plan.RebuildSpells = true;
}

void LiveReload::RebuildManagers(DbcStageData const& data)
{
    static constexpr char const* correctedFiles[] = { "Lock.dbc", "SkillLineAbility.dbc", "SummonProperties.dbc" };
    static constexpr char const* achievementFiles[] = { "Achievement.dbc", "Achievement_Criteria.dbc", "WorldMapOverlay.dbc" };
    static constexpr char const* animationFiles[] = { "TransportAnimation.dbc", "TransportRotation.dbc" };

    auto isStaged = [&](char const* file) { return data.Find(file) != nullptr; };

    if (std::ranges::any_of(correctedFiles, isStaged))
        sSpellMgr->ApplyDbcCorrections();

    if (std::ranges::any_of(achievementFiles, isStaged))
    {
        sAchievementMgr->LoadAchievementReferenceList();
        sAchievementMgr->LoadAchievementCriteriaList();
        sAchievementMgr->LoadCompletedAchievements();
        AddAchievementsOfOnlinePlayers();
    }

    if (std::ranges::any_of(animationFiles, isStaged))
        sTransportMgr->LoadTransportAnimationAndRotation();

    if (isStaged("CinematicCamera.dbc"))
        LoadM2Cameras(sWorld->GetDataPath());

    if (isStaged("Holidays.dbc"))
        sGameEventMgr->LoadHolidayDates();

    if (isStaged("CreatureSpellData.dbc"))
        sSpellMgr->LoadPetDefaultSpells();

    RegisterNewMaps(data);
}

void LiveReload::ReportLimits(DbcStageData const& data, Report& report)
{
    for (Limit const& limit : Limits)
        if (IsTriggered(data, limit.File, limit.When))
            report.NeedsRestart(std::string(limit.File) + ": " + limit.Text);

    ReportTaxiPaths(data, report);
    ReportReputationIndexes(data, report);
}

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
#include "ConditionMgr.h"
#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "GameObject.h"
#include "LiveReloadTables.h"
#include "ObjectMgr.h"
#include "SharedDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include <algorithm>

// Mind the SQL in this file: a query the database rejects stops the server.

namespace LiveReload
{
namespace Tables
{
namespace
{
    // a table that had more rows than this is not emptied on purpose
    constexpr uint32 MIN_FILLED_ROWS = 20;
    constexpr uint32 MAX_LISTED_IDS = 5;
    constexpr uint32 MAX_LOOT_GROUP_ID = 127;
    // the store is an array that reaches up to the highest id
    constexpr uint32 MAX_POI_QUEST_ID = 1000000;

    using Reason = Optional<std::string>;

    std::string Join(std::vector<int64> const& ids)
    {
        std::string result;
        for (std::size_t i = 0; i < ids.size() && i < MAX_LISTED_IDS; ++i)
            result += (i ? ", " : "") + std::to_string(ids[i]);

        return ids.size() > MAX_LISTED_IDS ? result + "..." : result;
    }

    std::vector<int64> SelectIds(std::string const& sql)
    {
        std::vector<int64> ids;
        if (QueryResult result = WorldDatabase.Query(sql.c_str()))
        {
            do
                ids.push_back(result->Fetch()[0].GetInt64());
            while (result->NextRow());
        }

        return ids;
    }

    /// Reason with the ids the query found, or nothing when it found none.
    Reason RefuseIds(std::vector<int64> const& ids, std::string const& what)
    {
        if (ids.empty())
            return {};

        return what + ": " + Join(ids);
    }

    /// Expects a query for pairs of ids, the second one is what the first one leads to.
    Reason FindLoop(char const* sql, std::string const& what)
    {
        std::multimap<int64, int64> links;
        if (QueryResult result = WorldDatabase.Query(sql))
        {
            do
            {
                Field const* fields = result->Fetch();
                links.emplace(fields[0].GetInt64(), fields[1].GetInt64());
            }
            while (result->NextRow());
        }

        // links to an end are fine, what is left in the end only leads in circles
        std::size_t previousCount = 0;
        while (previousCount != links.size())
        {
            previousCount = links.size();
            std::set<int64> sources;
            for (auto const& [from, to] : links)
                sources.insert(from);

            std::erase_if(links, [&sources](auto const& link) { return !sources.contains(link.second); });
        }

        if (links.empty())
            return {};

        return what + ": " + std::to_string(links.begin()->first);
    }

    Reason CheckLootTable(std::string const& table)
    {
        return RefuseIds(SelectIds(Trinity::StringFormat("SELECT DISTINCT Entry FROM {} WHERE GroupId > {}", table, MAX_LOOT_GROUP_ID)),
            table + " has a GroupId over 127 in entry");
    }

    Reason CheckReferenceLoot()
    {
        if (Reason reason = CheckLootTable("reference_loot_template"))
            return reason;

        return FindLoop("SELECT Entry, ABS(Reference) FROM reference_loot_template WHERE Reference <> 0", "reference_loot_template leads back to itself in entry");
    }

    Reason CheckCreatureTemplates(bool isBeforeDbcCommit)
    {
        if (isBeforeDbcCommit)
            return {};

        for (int64 faction : SelectIds("SELECT DISTINCT faction FROM creature_template"))
        {
            if (sFactionTemplateStore.LookupEntry(uint32(faction)))
                continue;

            return RefuseIds(SelectIds(Trinity::StringFormat("SELECT entry FROM creature_template WHERE faction = {}", faction)),
                Trinity::StringFormat("faction {} is not in FactionTemplate.dbc, used by creature_template", faction));
        }

        return {};
    }

    Reason CheckGameObjectTemplates()
    {
        QueryResult result = WorldDatabase.Query("SELECT entry, type FROM gameobject_template");
        if (!result)
            return {};

        std::set<uint32> changedTypes;
        std::vector<int64> refused;
        do
        {
            Field const* fields = result->Fetch();
            uint32 const entry = fields[0].GetUInt32();
            uint32 const type = fields[1].GetUInt8();
            if (type >= MAX_GAMEOBJECT_TYPE)
                return Trinity::StringFormat("gameobject_template {} has the unknown type {}", entry, type);

            GameObjectTemplate const* current = sObjectMgr->GetGameObjectTemplate(entry);
            if (!current || current->type == type)
                continue;

            if (current->type == GAMEOBJECT_TYPE_MAP_OBJ_TRANSPORT || type == GAMEOBJECT_TYPE_MAP_OBJ_TRANSPORT)
                refused.push_back(entry);
            else
                changedTypes.insert(entry);
        }
        while (result->NextRow());

        // the type decides which class and which data a spawned object has
        std::set<uint32> spawned;
        if (!changedTypes.empty())
            ForEachSpawned<GameObject>([&](GameObject const* object)
            {
                if (changedTypes.contains(object->GetEntry()))
                    spawned.insert(object->GetEntry());
            });

        refused.insert(refused.end(), spawned.begin(), spawned.end());
        return RefuseIds(refused, "the type of a gameobject cannot change while it is spawned, gameobject_template");
    }

    Reason CheckConditions(bool isBeforeDbcCommit)
    {
        // rows with a reference skip the validation of the loader
        if (Reason reason = RefuseIds(SelectIds(Trinity::StringFormat("SELECT DISTINCT SourceTypeOrReferenceId FROM conditions "
            "WHERE ConditionTypeOrReference < 0 AND SourceTypeOrReferenceId >= {}", uint32(CONDITION_SOURCE_TYPE_MAX))), "conditions has an unknown source type"))
            return reason;

        if (Reason reason = RefuseIds(SelectIds("SELECT DISTINCT c.ConditionTypeOrReference FROM conditions c WHERE c.ConditionTypeOrReference < 0 "
            "AND NOT EXISTS (SELECT 1 FROM conditions r WHERE r.SourceTypeOrReferenceId = c.ConditionTypeOrReference)"), "conditions uses a missing reference"))
            return reason;

        if (Reason reason = FindLoop("SELECT ABS(SourceTypeOrReferenceId), ABS(ConditionTypeOrReference) FROM conditions WHERE SourceTypeOrReferenceId < 0 "
            "AND ConditionTypeOrReference < 0 AND SourceTypeOrReferenceId <> ConditionTypeOrReference", "conditions has a reference that leads back to itself"))
            return reason;

        if (isBeforeDbcCommit)
            return {};

        std::vector<int64> spells = SelectIds(Trinity::StringFormat("SELECT DISTINCT SourceEntry FROM conditions WHERE ConditionTypeOrReference < 0 "
            "AND SourceTypeOrReferenceId = {} AND SourceGroup <> 0", uint32(CONDITION_SOURCE_TYPE_SPELL_IMPLICIT_TARGET)));
        std::erase_if(spells, [](int64 spell) { return sSpellMgr->GetSpellInfo(uint32(spell)) != nullptr; });
        return RefuseIds(spells, "conditions uses an unknown spell");
    }

    Reason CheckQuests()
    {
        if (Reason reason = RefuseIds(SelectIds("SELECT a.ID FROM quest_template_addon a JOIN quest_template_addon b ON b.ID = ABS(a.BreadcrumbForQuestId) "
            "WHERE a.BreadcrumbForQuestId <> 0 AND b.BreadcrumbForQuestId <> 0 AND NOT EXISTS (SELECT 1 FROM quest_template q WHERE q.ID = b.BreadcrumbForQuestId)"),
            "quest_template_addon has a breadcrumb that leads to a missing quest, quest"))
            return reason;

        // some of the buffers in the client have no length check
        return RefuseIds(SelectIds("SELECT ID FROM quest_template WHERE LENGTH(LogTitle) >= 512 OR LENGTH(LogDescription) >= 3000 OR LENGTH(QuestDescription) >= 3000 "
            "OR LENGTH(AreaDescription) >= 512 OR LENGTH(QuestCompletionLog) >= 2048 OR LENGTH(ObjectiveText1) >= 256 OR LENGTH(ObjectiveText2) >= 256 "
            "OR LENGTH(ObjectiveText3) >= 256 OR LENGTH(ObjectiveText4) >= 256"), "quest_template has a text that is too long for the client, quest");
    }

    Reason CheckQuestLocales()
    {
        return RefuseIds(SelectIds("SELECT DISTINCT ID FROM quest_template_locale WHERE LENGTH(Title) >= 512 OR LENGTH(Details) >= 3000 OR LENGTH(Objectives) >= 3000 "
            "OR LENGTH(EndText) >= 512 OR LENGTH(CompletedText) >= 2048 OR LENGTH(ObjectiveText1) >= 256 OR LENGTH(ObjectiveText2) >= 256 "
            "OR LENGTH(ObjectiveText3) >= 256 OR LENGTH(ObjectiveText4) >= 256"), "quest_template_locale has a text that is too long for the client, quest");
    }

    Reason CheckPlayerInfo()
    {
        for (char const* table : { "playercreateinfo", "player_classlevelstats", "player_levelstats", "player_xp_for_level" })
            if (SelectIds(Trinity::StringFormat("SELECT 1 FROM {} LIMIT 1", table)).empty())
                return Trinity::StringFormat("{} is empty", table);

        if (!SelectIds("SELECT 1 FROM player_classlevelstats WHERE level = 0 LIMIT 1").empty() || !SelectIds("SELECT 1 FROM player_levelstats WHERE level = 0 LIMIT 1").empty())
            return "player_classlevelstats or player_levelstats has a row for level 0";

        std::vector<int64> const classes = SelectIds("SELECT DISTINCT class FROM player_classlevelstats WHERE level = 1 AND basehp > 0");
        for (ChrClassesEntry const* entry : sChrClassesStore)
            if (entry->ID < MAX_CLASSES && std::ranges::find(classes, int64(entry->ID)) == classes.end())
                return Trinity::StringFormat("player_classlevelstats has no health at level 1 for class {}", entry->ID);

        if (QueryResult result = WorldDatabase.Query("SELECT p.race, p.class FROM playercreateinfo p LEFT JOIN player_levelstats s ON s.race = p.race AND s.class = p.class "
            "AND s.level = 1 WHERE s.str IS NULL OR s.str = 0"))
        {
            do
            {
                Field const* fields = result->Fetch();
                uint32 const race = fields[0].GetUInt32();
                uint32 const playerClass = fields[1].GetUInt32();
                if (sChrRacesStore.LookupEntry(race) && sChrClassesStore.LookupEntry(playerClass))
                    return Trinity::StringFormat("player_levelstats has no strength at level 1 for race {} class {}", race, playerClass);
            }
            while (result->NextRow());
        }

        return {};
    }

    Reason CheckPetLevelStats()
    {
        std::vector<int64> pets = SelectIds("SELECT DISTINCT p.creature_entry FROM pet_levelstats p WHERE NOT EXISTS "
            "(SELECT 1 FROM pet_levelstats q WHERE q.creature_entry = p.creature_entry AND q.level = 1 AND q.hp > 0)");
        std::erase_if(pets, [](int64 entry) { return !sObjectMgr->GetCreatureTemplate(uint32(entry)); });
        return RefuseIds(pets, "pet_levelstats has no health at level 1 for creature");
    }

    Reason CheckStep(Step step, bool isBeforeDbcCommit)
    {
        switch (step)
        {
            case Step::CreatureTemplates:
                return CheckCreatureTemplates(isBeforeDbcCommit);
            case Step::GameObjectTemplates:
                return CheckGameObjectTemplates();
            case Step::Conditions:
                return CheckConditions(isBeforeDbcCommit);
            case Step::Quests:
                return CheckQuests();
            case Step::QuestLocales:
                return CheckQuestLocales();
            case Step::QuestPoi:
                return RefuseIds(SelectIds(Trinity::StringFormat("SELECT DISTINCT QuestID FROM quest_poi WHERE QuestID > {}", MAX_POI_QUEST_ID)), "quest_poi has a very high QuestID");
            case Step::PlayerInfo:
                return CheckPlayerInfo();
            case Step::PetLevelStats:
                return CheckPetLevelStats();
            case Step::PageTexts:
                return FindLoop("SELECT ID, NextPageID FROM page_text WHERE NextPageID <> 0", "page_text leads back to itself in page");
            case Step::Vendors:
                return FindLoop("SELECT entry, -item FROM npc_vendor WHERE item < 0", "npc_vendor leads back to itself in entry");
            case Step::VehicleTemplateAccessories:
                return FindLoop("SELECT entry, accessory_entry FROM vehicle_template_accessory", "vehicle_template_accessory leads back to itself in entry");
            case Step::SpellTargetPositions:
                return RefuseIds(SelectIds(Trinity::StringFormat("SELECT DISTINCT ID FROM spell_target_position WHERE EffectIndex >= {}", uint32(MAX_SPELL_EFFECTS))),
                    "spell_target_position has an EffectIndex over 2 for spell");
            case Step::SpellRebuild:
                return RefuseIds(SelectIds(Trinity::StringFormat("SELECT DISTINCT spell FROM spell_pet_auras WHERE effectId >= {}", uint32(MAX_SPELL_EFFECTS))),
                    "spell_pet_auras has an effectId over 2 for spell");
            case Step::LootCreature:
                return CheckLootTable("creature_loot_template");
            case Step::LootFishing:
                return CheckLootTable("fishing_loot_template");
            case Step::LootGameObject:
                return CheckLootTable("gameobject_loot_template");
            case Step::LootItem:
                return CheckLootTable("item_loot_template");
            case Step::LootMail:
                return CheckLootTable("mail_loot_template");
            case Step::LootMilling:
                return CheckLootTable("milling_loot_template");
            case Step::LootPickpocketing:
                return CheckLootTable("pickpocketing_loot_template");
            case Step::LootSkinning:
                return CheckLootTable("skinning_loot_template");
            case Step::LootDisenchant:
                return CheckLootTable("disenchant_loot_template");
            case Step::LootProspecting:
                return CheckLootTable("prospecting_loot_template");
            case Step::LootSpell:
                return CheckLootTable("spell_loot_template");
            case Step::LootReference:
                return CheckReferenceLoot();
            default:
                return {};
        }
    }

    /// Tables that had rows at startup and lost all of them. A loader would drop everything it had loaded.
    std::set<std::string> FindEmptiedTables(StepSet const& steps)
    {
        std::set<std::string> tables;
        for (std::string const& table : GetFilledTables())
            if (steps.test(std::size_t(GetRegistry().at(table).FirstStep)) && SelectIds(Trinity::StringFormat("SELECT 1 FROM {} LIMIT 1", table)).empty())
                tables.insert(table);

        return tables;
    }

    Reason CheckEmptied(StepSet const& steps, std::set<std::string> const& emptiedTables)
    {
        for (std::string const& table : emptiedTables)
            if (steps.test(std::size_t(GetRegistry().at(table).FirstStep)))
                return table + " is empty now, the old rows stay in use. Restart the server if it has to be empty";

        return {};
    }
}

std::set<std::string> const& GetFilledTables()
{
    static std::set<std::string> const tables = []
    {
        std::set<std::string> result;
        for (auto const& [table, info] : GetRegistry())
            if (SelectIds(Trinity::StringFormat("SELECT 1 FROM {} LIMIT {}", table, MIN_FILLED_ROWS)).size() >= MIN_FILLED_ROWS)
                result.insert(table);

        return result;
    }();

    return tables;
}

std::map<std::string, std::string> FindRefusedTables(std::set<std::string> const& tables, bool isBeforeDbcCommit)
{
    StepSet allSteps;
    for (std::string const& table : tables)
        allSteps |= GetSteps(table);

    std::set<std::string> const emptiedTables = FindEmptiedTables(allSteps);
    std::map<std::string, std::string> refused;
    std::map<std::size_t, Reason> results;
    for (std::string const& table : tables)
    {
        StepSet const steps = GetSteps(table);
        Reason reason = CheckEmptied(steps, emptiedTables);
        for (std::size_t i = 0; i < steps.size() && !reason; ++i)
        {
            if (!steps.test(i))
                continue;

            auto [itr, isNew] = results.try_emplace(i);
            if (isNew)
                itr->second = CheckStep(Step(i), isBeforeDbcCommit);

            reason = itr->second;
        }

        if (reason)
            refused.emplace(table, *reason);
    }

    return refused;
}

void ReportUnknownScriptNames(std::set<std::string> const& tables, Report& report)
{
    std::pair<char const*, char const*> const columns[] =
    {
        { "achievement_criteria_data", "IF(type = 11, ScriptName, '')" },   // the other types do not use the name
        { "areatrigger_scripts", "ScriptName" },
        { "battleground_template", "ScriptName" },
        { "conditions", "ScriptName" },
        { "creature_template", "ScriptName" },
        { "game_weather", "ScriptName" },
        { "gameobject_template", "ScriptName" },
        { "instance_template", "script" },
        { "item_template", "ScriptName" },
        { "spell_script_names", "ScriptName" }
    };

    for (auto const& [table, column] : columns)
    {
        if (!tables.contains(table))
            continue;

        QueryResult result = WorldDatabase.PQuery("SELECT DISTINCT {} FROM {} WHERE {} <> ''", column, table, column);
        if (!result)
            continue;

        do
        {
            std::string const name = result->Fetch()[0].GetString();
            if (!sObjectMgr->GetScriptId(name))
                report.NeedsRestart(Trinity::StringFormat("{}: script name '{}' is new, names are read at startup only", table, name));
        }
        while (result->NextRow());
    }
}
}

void TableReload::Check(Plan& plan, Report& report)
{
    for (auto const& [table, reason] : Tables::FindRefusedTables(plan.Tables, !plan.DbcFiles.empty()))
    {
        report.Refused(table + ": " + reason);
        plan.Tables.erase(table);
    }

    Tables::ReportUnknownScriptNames(plan.Tables, report);
}
}

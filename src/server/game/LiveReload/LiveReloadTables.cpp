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

#include "LiveReloadTables.h"
#include "ConditionMgr.h"
#include "Creature.h"
#include "DatabaseEnv.h"
#include "GameObject.h"
#include "LiveReloadTablesDetail.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "StringFormat.h"
#include "WaypointManager.h"
#include "World.h"
#include "WorldSession.h"
#include <utility>

namespace LiveReload
{
namespace
{
    using Tables::Step;
    using Tables::StepSet;

    constexpr std::size_t MAX_LISTED_ENTRIES = 5;

    bool Contains(StepSet const& steps, Step step) { return steps.test(std::size_t(step)); }

    std::string Join(std::vector<uint32> const& entries)
    {
        std::string result;
        for (std::size_t i = 0; i < entries.size() && i < MAX_LISTED_ENTRIES; ++i)
            result += (i ? ", " : "") + std::to_string(entries[i]);

        return entries.size() > MAX_LISTED_ENTRIES ? Trinity::StringFormat("{} and {} more", result, entries.size() - MAX_LISTED_ENTRIES) : result;
    }

    /// Quest marks, usable gameobjects and spell clicks are only sent when something happens.
    void RefreshPlayerMarks(StepSet const& steps)
    {
        bool isNeeded = false;
        for (Step step : { Step::Quests, Step::CreatureQuestRelations, Step::GameObjectQuestRelations, Step::GameObjectsForQuests, Step::SpellClicks, Step::Conditions })
            isNeeded |= Contains(steps, step);

        if (!isNeeded)
            return;

        for (auto const& [accountId, session] : sWorld->GetAllSessions())
        {
            Player* player = session ? session->GetPlayer() : nullptr;
            if (!player || !player->IsInWorld())
                continue;

            player->SendQuestGiverStatusMultiple();
            player->UpdateVisibleGameobjectsOrSpellClicks();
        }
    }

    void ReportDeletedRows(std::string const& table, std::size_t storeSize, Report& report)
    {
        QueryResult result = WorldDatabase.PQuery("SELECT COUNT(*) FROM {}", table);
        uint64 const rows = result ? result->Fetch()[0].GetUInt64() : 0;
        if (storeSize > rows)
            report.NeedsRestart(Trinity::StringFormat("{}: {} deleted rows stay in use", table, storeSize - rows));
    }

    void ReportTables(std::set<std::string> const& tables, Tables::TemplateChanges const& changes, std::size_t changedPaths, Report& report)
    {
        std::string others;
        for (std::string const& table : tables)
        {
            if (table == "waypoint_data")
                report.Applied(Trinity::StringFormat("waypoint_data: {} paths changed", changedPaths));
            else if (auto itr = changes.Counts.find(table); itr != changes.Counts.end())
                report.Applied(Trinity::StringFormat("{}: {} changed, {} new", table, itr->second.first, itr->second.second));
            else
                others += (others.empty() ? "" : ", ") + table;
        }

        if (!others.empty())
            report.Applied("Reloaded: " + others);

        if (tables.contains("creature_template"))
            ReportDeletedRows("creature_template", sObjectMgr->GetCreatureTemplates().size(), report);
        if (tables.contains("gameobject_template"))
            ReportDeletedRows("gameobject_template", sObjectMgr->GetGameObjectTemplates().size(), report);
    }

    /// Online players need the entry of their race and class, so it outlives its row.
    void ReportKeptPlayerInfo(Report& report)
    {
        std::set<std::pair<uint32, uint32>> rows;
        if (QueryResult result = WorldDatabase.Query("SELECT race, class FROM playercreateinfo"))
        {
            do
                rows.emplace(result->Fetch()[0].GetUInt8(), result->Fetch()[1].GetUInt8());
            while (result->NextRow());
        }

        for (uint32 race = 0; race < MAX_RACES; ++race)
            for (uint32 playerClass = 0; playerClass < MAX_CLASSES; ++playerClass)
                if (sObjectMgr->GetPlayerInfo(race, playerClass) && !rows.contains({ race, playerClass }))
                    report.NeedsRestart(Trinity::StringFormat("playercreateinfo: the row of race {} class {} is gone, but it can still be created", race, playerClass));
    }

    void ReportLimits(StepSet const& steps, Tables::TemplateChanges const& changes, Report& report)
    {
        if (!changes.RespawnEntries.empty())
            report.Applied("Spawned creatures need a respawn for a part of the change (another VehicleId or difficulty entry, or a taunt immunity, root, "
                "aura, mount, emote, path or visibility distance that was removed): " + Join(changes.RespawnEntries));
        if (!changes.FactionEntries.empty())
            report.Applied("Creatures that were summoned keep their faction until they are summoned again: " + Join(changes.FactionEntries));
        if (!changes.GameObjectModelEntries.empty())
            report.Applied("New gameobject display, players who see one already need a relog: " + Join(changes.GameObjectModelEntries));
        if (changes.UnsentPackets)
            report.Applied(Trinity::StringFormat("{} changed names or texts are too many to send, players see them after they clear their Cache folder", changes.UnsentPackets));
        if (Contains(steps, Step::PlayerInfo))
        {
            report.Applied("Online players get new base stats with their next level or login");
            ReportKeptPlayerInfo(report);
        }
        if (std::set<uint32> const& missing = sConditionMgr->GetMissingReferences(); Contains(steps, Step::Conditions) && !missing.empty())
            report.Applied("conditions: no row of these references is valid, see the server log: " + Join({ missing.begin(), missing.end() }));
    }
}

void TableReload::Run(Plan const& plan, Report& report)
{
    std::set<std::string> tables;
    for (std::string const& table : plan.Tables)
        if (Tables::GetRegistry().contains(table))
            tables.insert(table);

    // again, now with the new DBC records and spells
    for (auto const& [table, reason] : Tables::FindRefusedTables(tables, false))
    {
        report.Refused(table + ": " + reason);
        tables.erase(table);
    }

    StepSet steps;
    for (std::string const& table : tables)
        steps |= Tables::GetSteps(table);

    if (steps.none())
        return;

    Tables::TemplateSnapshot const before(steps);
    std::unordered_set<uint32> changedPaths;
    for (std::size_t i = 0; i < steps.size(); ++i)
    {
        if (!steps.test(i))
            continue;

        auto idleTable = Tables::IdleScriptTables.find(Step(i));
        if (idleTable != Tables::IdleScriptTables.end() && sMapMgr->IsScriptScheduled())
            _waitingTables.insert(idleTable->second);
        else if (Step(i) == Step::Waypoints)
            changedPaths = sWaypointMgr->Load();
        else if (Tables::Loader load = Tables::GetLoader(Step(i)))
            load();
    }

    Tables::TemplateSnapshot const after(steps);
    Tables::TemplateChanges changes = before.Compare(after);
    before.SendChangedPackets(after, changes);

    std::size_t const creatures = QueueSpawned<Creature>(changes.Creatures.Entries, changes.Creatures.SpawnIds, changedPaths);
    std::size_t const gameObjects = QueueSpawned<GameObject>(changes.GameObjects.Entries, changes.GameObjects.SpawnIds, {});
    RefreshPlayerMarks(steps);

    ReportTables(tables, changes, changedPaths.size(), report);
    ReportLimits(steps, changes, report);
    if (creatures || gameObjects)
        report.Applied(Trinity::StringFormat("Updating {} spawned creatures and {} gameobjects, those in combat or dead later", creatures, gameObjects));
    if (!_waitingTables.empty())
        report.Applied("event_scripts and waypoint_scripts are loaded as soon as no such script is running");
}

std::set<std::string> TableReload::TakeWaitingTables()
{
    if (_waitingTables.empty() || sMapMgr->IsScriptScheduled())
        return {};

    return std::exchange(_waitingTables, {});
}
}

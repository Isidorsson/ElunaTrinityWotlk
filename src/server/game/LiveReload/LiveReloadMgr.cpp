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

#include "LiveReloadMgr.h"
#include "Chat.h"
#include "Config.h"
#include "DatabaseEnv.h"
#include "LiveReloadDbc.h"
#include "LiveReloadItems.h"
#include "LiveReloadSpells.h"
#include "Log.h"
#include "StringFormat.h"
#include "Util.h"
#include "World.h"
#include <algorithm>
#include <utility>

using namespace LiveReload;

namespace
{
    // one save in an editor often touches several tables and files: wait for all of them, but not for a tool that never stops writing
    constexpr uint32 MAX_SETTLING_TIME = 10 * IN_MILLISECONDS;
    constexpr uint32 DATABASE_RETRY_TIME = 5 * IN_MILLISECONDS;
    constexpr uint32 WAIT_ANNOUNCE_TIME = 15 * IN_MILLISECONDS;
    constexpr std::size_t MAX_CHAT_LINES = 12;

    constexpr char const* ITEM_TABLE = "item_template";

    // rows of these tables are merged into the store of a DBC file
    std::map<std::string, std::string> const DbcOverlayTables =
    {
        { "achievement_dbc",     "Achievement.dbc" },
        { "spell_dbc",           "Spell.dbc" },
        { "spelldifficulty_dbc", "SpellDifficulty.dbc" }
    };

    /// Keeps an import from dropping a table between the check for missing tables and the last loader:
    /// a query for a missing table stops the server. The loaders share one connection by default, a
    /// lock on one of several connections would not help them.
    class TableLock
    {
    public:
        TableLock() : _active(sConfigMgr->GetIntDefault("WorldDatabase.SynchThreads", 1) == 1)
        {
            if (!_active)
                return;

            // the world stands still while this waits
            WorldDatabase.DirectExecute("SET SESSION lock_wait_timeout = 2");
            WorldDatabase.DirectExecute("START TRANSACTION");
        }

        ~TableLock()
        {
            if (!_active)
                return;

            WorldDatabase.DirectExecute("COMMIT");
            WorldDatabase.DirectExecute("SET SESSION lock_wait_timeout = DEFAULT");
        }

        TableLock(TableLock const&) = delete;
        TableLock& operator=(TableLock const&) = delete;

        /// Returns false if another program holds one of the tables.
        bool Lock(std::vector<std::string> const& tables)
        {
            if (!_active || tables.empty())
                return true;

            std::string query;
            for (std::string const& table : tables)
                query += Trinity::StringFormat("{}(SELECT 1 FROM `{}` LIMIT 1)", query.empty() ? "" : " UNION ALL ", table);

            return WorldDatabase.Query(query.c_str()) != nullptr;
        }

    private:
        bool _active;
    };

    std::string Join(std::set<std::string> const& names)
    {
        std::string result;
        for (std::string const& name : names)
            result += (result.empty() ? "" : ", ") + name;

        return result;
    }

    std::string FindDbcFile(std::string const& name)
    {
        for (std::string const& fileName : DbcStage::GetFileNames())
            if (StringEqualI(fileName, name) || StringEqualI(fileName, name + ".dbc"))
                return fileName;

        return {};
    }
}

LiveReloadMgr* LiveReloadMgr::instance()
{
    static LiveReloadMgr instance;
    return &instance;
}

void LiveReloadMgr::LoadConfig()
{
    _enabled = sConfigMgr->GetBoolDefault("LiveReload.Enable", false, true);
    if (!_enabled)
        return;

    std::pair<Kind, char const*> const options[] =
    {
        { Kind::Database,  "LiveReload.Database" },
        { Kind::Items,     "LiveReload.Items" },
        { Kind::Templates, "LiveReload.Templates" },
        { Kind::Dbc,       "LiveReload.Dbc" },
        { Kind::Spells,    "LiveReload.Spells" }
    };

    for (auto const& [kind, option] : options)
        if (!sConfigMgr->GetBoolDefault(option, true))
            _disabledKinds.insert(kind);

    std::string ignored = sConfigMgr->GetStringDefault("LiveReload.IgnoreTables", "");
    strToLower(ignored);
    for (std::string_view table : Trinity::Tokenize(ignored, ' ', false))
        _ignoredTables.emplace(table);

    _pollTimer.SetInterval(std::max(sConfigMgr->GetIntDefault("LiveReload.Interval", 1000), 250));
}

void LiveReloadMgr::RememberLoadStart()
{
    LoadConfig();
    if (!_enabled)
        return;

    if (IsKindEnabled(Kind::Dbc))
        _dbcWatcher.Initialize(sWorld->GetDataPath() + "dbc", DbcStage::GetFileNames());

    if (QueryResult result = WorldDatabase.Query("SELECT CAST(UNIX_TIMESTAMP(NOW()) AS UNSIGNED)"))
        _loadStart = result->Fetch()[0].GetUInt64();
}

void LiveReloadMgr::Initialize()
{
    if (!_enabled)
        return;

    _tableWatcher.Initialize(GetWatchedTables(), GetKnownTables(), _loadStart);

    QueryResult expiry = WorldDatabase.Query("SHOW VARIABLES LIKE 'information_schema_stats_expiry'");
    if (expiry && expiry->Fetch()[1].GetString() != "0")
        TC_LOG_ERROR("server.loading", "Live reload does not see edits of tables: this MySQL server caches write times. Set information_schema_stats_expiry = 0 in its configuration");

    TC_LOG_INFO("server.loading", ">> Live reload is on: edits of world tables and DBC files are applied while the server runs");
}

bool LiveReloadMgr::IsKindEnabled(Kind kind) const
{
    return !_disabledKinds.contains(kind);
}

std::set<std::string> LiveReloadMgr::GetKnownTables()
{
    std::set<std::string> tables = TableReload::GetRestartOnlyTables();
    for (std::string const& table : TableReload::GetTables())
        tables.insert(table);

    for (std::string const& table : TableReload::GetUnwatchedTables())
        tables.insert(table);

    for (auto const& [table, fileName] : DbcOverlayTables)
        tables.insert(table);

    return tables;
}

std::set<std::string> LiveReloadMgr::GetWatchedTables() const
{
    std::set<std::string> tables = GetKnownTables();
    for (std::string const& table : TableReload::GetUnwatchedTables())
        tables.erase(table);

    for (std::string const& table : _ignoredTables)
        tables.erase(table);

    return tables;
}

void LiveReloadMgr::SetPaused(bool paused)
{
    _paused = paused;
}

bool LiveReloadMgr::Request(std::string const& tableOrFile)
{
    if (!_enabled)
        return false;

    std::string table = tableOrFile;
    strToLower(table);
    if (GetKnownTables().contains(table))
    {
        std::scoped_lock lock(_lock);
        _changedTables.insert(table);
        return true;
    }

    std::string const fileName = FindDbcFile(tableOrFile);
    if (fileName.empty())
        return false;

    std::scoped_lock lock(_lock);
    _changedFiles.insert(fileName);
    return true;
}

std::vector<std::string> LiveReloadMgr::GetStatus() const
{
    std::vector<std::string> lines;
    lines.push_back(!_enabled ? "Live reload is off (LiveReload.Enable = 0)." : _paused ? "Live reload is paused." : "Live reload is on.");

    std::scoped_lock lock(_lock);
    if (!_changedTables.empty())
        lines.push_back("Waiting tables: " + Join(_changedTables));
    if (!_changedFiles.empty())
        lines.push_back("Waiting files: " + Join(_changedFiles));
    if (!_lastResult.empty())
    {
        lines.push_back("Last reload:");
        lines.insert(lines.end(), _lastResult.begin(), _lastResult.end());
    }

    return lines;
}

void LiveReloadMgr::Update(uint32 diff)
{
    if (!_enabled)
        return;

    _tables.UpdateSpawned();
    _tableWatcher.Update();

    _pollTimer.Update(diff);
    if (_pollTimer.Passed())
    {
        _pollTimer.Reset();
        _tableWatcher.Poll();
        _dbcWatcher.Poll();
    }

    CollectChanges();
    if (!_paused && IsReadyToApply(diff))
        Apply();
}

void LiveReloadMgr::CollectChanges()
{
    std::scoped_lock lock(_lock);
    _changedTables.merge(_tableWatcher.TakeChanged());
    _changedTables.merge(_tables.TakeWaitingTables());
    _changedFiles.merge(_dbcWatcher.TakeChanged());
    if (_changedTables.empty() && _changedFiles.empty())
        return;

    _changedTables.merge(std::exchange(_keptPlan.Tables, {}));
    _changedFiles.merge(std::exchange(_keptPlan.DbcFiles, {}));
}

void LiveReloadMgr::KeepForNextChange(Plan const& plan)
{
    std::scoped_lock lock(_lock);
    _keptPlan.Tables = plan.Tables;
    _keptPlan.DbcFiles = plan.DbcFiles;
}

bool LiveReloadMgr::IsReadyToApply(uint32 diff)
{
    {
        std::scoped_lock lock(_lock);
        if (_changedTables.empty() && _changedFiles.empty())
        {
            _settlingTime = 0;
            _waitingTime = 0;
            _waitAnnounced = false;
            return false;
        }
    }

    _retryTime -= std::min(_retryTime, diff);
    if (_retryTime || _tableWatcher.IsRecreating())
        return false;

    if (_tableWatcher.IsSettling() || _dbcWatcher.IsSettling())
    {
        _settlingTime += diff;
        if (_settlingTime < MAX_SETTLING_TIME)
            return false;
    }

    if (ItemModSuspension::IsPossibleNow())
        return true;

    _waitingTime += diff;
    if (_waitingTime >= WAIT_ANNOUNCE_TIME && !_waitAnnounced)
    {
        _waitAnnounced = true;
        TC_LOG_INFO("server.loading", "Live reload waits: a player is changing maps or is disarmed");
        ChatHandler(nullptr).SendGlobalGMSysMessage("[LiveReload] Waiting: a player is changing maps or is disarmed.");
    }

    return false;
}

void LiveReloadMgr::Apply()
{
    uint32 const startTime = getMSTime();

    // A loader may read other tables than the changed one, so one broken table stops all of them
    TableLock lock;
    std::set<std::string> const broken = _tableWatcher.FindTablesWithChangedColumns();
    if (broken.empty() && !lock.Lock(_tableWatcher.GetReadTables()))
    {
        WaitForDatabase();
        return;
    }

    Report report;
    Plan plan = BuildPlan(report);
    std::string subject;
    {
        std::scoped_lock lock(_lock);
        std::set<std::string> names = std::exchange(_changedTables, {});
        names.merge(std::exchange(_changedFiles, {}));
        subject = Join(names);
    }

    _settlingTime = 0;
    _waitingTime = 0;
    _waitAnnounced = false;

    if (!broken.empty())
    {
        KeepForNextChange(plan);
        report.Refused("Tables are missing or have other columns than at startup: " + Join(broken) + ". Repair them, or update and restart the server");
    }
    else if (!plan.IsEmpty() && !Execute(plan, report))
        report.Refused("Nothing was changed. Fix the data and save it again.");

    Publish(report, subject, GetMSTimeDiffToNow(startTime));
}

void LiveReloadMgr::WaitForDatabase()
{
    _retryTime = DATABASE_RETRY_TIME;
    if (_waitAnnounced)
        return;

    _waitAnnounced = true;
    TC_LOG_INFO("server.loading", "Live reload waits: another program holds a lock on a world table");
    ChatHandler(nullptr).SendGlobalGMSysMessage("[LiveReload] Waiting: another program holds a lock on a world table.");
}

Plan LiveReloadMgr::BuildPlan(Report& report) const
{
    std::set<std::string> tables;
    Plan plan;
    {
        std::scoped_lock lock(_lock);
        tables = _changedTables;
        plan.DbcFiles = _changedFiles;
    }

    for (std::string const& table : tables)
        AddTable(table, plan, report);

    if (!plan.DbcFiles.empty() && !IsKindEnabled(Kind::Dbc))
    {
        report.Refused(Join(plan.DbcFiles) + ": skipped, LiveReload.Dbc is off");
        plan.DbcFiles.clear();
    }

    return plan;
}

void LiveReloadMgr::AddTable(std::string const& table, Plan& plan, Report& report) const
{
    if (auto itr = DbcOverlayTables.find(table); itr != DbcOverlayTables.end())
    {
        plan.DbcFiles.insert(itr->second);
        return;
    }

    Optional<Kind> const kind = TableReload::GetKind(table);
    if (!kind)
    {
        report.NeedsRestart(table + ": the server reads it only at startup");
        return;
    }

    if (!IsKindEnabled(*kind))
    {
        report.Refused(table + ": skipped, this kind of reload is off in the config");
        return;
    }

    plan.Tables.insert(table);
    if (*kind == Kind::Spells)
        plan.RebuildSpells = true;
}

void LiveReloadMgr::RemoveDisabledFollowUps(Plan& plan, Report& report) const
{
    std::erase_if(plan.Tables, [&](std::string const& table)
    {
        // a rebuild of the spells is not complete without these
        if (plan.RebuildSpells && (table == "conditions" || SpellReload::GetTables().contains(table)))
            return false;

        Optional<Kind> const kind = TableReload::GetKind(table);
        if (!_ignoredTables.contains(table) && (!kind || IsKindEnabled(*kind)))
            return false;

        report.Refused(table + ": should be loaded again after this change, but it is switched off in the config");
        return true;
    });
}

bool LiveReloadMgr::Execute(Plan& plan, Report& report)
{
    DbcStage dbc;
    dbc.Stage(plan, report);
    if (_spellsPending && !plan.DbcFiles.empty())
        plan.RebuildSpells = true;

    if (plan.RebuildSpells)
    {
        if (!IsKindEnabled(Kind::Spells))
        {
            report.Refused("This change needs a spell rebuild, but LiveReload.Spells is off");
            return false;
        }

        plan.Tables.insert(SpellReload::GetTables().begin(), SpellReload::GetTables().end());
    }

    RemoveDisabledFollowUps(plan, report);

    TableReload::Check(plan, report);
    if (plan.RebuildSpells && !std::ranges::includes(plan.Tables, SpellReload::GetTables()))
        return false;

    ItemModSuspension suspension;
    bool const everyone = plan.RebuildSpells || dbc.ChangesItemMods();
    if (everyone)
        suspension.SuspendAll();

    if (!dbc.IsEmpty())
    {
        SpellReload::PrepareDbcCommit(dbc, report);
        dbc.Commit(report);
    }

    if (plan.RebuildSpells)
    {
        _spellsPending = !SpellReload::Rebuild(dbc, plan, report);
        for (std::string const& table : SpellReload::GetTables())
            plan.Tables.erase(table);

        RemoveDisabledFollowUps(plan, report);
    }

    ItemReload items;
    if (plan.Tables.erase(ITEM_TABLE) && items.Load(report))
    {
        if (!everyone)
            suspension.SuspendUsersOf(items.GetChangedEntries());

        items.Commit(report);
    }

    if (plan.RebuildSpells)
        SpellReload::RefreshPlayers(report);

    _tables.Run(plan, report);

    suspension.Resume();
    items.SendToClients();
    return true;
}

void LiveReloadMgr::Publish(Report const& report, std::string const& subject, uint32 duration)
{
    std::vector<std::string> lines;
    lines.push_back(Trinity::StringFormat("[LiveReload] {} ({} ms)", subject, duration));
    for (std::string const& line : report.GetRefused())
        lines.push_back("  Not applied: " + line);
    for (std::string const& line : report.GetNeedsRestart())
        lines.push_back("  Needs a restart: " + line);
    for (std::string const& line : report.GetApplied())
        lines.push_back("  " + line);

    for (std::string const& line : lines)
        TC_LOG_INFO("server.loading", "{}", line);

    {
        std::scoped_lock lock(_lock);
        _lastResult = lines;
    }

    if (lines.size() > MAX_CHAT_LINES)
    {
        std::size_t const hidden = lines.size() - (MAX_CHAT_LINES - 1);
        lines.resize(MAX_CHAT_LINES - 1);
        lines.push_back(Trinity::StringFormat("  ... {} more lines in the server log", hidden));
    }

    for (std::string const& line : lines)
        ChatHandler(nullptr).SendGlobalGMSysMessage(line.c_str());
}

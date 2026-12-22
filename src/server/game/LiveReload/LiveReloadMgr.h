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

#ifndef TRINITYCORE_LIVE_RELOAD_MGR_H
#define TRINITYCORE_LIVE_RELOAD_MGR_H

#include "LiveReload.h"
#include "LiveReloadTables.h"
#include "LiveReloadWatcher.h"
#include "Timer.h"
#include <atomic>
#include <mutex>

/// Watches the world database and the DBC folder and applies edits while the server runs.
/// A development tool, switched on with LiveReload.Enable.
class TC_GAME_API LiveReloadMgr
{
public:
    static LiveReloadMgr* instance();

    /// Must run before the first loader: whatever is saved later counts as a change.
    void RememberLoadStart();

    /// Must run after everything is loaded.
    void Initialize();

    /// Expects the world thread, with idle map workers and no packet handler or script on the stack.
    void Update(uint32 diff);

    bool IsEnabled() const { return _enabled; }

    // The following may be called from any thread, they take effect in the next Update.

    void SetPaused(bool paused);
    bool IsPaused() const { return _paused; }

    /// Queues a table or DBC file as if it had just been changed. Returns false for unknown names.
    bool Request(std::string const& tableOrFile);

    /// One line per fact: state, what is waiting and the outcome of the last reload.
    std::vector<std::string> GetStatus() const;

private:
    LiveReloadMgr() = default;

    void LoadConfig();
    bool IsKindEnabled(LiveReload::Kind kind) const;
    static std::set<std::string> GetKnownTables();
    std::set<std::string> GetWatchedTables() const;

    void CollectChanges();
    bool IsReadyToApply(uint32 diff);
    void Apply();
    LiveReload::Plan BuildPlan(LiveReload::Report& report) const;
    void KeepForNextChange(LiveReload::Plan const& plan);
    void AddTable(std::string const& table, LiveReload::Plan& plan, LiveReload::Report& report) const;
    /// The DBC and spell steps add tables without knowing the config.
    void RemoveDisabledFollowUps(LiveReload::Plan& plan, LiveReload::Report& report) const;
    bool Execute(LiveReload::Plan& plan, LiveReload::Report& report);
    void WaitForDatabase();
    void Publish(LiveReload::Report const& report, std::string const& subject, uint32 duration);

    bool _enabled = false;
    std::atomic<bool> _paused = false;
    std::set<LiveReload::Kind> _disabledKinds;
    std::set<std::string> _ignoredTables;

    LiveReload::TableWatcher _tableWatcher;
    LiveReload::DbcWatcher _dbcWatcher;
    LiveReload::TableReload _tables;
    IntervalTimer _pollTimer;

    mutable std::mutex _lock;               // guards the members below, commands may come from map threads
    std::set<std::string> _changedTables;
    std::set<std::string> _changedFiles;
    std::vector<std::string> _lastResult;

    uint32 _settlingTime = 0;
    uint32 _waitingTime = 0;
    bool _waitAnnounced = false;
    uint32 _retryTime = 0;                  // a table was locked by someone else

    uint64 _loadStart = 0;                  // database time
    bool _spellsPending = false;            // the last rebuild was refused, DBC records and SpellInfos differ
    LiveReload::Plan _keptPlan;             // refused because of missing tables or columns
};

#define sLiveReloadMgr LiveReloadMgr::instance()

#endif // TRINITYCORE_LIVE_RELOAD_MGR_H

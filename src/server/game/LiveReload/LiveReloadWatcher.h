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

#ifndef TRINITYCORE_LIVE_RELOAD_WATCHER_H
#define TRINITYCORE_LIVE_RELOAD_WATCHER_H

#include "AsyncCallbackProcessor.h"
#include "DatabaseEnvFwd.h"
#include "Define.h"
#include "QueryCallback.h"
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace LiveReload
{
    /// Finds world tables that were written, whoever wrote them.
    class TableWatcher
    {
    public:
        /// Reports changes of the watched tables from now on, and those since loadStart (database time).
        /// The columns are remembered for all tables a loader may read.
        void Initialize(std::set<std::string> watchedTables, std::set<std::string> const& readTables, uint64 loadStart);

        /// Asks the database for the last write time of all tables. Does nothing while an answer is pending.
        void Poll();
        void Update() { _queries.ProcessReadyCallbacks(); }

        /// True while a table is being written. A tool that sends many statements is best reloaded once.
        bool IsSettling() const { return !_unsettled.empty(); }
        /// True while an import drops and creates tables.
        bool IsRecreating() const { return _databaseTime < _recreatedUntil; }
        std::set<std::string> TakeChanged();

        /// All tables a loader may read, as far as they existed at startup.
        std::vector<std::string> GetReadTables() const;

        /// Compares the columns of all tables with those at startup. A loader that selects a missing
        /// column stops the server, so tables returned here must not be reloaded.
        std::set<std::string> FindTablesWithChangedColumns() const;

    private:
        struct Stamp
        {
            uint64 Written = 0;     // 0 while nothing was written since the database server started
            uint64 Created = 0;
        };

        using ColumnTypes = std::map<std::string /*column*/, std::string /*type*/>;

        void HandlePoll(QueryResult result);
        static std::unordered_map<std::string, ColumnTypes> LoadColumns();

        std::set<std::string> _tables;
        std::unordered_map<std::string, Stamp> _stamps;
        std::unordered_map<std::string, ColumnTypes> _columns;
        std::set<std::string> _unsettled;
        std::set<std::string> _changed;
        QueryCallbackProcessor _queries;
        uint64 _loadStart = 0;
        uint64 _databaseTime = 0;
        uint64 _recreatedUntil = 0;
        bool _hasBaseline = false;
    };

    /// Finds DBC files that were replaced or written in place.
    class DbcWatcher
    {
    public:
        void Initialize(std::filesystem::path folder, std::vector<std::string> const& fileNames);

        void Poll();

        bool IsSettling() const { return !_unsettled.empty(); }
        std::set<std::string> TakeChanged();

    private:
        struct Stamp
        {
            // Copies keep the time of their source, so a new file can be older than the one it replaces
            std::filesystem::file_time_type Written;
            uintmax_t Size = 0;

            bool operator==(Stamp const&) const = default;
        };

        static Stamp ReadStamp(std::filesystem::path const& file);

        std::filesystem::path _folder;
        std::map<std::string, Stamp> _stamps;
        std::set<std::string> _unsettled;
        std::set<std::string> _changed;
    };
}

#endif // TRINITYCORE_LIVE_RELOAD_WATCHER_H

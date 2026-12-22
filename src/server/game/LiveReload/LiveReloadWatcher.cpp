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

#include "LiveReloadWatcher.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "Util.h"
#include <algorithm>
#include <utility>

namespace
{
    // information_schema has whole seconds only: once this many seconds have passed, no later write can share the time stamp
    constexpr uint64 TABLE_SETTLE_SECONDS = 2;
    // between two tables of a dump there can be one long INSERT
    constexpr uint64 RECREATE_SETTLE_SECONDS = 10;

    std::string GetTableName(Field const& field)
    {
        std::string name = field.GetString();
        strToLower(name);
        return name;
    }
}

namespace LiveReload
{
void TableWatcher::Initialize(std::set<std::string> watchedTables, std::set<std::string> const& readTables, uint64 loadStart)
{
    _tables = std::move(watchedTables);
    _loadStart = loadStart;
    _columns = LoadColumns();
    std::erase_if(_columns, [&](auto const& columns) { return !readTables.contains(columns.first); });
    Poll();
}

void TableWatcher::Poll()
{
    if (!_queries.Empty())
        return;

    _queries.AddCallback(WorldDatabase.AsyncQuery(
        "SELECT TABLE_NAME, CAST(COALESCE(UNIX_TIMESTAMP(UPDATE_TIME), 0) AS UNSIGNED), CAST(COALESCE(UNIX_TIMESTAMP(CREATE_TIME), 0) AS UNSIGNED), "
        "CAST(UNIX_TIMESTAMP(NOW()) AS UNSIGNED) FROM information_schema.TABLES WHERE TABLE_SCHEMA = DATABASE() AND TABLE_TYPE = 'BASE TABLE'")
        .WithCallback([this](QueryResult result) { HandlePoll(std::move(result)); }));
}

void TableWatcher::HandlePoll(QueryResult result)
{
    // a failed query looks like an empty one, skip this round
    if (!result)
        return;

    do
    {
        Field const* fields = result->Fetch();
        std::string table = GetTableName(fields[0]);
        if (!_tables.contains(table))
            continue;

        Stamp current{ fields[1].GetUInt64(), fields[2].GetUInt64() };
        _databaseTime = fields[3].GetUInt64();

        Stamp& known = _stamps[table];
        // The write time goes back to 0 when the database server restarts or drops the table from its cache
        bool const written = current.Written && current.Written != known.Written;
        bool const created = current.Created != known.Created;
        known = current;

        if (!_hasBaseline)
        {
            if (std::max(current.Written, current.Created) >= _loadStart)
                _unsettled.insert(table);
            continue;
        }

        if (created)
            _recreatedUntil = _databaseTime + RECREATE_SETTLE_SECONDS;

        if (written || created)
            _unsettled.insert(table);
        else if (_databaseTime >= std::max(current.Written, current.Created) + TABLE_SETTLE_SECONDS && _unsettled.erase(table))
            _changed.insert(table);
    } while (result->NextRow());

    _hasBaseline = true;
}

std::set<std::string> TableWatcher::TakeChanged()
{
    return std::exchange(_changed, {});
}

std::vector<std::string> TableWatcher::GetReadTables() const
{
    std::vector<std::string> tables;
    for (auto const& [table, columns] : _columns)
        tables.push_back(table);

    return tables;
}

std::set<std::string> TableWatcher::FindTablesWithChangedColumns() const
{
    std::set<std::string> result;
    std::unordered_map<std::string, ColumnTypes> const current = LoadColumns();
    for (auto const& [table, columns] : _columns)
    {
        auto itr = current.find(table);
        // additional columns are fine, the loaders name the ones they read
        if (itr == current.end() || !std::includes(itr->second.begin(), itr->second.end(), columns.begin(), columns.end()))
            result.insert(table);
    }

    return result;
}

std::unordered_map<std::string, TableWatcher::ColumnTypes> TableWatcher::LoadColumns()
{
    std::unordered_map<std::string, ColumnTypes> columns;
    QueryResult result = WorldDatabase.Query("SELECT TABLE_NAME, COLUMN_NAME, COLUMN_TYPE FROM information_schema.COLUMNS WHERE TABLE_SCHEMA = DATABASE()");
    if (!result)
        return columns;

    do
    {
        Field const* fields = result->Fetch();
        columns[GetTableName(fields[0])].emplace(fields[1].GetString(), fields[2].GetString());
    } while (result->NextRow());

    return columns;
}

void DbcWatcher::Initialize(std::filesystem::path folder, std::vector<std::string> const& fileNames)
{
    _folder = std::move(folder);
    for (std::string const& fileName : fileNames)
        _stamps[fileName] = ReadStamp(_folder / fileName);
}

void DbcWatcher::Poll()
{
    for (auto& [fileName, known] : _stamps)
    {
        Stamp const current = ReadStamp(_folder / fileName);
        if (!(current == known))
        {
            known = current;
            _unsettled.insert(fileName);
        }
        // a file that is missing for a moment is about to be replaced
        else if (current.Size && _unsettled.erase(fileName))
            _changed.insert(fileName);
    }
}

std::set<std::string> DbcWatcher::TakeChanged()
{
    return std::exchange(_changed, {});
}

DbcWatcher::Stamp DbcWatcher::ReadStamp(std::filesystem::path const& file)
{
    std::error_code error;
    Stamp stamp;
    stamp.Written = std::filesystem::last_write_time(file, error);
    if (error)
        return {};

    stamp.Size = std::filesystem::file_size(file, error);
    return error ? Stamp() : stamp;
}
}

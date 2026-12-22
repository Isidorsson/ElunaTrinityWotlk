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

#ifndef TRINITYCORE_LIVE_RELOAD_DBC_DATA_H
#define TRINITYCORE_LIVE_RELOAD_DBC_DATA_H

#include "DBCStores.h"
#include "LiveReload.h"
#include <map>
#include <memory>

/// Shared by the LiveReloadDbc*.cpp files only.
namespace LiveReload
{
    /// A freshly read file and how it differs from the store in use
    struct StagedFile
    {
        DBCFileInfo const* Info = nullptr;
        std::unique_ptr<DBCStorageBase> Fresh;      // gone after the commit
        DBCStorageChanges Changes;

        /// T has to be the record type of the file.
        template<class T>
        T const* Lookup(uint32 id) const { return static_cast<DBCStorage<T> const&>(*Fresh).LookupEntry(id); }

        std::vector<uint32> GetWrittenIds() const;
    };

    struct DbcStageData
    {
        std::map<std::string, StagedFile> Files;

        StagedFile const* Find(std::string const& file) const;
        /// True if the file has changed or new records.
        bool IsWritten(std::string const& file) const;
        bool HasNewIds(std::string const& file) const;

        /// The record as it will be after the commit.
        template<class T>
        T const* Lookup(std::string const& file, DBCStorage<T> const& live, uint32 id) const
        {
            if (StagedFile const* staged = Find(file))
                if (T const* entry = staged->Lookup<T>(id))
                    return entry;

            return live.LookupEntry(id);
        }
    };

    /// Such as "12, 15, 18 and 40 more"
    std::string FormatIds(std::vector<uint32> const& ids);

    /// Keeps values running objects rely on as they are in use, whatever the file says.
    void KeepFixedValues(StagedFile& file, Report& report);
    /// Returns why the changed records would crash the server, or nothing.
    std::string FindProblem(DbcStageData const& data, StagedFile const& file);

    /// Adds the tables whose loaders use the changed records.
    void PlanFollowUps(DbcStageData const& data, Plan& plan, Report& report);
    /// Refreshes everything outside of DBCStores.cpp that was built from the merged files.
    void RebuildManagers(DbcStageData const& data);
    /// Names the effects that only a restart or a new login brings.
    void ReportLimits(DbcStageData const& data, Report& report);
}

#endif // TRINITYCORE_LIVE_RELOAD_DBC_DATA_H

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

#ifndef TRINITYCORE_LIVE_RELOAD_DBC_H
#define TRINITYCORE_LIVE_RELOAD_DBC_H

#include "LiveReload.h"
#include <memory>

class DBCStorageBase;

namespace LiveReload
{
    struct DbcStageData;

    /// Reads changed DBC files into temporary stores, then merges them into the live stores.
    class TC_GAME_API DbcStage
    {
    public:
        DbcStage();
        ~DbcStage();

        /// Exact names of all files the server loads.
        static std::vector<std::string> const& GetFileNames();

        /// Parses and validates every file in plan.DbcFiles together with its database overlay.
        /// Touches no live data. Invalid files are reported and removed from the plan.
        /// Adds the tables that have to be reloaded because of the new records, and sets
        /// plan.RebuildSpells when a staged file takes part in building SpellInfo.
        void Stage(Plan& plan, Report& report);

        bool IsEmpty() const;

        /// Ids of changed and added records in a staged file, empty when it was not staged.
        std::vector<uint32> GetChangedIds(std::string const& file) const;

        /// The new records of a staged file until Commit, nullptr when it was not staged. The old ones are still in the live store.
        DBCStorageBase const* GetStagedStore(std::string const& file) const;

        /// True if a changed record is read when item bonuses, enchantments or set effects are applied.
        bool ChangesItemMods() const;

        /// Overwrites the live records, then rebuilds everything derived from them outside of SpellMgr.
        void Commit(Report& report);

    private:
        std::unique_ptr<DbcStageData> _data;
    };
}

#endif // TRINITYCORE_LIVE_RELOAD_DBC_H

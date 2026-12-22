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

#ifndef TRINITYCORE_LIVE_RELOAD_TABLES_H
#define TRINITYCORE_LIVE_RELOAD_TABLES_H

#include "LiveReload.h"
#include "ObjectGuid.h"
#include "Optional.h"
#include <deque>
#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace LiveReload
{
    /// Reloads world tables other than item_template and the DBC overlays.
    class TC_GAME_API TableReload
    {
    public:
        /// How a table is reloaded, or nothing when the table is not used by a loader that may run twice.
        static Optional<Kind> GetKind(std::string const& table);
        /// All tables GetKind knows.
        static std::vector<std::string> GetTables();
        /// Tables the server reads at startup only.
        static std::set<std::string> const& GetRestartOnlyTables();
        /// Tables the server reads at startup only as well, but nobody looks for changes in them:
        /// commands such as .npc move write them, after they changed the running server.
        static std::set<std::string> const& GetUnwatchedTables();

        /// Looks for rows that would crash a loader or leave it with an empty store.
        /// Reports them and removes the table from the plan.
        static void Check(Plan& plan, Report& report);

        /// Runs the loaders in dependency order, then the shared follow-ups once each.
        void Run(Plan const& plan, Report& report);

        /// Refreshes spawned creatures and gameobjects of reloaded templates, some per call.
        void UpdateSpawned();

        /// Tables Run put off because one of their scripts was running, once none is running any more.
        std::set<std::string> TakeWaitingTables();

    private:
        /// The guid of an object is unique on its map only.
        using ObjectKey = std::tuple<uint32 /*mapId*/, uint32 /*instanceId*/, ObjectGuid>;

        /// The flags are Tables::RefreshFlags.
        template<typename ObjectType>
        std::size_t QueueSpawned(std::unordered_map<uint32, uint8> const& entries, std::unordered_map<uint32, uint8> const& spawnIds,
            std::unordered_set<uint32> const& waypointPaths);

        std::map<ObjectKey, uint8 /*RefreshFlags*/> _pending;
        std::deque<ObjectKey> _pendingOrder;
        std::set<std::string> _waitingTables;
    };
}

#endif // TRINITYCORE_LIVE_RELOAD_TABLES_H

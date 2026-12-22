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

#ifndef TRINITY_WAYPOINTMANAGER_H
#define TRINITY_WAYPOINTMANAGER_H

#include "Define.h"
#include "WaypointDefines.h"
#include <vector>
#include <unordered_map>
#include <unordered_set>

class TC_GAME_API WaypointMgr
{
    public:
        static WaypointMgr* instance();

        // Attempts to reload a single path from database
        void ReloadPath(uint32 id);

        // Loads all paths from database and returns the ids of new and changed ones. Can run again: creatures
        // keep pointers to paths, so a path stays at its address and one without rows keeps its old nodes
        std::unordered_set<uint32> Load();

        // Returns the path from a given id
        WaypointPath const* GetPath(uint32 id) const;

    private:
        WaypointMgr() { }

        // Returns false when the path already has these nodes
        bool SetNodes(uint32 id, std::vector<WaypointNode>&& nodes);

        std::unordered_map<uint32, WaypointPath> _waypointStore;
};

#define sWaypointMgr WaypointMgr::instance()

#endif

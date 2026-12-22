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

#include "WaypointManager.h"
#include "DatabaseEnv.h"
#include "GridDefines.h"
#include "MapManager.h"
#include "Log.h"
#include <algorithm>

namespace
{
    // expects the columns point, position_x, position_y, position_z, orientation, move_type, delay, action, action_chance
    Optional<WaypointNode> ReadNode(uint32 pathId, Field const* fields)
    {
        WaypointNode waypoint;
        waypoint.id = fields[0].GetUInt32();
        waypoint.x = fields[1].GetFloat();
        waypoint.y = fields[2].GetFloat();
        waypoint.z = fields[3].GetFloat();
        if (!fields[4].IsNull())
            waypoint.orientation = fields[4].GetFloat();

        Trinity::NormalizeMapCoord(waypoint.x);
        Trinity::NormalizeMapCoord(waypoint.y);

        waypoint.moveType = fields[5].GetUInt32();
        if (waypoint.moveType >= WAYPOINT_MOVE_TYPE_MAX)
        {
            TC_LOG_ERROR("sql.sql", "Waypoint {} of path {} in waypoint_data has invalid move_type, ignoring", waypoint.id, pathId);
            return {};
        }

        waypoint.delay = fields[6].GetUInt32();
        waypoint.eventId = fields[7].GetUInt32();
        waypoint.eventChance = uint8(fields[8].GetInt16());
        return waypoint;
    }

    bool IsSameNode(WaypointNode const& left, WaypointNode const& right)
    {
        return left.id == right.id && left.x == right.x && left.y == right.y && left.z == right.z && left.orientation == right.orientation
            && left.delay == right.delay && left.eventId == right.eventId && left.moveType == right.moveType && left.eventChance == right.eventChance;
    }
}

std::unordered_set<uint32> WaypointMgr::Load()
{
    uint32 oldMSTime = getMSTime();

    std::unordered_set<uint32> changedPaths;

    //                                                0    1         2           3          4            5           6        7      8           9
    QueryResult result = WorldDatabase.Query("SELECT id, point, position_x, position_y, position_z, orientation, move_type, delay, action, action_chance FROM waypoint_data ORDER BY id, point");

    if (!result)
    {
        TC_LOG_INFO("server.loading", ">> Loaded 0 waypoints. DB table `waypoint_data` is empty!");
        return changedPaths;
    }

    std::unordered_map<uint32, std::vector<WaypointNode>> loadedPaths;
    uint32 count = 0;

    do
    {
        Field const* fields = result->Fetch();
        uint32 pathId = fields[0].GetUInt32();
        if (Optional<WaypointNode> waypoint = ReadNode(pathId, fields + 1))
        {
            loadedPaths[pathId].push_back(*waypoint);
            ++count;
        }
    }
    while (result->NextRow());

    for (auto& [pathId, nodes] : loadedPaths)
        if (SetNodes(pathId, std::move(nodes)))
            changedPaths.insert(pathId);

    TC_LOG_INFO("server.loading", ">> Loaded {} waypoints in {} ms", count, GetMSTimeDiffToNow(oldMSTime));
    return changedPaths;
}

WaypointMgr* WaypointMgr::instance()
{
    static WaypointMgr instance;
    return &instance;
}

void WaypointMgr::ReloadPath(uint32 id)
{
    WorldDatabasePreparedStatement* stmt = WorldDatabase.GetPreparedStatement(WORLD_SEL_WAYPOINT_DATA_BY_ID);

    stmt->setUInt32(0, id);

    PreparedQueryResult result = WorldDatabase.Query(stmt);

    if (!result)
        return;

    std::vector<WaypointNode> nodes;
    do
    {
        if (Optional<WaypointNode> waypoint = ReadNode(id, result->Fetch()))
            nodes.push_back(*waypoint);
    }
    while (result->NextRow());

    SetNodes(id, std::move(nodes));
}

bool WaypointMgr::SetNodes(uint32 id, std::vector<WaypointNode>&& nodes)
{
    auto [itr, isNew] = _waypointStore.try_emplace(id);
    WaypointPath& path = itr->second;
    if (!isNew && std::equal(path.nodes.begin(), path.nodes.end(), nodes.begin(), nodes.end(), IsSameNode))
        return false;

    path.id = id;
    path.nodes = std::move(nodes);
    return true;
}

WaypointPath const* WaypointMgr::GetPath(uint32 id) const
{
    auto itr = _waypointStore.find(id);
    if (itr != _waypointStore.end())
        return &itr->second;

    return nullptr;
}

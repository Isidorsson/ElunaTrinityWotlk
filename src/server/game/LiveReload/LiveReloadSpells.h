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

#ifndef TRINITYCORE_LIVE_RELOAD_SPELLS_H
#define TRINITYCORE_LIVE_RELOAD_SPELLS_H

#include "LiveReload.h"

namespace LiveReload
{
    class DbcStage;

    /// Rebuilds the spell store after a change to Spell.dbc, a DBC it depends on, or a spell table.
    class TC_GAME_API SpellReload
    {
    public:
        /// World tables read by Rebuild.
        static std::set<std::string> const& GetTables();

        /// Removes the auras whose removal still needs the old DBC records, and remembers the old
        /// ranks of changed talents for Rebuild. Must run before DbcStage::Commit.
        static void PrepareDbcCommit(DbcStage const& stage, Report& report);

        /// Builds a second spell store, compares it with the live one, stops all casts and removes all
        /// auras of the changed spells, then overwrites only these at their old addresses.
        /// Then resets the players who lost a talent rank, and adds follow-up tables such as `conditions` to the plan.
        /// Expects that no player is between maps and that item mods are suspended.
        /// Returns false if the old spells stay in use. The committed DBC records are applied by the next rebuild.
        static bool Rebuild(DbcStage const& stage, Plan& plan, Report& report);

        /// Gives players and pets their passive spells back and teaches them what is new. Belongs after the
        /// commit of new items, because a craft spell is only valid when its items exist, and before item
        /// mods are resumed. Does nothing if no rebuild went through since the last call.
        static void RefreshPlayers(Report& report);
    };
}

#endif // TRINITYCORE_LIVE_RELOAD_SPELLS_H

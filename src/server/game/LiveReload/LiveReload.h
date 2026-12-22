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

#ifndef TRINITYCORE_LIVE_RELOAD_H
#define TRINITYCORE_LIVE_RELOAD_H

#include "Define.h"
#include <set>
#include <string>
#include <vector>

/// Applies edits of world tables and DBC files to a running server.
///
/// Everything in this namespace runs on the world thread, from LiveReloadMgr::Update. The map
/// workers are idle at that point and no packet handler, spell or Lua frame is on the stack.
/// Game objects keep pointers into the stores, so a reload overwrites records in place
/// and never frees or erases them. Rows that vanish from the source stay in memory.
namespace LiveReload
{
    /// Every kind of reload can be switched off by its own config option.
    enum class Kind
    {
        Database,   // tables whose loader replaces plain lookup data
        Items,      // item_template
        Templates,  // creature, gameobject and quest templates
        Dbc,        // .dbc files
        Spells      // everything that changes a SpellInfo
    };

    /// What one reload has to do. Steps may add follow-up work for the steps after them.
    struct Plan
    {
        std::set<std::string> Tables;       // world tables, lower case
        std::set<std::string> DbcFiles;     // exact names the server loads, such as "Spell.dbc"
        bool RebuildSpells = false;

        bool IsEmpty() const { return Tables.empty() && DbcFiles.empty() && !RebuildSpells; }
    };

    /// Collects one line per outcome. The manager logs them and shows them to game masters.
    class TC_GAME_API Report
    {
    public:
        void Applied(std::string line) { _applied.push_back(std::move(line)); }
        /// The old data stays in use until the source is saved again.
        void Refused(std::string line) { _refused.push_back(std::move(line)); }
        /// The edit is valid but has no (or no complete) effect before a restart.
        void NeedsRestart(std::string line) { _needsRestart.push_back(std::move(line)); }

        std::vector<std::string> const& GetApplied() const { return _applied; }
        std::vector<std::string> const& GetRefused() const { return _refused; }
        std::vector<std::string> const& GetNeedsRestart() const { return _needsRestart; }

    private:
        std::vector<std::string> _applied;
        std::vector<std::string> _refused;
        std::vector<std::string> _needsRestart;
    };
}

#endif // TRINITYCORE_LIVE_RELOAD_H

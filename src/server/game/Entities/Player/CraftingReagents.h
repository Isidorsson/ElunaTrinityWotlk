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

#ifndef TRINITY_CRAFTINGREAGENTS_H
#define TRINITY_CRAFTINGREAGENTS_H

#include "Define.h"

class Player;
class SpellInfo;

/// Where the materials of a spell come from. Recipes of professions can also use the account bank, and the player chooses
/// where they are taken from first. For every other spell it is what the player carries, as Player::HasItemCount has it.
namespace CraftingReagents
{
    TC_GAME_API bool Has(Player const* player, SpellInfo const* spellInfo, uint32 entry, uint32 count);
    TC_GAME_API void Take(Player* player, SpellInfo const* spellInfo, uint32 entry, uint32 count);
}

#endif // TRINITY_CRAFTINGREAGENTS_H

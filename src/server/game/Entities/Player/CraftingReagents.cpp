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

#include "CraftingReagents.h"
#include "AccountBank.h"
#include "Bag.h"
#include "DigitalStorage.h"
#include "Player.h"
#include "SpellInfo.h"
#include <algorithm>
#include <array>
#include <vector>

using WorldPackets::DigitalStorage::CraftSource;

namespace
{
    /// Returns how many are still needed.
    uint32 TakeFromBags(Player* player, uint32 entry, uint32 count)
    {
        // Destroying an item changes the bags, so they are looked through first
        std::vector<Item*> items;
        auto add = [&](Item* item)
        {
            if (item && item->GetEntry() == entry && !item->IsInTrade())
                items.push_back(item);
        };

        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            add(player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));

        for (uint8 slot = KEYRING_SLOT_START; slot < CURRENCYTOKEN_SLOT_END; ++slot)
            add(player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));

        for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
            if (Bag const* bag = player->GetBagByPos(bagSlot))
                for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                    add(bag->GetItemByPos(slot));

        for (Item* item : items)
        {
            if (!count)
                break;

            player->DestroyItemCount(item, count, true);
        }

        return count;
    }
}

bool CraftingReagents::Has(Player const* player, SpellInfo const* spellInfo, uint32 entry, uint32 count)
{
    if (player->HasItemCount(entry, count))
        return true;

    if (!spellInfo->HasAttribute(SPELL_ATTR0_TRADESPELL))
        return false;

    uint32 const inBank = player->GetAccountBank()->GetReagentCount(entry);
    return inBank >= count || (inBank && player->HasItemCount(entry, count - inBank));
}

void CraftingReagents::Take(Player* player, SpellInfo const* spellInfo, uint32 entry, uint32 count)
{
    if (spellInfo->HasAttribute(SPELL_ATTR0_TRADESPELL))
    {
        std::array order = { CraftSource::Bags, CraftSource::Storage, CraftSource::AccountBank };
        auto const first = std::ranges::find(order, player->GetDigitalStorage()->GetCraftSource());
        std::rotate(order.begin(), first, first + 1);

        for (CraftSource source : order)
        {
            if (!count)
                return;

            switch (source)
            {
                case CraftSource::Storage:
                    count -= player->GetDigitalStorage()->DestroyItemCount(entry, count);
                    break;
                case CraftSource::AccountBank:
                    count -= player->GetAccountBank()->DestroyReagents(entry, count);
                    break;
                default:
                    count = TakeFromBags(player, entry, count);
                    break;
            }
        }
    }

    // For a recipe only what the player wears is left by now
    if (count)
        player->DestroyItemCount(entry, count, true);
}

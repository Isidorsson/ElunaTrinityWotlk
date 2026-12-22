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

#include "LiveReloadItems.h"
#include "Item.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "Player.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include <shared_mutex>

namespace LiveReload
{
    std::vector<Player*> GetConnectedPlayers()
    {
        std::vector<Player*> players;

        std::shared_lock<std::shared_mutex> lock(*HashMapHolder<Player>::GetLock());
        for (auto const& [guid, player] : ObjectAccessor::GetPlayers())
            players.push_back(player);

        return players;
    }

    namespace
    {
        bool IsDisarmed(Player const* player)
        {
            return !player->CanUseAttackType(BASE_ATTACK) || !player->CanUseAttackType(OFF_ATTACK) || !player->CanUseAttackType(RANGED_ATTACK);
        }

        bool UsesAnyOf(Player const* player, std::unordered_set<uint32> const& itemEntries)
        {
            if (itemEntries.contains(player->GetUInt32Value(PLAYER_AMMO_ID)))
                return true;

            for (uint8 slot = EQUIPMENT_SLOT_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
                if (Item const* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                    if (itemEntries.contains(item->GetEntry()) || item->HasGemOf(itemEntries))
                        return true;

            return false;
        }

        constexpr std::array<CombatRating, 3> HasteRatingTypes = { CR_HASTE_MELEE, CR_HASTE_RANGED, CR_HASTE_SPELL };

        int32 GetRatingFromAuras(Player const* player, CombatRating rating)
        {
            int32 amount = 0;
            for (AuraEffect const* effect : player->GetAuraEffectsByType(SPELL_AURA_MOD_RATING))
                if (effect->GetMiscValue() & (1 << rating))
                    amount += effect->GetAmount();

            return amount;
        }
    }

    ItemModSuspension::~ItemModSuspension()
    {
        Resume();
    }

    bool ItemModSuspension::IsPossibleNow()
    {
        for (Player const* player : GetConnectedPlayers())
            if (!player->IsInWorld() || player->IsBeingTeleportedFar() || IsDisarmed(player))
                return false;

        return true;
    }

    void ItemModSuspension::SuspendAll()
    {
        for (Player* player : GetConnectedPlayers())
            Suspend(player);
    }

    void ItemModSuspension::SuspendUsersOf(std::unordered_set<uint32> const& itemEntries)
    {
        if (itemEntries.empty())
            return;

        for (Player* player : GetConnectedPlayers())
            if (UsesAnyOf(player, itemEntries))
                Suspend(player);
    }

    void ItemModSuspension::Suspend(Player* player)
    {
        // equip spells can not be cast without a map
        if (!player->IsInWorld())
            return;

        auto [itr, isNew] = _suspended.try_emplace(player->GetGUID());
        if (!isNew)
            return;

        // removing an item bonus also lowers the current values
        SuspendedState& state = itr->second;
        state.Health = player->GetHealth();
        for (uint8 power = 0; power < MAX_POWERS; ++power)
            state.Powers[power] = player->GetPower(Powers(power));

        player->SetCanModifyStats(false);
        player->_RemoveAllItemMods();

        // haste is taken off with the combat rating tables of the moment, so none of it may stay on while they change
        for (std::size_t i = 0; i < HasteRatingTypes.size(); ++i)
        {
            state.HasteRatings[i] = GetRatingFromAuras(player, HasteRatingTypes[i]);
            player->ApplyRatingMod(HasteRatingTypes[i], state.HasteRatings[i], false);
        }
    }

    void ItemModSuspension::Resume()
    {
        for (auto const& [guid, state] : std::exchange(_suspended, {}))
            if (Player* player = ObjectAccessor::FindConnectedPlayer(guid); player && player->IsInWorld())
                Restore(player, state);
    }

    void ItemModSuspension::Restore(Player* player, SuspendedState const& state)
    {
        for (std::size_t i = 0; i < HasteRatingTypes.size(); ++i)
            player->ApplyRatingMod(HasteRatingTypes[i], state.HasteRatings[i], true);

        // the points of a random suffix also come from RandPropPoints.dbc
        for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                if (item->GetItemRandomPropertyId() < 0)
                    item->UpdateItemSuffixFactor();

        player->_ApplyAllItemMods();

        // two worn items that met the same requirement kept its auras alive for each other, but both may have changed
        player->RemoveItemDependentAurasAndCasts(nullptr);

        // death took these away and only equipping the item again brings them back
        if (!player->IsAlive())
            player->RemoveOwnedAuras([](Aura const* aura)
            {
                return !aura->GetCastItemGUID().IsEmpty() && !aura->IsPassive() && !aura->IsDeathPersistent();
            });

        player->SetCanModifyStats(true);
        player->UpdateAllStats();

        player->SetHealth(state.Health);
        for (uint8 power = 0; power < MAX_POWERS; ++power)
            player->SetPower(Powers(power), state.Powers[power]);

        // its share of the owner's stats is only passed on when a single stat changes
        if (Pet* pet = player->GetPet())
            pet->UpdateAllStats();
    }
}

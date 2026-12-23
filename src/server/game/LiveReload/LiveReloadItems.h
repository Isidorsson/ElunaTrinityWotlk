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

#ifndef TRINITYCORE_LIVE_RELOAD_ITEMS_H
#define TRINITYCORE_LIVE_RELOAD_ITEMS_H

#include "LiveReload.h"
#include "ItemTemplate.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "SharedDefines.h"
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Item;
class Player;

namespace LiveReload
{
    /// All players who are logged in, also those between maps. The list is a copy, no lock is held.
    TC_GAME_API std::vector<Player*> GetConnectedPlayers();

    /// Takes the effects of worn items off players while the data these effects come from changes.
    class TC_GAME_API ItemModSuspension
    {
    public:
        ItemModSuspension() = default;
        ~ItemModSuspension();
        ItemModSuspension(ItemModSuspension const&) = delete;
        ItemModSuspension& operator=(ItemModSuspension const&) = delete;

        /// False while a player is between maps or disarmed. Suspending would then leave wrong stats.
        static bool IsPossibleNow();

        void SuspendAll();
        /// Only players who wear one of the items, use it as ammo or have it as a gem in worn gear.
        void SuspendUsersOf(std::unordered_set<uint32> const& itemEntries);

        /// Applies all effects again from the current data and restores health and powers. Safe to call twice.
        void Resume();

    private:
        struct SuspendedState
        {
            uint32 Health = 0;
            std::array<uint32, MAX_POWERS> Powers = { };
            std::array<int32, 3> HasteRatings = { };    // melee, ranged, spell: the part that comes from auras
        };

        void Suspend(Player* player);
        static void Restore(Player* player, SuspendedState const& state);

        std::unordered_map<ObjectGuid, SuspendedState> _suspended;
    };

    /// Reloads item_template.
    class TC_GAME_API ItemReload
    {
    public:
        /// Reads and validates the whole table and finds out which templates differ. Touches no live data.
        /// Has to run after Item.dbc and the other DBCs used in validation were committed.
        /// Returns false when the table must not be used.
        bool Load(Report& report);

        std::unordered_set<uint32> const& GetChangedEntries() const { return _changedEntries; }

        /// Overwrites the changed templates in place, updates the values copied onto existing items
        /// and rebuilds the query packets. Item mods of all users must be suspended.
        void Commit(Report& report);

        /// Sends the changed templates to all clients.
        void SendToClients() const;

    private:
        struct LoadedTemplate
        {
            ItemTemplate Template = { };
            ItemTemplateSource Source;
        };

        /// An item of a player that is made from a changed template or has a gem made from one.
        struct AffectedItem
        {
            Item* Target = nullptr;
            Player* Owner = nullptr;
            bool IsStored = false;          // in a slot that is saved with the player, not in his mail or the buyback list
            bool IsInDigitalStorage = false;
            bool IsInAccountBank = false;
        };

        /// One text per item, gathered so that a mass edit gives one line instead of thousands.
        struct LoadNotes
        {
            std::vector<std::string> NeedsItemDbc;
            std::vector<std::string> InvalidValues;
            std::vector<std::string> UnknownScripts;
            std::vector<std::string> BagTypeChanges;
        };

        void LoadRow(Field* fields, LoadNotes& notes);
        void FindDeletedRows(std::unordered_set<uint32> const& rows, Report& report);

        void KeepOccupiedBagSlots(std::vector<Player*> const& players, Report& report);
        std::vector<Player*> RemoveObtainSpells(std::vector<Player*> const& players) const;
        std::vector<AffectedItem> FindAffectedItems(std::vector<Player*> const& players) const;
        void UpdateFromOldTemplate(AffectedItem const& item) const;
        static void MarkChanged(AffectedItem const& item);
        void CheckHandsLater(std::vector<Player*> const& players) const;
        bool ChangesItemSetNames() const;

        std::unordered_map<uint32, LoadedTemplate> _loaded;     // changed and new templates only
        std::unordered_set<uint32> _changedEntries;
        std::vector<uint32> _deletedEntries;
        bool _randomEnchantsLoaded = false;
    };
}

#endif // TRINITYCORE_LIVE_RELOAD_ITEMS_H

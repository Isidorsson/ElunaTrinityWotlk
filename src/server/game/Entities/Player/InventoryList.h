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

#ifndef TRINITY_INVENTORYLIST_H
#define TRINITY_INVENTORYLIST_H

#include "DigitalStoragePackets.h"
#include "InventorySearch.h"
#include "ObjectGuid.h"
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class InventoryArrangement;
class Item;
class Player;
struct ItemTemplate;

/// What the player received since the login or since tidying up. Only the newest are remembered.
class TC_GAME_API ReceivedItems
{
public:
    static constexpr std::size_t MAX_ENTRIES = 200;

    void Add(uint32 entry);
    void Clear();
    /// Higher for what came later, 0 for what is not new.
    uint32 GetSerial(uint32 entry) const;

private:
    std::unordered_map<uint32 /*entry*/, uint32> _serials;
    std::map<uint32 /*serial*/, uint32> _entries;
    uint32 _lastSerial = 0;                                 ///< never starts again: the client remembers what it has shown
};

/// The items of an inventory as the player wants to see them: filtered, in groups and sorted.
/// It is built for one message and must not outlive the items, the marks and the view.
class TC_GAME_API InventoryList
{
public:
    struct View
    {
        WorldPackets::DigitalStorage::Category Category = WorldPackets::DigitalStorage::Category::All;
        WorldPackets::DigitalStorage::SortOrder Sort = WorldPackets::DigitalStorage::SortOrder::Name;
        bool IsReversed = false;
        bool AreEmptySlotsHidden = false;
        std::string Search;
    };

    struct Row
    {
        Item const* Object = nullptr;
        ItemTemplate const* Template = nullptr;
        std::string_view Name;
        WorldPackets::DigitalStorage::Category Category = WorldPackets::DigitalStorage::Category::Other;
        bool IsFavorite = false;
        uint32 NewSerial = 0;
        uint32 Slot = 0;

        // What it is sorted by, before the name. The lowest come first.
        uint8 Part = 0;                                     ///< number of the group in the list, the last one is for no group
        bool IsBehindFavorites = false;
        uint64 Order = 0;
        ObjectGuid::LowType Guid = 0;
    };

    struct Marks
    {
        InventoryArrangement const& Arrangement;
        std::unordered_set<uint32> const& Favorites;
        ReceivedItems const& Received;
    };

    InventoryList(Player const* owner, Marks const& marks, View const& view);

    InventoryList(InventoryList const&) = delete;
    InventoryList& operator=(InventoryList const&) = delete;

    /// The view with the empty slots, when nothing is filtered or sorted. Its rows are the slots, so it does not need the other items:
    /// AddSlots then takes the place of Add and Sort.
    bool HasSlots() const;
    uint32 GetSlotCount() const;
    void AddSlots(uint32 first, uint32 end, std::function<Item const*(ObjectGuid::LowType)> const& findItem);

    void Reserve(std::size_t count) { _rows.reserve(count); }
    /// Leaves out what does not match.
    void Add(Item const* item);
    /// Only this many rows from the start are in order afterwards, a page does not need more.
    void Sort(std::size_t count);

    /// A row without an object is an empty slot.
    std::vector<Row> const& GetRows() const { return _rows; }
    /// Without the empty slots.
    uint32 GetItemCount() const;
    std::vector<WorldPackets::DigitalStorage::PagePart> GetParts() const;

    /// What the quests in the log want to have or use, also those that are ready to be handed in.
    static std::unordered_set<uint32> GetQuestEntries(Player const* player);

private:
    Row MakeRow(Item const* item) const;
    /// The groups in the order of the list.
    std::vector<uint8> GetGroups() const;
    bool IsInCategory(Row const& row, bool isQuestItem) const;
    uint64 GetOrder(Row const& row) const;
    std::string_view GetName(Item const* item);

    Player const* const _owner;
    Marks const _marks;
    View const& _view;
    InventorySearch const _search;
    std::unordered_set<uint32> const _questEntries;
    std::unordered_map<uint8 /*group*/, uint8> _partByGroup;
    std::vector<uint32> _partCounts;
    std::vector<Row> _rows;
    std::deque<std::string> _composedNames;                 ///< a deque, because the rows point at them
};

#endif // TRINITY_INVENTORYLIST_H

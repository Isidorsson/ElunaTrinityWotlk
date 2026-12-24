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

#ifndef TRINITY_INVENTORYSLOTMAP_H
#define TRINITY_INVENTORYSLOTMAP_H

#include "DatabaseEnvFwd.h"
#include "Define.h"
#include "ObjectGuid.h"
#include "Optional.h"
#include <map>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

/// Which item lies in which slot of the inventory window. A part is a group of the player, or 0 for what is in no group, and all items
/// of one entry are in the same part. An item that leaves the list frees its slot, and the slot is remembered until something else lies there.
class TC_GAME_API InventorySlotMap
{
public:
    /// The highest slot a player can choose, and how many can stay empty behind the last item.
    static constexpr uint32 MAX_SLOT = 60000;
    static constexpr uint32 MAX_GAP = 200;
    static constexpr std::size_t MAX_MEMORIES = 500;

    struct ListedItem
    {
        ObjectGuid::LowType Guid = 0;
        uint32 Entry = 0;
    };

    struct Row
    {
        ObjectGuid::LowType Item = 0;                       ///< 0: what is remembered for the stacks of the entry
        uint32 Entry = 0;
        uint32 Slot = 0;
    };

    struct Memory
    {
        uint8 Part = 0;
        uint32 Slot = 0;
        uint32 Number = 0;                                  ///< higher for what left later
    };

    static bool IsMergeable(uint32 entry);

    void SaveToDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid);
    bool HasUnsavedChanges() const { return !_changedRows.empty(); }

    /// Up to the last item, with the empty slots before it.
    uint32 GetSlotCount(uint8 part) const;
    uint32 GetItemCount(uint8 part) const;
    /// 0 for an empty slot.
    ObjectGuid::LowType GetItemAt(uint8 part, uint32 slot) const;
    /// Nothing for an item that is not in the list.
    Optional<uint32> GetSlotOf(ObjectGuid::LowType guid) const;
    /// Whether it is in the list with this entry.
    bool Contains(ListedItem const& item) const;
    uint32 GetHighestSlot(uint8 part) const;
    uint32 FindFirstFree(uint8 part, Optional<uint32> except = {}) const;
    uint32 FindFreeBehind(uint8 part) const;

    Optional<Memory> GetMemory(ObjectGuid::LowType guid) const;
    /// The one that was remembered last for a stack of this entry.
    Optional<uint32> GetSlotForStack(uint32 entry) const;
    uint32 GetLastMemory() const { return _lastMemory; }

    /// For what was saved. A row that cannot be used is deleted with the next save.
    void Load(Row const& row, uint8 part, bool isListed, uint32 highestSlot);
    /// The slot must be free. The item leaves the one it had.
    void Put(ListedItem const& item, uint8 part, uint32 slot);
    /// To a free slot of the same part.
    void Move(ObjectGuid::LowType guid, uint32 slot);
    /// For two items of one part.
    void Swap(ObjectGuid::LowType left, ObjectGuid::LowType right);
    /// Frees the slot and remembers it.
    void Leave(ObjectGuid::LowType guid);
    /// Without a GUID for any stack of the entry. The slot must be free.
    void Remember(ListedItem const& item, uint8 part, uint32 slot);
    /// Empties the slots of a part, or only those of one entry, and remembers nothing. Returns the items in the order of their slots.
    std::vector<ListedItem> TakeOut(uint8 part, Optional<uint32> entry = {});
    /// All items of the list, without gaps. Forgets everything that is not among them.
    void SetOrder(std::span<std::pair<uint8 /*part*/, ListedItem> const> items);

private:
    struct Cell
    {
        ObjectGuid::LowType Item = 0;
        uint32 Entry = 0;                                   ///< 0: nothing here
        uint32 Memory = 0;                                  ///< not 0: the item is gone, the slot is free

        bool IsTaken() const { return Entry && !Memory; }
    };

    struct Part
    {
        std::vector<Cell> Cells;                            ///< the last one is never empty
        uint32 SlotCount = 0;
        uint32 ItemCount = 0;
        mutable uint32 FirstFree = 0;                       ///< everything before it is taken
    };

    struct Place
    {
        uint32 Entry = 0;
        uint32 Slot = 0;
        uint8 Part = 0;
        bool IsRemembered = false;
    };

    struct RowKey
    {
        ObjectGuid::LowType Item = 0;
        uint32 Entry = 0;

        bool operator==(RowKey const& right) const = default;
    };

    struct RowKeyHash
    {
        std::size_t operator()(RowKey const& key) const { return std::hash<uint64>()(uint64(key.Entry) << 32 | key.Item); }
    };

    Part const* FindPart(uint8 part) const;
    Cell& GetCell(Part& part, uint32 slot);
    static void Trim(Part& part);
    /// The item has no slot afterwards, and none is remembered for it.
    void Drop(ObjectGuid::LowType guid);
    void Free(Place const& place);
    void Forget(uint8 part, uint32 slot);
    Optional<uint32> GetSavedSlot(RowKey const& key) const;

    std::unordered_map<uint8, Part> _parts;
    std::unordered_map<ObjectGuid::LowType, Place> _places;
    std::map<uint32 /*number*/, std::pair<uint8 /*part*/, uint32 /*slot*/>> _memories;
    std::unordered_map<uint32 /*entry*/, std::vector<uint32 /*slot*/>> _slotsForStacks;    ///< only what can be merged
    uint32 _lastMemory = 0;

    std::unordered_set<RowKey, RowKeyHash> _changedRows;    ///< since the last save, also those that are gone
};

#endif // TRINITY_INVENTORYSLOTMAP_H

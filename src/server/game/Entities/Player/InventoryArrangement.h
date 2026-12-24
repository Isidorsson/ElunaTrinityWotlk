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

#ifndef TRINITY_INVENTORYARRANGEMENT_H
#define TRINITY_INVENTORYARRANGEMENT_H

#include "DatabaseEnvFwd.h"
#include "Define.h"
#include "InventorySlotMap.h"
#include "ObjectGuid.h"
#include "Optional.h"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct ItemTemplate;

/// The groups a player gave the inventory, and the slots in them. It has to be told what is in the list and never moves an item itself.
class TC_GAME_API InventoryArrangement
{
public:
    static constexpr std::size_t MAX_GROUPS = 40;
    static constexpr std::size_t MAX_NAME_LENGTH = 24;
    /// The part of the list with everything that is in no group.
    static constexpr uint8 NO_GROUP = 0;

    using ListedItem = InventorySlotMap::ListedItem;
    /// GUIDs by equipment slot, 0 where nothing is worn.
    using WornItems = std::vector<ObjectGuid::LowType>;

    enum class PlaceResult : uint8
    {
        Ok,
        TooFar                                              ///< too many empty slots behind the last item
    };

    struct Group
    {
        uint8 Id = NO_GROUP;
        std::string Name;
    };

    static bool IsMergeable(ItemTemplate const* itemTemplate);
    /// Removes what would break links in the chat (|), a character dump (\) or the layout.
    static std::string CleanName(std::string const& text);

    void LoadFromDB(PreparedQueryResult groups, PreparedQueryResult members, PreparedQueryResult slots, PreparedQueryResult oldPlaces);
    void SaveToDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid);
    static void DeleteFromDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid);
    bool HasUnsavedChanges() const;

    // Groups, in the order of the list
    std::vector<Group> const& GetGroups() const { return _groups; }
    bool HasGroup(uint8 id) const { return FindGroup(id) != _groups.end(); }
    uint8 GetGroupOf(uint32 entry) const;
    /// All items of the entry go to the first free slots there. Nothing happens if they are in that group already.
    void SetGroupOf(uint32 entry, uint8 id);
    /// The last one of the list. Returns NO_GROUP if there are too many.
    uint8 AddGroup(std::string name);
    void RenameGroup(uint8 id, std::string name);
    /// The items go to the first free slots of what is in no group.
    void DeleteGroup(uint8 id);
    /// NO_GROUP: behind all others.
    void MoveGroup(uint8 id, uint8 before);

    // Slots
    InventorySlotMap const& GetSlots() const { return _slots; }
    /// False until the items get their slots for the first time.
    bool HasSlots() const { return _hasSlots; }
    /// Number in the own order of versions without slots, only until there are slots.
    Optional<uint32> GetOldPlace(ListedItem const& item) const;
    void SetWorn(WornItems worn) { _worn = std::move(worn); }
    /// What came into the list gets a slot, and what left it gives its slot away. Both can name items for which nothing changed.
    void Update(std::vector<ListedItem> const& listed, std::vector<ObjectGuid::LowType> const& gone, WornItems worn, bool areNewLast);
    /// All items of the list. They get the first slots of their groups in this order.
    void SetOrder(std::vector<ListedItem> const& items);
    /// For an item of the list. What lies there changes places with it, or makes room if it is in another group.
    PlaceResult Place(ListedItem const& item, uint8 group, uint32 slot);
    /// For an item that is not in the list now: it gets this slot when it comes, if nothing lies there.
    PlaceResult PlaceLater(ListedItem const& item, uint8 group, uint32 slot);

private:
    std::vector<Group>::const_iterator FindGroup(uint8 id) const;
    void MarkOrderOfGroupsChanged();

    /// For another group than the one the entry is in.
    std::vector<ListedItem> ChangeGroup(uint32 entry, uint8 id);
    void PutInFirstFree(std::vector<ListedItem> const& items, Optional<uint32> except = {});
    void UseSavedSlots(std::vector<ListedItem> const& listed);
    /// The slot of what the player put on instead of this item.
    Optional<uint32> GetSlotOfSuccessor(ListedItem const& item, WornItems const& worn, uint32 lastMemory) const;

    std::vector<Group> _groups;
    std::unordered_map<uint32 /*entry*/, uint8> _groupByEntry;
    InventorySlotMap _slots;
    bool _hasSlots = false;
    WornItems _worn;                                        ///< when the slots were brought up to date the last time

    // From the database, until the list is built for the first time
    std::vector<InventorySlotMap::Row> _savedSlots;
    std::unordered_map<uint32 /*entry*/, uint32> _oldPlacesByEntry;
    std::unordered_map<ObjectGuid::LowType, uint32> _oldPlacesByItem;

    // Changes since the last save
    std::unordered_set<uint8> _changedGroups;               ///< also those that are gone
    std::unordered_set<uint32 /*entry*/> _changedMembers;   ///< also those that left their group
};

#endif // TRINITY_INVENTORYARRANGEMENT_H

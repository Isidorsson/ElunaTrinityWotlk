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

#include "InventoryArrangement.h"
#include "DatabaseEnv.h"
#include "ItemTemplate.h"
#include "Util.h"
#include <algorithm>
#include <limits>
#include <utility>

/// Equipment sets and scripts (runecarving) know what can be worn by its GUID, and merging gives up one of the two.
bool InventoryArrangement::IsMergeable(ItemTemplate const* itemTemplate)
{
    InventoryType const inventoryType = itemTemplate->GetInventoryType();
    return inventoryType == INVTYPE_NON_EQUIP || inventoryType == INVTYPE_AMMO;
}

std::string InventoryArrangement::CleanName(std::string const& text)
{
    std::wstring name;
    if (!Utf8toWStr(text, name))
        return "";

    std::erase_if(name, [](wchar_t letter) { return letter < L' ' || letter == L'\x7F' || letter == L'|' || letter == L'\\'; });
    name.erase(0, name.find_first_not_of(L' '));
    if (name.size() > MAX_NAME_LENGTH)
        name.resize(MAX_NAME_LENGTH);
    name.erase(name.find_last_not_of(L' ') + 1);

    std::string result;
    return WStrToUtf8(name, result) ? result : "";
}

void InventoryArrangement::LoadFromDB(PreparedQueryResult groups, PreparedQueryResult members, PreparedQueryResult slots, PreparedQueryResult oldPlaces)
{
    if (groups)
    {
        do
        {
            //        0   1
            // SELECT id, name FROM character_inventory_group ORDER BY position
            Field* fields = groups->Fetch();
            if (uint8 const id = fields[0].GetUInt8(); id != NO_GROUP && _groups.size() < MAX_GROUPS)
                _groups.push_back({ .Id = id, .Name = fields[1].GetString() });
        } while (groups->NextRow());
    }

    if (members)
    {
        do
        {
            //        0      1
            // SELECT entry, group_id FROM character_inventory_group_item
            Field* fields = members->Fetch();
            if (uint8 const id = fields[1].GetUInt8(); HasGroup(id))
                _groupByEntry[fields[0].GetUInt32()] = id;
        } while (members->NextRow());
    }

    if (slots)
    {
        do
        {
            //        0     1      2
            // SELECT item, entry, slot FROM character_inventory_slot
            Field* fields = slots->Fetch();
            _savedSlots.push_back({ .Item = fields[0].GetUInt32(), .Entry = fields[1].GetUInt32(), .Slot = fields[2].GetUInt32() });
        } while (slots->NextRow());
        _hasSlots = true;
    }

    if (oldPlaces)
    {
        uint32 number = 0;
        do
        {
            //        0      1
            // SELECT entry, item FROM character_inventory_place ORDER BY position
            Field* fields = oldPlaces->Fetch();
            if (uint32 const entry = fields[0].GetUInt32())
                _oldPlacesByEntry[entry] = number++;
            else
                _oldPlacesByItem[fields[1].GetUInt32()] = number++;
        } while (oldPlaces->NextRow());
    }
}

void InventoryArrangement::SaveToDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid)
{
    CharacterDatabasePreparedStatement* stmt;
    for (uint8 id : _changedGroups)
    {
        auto itr = FindGroup(id);
        if (itr == _groups.end())
        {
            stmt = CharacterDatabase.GetPreparedStatement(CHAR_DEL_INVENTORY_GROUP);
            stmt->setUInt32(0, playerGuid);
            stmt->setUInt8(1, id);
        }
        else
        {
            stmt = CharacterDatabase.GetPreparedStatement(CHAR_REP_INVENTORY_GROUP);
            stmt->setUInt32(0, playerGuid);
            stmt->setUInt8(1, id);
            stmt->setString(2, itr->Name);
            stmt->setUInt8(3, uint8(std::distance(_groups.cbegin(), itr)));
        }
        trans->Append(stmt);
    }
    _changedGroups.clear();

    for (uint32 entry : _changedMembers)
    {
        if (uint8 const id = GetGroupOf(entry); id != NO_GROUP)
        {
            stmt = CharacterDatabase.GetPreparedStatement(CHAR_REP_INVENTORY_GROUP_ITEM);
            stmt->setUInt8(2, id);
        }
        else
            stmt = CharacterDatabase.GetPreparedStatement(CHAR_DEL_INVENTORY_GROUP_ITEM);

        stmt->setUInt32(0, playerGuid);
        stmt->setUInt32(1, entry);
        trans->Append(stmt);
    }
    _changedMembers.clear();

    _slots.SaveToDB(trans, playerGuid);
}

void InventoryArrangement::DeleteFromDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid)
{
    for (CharacterDatabaseStatements index : { CHAR_DEL_INVENTORY_GROUPS, CHAR_DEL_INVENTORY_GROUP_ITEMS, CHAR_DEL_INVENTORY_SLOTS, CHAR_DEL_INVENTORY_PLACES })
    {
        CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(index);
        stmt->setUInt32(0, playerGuid);
        trans->Append(stmt);
    }
}

bool InventoryArrangement::HasUnsavedChanges() const
{
    return !_changedGroups.empty() || !_changedMembers.empty() || _slots.HasUnsavedChanges();
}

std::vector<InventoryArrangement::Group>::const_iterator InventoryArrangement::FindGroup(uint8 id) const
{
    return std::ranges::find(_groups, id, &Group::Id);
}

uint8 InventoryArrangement::GetGroupOf(uint32 entry) const
{
    auto itr = _groupByEntry.find(entry);
    return itr != _groupByEntry.end() ? itr->second : NO_GROUP;
}

void InventoryArrangement::SetGroupOf(uint32 entry, uint8 id)
{
    // An item stays where the player put it when it is told to go where it is
    if (GetGroupOf(entry) != id)
        PutInFirstFree(ChangeGroup(entry, id));
}

/// Returns the items of the entry in the order they had. They have no slots any more.
std::vector<InventoryArrangement::ListedItem> InventoryArrangement::ChangeGroup(uint32 entry, uint8 id)
{
    std::vector<ListedItem> items = _slots.TakeOut(GetGroupOf(entry), entry);
    if (id == NO_GROUP)
        _groupByEntry.erase(entry);
    else
        _groupByEntry[entry] = id;
    _changedMembers.insert(entry);
    return items;
}

void InventoryArrangement::PutInFirstFree(std::vector<ListedItem> const& items, Optional<uint32> except /*= {}*/)
{
    for (ListedItem const& item : items)
    {
        uint8 const group = GetGroupOf(item.Entry);
        _slots.Put(item, group, _slots.FindFirstFree(group, except));
    }
}

uint8 InventoryArrangement::AddGroup(std::string name)
{
    if (_groups.size() >= MAX_GROUPS)
        return NO_GROUP;

    // The window remembers by the number which groups are folded, so one that was just deleted is not used again at once
    uint8 id = _groups.empty() ? NO_GROUP : std::ranges::max(_groups, {}, &Group::Id).Id;
    if (id == std::numeric_limits<uint8>::max())
        id = NO_GROUP;
    do
        ++id;
    while (HasGroup(id));

    _groups.push_back({ .Id = id, .Name = std::move(name) });
    _changedGroups.insert(id);
    return id;
}

void InventoryArrangement::RenameGroup(uint8 id, std::string name)
{
    auto itr = std::ranges::find(_groups, id, &Group::Id);
    if (itr == _groups.end() || itr->Name == name)
        return;

    itr->Name = std::move(name);
    _changedGroups.insert(id);
}

void InventoryArrangement::DeleteGroup(uint8 id)
{
    std::erase_if(_groups, [id](Group const& group) { return group.Id == id; });
    _changedGroups.insert(id);
    MarkOrderOfGroupsChanged();

    std::erase_if(_groupByEntry, [&](std::pair<uint32 const, uint8> const& pair)
    {
        if (pair.second != id)
            return false;

        _changedMembers.insert(pair.first);
        return true;
    });

    PutInFirstFree(_slots.TakeOut(id));
}

void InventoryArrangement::MoveGroup(uint8 id, uint8 before)
{
    auto itr = std::ranges::find(_groups, id, &Group::Id);
    if (itr == _groups.end() || id == before)
        return;

    Group group = std::move(*itr);
    _groups.erase(itr);
    _groups.insert(FindGroup(before), std::move(group));
    MarkOrderOfGroupsChanged();
}

void InventoryArrangement::MarkOrderOfGroupsChanged()
{
    for (Group const& group : _groups)
        _changedGroups.insert(group.Id);
}

Optional<uint32> InventoryArrangement::GetOldPlace(ListedItem const& item) const
{
    // In versions without slots the stacks that can be joined had one place for all of them
    if (auto itr = _oldPlacesByItem.find(item.Guid); itr != _oldPlacesByItem.end())
        return itr->second;

    auto itr = _oldPlacesByEntry.find(item.Entry);
    return itr != _oldPlacesByEntry.end() ? itr->second : Optional<uint32>();
}

void InventoryArrangement::UseSavedSlots(std::vector<ListedItem> const& listed)
{
    std::unordered_map<ObjectGuid::LowType, uint32> entries;
    entries.reserve(listed.size());
    for (ListedItem const& item : listed)
        entries.emplace(item.Guid, item.Entry);

    auto isListed = [&](InventorySlotMap::Row const& row)
    {
        auto itr = entries.find(row.Item);
        return itr != entries.end() && itr->second == row.Entry;
    };
    // What is in the list comes before what is only remembered, and the older of two items keeps the slot
    std::ranges::sort(_savedSlots, {}, [](InventorySlotMap::Row const& row) { return std::make_pair(row.Item, row.Entry); });
    std::ranges::stable_partition(_savedSlots, isListed);

    // More than the player can choose, for a list that is longer than that
    uint32 const highestSlot = InventorySlotMap::MAX_SLOT + uint32(_savedSlots.size());
    for (InventorySlotMap::Row const& row : _savedSlots)
        _slots.Load(row, GetGroupOf(row.Entry), isListed(row), highestSlot);

    _savedSlots = {};
}

Optional<uint32> InventoryArrangement::GetSlotOfSuccessor(ListedItem const& item, WornItems const& worn, uint32 lastMemory) const
{
    auto itr = std::ranges::find(_worn, item.Guid);
    std::size_t const slot = std::distance(_worn.begin(), itr);
    if (slot >= worn.size() || slot >= _worn.size() || !worn[slot])
        return {};

    // It only changed from one equipment slot to another. What is remembered for it says nothing about now.
    if (std::ranges::find(_worn, worn[slot]) != _worn.end())
        return {};

    Optional<InventorySlotMap::Memory> const memory = _slots.GetMemory(worn[slot]);
    if (!memory || memory->Number <= lastMemory || memory->Part != GetGroupOf(item.Entry))
        return {};

    return memory->Slot;
}

void InventoryArrangement::Update(std::vector<ListedItem> const& listed, std::vector<ObjectGuid::LowType> const& gone, WornItems worn, bool areNewLast)
{
    // Before the saved slots: what was put on since the login is remembered with them
    uint32 const lastMemory = _slots.GetLastMemory();
    if (!_savedSlots.empty())
        UseSavedSlots(listed);

    // The last ones first: of several stacks that are gone the first slot is remembered last, and the next stack gets it
    std::vector<std::pair<uint32 /*slot*/, ObjectGuid::LowType>> left;
    for (ObjectGuid::LowType guid : gone)
        if (Optional<uint32> const slot = _slots.GetSlotOf(guid))
            left.emplace_back(*slot, guid);
    std::ranges::sort(left, std::ranges::greater());
    for (auto const& [slot, guid] : left)
        _slots.Leave(guid);

    std::vector<ListedItem> added;
    for (ListedItem const& item : listed)
    {
        // a script can turn an item into another one
        Optional<uint32> const slot = _slots.GetSlotOf(item.Guid);
        if (!slot)
            added.push_back(item);
        else if (!_slots.Contains(item))
        {
            if (uint8 const group = GetGroupOf(item.Entry); _slots.GetItemAt(group, *slot) == item.Guid)
                _slots.Put(item, group, *slot);
            else
                added.push_back(item);
        }
    }
    std::ranges::sort(added, {}, &ListedItem::Guid);

    // Everything goes back to a slot of its own before the others take what is free
    std::erase_if(added, [&](ListedItem const& item)
    {
        Optional<InventorySlotMap::Memory> const memory = _slots.GetMemory(item.Guid);
        if (!memory || memory->Part != GetGroupOf(item.Entry))
            return false;

        _slots.Put(item, memory->Part, memory->Slot);
        return true;
    });
    std::erase_if(added, [&](ListedItem const& item)
    {
        Optional<uint32> slot = _slots.GetSlotForStack(item.Entry);
        if (!slot)
            slot = GetSlotOfSuccessor(item, worn, lastMemory);
        if (!slot)
            return false;

        _slots.Put(item, GetGroupOf(item.Entry), *slot);
        return true;
    });
    for (ListedItem const& item : added)
    {
        uint8 const group = GetGroupOf(item.Entry);
        _slots.Put(item, group, areNewLast ? _slots.FindFreeBehind(group) : _slots.FindFirstFree(group));
    }

    _worn = std::move(worn);
}

void InventoryArrangement::SetOrder(std::vector<ListedItem> const& items)
{
    std::vector<std::pair<uint8, ListedItem>> parts;
    parts.reserve(items.size());
    for (ListedItem const& item : items)
        parts.emplace_back(GetGroupOf(item.Entry), item);

    _slots.SetOrder(parts);
    _hasSlots = true;
    _oldPlacesByEntry.clear();
    _oldPlacesByItem.clear();
}

InventoryArrangement::PlaceResult InventoryArrangement::Place(ListedItem const& item, uint8 group, uint32 slot)
{
    if (slot > _slots.GetHighestSlot(group))
        return PlaceResult::TooFar;

    ObjectGuid::LowType const other = _slots.GetItemAt(group, slot);
    if (other == item.Guid)
        return PlaceResult::Ok;

    if (GetGroupOf(item.Entry) == group)
    {
        if (other)
            _slots.Swap(item.Guid, other);
        else
            _slots.Put(item, group, slot);
        return PlaceResult::Ok;
    }

    std::vector<ListedItem> followers = ChangeGroup(item.Entry, group);
    std::erase_if(followers, [&](ListedItem const& follower) { return follower.Guid == item.Guid; });
    if (other)
        _slots.Move(other, _slots.FindFirstFree(group));
    _slots.Put(item, group, slot);
    PutInFirstFree(followers);
    return PlaceResult::Ok;
}

InventoryArrangement::PlaceResult InventoryArrangement::PlaceLater(ListedItem const& item, uint8 group, uint32 slot)
{
    if (slot > _slots.GetHighestSlot(group))
        return PlaceResult::TooFar;

    uint8 const before = GetGroupOf(item.Entry);
    if (_slots.GetItemAt(group, slot) || (before != group && before != NO_GROUP))
        return PlaceResult::Ok;

    if (before != group)
        PutInFirstFree(ChangeGroup(item.Entry, group), slot);
    _slots.Remember(item, group, slot);
    return PlaceResult::Ok;
}

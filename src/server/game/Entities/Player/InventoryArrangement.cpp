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
#include "StringFormat.h"
#include "Util.h"
#include <algorithm>
#include <limits>

namespace
{
    /// So many items can be put into the same gap, one after the other, before the numbers have to be given again.
    constexpr int64 PLACE_GAP = int64(1) << 32;
    constexpr std::size_t MAX_PLACES_PER_STATEMENT = 500;
}

/// Equipment sets and scripts (runecarving) know what can be worn by its GUID, and merging gives up one of the two.
bool InventoryArrangement::IsMergeable(ItemTemplate const* itemTemplate)
{
    InventoryType const inventoryType = itemTemplate->GetInventoryType();
    return inventoryType == INVTYPE_NON_EQUIP || inventoryType == INVTYPE_AMMO;
}

InventoryArrangement::Key InventoryArrangement::GetKey(ItemTemplate const* itemTemplate, ObjectGuid::LowType guid)
{
    return IsMergeable(itemTemplate) ? Key{ .Entry = itemTemplate->GetId() } : Key{ .Item = guid };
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

void InventoryArrangement::LoadFromDB(PreparedQueryResult groups, PreparedQueryResult members, PreparedQueryResult places)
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

    if (!places)
        return;

    std::vector<Key> misplaced;
    do
    {
        //        0      1     2
        // SELECT entry, item, position FROM character_inventory_place
        Field* fields = places->Fetch();
        Key const key = { .Entry = fields[0].GetUInt32(), .Item = fields[1].GetUInt32() };
        int64 const position = fields[2].GetInt64();
        if (_keysByPlace.try_emplace(position, key).second)
            _places[key] = position;
        else
            misplaced.push_back(key);
    } while (places->NextRow());

    for (Key const key : misplaced)
        PlaceLast(key);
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

    // A new order gives every item another place. One statement for each of them would keep the database busy for a long time.
    std::string sql;
    std::size_t rows = 0;
    auto flush = [&]()
    {
        if (rows)
            trans->Append(sql.c_str());
        sql.clear();
        rows = 0;
    };

    for (Key const key : _changedPlaces)
    {
        sql += rows ? ", " : "REPLACE INTO character_inventory_place (guid, entry, item, position) VALUES ";
        Trinity::StringFormatTo(std::back_inserter(sql), "({}, {}, {}, {})", playerGuid, key.Entry, key.Item, _places.at(key));
        if (++rows == MAX_PLACES_PER_STATEMENT)
            flush();
    }
    flush();
    _changedPlaces.clear();
}

void InventoryArrangement::DeleteFromDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid)
{
    for (CharacterDatabaseStatements index : { CHAR_DEL_INVENTORY_GROUPS, CHAR_DEL_INVENTORY_GROUP_ITEMS, CHAR_DEL_INVENTORY_PLACES })
    {
        CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(index);
        stmt->setUInt32(0, playerGuid);
        trans->Append(stmt);
    }
}

bool InventoryArrangement::HasUnsavedChanges() const
{
    return !_changedGroups.empty() || !_changedMembers.empty() || !_changedPlaces.empty();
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
    if (GetGroupOf(entry) == id)
        return;

    if (id == NO_GROUP)
        _groupByEntry.erase(entry);
    else
        _groupByEntry[entry] = id;
    _changedMembers.insert(entry);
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

Optional<int64> InventoryArrangement::GetPlace(Key key) const
{
    auto itr = _places.find(key);
    return itr != _places.end() ? itr->second : Optional<int64>();
}

void InventoryArrangement::SetPlace(Key key, int64 position)
{
    auto [itr, isNew] = _places.try_emplace(key, position);
    if (!isNew)
    {
        _keysByPlace.erase(itr->second);
        itr->second = position;
    }

    _keysByPlace[position] = key;
    _changedPlaces.insert(key);
}

void InventoryArrangement::PlaceLast(Key key)
{
    if (_keysByPlace.empty())
    {
        SetPlace(key, 0);
        return;
    }

    if (_keysByPlace.rbegin()->second == key)
        return;

    if (_keysByPlace.rbegin()->first > std::numeric_limits<int64>::max() - PLACE_GAP)
        Renumber();
    SetPlace(key, _keysByPlace.rbegin()->first + PLACE_GAP);
}

void InventoryArrangement::PlaceBefore(Key key, Key other)
{
    auto target = _places.find(other);
    if (target == _places.end() || key == other)
        return;

    for (bool isRenumbered : { false, true })
    {
        auto next = _keysByPlace.find(target->second);
        if (next == _keysByPlace.begin())
        {
            if (next->first >= std::numeric_limits<int64>::min() + PLACE_GAP)
            {
                SetPlace(key, next->first - PLACE_GAP);
                return;
            }
        }
        else
        {
            auto const previous = std::prev(next);
            if (previous->second == key)
                return;

            if (uint64 const gap = uint64(next->first) - uint64(previous->first); gap > 1)
            {
                SetPlace(key, previous->first + int64(gap / 2));
                return;
            }
        }

        if (!isRenumbered)
            Renumber();
    }
}

void InventoryArrangement::SetOrder(std::vector<Key> const& keys)
{
    // the stacks of one entry all come with the same key, the first one counts
    std::vector<Key> all;
    std::unordered_set<Key, KeyHash> listed;
    for (Key const key : keys)
        if (listed.insert(key).second)
            all.push_back(key);
    for (auto const& [position, key] : _keysByPlace)
        if (!listed.contains(key))
            all.push_back(key);

    _keysByPlace.clear();
    int64 position = 0;
    for (Key const key : all)
    {
        // what has the right place already does not have to be saved
        auto [itr, isNew] = _places.try_emplace(key, position);
        if (isNew || itr->second != position)
        {
            itr->second = position;
            _changedPlaces.insert(key);
        }

        _keysByPlace.emplace_hint(_keysByPlace.end(), position, key);
        position += PLACE_GAP;
    }
}

void InventoryArrangement::Renumber()
{
    SetOrder({});
}

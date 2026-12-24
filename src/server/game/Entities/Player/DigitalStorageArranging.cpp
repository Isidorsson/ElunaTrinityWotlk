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

#include "DigitalStorage.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "Player.h"
#include <algorithm>
#include <limits>

// The requests of the player that change the order and the groups, but move no item

namespace Packets = WorldPackets::DigitalStorage;

namespace
{
    constexpr std::string_view GROUP_IS_GONE = "That group is no longer there.";

    InventoryArrangement::Key GetKey(Item const* item)
    {
        return InventoryArrangement::GetKey(item->GetTemplate(), item->GetGUID().GetCounter());
    }
}

bool DigitalStorage::IsArranging(Packets::Action action)
{
    switch (action)
    {
        case Packets::Action::Place:
        case Packets::Action::SetGroup:
        case Packets::Action::SaveGroup:
        case Packets::Action::MoveGroup:
        case Packets::Action::KeepOrder:
            return true;
        default:
            return false;
    }
}

DigitalStorage::Outcome DigitalStorage::Arrange(Packets::Request const& request)
{
    if (request.Action == Packets::Action::KeepOrder)
    {
        KeepOrder();
        return {};
    }

    if (request.Action == Packets::Action::MoveGroup)
        return MoveGroup(request.Count, request.ItemLowGUID);

    // a new group can be made without an item
    bool const isGroupSaved = request.Action == Packets::Action::SaveGroup;
    Item const* item = FindListed(request.ItemLowGUID);
    if (!item && (!isGroupSaved || request.ItemLowGUID))
        return Refuse(ITEM_IS_GONE);

    if (isGroupSaved)
        return SaveGroup(request.Count, request.Text, item);

    if (request.Action == Packets::Action::SetGroup)
        return SetGroup(item, request.Count);

    Item const* before = FindListed(request.Count);
    return before ? Place(item, before) : Refuse(ITEM_IS_GONE);
}

DigitalStorage::Outcome DigitalStorage::Place(Item const* item, Item const* before)
{
    InventoryArrangement::Key const key = GetKey(item);
    InventoryArrangement::Key const other = GetKey(before);
    if (key == other)
        return {};

    // The first own order is the one the player sees
    if (_arrangement.HasOwnOrder())
        PlaceNewItems();
    else
        KeepOrder();

    _arrangement.PlaceBefore(key, other);
    _arrangement.SetGroupOf(item->GetEntry(), _arrangement.GetGroupOf(before->GetEntry()));
    return {};
}

DigitalStorage::Outcome DigitalStorage::SetGroup(Item const* item, uint32 group)
{
    if (group != InventoryArrangement::NO_GROUP && !HasGroup(group))
        return Refuse(GROUP_IS_GONE);

    uint32 const entry = item->GetEntry();
    _arrangement.SetGroupOf(entry, uint8(group));
    if (!_arrangement.HasOwnOrder())
        return {};

    // All items of this kind come along. What can be worn has a place for each of them, and they stay in their order.
    PlaceNewItems();
    std::map<int64, InventoryArrangement::Key> keys;
    VisitListed([&](Item const* listed)
    {
        if (listed->GetEntry() != entry)
            return;

        InventoryArrangement::Key const key = GetKey(listed);
        if (Optional<int64> const place = _arrangement.GetPlace(key))
            keys.emplace(*place, key);
    });
    for (auto const& [place, key] : keys)
        _arrangement.PlaceLast(key);

    return {};
}

DigitalStorage::Outcome DigitalStorage::SaveGroup(uint32 group, std::string const& text, Item const* member)
{
    if (group != InventoryArrangement::NO_GROUP && !HasGroup(group))
        return Refuse(GROUP_IS_GONE);

    std::string name = InventoryArrangement::CleanName(text);
    if (group != InventoryArrangement::NO_GROUP && text.empty())
        _arrangement.DeleteGroup(uint8(group));
    else if (name.empty())
        return Refuse("Give the group a name.");
    else if (group != InventoryArrangement::NO_GROUP)
        _arrangement.RenameGroup(uint8(group), std::move(name));
    else
    {
        uint8 const added = _arrangement.AddGroup(std::move(name));
        if (added == InventoryArrangement::NO_GROUP)
            return Refuse("You cannot have more groups.");

        if (member)
            SetGroup(member, added);
    }

    _isArrangementPending = true;
    return {};
}

DigitalStorage::Outcome DigitalStorage::MoveGroup(uint32 group, uint32 before)
{
    if (!HasGroup(group) || (before != InventoryArrangement::NO_GROUP && !HasGroup(before)))
        return Refuse(GROUP_IS_GONE);

    _arrangement.MoveGroup(uint8(group), uint8(before));
    _isArrangementPending = true;
    return {};
}

bool DigitalStorage::HasGroup(uint32 group) const
{
    return group <= std::numeric_limits<uint8>::max() && _arrangement.HasGroup(uint8(group));
}

void DigitalStorage::KeepOrder()
{
    InventoryList::View const view = { .Sort = _browse->View.Sort, .IsReversed = _browse->View.IsReversed };
    if (view.Sort == Packets::SortOrder::Own)
    {
        PlaceNewItems();
        return;
    }

    InventoryList list(_owner, GetMarks(), view);
    list.Reserve(_stacks.size());
    VisitListed([&](Item const* item) { list.Add(item); });
    // What is worn is not in the list, but it comes back to its place there when it is taken off
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        if (Item const* item = _owner->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            list.Add(item);
    list.Sort(list.GetRows().size());

    std::vector<InventoryArrangement::Key> keys;
    keys.reserve(list.GetRows().size());
    for (InventoryList::Row const& row : list.GetRows())
        keys.push_back(InventoryArrangement::GetKey(row.Template, row.Guid));

    _arrangement.SetOrder(keys);
    _isArrangementPending = true;
}

void DigitalStorage::PlaceNewItems()
{
    std::vector<std::pair<ObjectGuid::LowType, InventoryArrangement::Key>> added;
    VisitListed([&](Item const* item)
    {
        if (InventoryArrangement::Key const key = GetKey(item); !_arrangement.GetPlace(key))
            added.emplace_back(item->GetGUID().GetCounter(), key);
    });
    if (added.empty())
        return;

    if (!_arrangement.HasOwnOrder())
        _isArrangementPending = true;

    std::ranges::sort(added, {}, &std::pair<ObjectGuid::LowType, InventoryArrangement::Key>::first);
    for (auto const& [guid, key] : added)
        if (!_arrangement.GetPlace(key))                    // another stack of the same item came first
            _arrangement.PlaceLast(key);
}

void DigitalStorage::SaveArrangement()
{
    if (!_arrangement.HasUnsavedChanges())
        return;

    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    _arrangement.SaveToDB(trans, _owner->GetGUID().GetCounter());
    CharacterDatabase.CommitTransaction(trans);
}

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
#include "AccountBank.h"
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

    InventoryArrangement::ListedItem ToListed(Item const* item)
    {
        return { .Guid = item->GetGUID().GetCounter(), .Entry = item->GetEntry() };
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
    // the player means the slots as they are now
    UpdateSlots();

    switch (request.Action)
    {
        case Packets::Action::KeepOrder:
            KeepOrder(request.Sort, request.HasFlag(Packets::RequestFlags::Reverse));
            return {};
        case Packets::Action::MoveGroup:
            return MoveGroup(request.Count, request.ItemLowGUID);
        case Packets::Action::Place:
            return Place(request.ItemLowGUID, request.DestBag, request.Count);
        default:
            break;
    }

    // a new group can be made without an item
    bool const isGroupSaved = request.Action == Packets::Action::SaveGroup;
    Item const* item = FindListed(request.ItemLowGUID);
    if (!item && (!isGroupSaved || request.ItemLowGUID))
        return Refuse(ITEM_IS_GONE);

    if (isGroupSaved)
        return SaveGroup(request.Count, request.Text, item);

    return SetGroup(item, request.Count);
}

DigitalStorage::Outcome DigitalStorage::Place(ObjectGuid::LowType guid, uint32 group, uint32 slot)
{
    if (group != InventoryArrangement::NO_GROUP && !HasGroup(group))
        return Refuse(GROUP_IS_GONE);

    Item const* item = FindListed(guid);
    bool const isListed = item != nullptr;
    if (!isListed)
        item = FindElsewhere(guid);
    if (!item)
        return Refuse(ITEM_IS_GONE);

    InventoryArrangement::PlaceResult const result = isListed ? _arrangement.Place(ToListed(item), uint8(group), slot) : _arrangement.PlaceLater(ToListed(item), uint8(group), slot);
    return result == InventoryArrangement::PlaceResult::Ok ? Outcome() : Refuse("That is too far away from your other items.");
}

Item const* DigitalStorage::FindElsewhere(ObjectGuid::LowType guid) const
{
    if (Item const* item = _owner->GetItemByGuid(ObjectGuid::Create<HighGuid::Item>(guid)))
        return item->GetEntry() != INVENTORY_BAG ? item : nullptr;

    if (!_owner->GetAccountBank()->IsActive())
        return nullptr;

    Item const* found = nullptr;
    _owner->GetAccountBank()->VisitItems([&](Item const* item)
    {
        if (item->GetGUID().GetCounter() == guid)
            found = item;
    });
    return found;
}

DigitalStorage::Outcome DigitalStorage::SetGroup(Item const* item, uint32 group)
{
    if (group != InventoryArrangement::NO_GROUP && !HasGroup(group))
        return Refuse(GROUP_IS_GONE);

    _arrangement.SetGroupOf(item->GetEntry(), uint8(group));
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

void DigitalStorage::KeepOrder(Packets::SortOrder sort, bool isReversed)
{
    InventoryList::View const view = { .Sort = sort, .IsReversed = isReversed };
    InventoryList list(_owner, GetMarks(), view);
    list.Reserve(_stacks.size());
    VisitListed([&](Item const* item) { list.Add(item); });
    list.Sort(list.GetRows().size());

    std::vector<InventoryArrangement::ListedItem> items;
    items.reserve(list.GetRows().size());
    for (InventoryList::Row const& row : list.GetRows())
        items.push_back(ToListed(row.Object));

    _arrangement.SetOrder(items);
}

void DigitalStorage::UpdateSlots()
{
    std::vector<InventoryArrangement::ListedItem> listed;
    std::unordered_set<ObjectGuid::LowType> carried;
    VisitCarried([&](Item const* item)
    {
        listed.push_back(ToListed(item));
        carried.insert(item->GetGUID().GetCounter());
    });

    std::vector<ObjectGuid::LowType> gone;
    for (ObjectGuid::LowType guid : _movedStacks)
    {
        if (auto itr = _stacks.find(guid); itr != _stacks.end())
            listed.push_back(ToListed(itr->second));
        else if (!carried.contains(guid))
            gone.push_back(guid);
    }
    for (ObjectGuid::LowType guid : _carriedItems)
        if (!carried.contains(guid) && !_stacks.contains(guid))
            gone.push_back(guid);

    _movedStacks.clear();
    _carriedItems.assign(carried.begin(), carried.end());

    if (_arrangement.HasSlots())
    {
        _arrangement.Update(listed, gone, GetWornItems(), _browse->AreNewLast);
        return;
    }

    // The first time everything is in the list of what has moved. The order of older versions goes on, what had no place in it comes last.
    _isArrangementPending = true;
    _arrangement.SetWorn(GetWornItems());
    if (std::ranges::none_of(listed, [&](InventoryArrangement::ListedItem const& item) { return _arrangement.GetOldPlace(item).has_value(); }))
    {
        KeepOrder(Packets::SortOrder::Type, false);
        return;
    }

    std::ranges::sort(listed, {}, [&](InventoryArrangement::ListedItem const& item)
    {
        return std::make_pair(_arrangement.GetOldPlace(item).value_or(std::numeric_limits<uint32>::max()), item.Guid);
    });
    _arrangement.SetOrder(listed);
}

std::vector<ObjectGuid::LowType> DigitalStorage::GetWornItems() const
{
    std::vector<ObjectGuid::LowType> worn(EQUIPMENT_SLOT_END);
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
        if (Item const* item = _owner->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            worn[slot] = item->GetGUID().GetCounter();

    return worn;
}

void DigitalStorage::SaveArrangement()
{
    if (!_arrangement.HasUnsavedChanges())
        return;

    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    _arrangement.SaveToDB(trans, _owner->GetGUID().GetCounter());
    CharacterDatabase.CommitTransaction(trans);
}

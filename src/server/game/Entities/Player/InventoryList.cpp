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

#include "InventoryList.h"
#include "DigitalStorage.h"
#include "InventoryArrangement.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "WorldSession.h"
#include <algorithm>
#include <limits>

using WorldPackets::DigitalStorage::Category;
using WorldPackets::DigitalStorage::SortOrder;

void ReceivedItems::Add(uint32 entry)
{
    uint32& serial = _serials[entry];
    _entries.erase(serial);
    serial = ++_lastSerial;
    _entries[serial] = entry;

    if (_entries.size() > MAX_ENTRIES)
    {
        _serials.erase(_entries.begin()->second);
        _entries.erase(_entries.begin());
    }
}

void ReceivedItems::Clear()
{
    _serials.clear();
    _entries.clear();
}

uint32 ReceivedItems::GetSerial(uint32 entry) const
{
    auto itr = _serials.find(entry);
    return itr != _serials.end() ? itr->second : 0;
}

InventoryList::InventoryList(Player const* owner, Marks const& marks, View const& view) :
    _owner(owner), _marks(marks), _view(view), _search(view.Search), _questEntries(GetQuestEntries(owner))
{
    if (_view.Category != Category::New)
        for (InventoryArrangement::Group const& group : _marks.Arrangement.GetGroups())
            _partByGroup.emplace(group.Id, uint8(_partByGroup.size()));

    _partCounts.resize(_partByGroup.size() + 1);
}

std::unordered_set<uint32> InventoryList::GetQuestEntries(Player const* player)
{
    std::unordered_set<uint32> entries;
    for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
    {
        uint32 const questId = player->GetQuestSlotQuestId(slot);
        Quest const* quest = questId ? sObjectMgr->GetQuestTemplate(questId) : nullptr;
        if (!quest || player->GetQuestStatus(questId) == QUEST_STATUS_FAILED)
            continue;

        entries.insert(quest->RequiredItemId.begin(), quest->RequiredItemId.end());
        entries.insert(quest->ItemDrop.begin(), quest->ItemDrop.end());
    }

    entries.erase(0);
    return entries;
}

void InventoryList::Add(Item const* item)
{
    ItemTemplate const* itemTemplate = item->GetTemplate();
    uint32 const entry = item->GetEntry();
    Row row = { .Object = item, .Template = itemTemplate, .Category = StoredItemText::GetCategory(itemTemplate), .IsFavorite = _marks.Favorites.contains(entry),
        .NewSerial = _marks.Received.GetSerial(entry), .Guid = item->GetGUID().GetCounter() };

    bool const isQuestItem = itemTemplate->GetClass() == ITEM_CLASS_QUEST || itemTemplate->GetBonding() == BIND_QUEST_ITEM || itemTemplate->GetBonding() == BIND_QUEST_ITEM1
        || itemTemplate->GetStartQuest() || _questEntries.contains(entry);
    if (!IsInCategory(row, isQuestItem))
        return;

    row.Name = GetName(item);
    if (!_search.IsEmpty() && !_search.Matches({ .Template = itemTemplate, .Name = row.Name, .IsSoulbound = item->IsSoulBound(), .IsNew = row.NewSerial != 0, .IsQuestItem = isQuestItem,
        .IsFavorite = row.IsFavorite, .IsInEquipmentSet = _search.NeedsEquipmentSets() && _owner->IsInEquipmentSet(item->GetGUID()) }))
        return;

    auto part = _partByGroup.find(_marks.Arrangement.GetGroupOf(entry));
    row.Part = part != _partByGroup.end() ? part->second : uint8(_partByGroup.size());
    ++_partCounts[row.Part];

    // In the own order and among what is new the player looks for one place, not for favorites
    row.IsBehindFavorites = !row.IsFavorite && _view.Sort != SortOrder::Own && _view.Category != Category::New;
    row.Order = GetOrder(row);
    _rows.push_back(row);
}

bool InventoryList::IsInCategory(Row const& row, bool isQuestItem) const
{
    switch (_view.Category)
    {
        case Category::All:
            return true;
        case Category::Favorite:
            return row.IsFavorite;
        case Category::New:
            return row.NewSerial != 0;
        case Category::Quest:
            return isQuestItem;
        default:
            return row.Category == _view.Category;
    }
}

uint64 InventoryList::GetOrder(Row const& row) const
{
    if (_view.Category == Category::New)
        return ~uint64(row.NewSerial);

    uint64 order = 0;
    switch (_view.Sort)
    {
        case SortOrder::Quality:
            order = ~uint64(row.Template->GetQuality());
            break;
        case SortOrder::Count:
            order = ~uint64(row.Object->GetCount());
            break;
        case SortOrder::ItemLevel:
            order = ~uint64(row.Template->GetBaseItemLevel());
            break;
        case SortOrder::Type:
            order = GetInventoryTypeOrder(row.Template);
            break;
        case SortOrder::Own:
            // the lowest negative number becomes 0
            return uint64(_marks.Arrangement.GetPlace(InventoryArrangement::GetKey(row.Template, row.Guid)).value_or(std::numeric_limits<int64>::max())) ^ (uint64(1) << 63);
        default:
            break;
    }

    return _view.IsReversed ? ~order : order;
}

std::string_view InventoryList::GetName(Item const* item)
{
    WorldSession const* session = _owner->GetSession();
    if (item->GetItemRandomPropertyId())
        return _composedNames.emplace_back(StoredItemText::GetDisplayName(item, session));

    return item->GetTemplate()->GetName(session->GetSessionDbLocaleIndex());
}

void InventoryList::Sort(std::size_t count)
{
    bool const isNameReversed = _view.IsReversed && _view.Sort == SortOrder::Name && _view.Category != Category::New;
    auto isBefore = [isNameReversed](Row const& left, Row const& right)
    {
        if (left.Part != right.Part)
            return left.Part < right.Part;
        if (left.IsBehindFavorites != right.IsBehindFavorites)
            return right.IsBehindFavorites;
        if (left.Order != right.Order)
            return left.Order < right.Order;
        if (int const order = left.Name.compare(right.Name))
            return isNameReversed ? order > 0 : order < 0;

        return left.Guid < right.Guid;
    };

    std::ranges::partial_sort(_rows, _rows.begin() + std::min(count, _rows.size()), isBefore);
}

std::vector<WorldPackets::DigitalStorage::PagePart> InventoryList::GetParts() const
{
    std::vector<WorldPackets::DigitalStorage::PagePart> parts;
    bool const areEmptyShown = _view.Category == Category::All && _search.IsEmpty();
    if (_view.Category != Category::New)
        for (InventoryArrangement::Group const& group : _marks.Arrangement.GetGroups())
            if (uint32 const count = _partCounts[_partByGroup.at(group.Id)]; count || areEmptyShown)
                parts.push_back({ .GroupId = group.Id, .Count = count });

    parts.push_back({ .GroupId = InventoryArrangement::NO_GROUP, .Count = _partCounts.back() });
    return parts;
}

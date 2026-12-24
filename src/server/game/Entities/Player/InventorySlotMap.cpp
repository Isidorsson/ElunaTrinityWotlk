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

#include "InventorySlotMap.h"
#include "DatabaseEnv.h"
#include "Errors.h"
#include "InventoryArrangement.h"
#include "ObjectMgr.h"
#include "StringFormat.h"
#include <algorithm>

namespace
{
    constexpr std::size_t MAX_ROWS_PER_STATEMENT = 500;
}

bool InventorySlotMap::IsMergeable(uint32 entry)
{
    ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(entry);
    return itemTemplate && InventoryArrangement::IsMergeable(itemTemplate);
}

void InventorySlotMap::SaveToDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid)
{
    // A new order gives every item another slot. One statement for each of them would keep the database busy for a long time.
    std::string removed;
    std::string changed;
    std::size_t removedRows = 0;
    std::size_t changedRows = 0;
    auto flush = [&](std::string& sql, std::size_t& rows, char const* end)
    {
        if (rows)
            trans->Append((sql + end).c_str());
        sql.clear();
        rows = 0;
    };

    for (RowKey const& key : _changedRows)
    {
        if (Optional<uint32> const slot = GetSavedSlot(key))
        {
            changed += changedRows ? ", " : "REPLACE INTO character_inventory_slot (guid, item, entry, slot) VALUES ";
            Trinity::StringFormatTo(std::back_inserter(changed), "({}, {}, {}, {})", playerGuid, key.Item, key.Entry, *slot);
            if (++changedRows == MAX_ROWS_PER_STATEMENT)
                flush(changed, changedRows, "");
        }
        else
        {
            if (!removedRows)
                removed = Trinity::StringFormat("DELETE FROM character_inventory_slot WHERE guid = {} AND (item, entry) IN (", playerGuid);
            Trinity::StringFormatTo(std::back_inserter(removed), "{}({}, {})", removedRows ? ", " : "", key.Item, key.Entry);
            if (++removedRows == MAX_ROWS_PER_STATEMENT)
                flush(removed, removedRows, ")");
        }
    }
    flush(changed, changedRows, "");
    flush(removed, removedRows, ")");
    _changedRows.clear();
}

Optional<uint32> InventorySlotMap::GetSavedSlot(RowKey const& key) const
{
    if (!key.Item)
    {
        auto itr = _slotsForStacks.find(key.Entry);
        return itr != _slotsForStacks.end() ? std::ranges::min(itr->second) : Optional<uint32>();
    }

    // The GUID of a stack that is gone says little: the next one of its kind has another
    auto itr = _places.find(key.Item);
    if (itr == _places.end() || itr->second.Entry != key.Entry || (itr->second.IsRemembered && _slotsForStacks.contains(key.Entry)))
        return {};

    return itr->second.Slot;
}

InventorySlotMap::Part const* InventorySlotMap::FindPart(uint8 part) const
{
    auto itr = _parts.find(part);
    return itr != _parts.end() ? &itr->second : nullptr;
}

uint32 InventorySlotMap::GetSlotCount(uint8 part) const
{
    Part const* found = FindPart(part);
    return found ? found->SlotCount : 0;
}

uint32 InventorySlotMap::GetItemCount(uint8 part) const
{
    Part const* found = FindPart(part);
    return found ? found->ItemCount : 0;
}

ObjectGuid::LowType InventorySlotMap::GetItemAt(uint8 part, uint32 slot) const
{
    Part const* found = FindPart(part);
    return found && slot < found->SlotCount && found->Cells[slot].IsTaken() ? found->Cells[slot].Item : 0;
}

Optional<uint32> InventorySlotMap::GetSlotOf(ObjectGuid::LowType guid) const
{
    auto itr = _places.find(guid);
    return itr != _places.end() && !itr->second.IsRemembered ? itr->second.Slot : Optional<uint32>();
}

bool InventorySlotMap::Contains(ListedItem const& item) const
{
    auto itr = _places.find(item.Guid);
    return itr != _places.end() && !itr->second.IsRemembered && itr->second.Entry == item.Entry;
}

uint32 InventorySlotMap::GetHighestSlot(uint8 part) const
{
    return std::min(MAX_SLOT, GetSlotCount(part) + MAX_GAP - 1);
}

uint32 InventorySlotMap::FindFirstFree(uint8 part, Optional<uint32> except /*= {}*/) const
{
    Part const* found = FindPart(part);
    if (!found)
        return except == 0u ? 1 : 0;

    auto skipTaken = [&](uint32 slot)
    {
        while (slot < found->SlotCount && found->Cells[slot].IsTaken())
            ++slot;
        return slot;
    };
    found->FirstFree = skipTaken(found->FirstFree);
    return except == found->FirstFree ? skipTaken(found->FirstFree + 1) : found->FirstFree;
}

uint32 InventorySlotMap::FindFreeBehind(uint8 part) const
{
    uint32 const slot = GetSlotCount(part);
    return slot <= MAX_SLOT ? slot : FindFirstFree(part);
}

Optional<InventorySlotMap::Memory> InventorySlotMap::GetMemory(ObjectGuid::LowType guid) const
{
    auto itr = _places.find(guid);
    if (itr == _places.end() || !itr->second.IsRemembered)
        return {};

    Place const& place = itr->second;
    return Memory{ .Part = place.Part, .Slot = place.Slot, .Number = _parts.at(place.Part).Cells[place.Slot].Memory };
}

Optional<uint32> InventorySlotMap::GetSlotForStack(uint32 entry) const
{
    auto itr = _slotsForStacks.find(entry);
    return itr != _slotsForStacks.end() ? itr->second.back() : Optional<uint32>();
}

InventorySlotMap::Cell& InventorySlotMap::GetCell(Part& part, uint32 slot)
{
    if (part.Cells.size() <= slot)
        part.Cells.resize(slot + 1);

    return part.Cells[slot];
}

void InventorySlotMap::Trim(Part& part)
{
    while (!part.Cells.empty() && !part.Cells.back().Entry)
        part.Cells.pop_back();
}

void InventorySlotMap::Load(Row const& row, uint8 part, bool isListed, uint32 highestSlot)
{
    ListedItem const item = { .Guid = row.Item, .Entry = row.Entry };
    Part const* found = FindPart(part);
    bool const isFree = !found || row.Slot >= found->Cells.size() || !found->Cells[row.Slot].Entry;
    if (!row.Entry || !isFree || row.Slot > highestSlot || (row.Item ? _places.contains(row.Item) : !IsMergeable(row.Entry)))
    {
        _changedRows.insert({ .Item = row.Item, .Entry = row.Entry });
        return;
    }

    bool const wasSaved = !_changedRows.contains({ .Item = row.Item, .Entry = row.Entry });
    if (isListed)
        Put(item, part, row.Slot);
    else
        Remember(item, part, row.Slot);
    if (wasSaved && GetSavedSlot({ .Item = row.Item, .Entry = row.Entry }) == row.Slot)
        _changedRows.erase({ .Item = row.Item, .Entry = row.Entry });
}

void InventorySlotMap::Put(ListedItem const& item, uint8 part, uint32 slot)
{
    Drop(item.Guid);
    Forget(part, slot);

    Part& target = _parts[part];
    Cell& cell = GetCell(target, slot);
    ASSERT(!cell.Entry);
    cell = { .Item = item.Guid, .Entry = item.Entry };
    ++target.ItemCount;
    target.SlotCount = std::max(target.SlotCount, slot + 1);
    _places[item.Guid] = { .Entry = item.Entry, .Slot = slot, .Part = part };
    _changedRows.insert({ .Item = item.Guid, .Entry = item.Entry });
}

void InventorySlotMap::Move(ObjectGuid::LowType guid, uint32 slot)
{
    Place const place = _places.at(guid);
    Put({ .Guid = guid, .Entry = place.Entry }, place.Part, slot);
}

void InventorySlotMap::Swap(ObjectGuid::LowType left, ObjectGuid::LowType right)
{
    Place& leftPlace = _places.at(left);
    Place& rightPlace = _places.at(right);
    std::vector<Cell>& cells = _parts.at(leftPlace.Part).Cells;
    std::swap(cells[leftPlace.Slot], cells[rightPlace.Slot]);
    std::swap(leftPlace.Slot, rightPlace.Slot);
    _changedRows.insert({ .Item = left, .Entry = leftPlace.Entry });
    _changedRows.insert({ .Item = right, .Entry = rightPlace.Entry });
}

void InventorySlotMap::Leave(ObjectGuid::LowType guid)
{
    auto itr = _places.find(guid);
    if (itr == _places.end() || itr->second.IsRemembered)
        return;

    Place const place = itr->second;
    Remember({ .Guid = guid, .Entry = place.Entry }, place.Part, place.Slot);
}

void InventorySlotMap::Remember(ListedItem const& item, uint8 part, uint32 slot)
{
    if (item.Guid)
        Drop(item.Guid);
    Forget(part, slot);

    Cell& cell = GetCell(_parts[part], slot);
    ASSERT(!cell.Entry);
    cell = { .Item = item.Guid, .Entry = item.Entry, .Memory = ++_lastMemory };
    _memories[cell.Memory] = { part, slot };
    if (item.Guid)
    {
        _places[item.Guid] = { .Entry = item.Entry, .Slot = slot, .Part = part, .IsRemembered = true };
        _changedRows.insert({ .Item = item.Guid, .Entry = item.Entry });
    }
    if (IsMergeable(item.Entry))
    {
        _slotsForStacks[item.Entry].push_back(slot);
        _changedRows.insert({ .Entry = item.Entry });
    }

    if (_memories.size() > MAX_MEMORIES)
    {
        auto const [oldPart, oldSlot] = _memories.begin()->second;
        Forget(oldPart, oldSlot);
    }
}

void InventorySlotMap::Drop(ObjectGuid::LowType guid)
{
    auto itr = _places.find(guid);
    if (itr == _places.end())
        return;

    Place const place = itr->second;
    if (place.IsRemembered)
    {
        Forget(place.Part, place.Slot);
        return;
    }

    _places.erase(itr);
    _changedRows.insert({ .Item = guid, .Entry = place.Entry });
    Free(place);
}

void InventorySlotMap::Free(Place const& place)
{
    Part& part = _parts.at(place.Part);
    part.Cells[place.Slot] = {};
    --part.ItemCount;
    part.FirstFree = std::min(part.FirstFree, place.Slot);
    while (part.SlotCount && !part.Cells[part.SlotCount - 1].IsTaken())
        --part.SlotCount;
    Trim(part);
}

void InventorySlotMap::Forget(uint8 part, uint32 slot)
{
    auto itr = _parts.find(part);
    if (itr == _parts.end() || slot >= itr->second.Cells.size() || !itr->second.Cells[slot].Memory)
        return;

    Cell const cell = std::exchange(itr->second.Cells[slot], {});
    Trim(itr->second);
    _memories.erase(cell.Memory);
    if (cell.Item)
    {
        _places.erase(cell.Item);
        _changedRows.insert({ .Item = cell.Item, .Entry = cell.Entry });
    }
    if (auto stacks = _slotsForStacks.find(cell.Entry); stacks != _slotsForStacks.end())
    {
        std::erase(stacks->second, slot);
        if (stacks->second.empty())
            _slotsForStacks.erase(stacks);
        _changedRows.insert({ .Entry = cell.Entry });
    }
}

std::vector<InventorySlotMap::ListedItem> InventorySlotMap::TakeOut(uint8 part, Optional<uint32> entry /*= {}*/)
{
    std::vector<ListedItem> items;
    auto itr = _parts.find(part);
    if (itr == _parts.end())
        return items;

    // the vector gets shorter meanwhile
    std::vector<Cell> const& cells = itr->second.Cells;
    for (uint32 slot = 0; slot < cells.size(); ++slot)
    {
        Cell const cell = cells[slot];
        if (!cell.Entry || (entry && cell.Entry != *entry))
            continue;

        if (cell.Memory)
        {
            Forget(part, slot);
            continue;
        }

        items.push_back({ .Guid = cell.Item, .Entry = cell.Entry });
        Drop(cell.Item);
    }

    return items;
}

void InventorySlotMap::SetOrder(std::span<std::pair<uint8 /*part*/, ListedItem> const> items)
{
    while (!_memories.empty())
    {
        auto const [part, slot] = _memories.begin()->second;
        Forget(part, slot);
    }

    std::unordered_map<ObjectGuid::LowType, Place> const before = std::exchange(_places, {});
    _parts.clear();
    _places.reserve(items.size());
    for (auto const& [partId, item] : items)
    {
        Part& part = _parts[partId];
        Place const place = { .Entry = item.Entry, .Slot = part.SlotCount, .Part = partId };
        if (!_places.try_emplace(item.Guid, place).second)
            continue;

        part.Cells.push_back({ .Item = item.Guid, .Entry = item.Entry });
        ++part.SlotCount;
        ++part.ItemCount;

        // what has the right slot already does not have to be saved
        auto itr = before.find(item.Guid);
        if (itr == before.end() || itr->second.Entry != place.Entry || itr->second.Slot != place.Slot)
            _changedRows.insert({ .Item = item.Guid, .Entry = item.Entry });
    }

    for (auto const& [guid, place] : before)
        if (auto itr = _places.find(guid); itr == _places.end() || itr->second.Entry != place.Entry)
            _changedRows.insert({ .Item = guid, .Entry = place.Entry });
}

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

#include "AccountBank.h"
#include "Bag.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "DatabaseEnv.h"
#include "DigitalStorage.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "StringFormat.h"
#include "Timer.h"
#include "World.h"
#include "WorldSession.h"
#include <algorithm>
#include <functional>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace Packets = WorldPackets::AccountBank;

namespace
{
    constexpr uint8 ANYWHERE = 255;
    constexpr uint32 MAX_REQUESTS_PER_SECOND = 20;

    constexpr std::string_view ITEM_IS_GONE = "That item is no longer there.";
    constexpr std::string_view NO_SUCH_SLOT = "There is no such slot.";
    constexpr std::string_view SLOT_IS_TAKEN = "That slot is taken.";

    /// The backpack and the bags the player carries, without keys and currencies.
    bool IsCarriedBagPos(uint8 bag, uint8 slot)
    {
        if (bag == INVENTORY_SLOT_BAG_0)
            return slot >= INVENTORY_SLOT_ITEM_START && slot < INVENTORY_SLOT_ITEM_END;

        return bag >= INVENTORY_SLOT_BAG_START && bag < INVENTORY_SLOT_BAG_END && slot != NULL_SLOT;
    }

    /// 0 if every character of the account can use the item.
    ObjectGuid::LowType GetBoundTo(Item const* item, ObjectGuid::LowType character)
    {
        return item->IsSoulBound() && !item->IsBoundAccountWide() ? character : 0;
    }
}

void AccountBank::Plan::Add(Slot& target, uint32 count)
{
    Parts.push_back({ .Target = &target, .Count = count });
    Total += count;
}

AccountBank::AccountBank(Player* owner) : _owner(owner), _isLoaded(false), _isAnnounced(false), _isOldBankChecked(false), _areCountsPending(false), _requestWindowStart(0), _requestsInWindow(0)
{
}

AccountBank::~AccountBank()
{
    VisitItems([](Item* item) { delete item; });
}

// The login queries wait in the same queue as the save of the character that was online before. With more than one
// CharacterDatabase.WorkerThreads they could overtake it and load a bank from before the last change.
void AccountBank::LoadFromDB(PreparedQueryResult result)
{
    _isLoaded = true;
    if (!result)
        return;

    // Whatever cannot be used is left alone in the database, so that nothing is lost and it can be looked at
    do
    {
        //       0-12           13    14   15    16          17
        // SELECT item columns, item, tab, slot, bound_guid, other place FROM account_bank_item
        Field* fields = result->Fetch();
        ObjectGuid::LowType const guid = fields[13].GetUInt32();
        uint32 const account = _owner->GetSession()->GetAccountId();
        uint16 const tab = fields[14].GetUInt16();
        if (tab < MAX_TABS && tab >= _tabs.size())
            _tabs.resize(tab + 1);

        Slot* slot = GetSlot(tab, fields[15].GetUInt8());
        if (!slot)
        {
            TC_LOG_ERROR("entities.player.loading", "AccountBank::LoadFromDB: Account {} has item {} in a slot that does not exist, skipped.", account, guid);
            continue;
        }

        slot->IsBlocked = true;
        if (fields[0].IsNull())
        {
            TC_LOG_ERROR("entities.player.loading", "AccountBank::LoadFromDB: Account {} has item {} that does not exist in `item_instance`, skipped.", account, guid);
            continue;
        }

        if (!fields[17].IsNull())
        {
            TC_LOG_ERROR("entities.player.loading", "AccountBank::LoadFromDB: Account {} has item {} that is also in a bag, a storage, a mail, an auction or a guild bank, skipped.", account, guid);
            continue;
        }

        uint32 const entry = fields[1].GetUInt32();
        ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(entry);
        Item* item = itemTemplate ? NewItemOrBag(itemTemplate) : nullptr;
        if (!item || !item->LoadFromDB(guid, ObjectGuid::Empty, fields, entry))
        {
            TC_LOG_ERROR("entities.player.loading", "AccountBank::LoadFromDB: Account {} has item {} (entry {}) that could not be loaded, skipped.", account, guid, entry);
            delete item;
            continue;
        }

        item->FSetState(ITEM_UNCHANGED);
        // the template can have changed since the item was stored
        ObjectGuid::LowType const boundTo = fields[16].GetUInt32();
        *slot = { .Object = item, .BoundTo = GetBoundTo(item, boundTo) };
        if (slot->BoundTo != boundTo)
            _changedItems.insert(guid);
    } while (result->NextRow());
}

void AccountBank::SaveToDB(CharacterDatabaseTransaction trans)
{
    if (_changedItems.empty())
        return;

    // All rows go before the first new one: two items that changed places would meet in the unique key of the slots
    CharacterDatabasePreparedStatement* stmt;
    for (ObjectGuid::LowType guid : _changedItems)
    {
        stmt = CharacterDatabase.GetPreparedStatement(CHAR_DEL_ACCOUNT_BANK_ITEM);
        stmt->setUInt32(0, guid);
        trans->Append(stmt);
    }

    for (ObjectGuid::LowType guid : _discardedItems)
    {
        Item::DeleteFromInventoryDB(trans, guid);
        Item::DeleteFromDB(trans, guid);
    }
    _discardedItems.clear();

    for (uint16 tab = 0; tab < _tabs.size(); ++tab)
    {
        for (uint8 i = 0; i < SLOTS_PER_TAB; ++i)
        {
            Slot const& slot = _tabs[tab][i];
            if (!slot.Object || !_changedItems.contains(slot.Object->GetGUID().GetCounter()))
                continue;

            ObjectGuid::LowType const guid = slot.Object->GetGUID().GetCounter();
            Item::DeleteFromInventoryDB(trans, guid);

            stmt = CharacterDatabase.GetPreparedStatement(CHAR_INS_ACCOUNT_BANK_ITEM);
            stmt->setUInt32(0, guid);
            stmt->setUInt32(1, _owner->GetSession()->GetAccountId());
            stmt->setUInt16(2, tab);
            stmt->setUInt8(3, i);
            stmt->setUInt32(4, slot.BoundTo);
            trans->Append(stmt);

            slot.Object->SaveToDB(trans);
        }
    }
    _changedItems.clear();
}

void AccountBank::HandleCharacterDeleted(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid)
{
    bool const keepItems = sWorld->getBoolConfig(CONFIG_ACCOUNT_BANK_SHARE_SOULBOUND);
    if (keepItems)
    {
        CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_UPD_ACCOUNT_BANK_UNBIND);
        stmt->setUInt32(0, playerGuid);
        trans->Append(stmt);
    }
    else
    {
        for (CharacterDatabaseStatements index : { CHAR_DEL_ACCOUNT_BANK_BOUND_ITEM_INSTANCES, CHAR_DEL_ACCOUNT_BANK_BOUND_ITEMS })
        {
            CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(index);
            stmt->setUInt32(0, playerGuid);
            trans->Append(stmt);
        }
    }

    // A game master can delete a character while another one of the account is online
    for (auto const& [accountId, session] : sWorld->GetAllSessions())
        if (session)
            if (Player* player = session->GetPlayer())
                player->GetAccountBank()->ForgetCharacter(playerGuid, keepItems);
}

void AccountBank::ForgetCharacter(ObjectGuid::LowType playerGuid, bool keepItems)
{
    _areCountsPending = true;
    for (Tab& tab : _tabs)
    {
        for (Slot& slot : tab)
        {
            if (!slot.Object || slot.BoundTo != playerGuid)
                continue;

            slot.BoundTo = 0;
            if (!keepItems)
            {
                delete slot.Object;
                slot.Object = nullptr;
            }
        }
    }
}

void AccountBank::MarkChanged(Item* item)
{
    if (item->GetState() != ITEM_NEW)
        item->FSetState(ITEM_CHANGED);

    OnItemChanged(item->GetGUID().GetCounter());
}

void AccountBank::OnItemChanged(ObjectGuid::LowType guid)
{
    _changedItems.insert(guid);
    _areCountsPending = true;
}

AccountBank::Outcome AccountBank::Refuse(std::string_view message)
{
    return { .Status = Packets::Status::Refused, .Message = std::string(message) };
}

bool AccountBank::IsActive() const
{
    return _isLoaded && sWorld->getBoolConfig(CONFIG_ACCOUNT_BANK_ENABLE);
}

bool AccountBank::IsIntoOldBank(uint16 src, uint16 dst) const
{
    return IsActive() && Player::IsBankPos(dst) && !Player::IsBankPos(src);
}

InventoryResult AccountBank::CheckOldBankSwap(uint16 src, uint16 dst) const
{
    if (IsIntoOldBank(src, dst))
        return EQUIP_ERR_WRONG_SLOT;

    Item* item = _owner->GetItemByPos(src);
    Item const* exchanged = _owner->GetItemByPos(dst);
    if (!item || !exchanged || !IsIntoOldBank(dst, src))
        return EQUIP_ERR_OK;

    ItemPosCountVec dest;
    bool const isJoined = !item->IsBag() && !exchanged->IsBag() && Player::IsInventoryPos(dst)
        && _owner->CanStoreItem(dst >> 8, dst & 255, dest, item, false) == EQUIP_ERR_OK;
    return isJoined ? EQUIP_ERR_OK : EQUIP_ERR_CANT_SWAP;
}

bool AccountBank::IsUsedForCrafting() const
{
    return IsActive() && sWorld->getBoolConfig(CONFIG_ACCOUNT_BANK_CRAFTING);
}

std::string_view AccountBank::GetStoreRefusal(Item const* item) const
{
    return _owner->GetDigitalStorage()->GetStoreRefusal(item, true);
}

bool AccountBank::CanTake(Slot const& slot) const
{
    return !slot.BoundTo || slot.BoundTo == _owner->GetGUID().GetCounter() || sWorld->getBoolConfig(CONFIG_ACCOUNT_BANK_SHARE_SOULBOUND);
}

AccountBank::Slot* AccountBank::GetSlot(uint16 tab, uint8 slot)
{
    return tab < _tabs.size() && slot < SLOTS_PER_TAB ? &_tabs[tab][slot] : nullptr;
}

uint16 AccountBank::GrowTabs()
{
    auto isUsed = [](Tab const& tab) { return std::ranges::any_of(tab, [](Slot const& slot) { return slot.Object || slot.IsBlocked; }); };

    std::size_t used = _tabs.size();
    while (used && !isUsed(_tabs[used - 1]))
        --used;

    uint16 const tabs = uint16(std::min<std::size_t>(used + 1, MAX_TABS));
    if (_tabs.size() < tabs)
        _tabs.resize(tabs);

    return tabs;
}

void AccountBank::MarkTabChanged(Slot const* slot)
{
    for (uint16 tab = 0; tab < _tabs.size(); ++tab)
        if (!std::less<>()(slot, _tabs[tab].data()) && std::less<>()(slot, _tabs[tab].data() + SLOTS_PER_TAB))
            _changedTabs.insert(tab);
}

AccountBank::Slot* AccountBank::FindSource(Packets::Request const& request)
{
    Slot* slot = GetSlot(request.Tab, request.Slot);
    return slot && slot->Object && slot->Object->GetGUID().GetCounter() == request.ItemLowGUID ? slot : nullptr;
}

uint32 AccountBank::GetRoomInStack(Slot const& into, Item const* item, ObjectGuid::LowType boundTo)
{
    // The entry comes first, because a large bank asks this for every slot
    if (!into.Object || into.Object == item || into.Object->GetEntry() != item->GetEntry() || into.Object->GetCount() >= DigitalStorage::MAX_STACK_COUNT)
        return 0;

    // the flags of two soulbound stacks are the same, whoever they belong to
    if (into.BoundTo != boundTo || !DigitalStorage::CanMerge(into.Object, item))
        return 0;

    return DigitalStorage::MAX_STACK_COUNT - into.Object->GetCount();
}

AccountBank::Plan AccountBank::MakePlan(uint16 destTab, uint8 destSlot, Slot const& source, uint32 count)
{
    Plan plan;
    if (destSlot != ANYWHERE)
    {
        Slot* target = GetSlot(destTab, destSlot);
        if (!target)
            plan.Refusal = NO_SUCH_SLOT;
        else if (!target->Object && !target->IsBlocked)
            plan.Add(*target, count);
        else if (uint32 const room = GetRoomInStack(*target, source.Object, source.BoundTo))
            plan.Add(*target, std::min(room, count));
        else
            plan.Refusal = SLOT_IS_TAKEN;

        return plan;
    }

    Slot* free = nullptr;
    for (Tab& tab : _tabs)
    {
        for (Slot& target : tab)
        {
            if (!target.Object)
            {
                if (!free && !target.IsBlocked)
                    free = &target;
            }
            else if (uint32 const room = std::min(GetRoomInStack(target, source.Object, source.BoundTo), count - plan.Total))
                plan.Add(target, room);
        }
    }

    if (plan.Total < count && !free && _tabs.size() < MAX_TABS)
        free = &_tabs.emplace_back().front();

    if (plan.Total < count)
    {
        if (free)
            plan.Add(*free, count - plan.Total);
        else
            plan.Refusal = "The account bank is full.";
    }

    return plan;
}

void AccountBank::Put(Slot& target, Item* item, ObjectGuid::LowType boundTo)
{
    item->SetContainedIn(ObjectGuid::Empty);
    item->SetContainer(nullptr);
    item->SetSlot(NULL_SLOT);

    // Without an owner in the database the item outlives the character that brought it
    if (!item->GetOwnerGUID().IsEmpty())
    {
        item->SetOwnerGUID(ObjectGuid::Empty);
        item->FSetState(ITEM_NEW);
    }

    target.Object = item;
    target.BoundTo = boundTo;
    OnItemChanged(item->GetGUID().GetCounter());
}

Item* AccountBank::Clear(Slot& slot)
{
    OnItemChanged(slot.Object->GetGUID().GetCounter());
    slot.BoundTo = 0;
    return std::exchange(slot.Object, nullptr);
}

void AccountBank::Discard(Item* item)
{
    OnItemChanged(item->GetGUID().GetCounter());
    _discardedItems.insert(item->GetGUID().GetCounter());
    delete item;
}

void AccountBank::Carry(Plan const& plan, Item* item, ObjectGuid::LowType boundTo)
{
    for (Plan::Part const& part : plan.Parts)
    {
        MarkTabChanged(part.Target);
        if (!part.Target->Object)                           // always the last part
        {
            if (item->GetCount() != part.Count)
            {
                item->SetCount(part.Count);
                MarkChanged(item);
            }
            Put(*part.Target, item, boundTo);
            return;
        }

        part.Target->Object->SetCount(part.Target->Object->GetCount() + part.Count);
        MarkChanged(part.Target->Object);
    }

    Discard(item);
}

std::string_view AccountBank::PutIn(Item* item, uint32 count, uint16 destTab, uint8 destSlot)
{
    Slot const source = { .Object = item, .BoundTo = GetBoundTo(item, _owner->GetGUID().GetCounter()) };
    Plan const plan = MakePlan(destTab, destSlot, source, count);
    if (!plan.Refusal.empty())
        return plan.Refusal;

    DigitalStorage* storage = _owner->GetDigitalStorage();
    Item* moved = item;
    if (storage->Contains(item))
        moved = storage->MoveOut(item, plan.Total);
    else if (plan.Total == item->GetCount())
        _owner->MoveItemFromInventory(item->GetBagSlot(), item->GetSlot(), true);
    else
    {
        moved = storage->CopyPart(item, plan.Total);
        if (moved)
        {
            item->SetCount(item->GetCount() - plan.Total);
            item->SetState(ITEM_CHANGED, _owner);
            item->SendUpdateToPlayer(_owner);
            _owner->ItemRemovedQuestCheck(item->GetEntry(), plan.Total);
        }
    }

    if (!moved)
        return StoredItemText::Describe(EQUIP_ERR_SPLIT_FAILED);

    Carry(plan, moved, source.BoundTo);
    return "";
}

void AccountBank::TakeOut(Slot& source, uint32 count)
{
    MarkTabChanged(&source);
    Item* item = source.Object;
    if (count == item->GetCount())
    {
        Clear(source);
        return;
    }

    item->SetCount(item->GetCount() - count);
    MarkChanged(item);
}

bool AccountBank::MoveToStorage(Slot& source, uint32 count)
{
    DigitalStorage* storage = _owner->GetDigitalStorage();
    bool const isWhole = count == source.Object->GetCount();
    Item* moved = isWhole ? source.Object : storage->CopyPart(source.Object, count);
    if (!moved)
        return false;

    if (!storage->GetMoveInRefusal(moved).empty())
    {
        if (!isWhole)
            delete moved;
        return false;
    }

    TakeOut(source, count);
    storage->MoveIn(moved);
    return true;
}

void AccountBank::Update()
{
    bool const isActive = IsActive();
    if (_isAnnounced != isActive)
    {
        Packets::Hello hello;
        hello.Enabled = isActive;
        hello.Tabs = GrowTabs();
        hello.SlotsPerTab = SLOTS_PER_TAB;
        _owner->SendDirectMessage(hello.Write());
        _isAnnounced = isActive;

        _areCountsPending = isActive;
        _sentCounts.clear();
    }

    if (!isActive)
        return;

    if (!_isOldBankChecked)
        TakeOverOldBank();

    if (_areCountsPending || _isSentForCrafting != IsUsedForCrafting())
        SendReagentCounts();
}

void AccountBank::TakeOverOldBank()
{
    if (!IsActive() || !_owner->IsInWorld() || _owner->IsBeingTeleported())
        return;

    _isOldBankChecked = true;

    uint32 moved = 0;
    auto takeOver = [&](Item* item)
    {
        if (item && GetStoreRefusal(item).empty() && TakeOver(item))
            ++moved;
    };

    for (uint8 slot = BANK_SLOT_ITEM_START; slot < BANK_SLOT_ITEM_END; ++slot)
        takeOver(_owner->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));

    for (uint8 bagSlot = BANK_SLOT_BAG_START; bagSlot < BANK_SLOT_BAG_END; ++bagSlot)
    {
        if (Bag* bag = _owner->GetBagByPos(bagSlot))
            for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                takeOver(bag->GetItemByPos(slot));

        // the bag itself, once it is empty
        takeOver(_owner->GetItemByPos(INVENTORY_SLOT_BAG_0, bagSlot));
    }

    if (!moved)
        return;

    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    _owner->SaveInventoryAndGoldToDB(trans);
    CharacterDatabase.CommitTransaction(trans);

    ChatHandler(_owner->GetSession()).PSendSysMessage("Moved from this character's old bank to your account bank: %u %s.", moved, moved == 1 ? "stack" : "stacks");
}

bool AccountBank::TakeOver(Item* item)
{
    Slot const source = { .Object = item, .BoundTo = GetBoundTo(item, _owner->GetGUID().GetCounter()) };
    Plan const plan = MakePlan(0, ANYWHERE, source, item->GetCount());
    if (!plan.Refusal.empty())
        return false;

    // Not MoveItemFromInventory: that one also takes the item off the quest log, where a bank never counted
    _owner->RemoveItem(item->GetBagSlot(), item->GetSlot(), true);
    RemoveItemFromUpdateQueueOf(item, _owner);
    if (item->IsInWorld())
    {
        item->RemoveFromWorld();
        item->DestroyForPlayer(_owner);
    }
    Carry(plan, item, source.BoundTo);
    return true;
}

uint32 AccountBank::GetReagentCount(uint32 entry) const
{
    if (!IsUsedForCrafting())
        return 0;

    uint32 count = 0;
    for (Tab const& tab : _tabs)
        for (Slot const& slot : tab)
            if (slot.Object && slot.Object->GetEntry() == entry && CanTake(slot))
                count += slot.Object->GetCount();

    return count;
}

uint32 AccountBank::DestroyReagents(uint32 entry, uint32 count)
{
    if (!IsUsedForCrafting())
        return 0;

    uint32 left = count;
    for (Tab& tab : _tabs)
    {
        for (Slot& slot : tab)
        {
            if (!left)
                return count;

            if (!slot.Object || slot.Object->GetEntry() != entry || !CanTake(slot))
                continue;

            uint32 const part = std::min(left, slot.Object->GetCount());
            left -= part;
            if (part == slot.Object->GetCount())
                Discard(Clear(slot));
            else
            {
                slot.Object->SetCount(slot.Object->GetCount() - part);
                MarkChanged(slot.Object);
            }
        }
    }

    return count - left;
}

void AccountBank::SendReagentCounts()
{
    _areCountsPending = false;
    _isSentForCrafting = IsUsedForCrafting();

    std::map<uint32, uint32> counts;
    if (IsUsedForCrafting())
        for (Tab const& tab : _tabs)
            for (Slot const& slot : tab)
                if (slot.Object && CanTake(slot))
                    counts[slot.Object->GetEntry()] += slot.Object->GetCount();

    if (_sentCounts == counts)
        return;

    _owner->SendDirectMessage(Packets::Counts(counts).Write());
    _sentCounts = std::move(counts);
}

void AccountBank::OnClientEnteredWorld()
{
    _isAnnounced = false;
}

void AccountBank::HandleRequest(Packets::Request const& request, bool isAtBanker)
{
    if (IsRequestTooSoon() || !request.IsValid())
        return;

    GrowTabs();
    _changedTabs.clear();

    Outcome outcome;
    if (!IsActive())
        outcome = { .Status = Packets::Status::Unavailable, .Message = "The account bank is switched off." };
    else if (!isAtBanker)
        outcome = { .Status = Packets::Status::Unavailable, .Message = "You are too far away from the banker." };
    else if (request.Action != Packets::Action::Open)
    {
        if (_owner->GetDigitalStorage()->IsOwnerBusy())
            outcome = { .Status = Packets::Status::Busy, .Message = "You cannot do that right now." };
        else
        {
            outcome = Execute(request);

            // Bags and bank in one transaction, so that a crash can neither lose nor double an item
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            _owner->SaveInventoryAndGoldToDB(trans);
            CharacterDatabase.CommitTransaction(trans);
        }
    }

    SendTab(request.RequestID, request.View, outcome);
}

AccountBank::Outcome AccountBank::Execute(Packets::Request const& request)
{
    switch (request.Action)
    {
        case Packets::Action::Deposit:
            return Deposit(request);
        case Packets::Action::Withdraw:
            return Withdraw(request);
        case Packets::Action::Move:
            return Move(request);
        case Packets::Action::Sort:
            return Sort();
        case Packets::Action::DepositMaterials:
            return DepositMaterials();
        default:
            return {};
    }
}

AccountBank::Outcome AccountBank::Deposit(Packets::Request const& request)
{
    bool const isStored = request.Bag == ANYWHERE && request.BagSlot == ANYWHERE;
    if (!isStored && !IsCarriedBagPos(request.Bag, request.BagSlot))
        return Refuse(NO_SUCH_SLOT);

    Item* item = isStored ? _owner->GetDigitalStorage()->FindStored(request.ItemLowGUID) : _owner->GetItemByPos(request.Bag, request.BagSlot);
    if (!item || item->GetGUID().GetCounter() != request.ItemLowGUID || item->GetCount() < request.Count)
        return Refuse(ITEM_IS_GONE);

    if (std::string_view const refusal = GetStoreRefusal(item); !refusal.empty())
        return Refuse(refusal);

    if (std::string_view const refusal = PutIn(item, request.Count ? request.Count : item->GetCount(), request.DestTab, request.DestSlot); !refusal.empty())
        return Refuse(refusal);

    return {};
}

AccountBank::Outcome AccountBank::DepositMaterials()
{
    std::unordered_set<uint32 /*entry*/> kinds;
    std::string_view refusal = "You have no materials to put in the bank.";
    for (Item* item : _owner->GetDigitalStorage()->GetMaterialsForBank())
    {
        // joining a stack deletes the item
        uint32 const entry = item->GetEntry();
        if (std::string_view const problem = PutIn(item, item->GetCount(), 0, ANYWHERE); problem.empty())
            kinds.insert(entry);
        else
            refusal = problem;
    }

    if (kinds.empty())
        return Refuse(refusal);

    return { .Message = Trinity::StringFormat("Put {} {} of materials in the bank.", kinds.size(), kinds.size() == 1 ? "kind" : "kinds") };
}

AccountBank::Outcome AccountBank::Withdraw(Packets::Request const& request)
{
    Slot* source = FindSource(request);
    if (!source || source->Object->GetCount() < request.Count)
        return Refuse(ITEM_IS_GONE);

    if (!CanTake(*source))
        return Refuse("That item is bound to another character.");

    Item* item = source->Object;
    uint32 count = request.Count ? request.Count : item->GetCount();
    bool const isAnywhere = request.Bag == ANYWHERE && request.BagSlot == ANYWHERE;
    if (isAnywhere && count > item->GetMaxStackCount() && MoveToStorage(*source, count))
        return {};

    // Into the bags at most one stack: more would be cloned, and a clone has no enchantments and charges.
    // That is also how quest items leave a larger stack, as they cannot be stored.
    count = std::min(count, item->GetMaxStackCount());

    uint8 bag = NULL_BAG;
    uint8 slot = NULL_SLOT;
    if (!isAnywhere)
    {
        bag = request.Bag;
        slot = request.BagSlot;
        if (!IsCarriedBagPos(bag, slot) || !_owner->IsValidPos(bag, slot, true))
            return Refuse(NO_SUCH_SLOT);

        if (Item const* carried = _owner->GetItemByPos(bag, slot))
        {
            uint32 const maximum = item->GetMaxStackCount();
            if (!DigitalStorage::CanMerge(carried, item) || carried->GetCount() >= maximum)
                return Refuse(SLOT_IS_TAKEN);

            count = std::min(count, maximum - carried->GetCount());
        }
    }

    bool const isWhole = count == item->GetCount();
    Item* moved = isWhole ? item : _owner->GetDigitalStorage()->CopyPart(item, count);
    if (!moved)
        return Refuse(StoredItemText::Describe(EQUIP_ERR_SPLIT_FAILED));

    // a soulbound item is refused to everyone but its owner
    moved->SetOwnerGUID(_owner->GetGUID());

    ItemPosCountVec dest;
    if (InventoryResult const result = _owner->CanStoreItem(bag, slot, dest, item->GetEntry(), count, moved, false); result != EQUIP_ERR_OK)
    {
        if (isWhole)
            item->SetOwnerGUID(ObjectGuid::Empty);
        else
            delete moved;

        return Refuse(StoredItemText::Describe(result));
    }

    TakeOut(*source, count);

    // Joining a stack in the bags deletes the item.
    uint32 const entry = moved->GetEntry();
    _owner->MoveItemToInventory(dest, moved, true);
    _owner->GetDigitalStorage()->KeepWithdrawn(entry);
    return {};
}

AccountBank::Outcome AccountBank::Move(Packets::Request const& request)
{
    Slot* source = FindSource(request);
    if (!source || source->Object->GetCount() < request.Count)
        return Refuse(ITEM_IS_GONE);

    Slot* target = request.DestSlot != ANYWHERE ? GetSlot(request.DestTab, request.DestSlot) : nullptr;
    if (target == source)
        return {};

    Item* item = source->Object;
    uint32 const count = request.Count ? request.Count : item->GetCount();
    Plan const plan = MakePlan(request.DestTab, request.DestSlot, *source, count);
    if (!plan.Refusal.empty())
    {
        if (!target || !target->Object || count != item->GetCount())
            return Refuse(plan.Refusal);

        std::swap(*source, *target);
        MarkTabChanged(source);
        MarkTabChanged(target);
        OnItemChanged(source->Object->GetGUID().GetCounter());
        OnItemChanged(target->Object->GetGUID().GetCounter());
        return {};
    }

    ObjectGuid::LowType const boundTo = source->BoundTo;
    Item* moved = plan.Total == item->GetCount() ? item : _owner->GetDigitalStorage()->CopyPart(item, plan.Total);
    if (!moved)
        return Refuse(StoredItemText::Describe(EQUIP_ERR_SPLIT_FAILED));

    TakeOut(*source, plan.Total);
    Carry(plan, moved, boundTo);
    return {};
}

AccountBank::Outcome AccountBank::Sort()
{
    struct Stack
    {
        Slot Content;
        Slot const* From = nullptr;
        std::string Name;
    };

    std::vector<Stack> stacks;
    std::unordered_map<uint32 /*entry*/, std::vector<std::size_t>> stacksByEntry;
    for (Tab& tab : _tabs)
    {
        for (Slot& slot : tab)
        {
            if (!slot.Object)
                continue;

            uint32 const count = slot.Object->GetCount();
            uint32 left = count;
            std::vector<std::size_t>& same = stacksByEntry[slot.Object->GetEntry()];
            for (std::size_t index : same)
            {
                Slot const& into = stacks[index].Content;
                uint32 const moved = std::min(GetRoomInStack(into, slot.Object, slot.BoundTo), left);
                if (!moved)
                    continue;

                into.Object->SetCount(into.Object->GetCount() + moved);
                MarkChanged(into.Object);
                MarkTabChanged(stacks[index].From);
                left -= moved;
            }

            if (left != count)
                MarkTabChanged(&slot);
            if (!left)
            {
                Discard(Clear(slot));
                continue;
            }

            if (left != count)
            {
                slot.Object->SetCount(left);
                MarkChanged(slot.Object);
            }
            same.push_back(stacks.size());
            stacks.push_back({ .Content = { .Object = slot.Object, .BoundTo = slot.BoundTo }, .From = &slot, .Name = StoredItemText::GetDisplayName(slot.Object, _owner->GetSession()) });
        }
    }

    std::ranges::sort(stacks, [](Stack const& left, Stack const& right)
    {
        auto getKey = [](Stack const& stack)
        {
            ItemTemplate const* itemTemplate = stack.Content.Object->GetTemplate();
            return std::make_tuple(itemTemplate->GetClass(), itemTemplate->GetSubClass(), -int32(itemTemplate->GetQuality()), std::string_view(stack.Name),
                itemTemplate->GetId(), -int64(stack.Content.Object->GetCount()), stack.Content.Object->GetGUID().GetCounter());
        };
        return getKey(left) < getKey(right);
    });

    // There are never fewer slots than before: a blocked one had no item that is sorted here
    auto next = stacks.begin();
    for (uint16 tab = 0; tab < _tabs.size(); ++tab)
    {
        for (Slot& slot : _tabs[tab])
        {
            if (slot.IsBlocked)
                continue;

            Slot const content = next != stacks.end() ? next->Content : Slot();
            // Only what has another place is saved: a large bank that is nearly in order stays quick to sort
            if (content.Object && next->From != &slot)
                OnItemChanged(content.Object->GetGUID().GetCounter());
            if (slot.Object != content.Object)
                _changedTabs.insert(tab);

            slot = content;
            if (next != stacks.end())
                ++next;
        }
    }

    return {};
}

void AccountBank::SendTab(uint32 requestId, uint16 tabId, Outcome const& outcome)
{
    Packets::Tab packet;
    packet.RequestID = requestId;
    packet.TabId = tabId;
    packet.Status = outcome.Status;
    packet.Message = outcome.Message;

    if (IsActive())
    {
        packet.Tabs = GrowTabs();
        packet.Changed = _changedTabs;
        VisitItems([&packet](Item const*) { ++packet.Stacks; });

        // The tab can be gone by now, with the last item in it
        for (uint8 i = 0; i < SLOTS_PER_TAB && tabId < packet.Tabs; ++i)
        {
            Slot const& slot = _tabs[tabId][i];
            Item const* item = slot.Object;
            if (!item)
                continue;

            Packets::TabRow& row = packet.Rows.emplace_back();
            row.Slot = i;
            row.ItemLowGUID = item->GetGUID().GetCounter();
            row.Entry = item->GetEntry();
            row.Count = item->GetCount();
            row.Quality = uint8(item->GetTemplate()->GetQuality());
            row.Category = uint8(StoredItemText::GetCategory(item->GetTemplate()));
            row.Soulbound = item->IsSoulBound();
            row.CanTake = CanTake(slot);
            row.Durability = item->GetUInt32Value(ITEM_FIELD_DURABILITY);
            row.MaxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
            row.Link = StoredItemText::GetLink(item, _owner->GetLevel());
            row.Name = StoredItemText::GetDisplayName(item, _owner->GetSession());
            row.Icon = StoredItemText::GetIconName(item->GetTemplate());
            if (slot.BoundTo)
                sCharacterCache->GetCharacterNameByGuid(ObjectGuid::Create<HighGuid::Player>(slot.BoundTo), row.BoundTo);
        }
    }

    _owner->SendDirectMessage(packet.Write());
}

bool AccountBank::IsRequestTooSoon()
{
    uint32 const now = getMSTime();
    if (getMSTimeDiff(_requestWindowStart, now) >= 1 * IN_MILLISECONDS)
    {
        _requestWindowStart = now;
        _requestsInWindow = 0;
    }

    return ++_requestsInWindow > MAX_REQUESTS_PER_SECOND;
}

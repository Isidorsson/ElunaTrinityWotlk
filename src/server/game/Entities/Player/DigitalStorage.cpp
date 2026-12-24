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
#include "Bag.h"
#include "Chat.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "ItemPackets.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "LootItemStorage.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Spell.h"
#include "StringFormat.h"
#include "Timer.h"
#include "TradeData.h"
#include "Util.h"
#include "World.h"
#include "WorldSession.h"
#include <limits>
#include <span>
#include <tuple>

namespace Packets = WorldPackets::DigitalStorage;
using namespace StoredItemText;

namespace
{
    constexpr uint8 ANYWHERE = 255;
    constexpr uint32 HEARTHSTONE = 6948;
    constexpr uint32 REFILL_INTERVAL = 1 * IN_MILLISECONDS;
    constexpr uint32 KEEP_WITHDRAWN_TIME = 30 * IN_MILLISECONDS;
    constexpr uint32 MAX_REQUESTS_PER_SECOND = 20;
    constexpr uint32 MAX_MOVES_PER_STEP = 40;

    constexpr std::string_view INVENTORY_IS_FULL = "Your inventory is full.";
    constexpr std::string_view TOO_MUCH_MONEY = "You cannot carry that much money.";

    /// Stops overflow while the storage itself looks for a free slot.
    class MoveScope
    {
    public:
        explicit MoveScope(bool& isMoving) : _isMoving(isMoving), _previous(std::exchange(isMoving, true)) { }
        ~MoveScope() { _isMoving = _previous; }

        MoveScope(MoveScope const&) = delete;
        MoveScope& operator=(MoveScope const&) = delete;

    private:
        bool& _isMoving;
        bool _previous;
    };

    template<typename Visitor>
    void VisitBagItems(Player const* player, Visitor const& visit)
    {
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                visit(item);

        for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
            if (Bag const* bag = player->GetBagByPos(bagSlot))
                for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                    if (Item* item = bag->GetItemByPos(slot))
                        visit(item);
    }

    template<typename Visitor>
    void VisitKeys(Player const* player, Visitor const& visit)
    {
        for (uint8 slot = KEYRING_SLOT_START; slot < KEYRING_SLOT_END; ++slot)
            if (Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                visit(item);
    }

    bool IsQuiver(Item const* item)
    {
        return item->GetTemplate()->GetClass() == ITEM_CLASS_QUIVER;
    }

    bool IsDamaged(Item const* item)
    {
        return item->GetUInt32Value(ITEM_FIELD_DURABILITY) < item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
    }

    ItemEffect const* GetUseEffect(ItemTemplate const* itemTemplate)
    {
        auto itr = std::ranges::find_if(itemTemplate->Effects, [](ItemEffect const& effect) { return effect.SpellID > 0 && effect.TriggerType == ITEM_SPELLTRIGGER_ON_USE; });
        return itr != itemTemplate->Effects.end() ? &*itr : nullptr;
    }

    bool HasObtainSpell(ItemTemplate const* itemTemplate)
    {
        return std::ranges::any_of(itemTemplate->Effects, [](ItemEffect const& effect) { return effect.SpellID > 0 && effect.TriggerType == ITEM_SPELLTRIGGER_ON_NO_DELAY_USE; });
    }

    /// Anything a right click in the bags does something with, except wearing it.
    bool IsUsable(ItemTemplate const* itemTemplate)
    {
        return GetUseEffect(itemTemplate) || itemTemplate->GetStartQuest() || itemTemplate->HasFlag(ITEM_FLAG_HAS_LOOT);
    }

    bool HasTemporaryEnchantment(Item const* item)
    {
        if (item->GetEnchantmentId(TEMP_ENCHANTMENT_SLOT))
            return true;

        for (uint8 slot = 0; slot < MAX_ENCHANTMENT_SLOT; ++slot)
            if (item->GetEnchantmentDuration(EnchantmentSlot(slot)))
                return true;

        return false;
    }

    std::string FormatMoney(uint64 copper)
    {
        std::string text;
        for (auto const& [amount, letter] : { std::make_pair(copper / GOLD, 'g'), std::make_pair(copper % GOLD / SILVER, 's'), std::make_pair(copper % SILVER, 'c') })
            if (amount)
                text += Trinity::StringFormat("{}{}{}", text.empty() ? "" : " ", amount, letter);

        return text;
    }
}

namespace StoredItemText
{
Packets::Category GetCategory(ItemTemplate const* itemTemplate)
{
    switch (itemTemplate->GetClass())
    {
        case ITEM_CLASS_WEAPON:
        case ITEM_CLASS_ARMOR:
            return Packets::Category::Equipment;
        case ITEM_CLASS_CONSUMABLE:
            return Packets::Category::Consumable;
        case ITEM_CLASS_TRADE_GOODS:
        case ITEM_CLASS_REAGENT:
        case ITEM_CLASS_GEM:
            return Packets::Category::Material;
        default:
            return Packets::Category::Other;
    }
}

    std::string GetDisplayName(Item const* item, WorldSession const* session)
    {
        std::string name = item->GetTemplate()->GetName(session->GetSessionDbLocaleIndex());

        std::array<char const*, 16> const* suffix = nullptr;
        int32 const randomId = item->GetItemRandomPropertyId();
        if (randomId < 0)
        {
            if (ItemRandomSuffixEntry const* entry = sItemRandomSuffixStore.LookupEntry(-randomId))
                suffix = &entry->Name;
        }
        else if (randomId > 0)
        {
            if (ItemRandomPropertiesEntry const* entry = sItemRandomPropertiesStore.LookupEntry(randomId))
                suffix = &entry->Name;
        }

        if (suffix)
        {
            name += ' ';
            name += (*suffix)[session->GetSessionDbcLocale()];
        }

        return name;
    }

    std::string GetLink(Item const* item, uint8 level)
    {
        int32 const randomId = item->GetItemRandomPropertyId();
        return Trinity::StringFormat("item:{}:{}:{}:{}:{}:0:{}:{}:{}", item->GetEntry(),
            item->GetEnchantmentId(PERM_ENCHANTMENT_SLOT),
            item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT), item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_2), item->GetEnchantmentId(SOCK_ENCHANTMENT_SLOT_3),
            randomId, randomId < 0 ? item->GetItemSuffixFactor() : 0, level);
    }

    std::string GetIconName(ItemTemplate const* itemTemplate)
    {
        ItemDisplayInfoEntry const* display = sItemDisplayInfoStore.LookupEntry(itemTemplate->GetDisplayId());
        if (!display)
            return "";

        // a few names have the file extension
        std::string const icon = display->InventoryIcon;
        return icon.substr(0, icon.find('.'));
    }

    std::string_view Describe(InventoryResult result)
    {
        switch (result)
        {
            case EQUIP_ERR_INV_FULL:
            case EQUIP_ERR_BAG_FULL:
                return INVENTORY_IS_FULL;
            case EQUIP_ERR_ITEM_MAX_COUNT:
            case EQUIP_ERR_ITEM_MAX_LIMIT_CATEGORY_COUNT_EXCEEDED_IS:
                return "You cannot carry more of those.";
            case EQUIP_ERR_WRONG_SLOT:
            case EQUIP_ERR_WRONG_BAG_TYPE:
            case EQUIP_ERR_CANT_STACK:
                return "It does not fit there.";
            case EQUIP_ERR_CANT_EQUIP_LEVEL_I:
                return "Your level is too low for that item.";
            case EQUIP_ERR_CANT_EQUIP_SKILL:
            case EQUIP_ERR_PROFICIENCY_NEEDED:
            case EQUIP_ERR_2HSKILLNOTFOUND:
                return "You do not have the skill for that item.";
            case EQUIP_ERR_CANT_EQUIP_REPUTATION:
                return "You do not have the reputation for that item.";
            case EQUIP_ERR_CANT_EQUIP_EVER:
            case EQUIP_ERR_CANT_EQUIP_EVER_2:
                return "You can never use that item.";
            case EQUIP_ERR_NO_SLOT_AVAILABLE:
            case EQUIP_ERR_NOT_EQUIPPABLE:
                return "That item cannot be equipped.";
            case EQUIP_ERR_NOT_IN_COMBAT:
                return "You cannot do that in combat.";
            case EQUIP_ERR_CLIENT_LOCKED_OUT:
            case EQUIP_ERR_GENERIC_STUNNED:
            case EQUIP_ERR_NOT_DURING_ARENA_MATCH:
                return "You cannot do that right now.";
            default:
                return "You cannot do that with this item.";
        }
    }
}

DigitalStorage::DigitalStorage(Player* owner) : _owner(owner), _capacity(0), _craftSource(Packets::CraftSource::Bags), _isLoaded(false), _areSettingsChanged(false), _isMoving(false), _keptItems(std::make_shared<std::vector<Item const*>>()), _areWornBagsExplained(false),
    _isAnnounced(false), _isChangePending(false), _isArrangementPending(false), _areCountsPending(false), _areFavoritesPending(false), _isCraftSourcePending(false), _lastRefillTime(0), _requestWindowStart(0), _requestsInWindow(0)
{
}

DigitalStorage::~DigitalStorage()
{
    for (auto const& [guid, item] : _stacks)
        delete item;

    for (Item* item : _garbage)
        delete item;
}

void DigitalStorage::LoadArrangementFromDB(PreparedQueryResult groups, PreparedQueryResult members, PreparedQueryResult slots, PreparedQueryResult oldPlaces)
{
    _arrangement.LoadFromDB(std::move(groups), std::move(members), std::move(slots), std::move(oldPlaces));
    _arrangement.SetWorn(GetWornItems());
}

void DigitalStorage::LoadFromDB(PreparedQueryResult settings, PreparedQueryResult items, PreparedQueryResult favorites)
{
    _isLoaded = true;
    _capacity = sWorld->getIntConfig(CONFIG_DIGITAL_STORAGE_INITIAL_SLOTS);
    if (settings)
    {
        //        0         1
        // SELECT capacity, craft_source FROM character_digital_storage
        Field* fields = settings->Fetch();
        _capacity = std::max(_capacity, fields[0].GetUInt32());
        if (uint8 const source = fields[1].GetUInt8(); source < AsUnderlyingType(Packets::CraftSource::Max))
            _craftSource = Packets::CraftSource(source);
    }

    if (favorites)
        do
            _favorites.insert((*favorites)[0].GetUInt32());
        while (favorites->NextRow());

    if (!items)
        return;

    // Whatever cannot be used is left alone in the database, so that nothing is lost and it can be looked at
    std::map<std::string, std::vector<uint32>> entriesByTag;
    do
    {
        //       0-12           13    14   15
        // SELECT item columns, item, tag, other place FROM character_digital_storage_item
        Field* fields = items->Fetch();
        ObjectGuid::LowType const guid = fields[13].GetUInt32();
        if (fields[0].IsNull())
        {
            TC_LOG_ERROR("entities.player.loading", "DigitalStorage::LoadFromDB: Player {} has stored item {} that does not exist in `item_instance`, skipped.", _owner->GetGUID(), guid);
            continue;
        }

        if (!fields[15].IsNull() || _stacks.contains(guid))
        {
            TC_LOG_ERROR("entities.player.loading", "DigitalStorage::LoadFromDB: Player {} has stored item {} that is also in a bag, a mail, an auction or a guild bank, skipped.", _owner->GetGUID(), guid);
            continue;
        }

        uint32 const entry = fields[1].GetUInt32();
        ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(entry);
        Item* item = itemTemplate ? NewItemOrBag(itemTemplate) : nullptr;
        if (!item || !item->LoadFromDB(guid, _owner->GetGUID(), fields, entry))
        {
            TC_LOG_ERROR("entities.player.loading", "DigitalStorage::LoadFromDB: Player {} has stored item {} (entry {}) that could not be loaded, skipped.", _owner->GetGUID(), guid, entry);
            delete item;
            continue;
        }

        item->FSetState(ITEM_UNCHANGED);
        AddStack(item);
        _changedStacks.erase(guid);
        if (std::string const tag = InventoryArrangement::CleanName(fields[14].GetString()); !tag.empty())
            entriesByTag[tag].push_back(entry);
    } while (items->NextRow());

    if (!entriesByTag.empty())
        TurnTagsIntoGroups(entriesByTag);
}

void DigitalStorage::TurnTagsIntoGroups(std::map<std::string, std::vector<uint32>> const& entriesByTag)
{
    for (auto const& [tag, entries] : entriesByTag)
    {
        auto const itr = std::ranges::find(_arrangement.GetGroups(), tag, &InventoryArrangement::Group::Name);
        uint8 const group = itr != _arrangement.GetGroups().end() ? itr->Id : _arrangement.AddGroup(tag);
        if (group == InventoryArrangement::NO_GROUP)
            break;

        for (uint32 entry : entries)
            if (_arrangement.GetGroupOf(entry) == InventoryArrangement::NO_GROUP)
                _arrangement.SetGroupOf(entry, group);
    }

    // Together, else a group that the player deletes would come back with the next login
    ObjectGuid::LowType const playerGuid = _owner->GetGUID().GetCounter();
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_UPD_DIGITAL_STORAGE_CLEAR_TAGS);
    stmt->setUInt32(0, playerGuid);
    trans->Append(stmt);
    _arrangement.SaveToDB(trans, playerGuid);
    CharacterDatabase.CommitTransaction(trans);
}

bool DigitalStorage::Rescue(Item* item)
{
    if (!IsActive() || !GetStoreRefusal(item).empty() || !HasRoomFor(item))
        return false;

    Keep(item);
    return true;
}

void DigitalStorage::SaveToDB(CharacterDatabaseTransaction trans)
{
    // Scripts can still change an item that was moved here, which puts it into the queue that deletes items without a slot
    for (Item* item : _owner->GetItemUpdateQueue())
    {
        if (!item || !Contains(item))
            continue;

        RemoveItemFromUpdateQueueOf(item, _owner);
        MarkChanged(item);
    }
    for (Item* item : _garbage)
        RemoveItemFromUpdateQueueOf(item, _owner);

    CharacterDatabasePreparedStatement* stmt;
    ObjectGuid::LowType const playerGuid = _owner->GetGUID().GetCounter();

    if (_areSettingsChanged)
    {
        stmt = CharacterDatabase.GetPreparedStatement(CHAR_REP_DIGITAL_STORAGE);
        stmt->setUInt32(0, playerGuid);
        stmt->setUInt32(1, _capacity);
        stmt->setUInt8(2, AsUnderlyingType(_craftSource));
        trans->Append(stmt);
        _areSettingsChanged = false;
    }

    for (ObjectGuid::LowType guid : _removedStacks)
    {
        stmt = CharacterDatabase.GetPreparedStatement(CHAR_DEL_DIGITAL_STORAGE_ITEM);
        stmt->setUInt32(0, guid);
        trans->Append(stmt);
    }
    _removedStacks.clear();

    for (ObjectGuid::LowType guid : _discardedItems)
    {
        Item::DeleteFromInventoryDB(trans, guid);
        Item::DeleteFromDB(trans, guid);
    }
    _discardedItems.clear();

    for (ObjectGuid::LowType guid : _changedStacks)
    {
        Item::DeleteFromInventoryDB(trans, guid);

        stmt = CharacterDatabase.GetPreparedStatement(CHAR_REP_DIGITAL_STORAGE_ITEM);
        stmt->setUInt32(0, guid);
        stmt->setUInt32(1, playerGuid);
        trans->Append(stmt);

        _stacks.at(guid)->SaveToDB(trans);
    }
    _changedStacks.clear();

    for (uint32 entry : _changedFavorites)
    {
        stmt = CharacterDatabase.GetPreparedStatement(_favorites.contains(entry) ? CHAR_REP_DIGITAL_STORAGE_FAVORITE : CHAR_DEL_DIGITAL_STORAGE_FAVORITE);
        stmt->setUInt32(0, playerGuid);
        stmt->setUInt32(1, entry);
        trans->Append(stmt);
    }
    _changedFavorites.clear();

    _arrangement.SaveToDB(trans, playerGuid);
}

void DigitalStorage::DeleteFromDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid)
{
    CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_DEL_DIGITAL_STORAGE);
    stmt->setUInt32(0, playerGuid);
    trans->Append(stmt);

    stmt = CharacterDatabase.GetPreparedStatement(CHAR_DEL_DIGITAL_STORAGE_ITEMS);
    stmt->setUInt32(0, playerGuid);
    trans->Append(stmt);

    stmt = CharacterDatabase.GetPreparedStatement(CHAR_DEL_DIGITAL_STORAGE_FAVORITES);
    stmt->setUInt32(0, playerGuid);
    trans->Append(stmt);

    InventoryArrangement::DeleteFromDB(trans, playerGuid);
}

DigitalStorage::Outcome DigitalStorage::Refuse(std::string_view message)
{
    return { .Status = Packets::Status::Refused, .Message = std::string(message) };
}

bool DigitalStorage::IsActive() const
{
    return _isLoaded && sWorld->getBoolConfig(CONFIG_DIGITAL_STORAGE_ENABLE);
}

bool DigitalStorage::IsOwnerBusy(bool allowTrade /*= false*/) const
{
    return !_owner->IsAlive() || (!allowTrade && _owner->GetTradeData()) || _owner->IsBeingTeleported() || _owner->IsNonMeleeSpellCast(false, false, true);
}

bool DigitalStorage::IsUnlimited()
{
    return !sWorld->getIntConfig(CONFIG_DIGITAL_STORAGE_INITIAL_SLOTS);
}

uint32 DigitalStorage::GetFreeStacks() const
{
    if (IsUnlimited())
        return std::numeric_limits<uint32>::max();

    return _stacks.size() < _capacity ? _capacity - uint32(_stacks.size()) : 0;
}

uint32 DigitalStorage::GetNextUpgradeSlots() const
{
    if (IsUnlimited())
        return 0;

    uint32 const maximum = sWorld->getIntConfig(CONFIG_DIGITAL_STORAGE_MAXIMUM_SLOTS);
    return _capacity < maximum ? std::min(sWorld->getIntConfig(CONFIG_DIGITAL_STORAGE_UPGRADE_SLOTS), maximum - _capacity) : 0;
}

uint32 DigitalStorage::GetItemCount(uint32 entry, Item const* skipItem /*= nullptr*/) const
{
    if (!IsActive())
        return 0;

    uint32 count = 0;
    if (auto itr = _stacksByEntry.find(entry); itr != _stacksByEntry.end())
        for (ObjectGuid::LowType guid : itr->second)
            if (Item const* item = _stacks.at(guid); item != skipItem)
                count += item->GetCount();

    // the same rule as in Player::GetItemCount: gems in sockets count when a gem is checked
    if (skipItem && skipItem->GetTemplate()->GetGemProperties())
        for (auto const& [guid, item] : _stacks)
            if (item != skipItem && item->GetTemplate()->GetSocketColor(0))
                count += item->GetGemCountWithID(entry) * item->GetCount();

    return count;
}

uint32 DigitalStorage::GetItemCountWithLimitCategory(uint32 limitCategory, Item const* skipItem) const
{
    if (!IsActive())
        return 0;

    uint32 count = 0;
    for (auto const& [guid, item] : _stacks)
        if (item != skipItem && item->GetTemplate()->GetItemLimitCategory() == limitCategory)
            count += item->GetCount();

    return count;
}

bool DigitalStorage::HasTotemCategory(uint32 totemCategory) const
{
    if (!IsActive())
        return false;

    return std::ranges::any_of(_stacks, [&](StackMap::value_type const& pair)
    {
        Item* item = pair.second;
        uint32 const itemCategory = item->GetTemplate()->GetTotemCategory();
        return itemCategory && IsTotemCategoryCompatibleWith(itemCategory, totemCategory) && _owner->CanUseItem(item) == EQUIP_ERR_OK;
    });
}

bool DigitalStorage::HasDamagedItems() const
{
    return IsActive() && std::ranges::any_of(_stacks, [](StackMap::value_type const& pair) { return IsDamaged(pair.second); });
}

void DigitalStorage::RepairAll()
{
    if (!IsActive())
        return;

    for (auto const& [guid, item] : _stacks)
    {
        if (!IsDamaged(item))
            continue;

        item->SetDurability(item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY));
        MarkChanged(item);
    }
}

uint32 DigitalStorage::DestroyItemCount(uint32 entry, uint32 count)
{
    if (!IsActive())
        return 0;

    uint32 destroyed = 0;
    while (destroyed < count)
    {
        auto itr = _stacksByEntry.find(entry);
        if (itr == _stacksByEntry.end())
            break;

        auto stack = _stacks.find(itr->second.back());
        uint32 const part = std::min(count - destroyed, stack->second->GetCount());
        DestroyPart(stack, part);
        destroyed += part;
    }

    return destroyed;
}

bool DigitalStorage::MakeRoom(ItemTemplate const* incoming, uint32 count, Item const* incomingItem, bool acceptLess)
{
    // Without a request in this session the client may not know the storage, then the items would just be gone for the player
    if (!IsActive() || !_browse || _isMoving || !_owner->IsInWorld())
        return false;

    std::vector<Item*> candidates;
    VisitBagItems(_owner, [&](Item* item)
    {
        if (item == incomingItem || WasJustWithdrawn(item->GetEntry()) || !CanLeaveBagsUnasked(item, true))
            return;

        // a free slot in a herb bag does not help a sword
        if (Bag const* bag = item->GetContainer(); bag && (bag == incomingItem || !ItemCanGoIntoBag(incoming, bag->GetTemplate())))
            return;

        candidates.push_back(item);
    });

    // Materials are missed the least and what can be used at once the most, grey things before blue ones.
    // What the player took out comes last: it can be attached to a letter or lie in the auction slot, only the client knows.
    auto getRank = [this](Item const* item)
    {
        Packets::Category const category = StoredItemText::GetCategory(item->GetTemplate());
        uint8 const group = IsUsable(item->GetTemplate()) ? 3 : category == Packets::Category::Material ? 0 : category == Packets::Category::Equipment ? 2 : 1;
        return std::make_tuple(_takenOut.contains(item->GetEntry()), group, item->GetTemplate()->GetQuality());
    };
    std::ranges::stable_sort(candidates, std::ranges::less(), getRank);

    uint32 const stackSize = incoming->GetMaxStackSize();
    uint32 const neededSlots = (count - 1) / stackSize + 1;
    uint32 freeStacks = GetFreeStacks();
    std::vector<Item*> chosen;
    for (Item* item : candidates)
    {
        if (chosen.size() >= neededSlots)
            break;

        if (GetRoomInStacks(item) < item->GetCount())
        {
            if (!freeStacks)
                continue;
            --freeStacks;
        }

        chosen.push_back(item);
    }

    if (chosen.empty() || (chosen.size() < neededSlots && !acceptLess))
        return false;

    bool hasMoved = false;
    for (Item* item : chosen)
        hasMoved |= StoreFromBags(item);

    return hasMoved;
}

bool DigitalStorage::Contains(Item const* item) const
{
    auto itr = _stacks.find(item->GetGUID().GetCounter());
    return itr != _stacks.end() && itr->second == item;
}

void DigitalStorage::MarkChanged(Item* item)
{
    if (item->GetState() != ITEM_NEW)
        item->FSetState(ITEM_CHANGED);

    _changedStacks.insert(item->GetGUID().GetCounter());
    OnContentChanged();
}

void DigitalStorage::Update()
{
    for (Item* item : _garbage)
    {
        RemoveItemFromUpdateQueueOf(item, _owner);
        delete item;
    }
    _garbage.clear();

    bool const isActive = IsActive();
    if (_isAnnounced != isActive)
    {
        Packets::Hello hello;
        hello.Enabled = isActive;
        _owner->SendDirectMessage(hello.Write());

        _isAnnounced = isActive;
        _isArrangementPending = isActive;
        _areCountsPending = isActive;
        _areFavoritesPending = isActive;
        _isCraftSourcePending = isActive;
        _sentCounts.reset();
    }

    if (!isActive)
        return;

    uint32 const now = getMSTime();
    if (getMSTimeDiff(_lastRefillTime, now) >= REFILL_INTERVAL)
    {
        _lastRefillTime = now;
        RefillBags();
        Tidy();
    }

    if (_isArrangementPending)
        SendArrangement();

    if (_areFavoritesPending)
    {
        Packets::Favorites favorites(_favorites);
        _owner->SendDirectMessage(favorites.Write());
        _areFavoritesPending = false;
    }

    if (_isCraftSourcePending)
    {
        _owner->SendDirectMessage(Packets::Crafting(_craftSource).Write());
        _isCraftSourcePending = false;
    }

    if (_areCountsPending)
        SendCounts();

    // Only a window that is open needs a new page, and only the client knows whether it is
    if (_isChangePending && _browse)
        _owner->SendDirectMessage(Packets::Changed().Write());
    _isChangePending = false;
}

void DigitalStorage::OnItemReceived(uint32 entry)
{
    if (entry == INVENTORY_BAG)
        return;

    _received.Add(entry);
    _isChangePending = true;
}

void DigitalStorage::OnClientEnteredWorld()
{
    _isAnnounced = false;
}

void DigitalStorage::OnLogout()
{
    // Without a request in this session it is not known where the player wants new items
    if (IsActive() && _browse && _arrangement.HasSlots())
        UpdateSlots();
}

std::string_view DigitalStorage::GetStoreRefusal(Item const* item, bool isForBank /*= false*/) const
{
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (itemTemplate->GetId() == INVENTORY_BAG)
        return "That bag is your inventory.";
    if (!isForBank && (itemTemplate->GetClass() == ITEM_CLASS_QUEST || itemTemplate->GetBonding() == BIND_QUEST_ITEM || itemTemplate->GetBonding() == BIND_QUEST_ITEM1))
        return "Quest items cannot be stored.";
    if (itemTemplate->GetClass() == ITEM_CLASS_KEY || (itemTemplate->GetBagFamily() & BAG_FAMILY_MASK_KEYS))
        return "Keys cannot be stored.";
    if (itemTemplate->IsCurrencyToken())
        return "Currencies cannot be stored.";
    if (item->IsNotEmptyBag())
        return "Empty the bag first.";
    if (item->IsWrapped())
        return "Wrapped items cannot be stored.";
    if (itemTemplate->HasFlag(ITEM_FLAG_CONJURED))
        return "Conjured items cannot be stored.";
    if (itemTemplate->GetDuration() || item->GetUInt32Value(ITEM_FIELD_DURATION))
        return "Items with a time limit cannot be stored.";
    if (HasTemporaryEnchantment(item))
        return "Items with a temporary enchantment cannot be stored.";
    if (item->IsRefundable())
        return "Items you can still return cannot be stored.";
    if (item->IsBOPTradeable())
        return "Items you can still trade with your group cannot be stored.";
    // the item itself only knows it while the trade is carried out, not while the window is open
    TradeData const* trade = _owner->GetTradeData();
    if (item->IsInTrade() || (trade && (trade->HasItem(item->GetGUID()) || trade->GetSpellCastItem() == item)))
        return "That item is being traded.";
    if (item->m_lootGenerated || _owner->GetLootGUID() == item->GetGUID() || sLootItemStorage->HasStoredLoot(item->GetGUID().GetCounter()))
        return "Take everything out of it first.";
    if (itemTemplate->GetArea() || itemTemplate->GetMap())
        return "That item cannot leave this place.";
    if (HasObtainSpell(itemTemplate))
        return "That item only works while you carry it.";

    return "";
}

bool DigitalStorage::IsOnActionBar(uint32 entry) const
{
    return std::ranges::any_of(_owner->GetActionButtons(), [entry](ActionButtonList::value_type const& pair)
    {
        ActionButton const& button = pair.second;
        return button.uState != ACTIONBUTTON_DELETED && button.GetType() == ACTION_BUTTON_ITEM && button.GetAction() == entry;
    });
}

std::unordered_set<uint32> DigitalStorage::GetActionBarEntries() const
{
    std::unordered_set<uint32> entries;
    for (auto const& [index, button] : _owner->GetActionButtons())
        if (button.uState != ACTIONBUTTON_DELETED && button.GetType() == ACTION_BUTTON_ITEM)
            entries.insert(button.GetAction());

    return entries;
}

bool DigitalStorage::IsUsedBySpell(Item const* item) const
{
    for (uint32 i = 0; i < CURRENT_MAX_SPELL; ++i)
        if (Spell const* spell = _owner->GetCurrentSpell(i))
            if (spell->m_CastItem == item || spell->m_targets.GetItemTarget() == item)
                return true;

    return false;
}

void DigitalStorage::KeepWithdrawn(uint32 entry)
{
    _withdrawTimes[entry] = getMSTime();
    _takenOut.insert(entry);
}

bool DigitalStorage::WasJustWithdrawn(uint32 entry) const
{
    auto itr = _withdrawTimes.find(entry);
    return itr != _withdrawTimes.end() && getMSTimeDiff(itr->second, getMSTime()) < KEEP_WITHDRAWN_TIME;
}

bool DigitalStorage::CanLeaveBagsUnasked(Item const* item, bool allowUsable) const
{
    uint32 const entry = item->GetEntry();
    if (std::ranges::find(*_keptItems, item) != _keptItems->end() || entry == HEARTHSTONE || (!allowUsable && IsUsable(item->GetTemplate())))
        return false;

    return entry != _owner->GetUInt32Value(PLAYER_AMMO_ID)
        && GetStoreRefusal(item).empty()
        && !IsOnActionBar(entry)
        && !IsUsedBySpell(item)
        && !_owner->IsInEquipmentSet(item->GetGUID());
}

bool DigitalStorage::CanMerge(Item const* into, Item const* from)
{
    if (!InventoryArrangement::IsMergeable(into->GetTemplate()))
        return false;

    if (into->GetEntry() != from->GetEntry() || into->GetText() != from->GetText())
        return false;

    for (uint16 field = ITEM_FIELD_CREATOR; field < ITEM_FIELD_CREATE_PLAYED_TIME; ++field)
        if (field != ITEM_FIELD_STACK_COUNT && into->GetUInt32Value(field) != from->GetUInt32Value(field))
            return false;

    return true;
}

Item* DigitalStorage::FindCarried(ObjectGuid::LowType guid) const
{
    Item* found = nullptr;
    auto check = [&](Item* item)
    {
        if (item->GetGUID().GetCounter() == guid && item->GetEntry() != INVENTORY_BAG)
            found = item;
    };
    VisitBagItems(_owner, check);
    VisitKeys(_owner, check);
    return found;
}

Item* DigitalStorage::FindStored(ObjectGuid::LowType guid) const
{
    if (!IsActive())
        return nullptr;

    auto itr = _stacks.find(guid);
    return itr != _stacks.end() ? itr->second : nullptr;
}

Item* DigitalStorage::FindListed(ObjectGuid::LowType guid) const
{
    Item* item = FindStored(guid);
    return item ? item : FindCarried(guid);
}

void DigitalStorage::VisitCarried(std::function<void(Item const*)> const& visit) const
{
    auto visitItem = [&](Item const* item)
    {
        if (item->GetEntry() != INVENTORY_BAG)
            visit(item);
    };
    VisitBagItems(_owner, visitItem);
    VisitKeys(_owner, visitItem);
}

void DigitalStorage::VisitListed(std::function<void(Item const*)> const& visit) const
{
    // One list for the player, who does not see where an item is
    VisitCarried(visit);
    VisitItems(visit);
}

uint32 DigitalStorage::GetRoomInStacks(Item const* item) const
{
    auto itr = _stacksByEntry.find(item->GetEntry());
    if (itr == _stacksByEntry.end())
        return 0;

    uint32 room = 0;
    for (ObjectGuid::LowType guid : itr->second)
        if (Item const* stack = _stacks.at(guid); stack->GetCount() < MAX_STACK_COUNT && CanMerge(stack, item))
            room += MAX_STACK_COUNT - stack->GetCount();

    return room;
}

bool DigitalStorage::HasRoomFor(Item const* item) const
{
    return GetFreeStacks() || GetRoomInStacks(item) >= item->GetCount();
}

void DigitalStorage::AddStack(Item* item)
{
    ObjectGuid::LowType const guid = item->GetGUID().GetCounter();
    item->SetContainedIn(ObjectGuid::Empty);
    item->SetContainer(nullptr);
    item->SetSlot(NULL_SLOT);

    _stacks[guid] = item;
    _stacksByEntry[item->GetEntry()].push_back(guid);
    _changedStacks.insert(guid);
    _removedStacks.erase(guid);
    _movedStacks.insert(guid);
}

Item* DigitalStorage::RemoveStack(StackMap::iterator itr)
{
    ObjectGuid::LowType const guid = itr->first;
    Item* item = itr->second;

    auto byEntry = _stacksByEntry.find(item->GetEntry());
    std::erase(byEntry->second, guid);
    if (byEntry->second.empty())
        _stacksByEntry.erase(byEntry);

    _stacks.erase(itr);
    _changedStacks.erase(guid);
    _removedStacks.insert(guid);
    _movedStacks.insert(guid);
    return item;
}

void DigitalStorage::DiscardItem(Item* item)
{
    _discardedItems.insert(item->GetGUID().GetCounter());
    _garbage.push_back(item);
}

uint32 DigitalStorage::FillUp(Item* target, Item const* item, uint32 count)
{
    uint32 const targetCount = target->GetCount();
    if (targetCount >= MAX_STACK_COUNT || !CanMerge(target, item))
        return count;

    uint32 const moved = std::min(MAX_STACK_COUNT - targetCount, count);
    target->SetCount(targetCount + moved);
    MarkChanged(target);
    return count - moved;
}

uint32 DigitalStorage::MergeIntoStacks(Item const* item)
{
    uint32 left = item->GetCount();
    auto itr = _stacksByEntry.find(item->GetEntry());
    if (itr == _stacksByEntry.end())
        return left;

    for (ObjectGuid::LowType guid : itr->second)
        if (!(left = FillUp(_stacks.at(guid), item, left)))
            break;

    return left;
}

void DigitalStorage::Keep(Item* item)
{
    RemoveItemFromUpdateQueueOf(item, _owner);

    if (uint32 const left = MergeIntoStacks(item))
    {
        if (left != item->GetCount() || item->GetOwnerGUID() != _owner->GetGUID())
        {
            item->SetOwnerGUID(_owner->GetGUID());
            item->SetCount(left);
            if (item->GetState() != ITEM_NEW)
                item->FSetState(ITEM_CHANGED);
        }
        AddStack(item);
    }
    else
        DiscardItem(item);

    OnContentChanged();
}

bool DigitalStorage::StoreFromBags(Item* item)
{
    if (!HasRoomFor(item))
        return false;

    // No quest checks: the item still counts as carried
    LiftItem(item);
    Keep(item);
    return true;
}

std::string_view DigitalStorage::GetMoveInRefusal(Item* item) const
{
    if (!IsActive())
        return "That does not fit in your inventory.";

    if (std::string_view const refusal = GetStoreRefusal(item); !refusal.empty())
        return refusal;

    if (!HasRoomFor(item))
        return Describe(EQUIP_ERR_INV_FULL);

    InventoryResult const result = _owner->CanTakeMoreSimilarItems(item);
    return result == EQUIP_ERR_OK ? "" : Describe(result);
}

void DigitalStorage::MoveIn(Item* item)
{
    uint32 const entry = item->GetEntry();
    uint32 const count = item->GetCount();
    if (item->IsInWorld())
    {
        item->RemoveFromWorld();
        item->DestroyForPlayer(_owner);
    }
    Keep(item);

    _owner->ItemAddedQuestCheck(entry, count);
}

Item* DigitalStorage::MoveOut(Item* item, uint32 count /*= 0*/)
{
    auto itr = _stacks.find(item->GetGUID().GetCounter());
    if (itr == _stacks.end())
        return nullptr;

    Item* moved = Detach(itr, count ? count : item->GetCount());
    if (moved)
        _owner->ItemRemovedQuestCheck(moved->GetEntry(), moved->GetCount());
    return moved;
}

std::vector<Item*> DigitalStorage::GetMaterialsForBank() const
{
    std::unordered_set<uint32> const questEntries = InventoryList::GetQuestEntries(_owner);
    std::unordered_set<uint32> const actionBarEntries = GetActionBarEntries();
    uint32 const ammo = _owner->GetUInt32Value(PLAYER_AMMO_ID);

    std::vector<Item*> items;
    auto add = [&](Item* item)
    {
        ItemTemplate const* itemTemplate = item->GetTemplate();
        uint32 const entry = item->GetEntry();
        // Class spells need their reagents, and only those that are carried
        if (StoredItemText::GetCategory(itemTemplate) != Packets::Category::Material || itemTemplate->GetClass() == ITEM_CLASS_REAGENT)
            return;

        if (entry != ammo && !questEntries.contains(entry) && !actionBarEntries.contains(entry) && !IsUsedBySpell(item)
            && !_owner->IsInEquipmentSet(item->GetGUID()) && GetStoreRefusal(item, true).empty())
            items.push_back(item);
    };
    VisitBagItems(_owner, add);
    if (IsActive())
        VisitItems(add);
    return items;
}

Item* DigitalStorage::CopyPart(Item const* source, uint32 count) const
{
    Item* item = NewItemOrBag(source->GetTemplate());
    if (!item->Create(sObjectMgr->GetGenerator<HighGuid::Item>().Generate(), source->GetEntry(), _owner))
    {
        delete item;
        return nullptr;
    }

    for (uint16 field = ITEM_FIELD_CREATOR; field < ITEM_END; ++field)
        item->SetUInt32Value(field, source->GetUInt32Value(field));

    item->SetText(source->GetText());
    item->SetCount(count);
    return item;
}

InventoryResult DigitalStorage::TakeOut(StackMap::iterator itr, uint32 count, uint8 bag, uint8 slot, Item*& taken)
{
    MoveScope scope(_isMoving);
    Item* item = itr->second;
    uint32 const entry = item->GetEntry();
    uint32 const stored = item->GetCount();
    uint32 const stackSize = std::min(item->GetMaxStackCount(), stored);
    count = count ? std::min(count, stackSize) : stackSize;

    // The stored amount goes down first, it counts for the limits of unique items
    bool const isWhole = count == stored;
    if (isWhole)
        RemoveStack(itr);
    else
        item->SetCount(stored - count);

    ItemPosCountVec dest;
    InventoryResult result = _owner->CanStoreItem(bag, slot, dest, entry, count, isWhole ? item : nullptr, false);
    Item* moved = nullptr;
    if (result == EQUIP_ERR_OK)
    {
        moved = isWhole ? item : CopyPart(item, count);
        if (!moved)
            result = EQUIP_ERR_SPLIT_FAILED;
    }

    if (result != EQUIP_ERR_OK)
    {
        if (isWhole)
            AddStack(item);
        else
            item->SetCount(stored);
        return result;
    }

    if (!isWhole)
        MarkChanged(item);

    taken = _owner->StoreItem(dest, moved, true);
    _withdrawTimes[entry] = getMSTime();
    OnContentChanged();
    return EQUIP_ERR_OK;
}

DigitalStorage::Outcome DigitalStorage::TakeToFreeSlot(StackMap::iterator itr, uint32 count, Item*& taken)
{
    ItemTemplate const* itemTemplate = itr->second->GetTemplate();
    auto findFreeSlot = [&]() -> Optional<std::pair<uint8, uint8>>
    {
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            if (!_owner->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
                return std::make_pair(uint8(INVENTORY_SLOT_BAG_0), slot);

        for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
            if (Bag const* bag = _owner->GetBagByPos(bagSlot))
                if (ItemCanGoIntoBag(itemTemplate, bag->GetTemplate()))
                    for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                        if (!bag->GetItemByPos(slot))
                            return std::make_pair(bagSlot, uint8(slot));

        return {};
    };

    Optional<std::pair<uint8, uint8>> place = findFreeSlot();
    if (!place)
    {
        // Storing something else can move the stacks in memory
        ObjectGuid::LowType const guid = itr->first;
        if (MakeRoom(itemTemplate, 1, nullptr, false))
        {
            itr = _stacks.find(guid);
            place = findFreeSlot();
        }
    }

    if (!place)
        return Refuse(Describe(EQUIP_ERR_INV_FULL));

    InventoryResult const result = TakeOut(itr, count, place->first, place->second, taken);
    if (result != EQUIP_ERR_OK)
        return Refuse(Describe(result));

    return {};
}

Item* DigitalStorage::Detach(StackMap::iterator itr, uint32 count)
{
    Item* item = itr->second;
    if (count >= item->GetCount())
    {
        RemoveStack(itr);
        RemoveItemFromUpdateQueueOf(item, _owner);
        OnContentChanged();
        return item;
    }

    Item* part = CopyPart(item, count);
    if (!part)
        return nullptr;

    part->SetContainedIn(ObjectGuid::Empty);
    part->SetSlot(NULL_SLOT);
    item->SetCount(item->GetCount() - count);
    MarkChanged(item);
    return part;
}

void DigitalStorage::DestroyPart(StackMap::iterator itr, uint32 count)
{
    Item* item = itr->second;
    uint32 const entry = item->GetEntry();
    if (count < item->GetCount())
    {
        item->SetCount(item->GetCount() - count);
        MarkChanged(item);
    }
    else
    {
        sScriptMgr->OnItemRemove(_owner, item);
        DiscardItem(RemoveStack(itr));
        OnContentChanged();
    }

    _owner->ItemRemovedQuestCheck(entry, count);
}

void DigitalStorage::RefillBags()
{
    if (_stacks.empty() || IsOwnerBusy())
        return;

    auto refill = [this](uint32 entry, uint32 minimum)
    {
        auto itr = _stacksByEntry.find(entry);
        if (itr == _stacksByEntry.end() || _owner->GetItemCount(entry) - GetItemCount(entry) >= minimum)
            return false;

        Item* taken;
        return TakeOut(_stacks.find(itr->second.front()), 0, NULL_BAG, NULL_SLOT, taken) == EQUIP_ERR_OK;
    };

    // the client does not shoot without arrows in the bags, so these come before the last one is gone
    if (refill(_owner->GetUInt32Value(PLAYER_AMMO_ID), MIN_CARRIED_AMMO))
        return;

    for (auto const& [index, button] : _owner->GetActionButtons())
        if (button.uState != ACTIONBUTTON_DELETED && button.GetType() == ACTION_BUTTON_ITEM && refill(button.GetAction(), 1))
            return;
}

bool DigitalStorage::IsInventoryBagKnown()
{
    ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(INVENTORY_BAG);
    return itemTemplate && itemTemplate->GetClass() == ITEM_CLASS_CONTAINER && itemTemplate->GetInventoryType() == INVTYPE_BAG && itemTemplate->GetContainerSlots();
}

void DigitalStorage::CheckInventoryBag()
{
    if (IsInventoryBagKnown())
        return;

    QueryResult result = CharacterDatabase.PQuery("SELECT COUNT(*) FROM item_instance WHERE itemEntry = {}", INVENTORY_BAG);
    if (uint64 const worn = result ? (*result)[0].GetUInt64() : 0)
        TC_LOG_ERROR("sql.sql", "DigitalStorage: `item_template` has no bag {}, but {} characters have their items in it. Stop the server and run sql/updates/world/3.3.5/2026_12_24_00_world.sql "
            "on the world database before they log in. Without it their items go to the storage, and what cannot be stored to their mailbox.", INVENTORY_BAG, worn);
    else
        TC_LOG_ERROR("sql.sql", "DigitalStorage: `item_template` has no bag {}, so characters keep their own bags. sql/updates/world/3.3.5/2026_12_24_00_world.sql adds it.", INVENTORY_BAG);
}

Bag* DigitalStorage::GetInventoryBag() const
{
    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
        if (Bag* bag = _owner->GetBagByPos(slot); bag && bag->GetEntry() == INVENTORY_BAG)
            return bag;

    return nullptr;
}

bool DigitalStorage::EquipInventoryBag()
{
    uint16 place;
    if (Item* bag = _owner->GetItemByEntry(INVENTORY_BAG))
    {
        if (_owner->CanEquipItem(NULL_SLOT, place, bag, false) != EQUIP_ERR_OK)
            return false;

        LiftItem(bag);
        _owner->EquipItem(place, bag, true);
        return true;
    }

    // It is unique, so one that is somewhere else is never followed by a second
    return _owner->CanEquipNewItem(NULL_SLOT, place, INVENTORY_BAG, false) == EQUIP_ERR_OK && _owner->EquipNewItem(place, INVENTORY_BAG, true);
}

void DigitalStorage::Tidy()
{
    // Without a request in this session the client may not know the storage, as in MakeRoom
    if (!_browse || !_owner->IsInWorld() || IsOwnerBusy())
        return;

    uint32 moves = MAX_MOVES_PER_STEP;
    StoreMaterials(moves);

    // Bags cannot be changed in combat, and a loot window needs its item where it is
    if (!moves || _owner->IsInCombat() || _owner->GetLootGUID().IsItem() || !IsInventoryBagKnown())
        return;

    bool hasFreeBagSlot = false;
    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
        hasFreeBagSlot |= !_owner->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);

    if (!GetInventoryBag() && hasFreeBagSlot && !EquipInventoryBag())
        return;

    // Only the client knows what is attached to a letter, so the bags wait until the player has left the mailbox.
    // The mailbox of the GM command is the player, who never leaves it.
    if (_mailbox != _owner->GetGUID() && _owner->GetSession()->CanOpenMailBox(_mailbox))
        return;

    std::vector<std::pair<uint32 /*items*/, Bag*>> bags;
    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
        if (Bag* bag = _owner->GetBagByPos(slot); bag && bag->GetEntry() != INVENTORY_BAG && !IsQuiver(bag))
            bags.emplace_back(bag->GetBagSize() - bag->GetFreeSlots(), bag);

    // An old character has no slot for the hidden bag. The bag with the fewest items makes place the soonest.
    std::ranges::stable_sort(bags, std::ranges::less(), &std::pair<uint32, Bag*>::first);
    uint32 const movesBefore = moves;
    bool isPlaceMissing = false;
    for (auto const& [count, bag] : bags)
    {
        BagResult const result = PutAwayBag(bag, moves);
        isPlaceMissing |= result == BagResult::NoPlace;
        if (result != BagResult::Moved)
            continue;

        if (!GetInventoryBag())
        {
            if (!Player::IsBagPos(bag->GetPos()))
                EquipInventoryBag();
            return;
        }

        if (!moves)
            return;
    }

    // what moved in this step can make place in the next one
    if (isPlaceMissing && moves == movesBefore)
        ExplainWornBags();
}

void DigitalStorage::ExplainWornBags()
{
    // what was just taken out can be stored again in a moment
    if (_areWornBagsExplained || std::ranges::any_of(_withdrawTimes, [this](auto const& pair) { return WasJustWithdrawn(pair.first); }))
        return;

    _areWornBagsExplained = true;
    ChatHandler(_owner->GetSession()).SendSysMessage("Your old bags cannot be put away yet: you have too many items that cannot be stored, such as quest items and what is on your action bars. "
        "Sell some of them or put them in the bank.");
}

bool DigitalStorage::StoreMaterials(uint32& moves)
{
    std::vector<Item*> items;
    VisitBagItems(_owner, [&](Item* item)
    {
        if (StoredItemText::GetCategory(item->GetTemplate()) == Packets::Category::Material && !_takenOut.contains(item->GetEntry()) && CanLeaveBagsUnasked(item, false))
            items.push_back(item);
    });

    bool hasRoom = true;
    for (Item* item : items)
    {
        if (!moves)
            break;

        if (StoreFromBags(item))
            --moves;
        else
            hasRoom = false;
    }

    return hasRoom;
}

DigitalStorage::BagResult DigitalStorage::PutAwayBag(Bag* bag, uint32& moves)
{
    // with its content, that moves first
    if (_owner->CanUnequipItem(bag->GetPos(), true) != EQUIP_ERR_OK)
        return BagResult::Later;

    std::vector<Item*> items;
    for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
        if (Item* item = bag->GetItemByPos(slot))
            items.push_back(item);

    // Nothing moves before there is a place for everything. What does not fit in other slots goes to the storage.
    std::vector<uint16> places;
    std::unordered_set<Item const*> stored;
    auto countMissingPlaces = [&]() -> uint32
    {
        places = GetFreePlaces(bag);
        stored.clear();
        uint32 freeStacks = GetFreeStacks();
        for (Item* item : items)
        {
            if (items.size() - stored.size() < places.size())
                break;

            if (WasJustWithdrawn(item->GetEntry()) || !CanLeaveBagsUnasked(item, true))
                continue;

            if (GetRoomInStacks(item) < item->GetCount())
            {
                if (!freeStacks)
                    continue;
                --freeStacks;
            }

            stored.insert(item);
        }

        // the bag itself needs a slot too, one that is not its own
        std::size_t const needed = items.size() - stored.size() + 1;
        return needed > places.size() ? uint32(needed - places.size()) : 0;
    };

    if (uint32 const missing = countMissingPlaces())
    {
        // from the other bags and the backpack, all of it or nothing
        if (!MakeRoom(bag->GetTemplate(), missing, bag, false))
            return BagResult::NoPlace;

        moves -= std::min(moves, missing);
        if (countMissingPlaces())
            return BagResult::Later;
    }

    if (std::ranges::any_of(items, [&](Item* item) { return !stored.contains(item) && _owner->CanTakeMoreSimilarItems(item) != EQUIP_ERR_OK; }))
        return BagResult::Later;

    auto place = places.begin();
    for (Item* item : items)
    {
        if (!moves)
            return BagResult::Moved;

        if (!(stored.contains(item) ? StoreFromBags(item) : MoveTo(item, *place++)))
            return BagResult::Later;
        --moves;
    }

    if (!moves)
        return BagResult::Moved;

    if (_owner->CanUnequipItem(bag->GetPos(), false) != EQUIP_ERR_OK || !MoveTo(bag, *place))
        return BagResult::Later;
    --moves;

    WorldSession* session = _owner->GetSession();
    ChatHandler(session).SendSysMessage(Trinity::StringFormat("You do not need bags. |c{:08x}|H{}|h[{}]|h|r is in your inventory now.",
        ItemQualityColors[bag->GetTemplate()->GetQuality()], GetLink(bag, _owner->GetLevel()), GetDisplayName(bag, session)));
    return BagResult::Moved;
}

std::vector<uint16> DigitalStorage::GetFreePlaces(Bag const* except) const
{
    std::vector<uint16> places;
    Bag const* inventoryBag = GetInventoryBag();
    for (uint8 bagSlot = INVENTORY_SLOT_BAG_START; bagSlot < INVENTORY_SLOT_BAG_END; ++bagSlot)
    {
        // the other bags are put away as well, so they only help as long as there is no hidden bag
        Bag const* bag = _owner->GetBagByPos(bagSlot);
        if (!bag || bag == except || (inventoryBag && bag != inventoryBag))
            continue;

        ItemTemplate const* bagTemplate = bag->GetTemplate();
        if (bagTemplate->GetClass() != ITEM_CLASS_CONTAINER || bagTemplate->GetSubClass() != ITEM_SUBCLASS_CONTAINER)
            continue;

        for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
            if (!bag->GetItemByPos(slot))
                places.push_back(uint16(bagSlot << 8 | slot));
    }

    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (!_owner->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            places.push_back(uint16(INVENTORY_SLOT_BAG_0 << 8 | slot));

    return places;
}

void DigitalStorage::LiftItem(Item* item)
{
    _owner->RemoveItem(item->GetBagSlot(), item->GetSlot(), true);
    item->RemoveFromWorld();
    item->DestroyForPlayer(_owner);
}

bool DigitalStorage::MoveTo(Item* item, uint16 place)
{
    // a second position would mean that a part is left over
    ItemPosCountVec dest;
    if (_owner->CanStoreItem(place >> 8, place & 255, dest, item, false) != EQUIP_ERR_OK || dest.size() != 1)
        return false;

    LiftItem(item);
    _owner->StoreItem(dest, item, true);
    if (item->IsBOPTradeable())
        _owner->AddTradeableItem(item);
    return true;
}

void DigitalStorage::OnContentChanged()
{
    _areCountsPending = true;
    _isChangePending = true;
}

void DigitalStorage::HandleRequest(Packets::Request const& request)
{
    if (IsRequestTooSoon() || !request.IsValid())
        return;

    _browse = { .Offset = request.Offset, .PageSize = request.PageSize, .View = { .Category = request.Category, .Sort = request.Sort, .IsReversed = request.HasFlag(Packets::RequestFlags::Reverse),
        .AreEmptySlotsHidden = request.HasFlag(Packets::RequestFlags::NoGaps), .Search = request.Search }, .AreNewLast = request.HasFlag(Packets::RequestFlags::NewLast) };

    Outcome outcome;
    if (!IsActive())
        outcome = { .Status = Packets::Status::Unavailable, .Message = "That is switched off on this server." };
    else if (request.Action == Packets::Action::CraftSource)   // nothing moves, so it does not matter what the player is doing
        outcome = SetCraftSource(request.Count);
    else if (IsArranging(request.Action))
        outcome = Arrange(request);
    else if (request.Action != Packets::Action::Browse)
    {
        // What is taken out during a trade can be offered in it, and storing something else makes the place for it.
        // What is offered already stays where it is, see GetStoreRefusal.
        bool const allowTrade = request.Action == Packets::Action::Withdraw || request.Action == Packets::Action::Store;
        if (IsOwnerBusy(allowTrade))
            outcome = { .Status = Packets::Status::Busy, .Message = "You cannot do that right now." };
        else
        {
            outcome = Execute(request);

            // Bags, storage and money in one transaction, so that a crash can neither lose nor double an item
            CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
            _owner->SaveInventoryAndGoldToDB(trans);
            CharacterDatabase.CommitTransaction(trans);
        }
    }

    SendPage(request.RequestID, outcome);

    // After an action the window asks for all its pages anyway. A Browse only brings one of them, and the others can have changed too.
    if (request.Action != Packets::Action::Browse)
        _isChangePending = false;

    // Last, because new items get their slots when the list is built
    SaveArrangement();
}

DigitalStorage::Outcome DigitalStorage::Execute(Packets::Request const& request)
{
    switch (request.Action)
    {
        case Packets::Action::Store:
            return StoreOne(request.ItemLowGUID);
        case Packets::Action::StoreAll:
            return TidyUp();
        case Packets::Action::Favorite:
            return ToggleFavorite(request.ItemLowGUID);
        case Packets::Action::Merge:
            Restack();
            return {};
        case Packets::Action::Expand:
            return Expand(request.Count);
        case Packets::Action::SellJunk:
            return SellJunk(request.Target);
        case Packets::Action::Retired:
            return Refuse("That is not possible any more.");
        default:
            break;
    }

    // A macro only knows the kind of item
    bool const isAnyOfKind = !request.ItemLowGUID && (request.Action == Packets::Action::Use || request.Action == Packets::Action::Equip);
    auto itr = _stacks.find(request.ItemLowGUID);
    if (isAnyOfKind)
        if (auto stacks = _stacksByEntry.find(request.Count); stacks != _stacksByEntry.end())
            itr = _stacks.find(stacks->second.front());

    if (itr == _stacks.end())
    {
        Item const* carried = isAnyOfKind ? _owner->GetItemByEntry(request.Count) : FindCarried(request.ItemLowGUID);
        // The client uses it from the bags anyway, see Use
        if (carried && isAnyOfKind && request.Action == Packets::Action::Use)
            return {};

        return Refuse(carried ? "You have that item at hand already." : ITEM_IS_GONE);
    }

    switch (request.Action)
    {
        case Packets::Action::Withdraw:
            return Withdraw(itr, request);
        case Packets::Action::Split:
            return Split(itr, request.Count);
        case Packets::Action::Use:
            return Use(itr);
        case Packets::Action::Equip:
            return Equip(itr, Player::IsEquipmentPos(request.DestBag, request.DestSlot) ? request.DestSlot : uint8(NULL_SLOT));
        case Packets::Action::Sell:
            return Sell(itr, request.Count, request.Target);
        case Packets::Action::Destroy:
            return Destroy(itr, request.Count);
        default:
            return {};
    }
}

DigitalStorage::Outcome DigitalStorage::StoreOne(ObjectGuid::LowType guid)
{
    Item* item = FindCarried(guid);
    if (!item)
        return Refuse(ITEM_IS_GONE);

    if (std::string_view const refusal = GetStoreRefusal(item); !refusal.empty())
        return Refuse(refusal);

    // The game puts on a set only from slots. The banks do not ask this, what is in them is out of reach anyway.
    if (_owner->IsInEquipmentSet(item->GetGUID()))
        return Refuse("Items of an equipment set cannot be stored.");

    // RefillBags would take it back within a second
    uint32 const entry = item->GetEntry();
    uint32 const left = _owner->GetItemCount(entry) - GetItemCount(entry) - item->GetCount();
    if (left < MIN_CARRIED_AMMO && entry == _owner->GetUInt32Value(PLAYER_AMMO_ID))
        return Refuse("That is the ammunition you are using.");
    if (!left && IsOnActionBar(entry))
        return Refuse("That item is on your action bar.");

    if (!StoreFromBags(item))
        return Refuse(INVENTORY_IS_FULL);

    // One in another slot was taken out too. It can be in a mail that is being written, which only the client knows.
    if (!left)
        _takenOut.erase(entry);
    return {};
}

DigitalStorage::Outcome DigitalStorage::ToggleFavorite(ObjectGuid::LowType guid)
{
    Item const* item = FindListed(guid);
    if (!item)
        return Refuse(ITEM_IS_GONE);

    uint32 const entry = item->GetEntry();
    if (!_favorites.erase(entry))
    {
        if (_favorites.size() >= MAX_FAVORITES)
            return Refuse("You cannot have more favorites.");
        _favorites.insert(entry);
    }

    _changedFavorites.insert(entry);
    _areFavoritesPending = true;
    return {};
}

DigitalStorage::Outcome DigitalStorage::TidyUp()
{
    _takenOut.clear();
    _received.Clear();

    // joining stacks first makes room for more
    Restack();
    uint32 moves = std::numeric_limits<uint32>::max();
    return StoreMaterials(moves) ? Outcome() : Refuse(INVENTORY_IS_FULL);
}

DigitalStorage::Outcome DigitalStorage::Withdraw(StackMap::iterator itr, Packets::Request const& request)
{
    uint8 bag = request.DestBag;
    uint8 slot = request.DestSlot;
    if (bag == ANYWHERE && slot == ANYWHERE)
    {
        bag = NULL_BAG;
        slot = NULL_SLOT;
    }
    else if (slot == NULL_SLOT || !Player::IsInventoryPos(bag, slot) || !_owner->IsValidPos(bag, slot, true))
        return Refuse(Describe(EQUIP_ERR_WRONG_SLOT));

    Item* taken;
    ItemTemplate const* itemTemplate = itr->second->GetTemplate();
    InventoryResult result = TakeOut(itr, request.Count, bag, slot, taken);
    // Storing something else can move the stacks in memory
    if (result == EQUIP_ERR_INV_FULL && bag == NULL_BAG && MakeRoom(itemTemplate, 1, nullptr, false))
        result = TakeOut(_stacks.find(request.ItemLowGUID), request.Count, bag, slot, taken);

    if (result != EQUIP_ERR_OK)
        return Refuse(Describe(result));

    KeepWithdrawn(itemTemplate->GetId());
    return {};
}

DigitalStorage::Outcome DigitalStorage::Split(StackMap::iterator itr, uint32 count)
{
    Item* item = itr->second;
    if (!count || count >= item->GetCount())
        return Refuse("You cannot split it like that.");

    if (!GetFreeStacks())
        return Refuse(INVENTORY_IS_FULL);

    Item* part = CopyPart(item, count);
    if (!part)
        return Refuse("You cannot split it like that.");

    item->SetCount(item->GetCount() - count);
    MarkChanged(item);
    AddStack(part);
    return {};
}

void DigitalStorage::Restack()
{
    for (auto const& [entry, stacks] : _stacksByEntry)
    {
        if (stacks.size() < 2 || !InventoryArrangement::IsMergeable(sObjectMgr->GetItemTemplate(entry)))
            continue;

        // Each stack only looks at those with room left. All against all takes too long, the storage has no limit.
        std::vector<Item*> kept;
        for (ObjectGuid::LowType guid : std::vector(stacks))
        {
            auto itr = _stacks.find(guid);
            Item* item = itr->second;
            uint32 const count = item->GetCount();
            if (count >= MAX_STACK_COUNT)
                continue;

            uint32 left = count;
            for (Item* target : kept)
                if (!(left = FillUp(target, item, left)))
                    break;

            // never the last one of its entry: the stack it went into is still there
            if (!left)
            {
                DiscardItem(RemoveStack(itr));
                continue;
            }

            if (left != count)
            {
                item->SetCount(left);
                MarkChanged(item);
                std::erase_if(kept, [](Item const* target) { return target->GetCount() >= MAX_STACK_COUNT; });
            }
            kept.push_back(item);
        }
    }
}

DigitalStorage::Outcome DigitalStorage::Expand(uint32 quotedPrice)
{
    uint32 const slots = GetNextUpgradeSlots();
    if (!slots)
        return Refuse("Your inventory cannot grow any further.");

    uint32 const price = sWorld->getIntConfig(CONFIG_DIGITAL_STORAGE_UPGRADE_COST);
    if (quotedPrice != price)
        return Refuse("The price has changed.");

    if (!_owner->HasEnoughMoney(price))
        return Refuse("You do not have enough money.");

    _owner->ModifyMoney(-int32(price));
    _capacity += slots;
    _areSettingsChanged = true;
    return {};
}

DigitalStorage::Outcome DigitalStorage::SetCraftSource(uint32 source)
{
    if (source >= AsUnderlyingType(Packets::CraftSource::Max))
        return Refuse("There is no such choice.");

    _craftSource = Packets::CraftSource(source);
    _areSettingsChanged = true;
    _isCraftSourcePending = true;
    return {};
}

/// Puts one of these items in the bags. The client uses it from there: only it can open a loot window or a quest, and ask for a target.
DigitalStorage::Outcome DigitalStorage::Use(StackMap::iterator itr)
{
    Item* item = itr->second;
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (itemTemplate->GetInventoryType() != INVTYPE_NON_EQUIP)
        return Equip(itr, NULL_SLOT);

    if (!IsUsable(itemTemplate) && !itemTemplate->GetPageText())
        return Refuse("That item cannot be used.");

    if (InventoryResult const result = _owner->CanUseItem(item); result != EQUIP_ERR_OK)
        return Refuse(Describe(result));

    if (itemTemplate->HasFlag(ITEM_FLAG_HAS_LOOT) && itemTemplate->GetLockID() && item->IsLocked())
        return Refuse("It is locked. Take it out first.");

    // One that could not be used the last time is still in the bags. Without this every click would fill another slot.
    // The client goes by the entry too.
    if (_owner->GetItemByEntry(item->GetEntry()))
        return {};

    Item* taken = nullptr;
    Outcome outcome = TakeToFreeSlot(itr, 1, taken);
    if (taken)
        KeepWithdrawn(taken->GetEntry());
    return outcome;
}

DigitalStorage::Outcome DigitalStorage::Equip(StackMap::iterator itr, uint8 wantedSlot)
{
    Item* item = itr->second;
    if (item->GetTemplate()->GetInventoryType() == INVTYPE_AMMO)
    {
        // Arrows are not worn, but the client only shoots with those in the bags
        uint32 const entry = item->GetEntry();
        InventoryResult result = _owner->CanUseAmmo(entry);
        Item* taken;
        if (result == EQUIP_ERR_OK && !_owner->GetItemByEntry(entry))
            result = TakeOut(itr, 0, NULL_BAG, NULL_SLOT, taken);

        if (result != EQUIP_ERR_OK)
            return Refuse(Describe(result));

        _owner->SetAmmo(entry);
        return {};
    }

    {
        if (item->IsBag() && !IsQuiver(item) && IsInventoryBagKnown())
            return Refuse("You do not need bags: your inventory has no limit.");

        MoveScope scope(_isMoving);
        uint16 dest;
        InventoryResult const result = _owner->CanEquipItem(wantedSlot, dest, item, !item->IsBag());
        // without a free slot for a bag the core says that it cannot be equipped at all
        if (item->IsBag() && wantedSlot == NULL_SLOT && (result == EQUIP_ERR_NO_SLOT_AVAILABLE || result == EQUIP_ERR_NOT_EQUIPPABLE))
            return Refuse("All your bag slots are taken.");
        if (result != EQUIP_ERR_OK)
            return Refuse(Describe(result));
    }

    Item* taken = nullptr;
    if (Outcome outcome = TakeToFreeSlot(itr, 0, taken); outcome.Status != Packets::Status::Ok)
        return outcome;

    ObjectGuid const guid = taken->GetGUID();

    if (wantedSlot != NULL_SLOT)
    {
        // making room for the unequipped item must not take the new one away
        KeepInBags keepInBags(*this, taken);
        _owner->SwapItem(taken->GetPos(), uint16(INVENTORY_SLOT_BAG_0 << 8 | wantedSlot));
    }
    else
    {
        WorldPackets::Item::AutoEquipItem packet{ WorldPacket(CMSG_AUTOEQUIP_ITEM) };
        packet.PackSlot = taken->GetBagSlot();
        packet.Slot = taken->GetSlot();
        _owner->GetSession()->HandleAutoEquipItemOpcode(packet);
    }

    taken = _owner->GetItemByGuid(guid);
    if (!taken || !Player::IsInventoryPos(taken->GetPos()))
        return {};

    KeepWithdrawn(taken->GetEntry());
    return Refuse("It could not be equipped and is in your inventory now.");
}

DigitalStorage::Outcome DigitalStorage::TurnToMerchant(ObjectGuid vendorGuid)
{
    Creature const* vendor = _owner->GetNPCIfCanInteractWith(vendorGuid, UNIT_NPC_FLAG_VENDOR);
    if (!vendor)
        return Refuse("You are too far away from the merchant.");

    if (vendor->GetCreatureTemplate()->flags_extra & CREATURE_FLAG_EXTRA_NO_SELL_VENDOR)
        return Refuse("This merchant does not buy anything.");

    if (_owner->HasUnitState(UNIT_STATE_DIED))
        _owner->RemoveAurasByType(SPELL_AURA_FEIGN_DEATH);

    return {};
}

bool DigitalStorage::HasRoomForMoney(uint64 money) const
{
    return _owner->GetMoney() + money < MAX_MONEY_AMOUNT;
}

void DigitalStorage::HandOver(Item* item, uint32 money)
{
    _owner->ItemRemovedQuestCheck(item->GetEntry(), item->GetCount());
    _owner->AddItemToBuyBackSlot(item);
    // the client has no object yet for what was stored
    if (!item->IsInWorld())
        item->SendUpdateToPlayer(_owner);

    _owner->ModifyMoney(money);
    _owner->UpdateAchievementCriteria(ACHIEVEMENT_CRITERIA_TYPE_MONEY_FROM_VENDORS, money);
}

DigitalStorage::Outcome DigitalStorage::Sell(StackMap::iterator itr, uint32 count, ObjectGuid vendorGuid)
{
    if (Outcome outcome = TurnToMerchant(vendorGuid); outcome.Status != Packets::Status::Ok)
        return outcome;

    Item const* item = itr->second;
    uint32 const price = item->GetSellPrice(true);
    if (!price)
        return Refuse("The merchant does not want that item.");

    // All of it in one go, and the merchant gives all of it back: a stack in here never passes a slot
    count = count ? std::min(count, item->GetCount()) : item->GetCount();
    uint64 const money = uint64(price) * count;
    if (!HasRoomForMoney(money))
        return Refuse(TOO_MUCH_MONEY);

    Item* sold = Detach(itr, count);
    if (!sold)
        return Refuse("The merchant did not take it.");

    HandOver(sold, uint32(money));
    return {};
}

DigitalStorage::Outcome DigitalStorage::SellJunk(ObjectGuid vendorGuid)
{
    if (Outcome outcome = TurnToMerchant(vendorGuid); outcome.Status != Packets::Status::Ok)
        return outcome;

    std::unordered_set<uint32> const actionBarEntries = GetActionBarEntries();
    uint32 const ammo = _owner->GetUInt32Value(PLAYER_AMMO_ID);

    std::vector<std::pair<uint64 /*money*/, ObjectGuid>> junk;
    auto add = [&](Item const* item)
    {
        uint32 const price = item->GetTemplate()->GetQuality() == ITEM_QUALITY_POOR ? item->GetSellPrice(true) : 0;
        if (!price)
            return;

        uint32 const entry = item->GetEntry();
        if (entry == ammo || actionBarEntries.contains(entry) || IsUsedBySpell(item) || _owner->IsInEquipmentSet(item->GetGUID()))
            return;

        if (item->GetOwnerGUID() != _owner->GetGUID() || item->IsNotEmptyBag() || item->IsRefundable() || item->m_lootGenerated || _owner->GetLootGUID() == item->GetGUID())
            return;

        junk.emplace_back(uint64(price) * item->GetCount(), item->GetGUID());
    };
    VisitBagItems(_owner, add);
    VisitItems(add);
    if (junk.empty())
        return Refuse("You have no gray items to sell.");

    // The merchant keeps only the last few for the player to buy back, so these are the most valuable
    std::ranges::sort(junk);

    uint64 earned = 0;
    uint32 sold = 0;
    for (auto const& [value, guid] : junk)
    {
        // a script that sees the money come in can do anything to the other items
        auto itr = _stacks.find(guid.GetCounter());
        Item* item = itr != _stacks.end() ? itr->second : _owner->GetItemByGuid(guid);
        if (!item)
            continue;

        uint32 const count = item->GetCount();
        uint64 const money = uint64(item->GetSellPrice(true)) * count;
        if (!HasRoomForMoney(money))
            break;

        if (itr != _stacks.end())
            Detach(itr, count);
        else
        {
            _owner->RemoveItem(item->GetBagSlot(), item->GetSlot(), true);
            RemoveItemFromUpdateQueueOf(item, _owner);
        }

        HandOver(item, uint32(money));
        earned += money;
        sold += count;
    }

    if (!sold)
        return Refuse(TOO_MUCH_MONEY);

    return { .Message = Trinity::StringFormat("Sold {} gray {} for {}.", sold, sold == 1 ? "item" : "items", FormatMoney(earned)) };
}

DigitalStorage::Outcome DigitalStorage::Destroy(StackMap::iterator itr, uint32 count)
{
    Item const* item = itr->second;
    if (item->GetTemplate()->HasFlag(ITEM_FLAG_NO_USER_DESTROY))
        return Refuse("That item cannot be destroyed.");

    DestroyPart(itr, count ? std::min(count, item->GetCount()) : item->GetCount());
    return {};
}

void DigitalStorage::SendPage(uint32 requestId, Outcome const& outcome)
{
    Packets::Page page;
    page.RequestID = requestId;
    page.Status = outcome.Status;
    page.Message = outcome.Message;

    if (!IsActive())
    {
        _owner->SendDirectMessage(page.Write());
        return;
    }

    page.Capacity = IsUnlimited() ? Packets::UNLIMITED : _capacity;
    page.Used = uint32(_stacks.size());
    page.UpgradeSlots = GetNextUpgradeSlots();
    page.UpgradePrice = page.UpgradeSlots ? sWorld->getIntConfig(CONFIG_DIGITAL_STORAGE_UPGRADE_COST) : 0;

    UpdateSlots();

    InventoryList list(_owner, GetMarks(), _browse->View);
    bool const hasSlots = list.HasSlots();
    if (!hasSlots)
    {
        list.Reserve(_stacks.size());
        VisitListed([&](Item const* item) { list.Add(item); });
    }

    std::vector<InventoryList::Row> const& rows = list.GetRows();
    page.Total = hasSlots ? list.GetSlotCount() : uint32(rows.size());
    page.Offset = _browse->Offset;
    if (page.Offset >= page.Total)
        page.Offset = page.Total ? (page.Total - 1) / _browse->PageSize * _browse->PageSize : 0;

    uint32 const count = std::min<uint32>(_browse->PageSize, page.Total - page.Offset);
    if (hasSlots)
    {
        std::unordered_map<ObjectGuid::LowType, Item const*> carried;
        VisitCarried([&](Item const* item) { carried.emplace(item->GetGUID().GetCounter(), item); });
        list.AddSlots(page.Offset, page.Offset + count, [&](ObjectGuid::LowType guid)
        {
            auto itr = carried.find(guid);
            return itr != carried.end() ? itr->second : FindStored(guid);
        });
    }
    else
        list.Sort(std::size_t(page.Offset) + count);

    page.Rows.reserve(count);
    for (InventoryList::Row const& listed : std::span(rows).subspan(hasSlots ? 0 : page.Offset, count))
    {
        Packets::PageRow& row = page.Rows.emplace_back();
        Item const* item = listed.Object;
        if (!item)
            continue;

        row.ItemLowGUID = listed.Guid;
        row.Entry = item->GetEntry();
        row.Count = item->GetCount();
        row.Quality = uint8(listed.Template->GetQuality());
        row.Favorite = listed.IsFavorite;
        row.Category = listed.Category;
        row.InventoryType = uint8(listed.Template->GetInventoryType());
        row.Soulbound = item->IsSoulBound();
        row.Durability = item->GetUInt32Value(ITEM_FIELD_DURABILITY);
        row.MaxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
        row.Link = GetLink(item, _owner->GetLevel());
        row.Name = listed.Name;
        row.Icon = GetIconName(listed.Template);
        row.NewSerial = listed.NewSerial;
        row.Slot = listed.Slot;
    }
    page.Items = list.GetItemCount();
    page.Parts = list.GetParts();

    // The page that follows already has the new groups
    if (_isArrangementPending)
        SendArrangement();

    _owner->SendDirectMessage(page.Write());
}

void DigitalStorage::SendArrangement()
{
    _isArrangementPending = false;
    _owner->SendDirectMessage(Packets::Arrangement(_arrangement.HasSlots(), _arrangement.GetGroups()).Write());
}

void DigitalStorage::SendCounts()
{
    _areCountsPending = false;

    std::vector<Packets::StoredCount> counts;
    counts.reserve(_stacksByEntry.size());
    for (auto const& [entry, stacks] : _stacksByEntry)
        counts.push_back({ .Entry = entry, .Count = GetItemCount(entry), .TotemCategory = sObjectMgr->GetItemTemplate(entry)->GetTotemCategory() });

    if (_sentCounts == counts)
        return;

    _owner->SendDirectMessage(Packets::Counts(counts).Write());
    _sentCounts = std::move(counts);
}

bool DigitalStorage::IsRequestTooSoon()
{
    uint32 const now = getMSTime();
    if (getMSTimeDiff(_requestWindowStart, now) >= 1 * IN_MILLISECONDS)
    {
        _requestWindowStart = now;
        _requestsInWindow = 0;
    }

    return ++_requestsInWindow > MAX_REQUESTS_PER_SECOND;
}

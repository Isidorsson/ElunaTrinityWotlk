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

namespace Packets = WorldPackets::DigitalStorage;
using namespace StoredItemText;

namespace
{
    constexpr uint8 ANYWHERE = 255;
    constexpr uint32 HEARTHSTONE = 6948;
    constexpr uint32 REFILL_INTERVAL = 1 * IN_MILLISECONDS;
    constexpr uint32 KEEP_WITHDRAWN_TIME = 30 * IN_MILLISECONDS;
    constexpr uint32 MAX_REQUESTS_PER_SECOND = 20;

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

    /// Removes what would break links in the chat (|), a character dump (\) or the layout.
    std::string CleanTag(std::string const& text)
    {
        std::wstring tag;
        if (!Utf8toWStr(text, tag))
            return "";

        std::erase_if(tag, [](wchar_t letter) { return letter < L' ' || letter == L'\x7F' || letter == L'|' || letter == L'\\'; });
        tag.erase(0, tag.find_first_not_of(L' '));
        if (tag.size() > DigitalStorage::MAX_TAG_LENGTH)
            tag.resize(DigitalStorage::MAX_TAG_LENGTH);
        tag.erase(tag.find_last_not_of(L' ') + 1);

        std::string result;
        return WStrToUtf8(tag, result) ? result : "";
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
                return "Your bags are full.";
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

DigitalStorage::DigitalStorage(Player* owner) : _owner(owner), _capacity(0), _craftSource(Packets::CraftSource::Bags), _isLoaded(false), _areSettingsChanged(false), _isMoving(false), _keptItem(nullptr),
    _isAnnounced(false), _isPagePending(false), _areCountsPending(false), _areFavoritesPending(false), _isCraftSourcePending(false), _lastRefillTime(0), _requestWindowStart(0), _requestsInWindow(0)
{
}

DigitalStorage::~DigitalStorage()
{
    for (auto const& [guid, stack] : _stacks)
        delete stack.Object;

    for (Item* item : _garbage)
        delete item;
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
        AddStack(item, fields[14].GetString());
        _changedStacks.erase(guid);
    } while (items->NextRow());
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
        Stack const& stack = _stacks.at(guid);
        Item::DeleteFromInventoryDB(trans, guid);

        stmt = CharacterDatabase.GetPreparedStatement(CHAR_REP_DIGITAL_STORAGE_ITEM);
        stmt->setUInt32(0, guid);
        stmt->setUInt32(1, playerGuid);
        stmt->setString(2, stack.Tag);
        trans->Append(stmt);

        stack.Object->SaveToDB(trans);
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
}

DigitalStorage::Outcome DigitalStorage::Refuse(std::string_view message)
{
    return { .Status = Packets::Status::Refused, .Message = std::string(message) };
}

bool DigitalStorage::IsActive() const
{
    return _isLoaded && sWorld->getBoolConfig(CONFIG_DIGITAL_STORAGE_ENABLE);
}

bool DigitalStorage::IsOwnerBusy() const
{
    return !_owner->IsAlive() || _owner->GetTradeData() || _owner->IsBeingTeleported() || _owner->IsNonMeleeSpellCast(false, false, true);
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
            if (Item const* item = _stacks.at(guid).Object; item != skipItem)
                count += item->GetCount();

    // the same rule as in Player::GetItemCount: gems in sockets count when a gem is checked
    if (skipItem && skipItem->GetTemplate()->GetGemProperties())
        for (auto const& [guid, stack] : _stacks)
            if (stack.Object != skipItem && stack.Object->GetTemplate()->GetSocketColor(0))
                count += stack.Object->GetGemCountWithID(entry) * stack.Object->GetCount();

    return count;
}

uint32 DigitalStorage::GetItemCountWithLimitCategory(uint32 limitCategory, Item const* skipItem) const
{
    if (!IsActive())
        return 0;

    uint32 count = 0;
    for (auto const& [guid, stack] : _stacks)
        if (stack.Object != skipItem && stack.Object->GetTemplate()->GetItemLimitCategory() == limitCategory)
            count += stack.Object->GetCount();

    return count;
}

bool DigitalStorage::HasTotemCategory(uint32 totemCategory) const
{
    if (!IsActive())
        return false;

    return std::ranges::any_of(_stacks, [&](StackMap::value_type const& pair)
    {
        Item* item = pair.second.Object;
        uint32 const itemCategory = item->GetTemplate()->GetTotemCategory();
        return itemCategory && IsTotemCategoryCompatibleWith(itemCategory, totemCategory) && _owner->CanUseItem(item) == EQUIP_ERR_OK;
    });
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
        uint32 const part = std::min(count - destroyed, stack->second.Object->GetCount());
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
        if (item == incomingItem || !CanLeaveBagsUnasked(item, false))
            return;

        // a free slot in a herb bag does not help a sword
        if (Bag const* bag = item->GetContainer(); bag && (bag == incomingItem || !ItemCanGoIntoBag(incoming, bag->GetTemplate())))
            return;

        candidates.push_back(item);
    });

    // Materials are missed the least and equipment the most, grey things before blue ones
    auto getRank = [](Item const* item)
    {
        Packets::Category const category = StoredItemText::GetCategory(item->GetTemplate());
        uint8 const group = category == Packets::Category::Material ? 0 : category == Packets::Category::Equipment ? 2 : 1;
        return std::make_pair(group, item->GetTemplate()->GetQuality());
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
    return itr != _stacks.end() && itr->second.Object == item;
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
    }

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

    if (_isPagePending && _browse)
        SendPage(0, {});
    _isPagePending = false;
}

void DigitalStorage::OnClientEnteredWorld()
{
    _isAnnounced = false;
}

std::string_view DigitalStorage::GetStoreRefusal(Item const* item, bool isForBank /*= false*/) const
{
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (!isForBank && (itemTemplate->GetClass() == ITEM_CLASS_QUEST || itemTemplate->GetBonding() == BIND_QUEST_ITEM || itemTemplate->GetBonding() == BIND_QUEST_ITEM1))
        return "Quest items stay in your bags.";
    if (itemTemplate->GetClass() == ITEM_CLASS_KEY || (itemTemplate->GetBagFamily() & BAG_FAMILY_MASK_KEYS))
        return "Keys belong on the keyring.";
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
    if (item->IsInTrade() || (trade && trade->HasItem(item->GetGUID())))
        return "That item is being traded.";
    if (item->m_lootGenerated || _owner->GetLootGUID() == item->GetGUID() || sLootItemStorage->HasStoredLoot(item->GetGUID().GetCounter()))
        return "Take everything out of it first.";
    if (itemTemplate->GetArea() || itemTemplate->GetMap())
        return "That item cannot leave this place.";
    if (HasObtainSpell(itemTemplate))
        return "That item only works in your bags.";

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
}

bool DigitalStorage::CanLeaveBagsUnasked(Item const* item, bool allowUsable) const
{
    uint32 const entry = item->GetEntry();
    if (item == _keptItem || entry == HEARTHSTONE || _favorites.contains(entry) || (!allowUsable && IsUsable(item->GetTemplate())))
        return false;

    if (auto itr = _withdrawTimes.find(entry); itr != _withdrawTimes.end() && getMSTimeDiff(itr->second, getMSTime()) < KEEP_WITHDRAWN_TIME)
        return false;

    return entry != _owner->GetUInt32Value(PLAYER_AMMO_ID)
        && GetStoreRefusal(item).empty()
        && !IsOnActionBar(entry)
        && !IsUsedBySpell(item)
        && !_owner->IsInEquipmentSet(item->GetGUID());
}

bool DigitalStorage::CanMerge(Item const* into, Item const* from)
{
    // Equipment sets and scripts (runecarving) know what can be worn by its GUID, and merging gives up one of the two
    InventoryType const inventoryType = into->GetTemplate()->GetInventoryType();
    if (inventoryType != INVTYPE_NON_EQUIP && inventoryType != INVTYPE_AMMO)
        return false;

    if (into->GetEntry() != from->GetEntry() || into->GetText() != from->GetText())
        return false;

    for (uint16 field = ITEM_FIELD_CREATOR; field < ITEM_FIELD_CREATE_PLAYED_TIME; ++field)
        if (field != ITEM_FIELD_STACK_COUNT && into->GetUInt32Value(field) != from->GetUInt32Value(field))
            return false;

    return true;
}

uint32 DigitalStorage::GetRoomInStacks(Item const* item) const
{
    auto itr = _stacksByEntry.find(item->GetEntry());
    if (itr == _stacksByEntry.end())
        return 0;

    uint32 room = 0;
    for (ObjectGuid::LowType guid : itr->second)
        if (Stack const& stack = _stacks.at(guid); stack.Tag.empty() && stack.Object->GetCount() < MAX_STACK_COUNT && CanMerge(stack.Object, item))
            room += MAX_STACK_COUNT - stack.Object->GetCount();

    return room;
}

void DigitalStorage::AddStack(Item* item, std::string tag)
{
    ObjectGuid::LowType const guid = item->GetGUID().GetCounter();
    item->SetContainedIn(ObjectGuid::Empty);
    item->SetContainer(nullptr);
    item->SetSlot(NULL_SLOT);

    _stacks[guid] = { .Object = item, .Tag = std::move(tag) };
    _stacksByEntry[item->GetEntry()].push_back(guid);
    _changedStacks.insert(guid);
    _removedStacks.erase(guid);
}

Item* DigitalStorage::RemoveStack(StackMap::iterator itr)
{
    ObjectGuid::LowType const guid = itr->first;
    Item* item = itr->second.Object;

    auto byEntry = _stacksByEntry.find(item->GetEntry());
    std::erase(byEntry->second, guid);
    if (byEntry->second.empty())
        _stacksByEntry.erase(byEntry);

    _stacks.erase(itr);
    _changedStacks.erase(guid);
    _removedStacks.insert(guid);
    return item;
}

void DigitalStorage::DiscardItem(Item* item)
{
    _discardedItems.insert(item->GetGUID().GetCounter());
    _garbage.push_back(item);
}

uint32 DigitalStorage::MergeInto(std::string_view tag, Item* item)
{
    uint32 left = item->GetCount();
    auto itr = _stacksByEntry.find(item->GetEntry());
    if (itr == _stacksByEntry.end())
        return left;

    for (ObjectGuid::LowType guid : itr->second)
    {
        Stack& target = _stacks.at(guid);
        uint32 const targetCount = target.Object->GetCount();
        if (target.Object == item || target.Tag != tag || targetCount >= MAX_STACK_COUNT || !CanMerge(target.Object, item))
            continue;

        uint32 const moved = std::min(MAX_STACK_COUNT - targetCount, left);
        target.Object->SetCount(targetCount + moved);
        MarkChanged(target.Object);

        left -= moved;
        if (!left)
            break;
    }

    return left;
}

bool DigitalStorage::StoreFromBags(Item* item)
{
    if (!GetFreeStacks() && GetRoomInStacks(item) < item->GetCount())
        return false;

    // No quest checks: the item still counts as carried
    _owner->RemoveItem(item->GetBagSlot(), item->GetSlot(), true);
    RemoveItemFromUpdateQueueOf(item, _owner);
    item->RemoveFromWorld();
    item->DestroyForPlayer(_owner);

    if (uint32 const left = MergeInto("", item))
    {
        if (left != item->GetCount())
        {
            item->SetCount(left);
            if (item->GetState() != ITEM_NEW)
                item->FSetState(ITEM_CHANGED);
        }
        AddStack(item, "");
    }
    else
        DiscardItem(item);

    OnContentChanged();
    return true;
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
    Item* item = itr->second.Object;
    uint32 const entry = item->GetEntry();
    uint32 const stored = item->GetCount();
    uint32 const stackSize = std::min(item->GetMaxStackCount(), stored);
    count = count ? std::min(count, stackSize) : stackSize;

    // The stored amount goes down first, it counts for the limits of unique items
    bool const isWhole = count == stored;
    std::string tag = itr->second.Tag;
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
            AddStack(item, std::move(tag));
        else
            item->SetCount(stored);
        return result;
    }

    if (!isWhole)
        MarkChanged(item);

    taken = _owner->StoreItem(dest, moved, true);
    KeepWithdrawn(entry);
    OnContentChanged();
    return EQUIP_ERR_OK;
}

DigitalStorage::Outcome DigitalStorage::TakeToFreeSlot(StackMap::iterator itr, uint32 count, Item*& taken)
{
    ItemTemplate const* itemTemplate = itr->second.Object->GetTemplate();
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
    return result == EQUIP_ERR_OK ? Outcome() : Refuse(Describe(result));
}

void DigitalStorage::DestroyPart(StackMap::iterator itr, uint32 count)
{
    Item* item = itr->second.Object;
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

void DigitalStorage::OnContentChanged()
{
    _areCountsPending = true;
    _isPagePending = true;
}

void DigitalStorage::HandleRequest(Packets::Request const& request)
{
    if (IsRequestTooSoon() || !request.IsValid())
        return;

    _browse = { .Offset = request.Offset, .PageSize = request.PageSize, .Category = request.Category, .Sort = request.Sort, .Search = request.Search };

    Outcome outcome;
    if (!IsActive())
        outcome = { .Status = Packets::Status::Unavailable, .Message = "The digital storage is switched off." };
    else if (request.Action == Packets::Action::CraftSource)   // nothing moves, so it does not matter what the player is doing
        outcome = SetCraftSource(request.Count);
    else if (request.Action != Packets::Action::Browse)
    {
        if (IsOwnerBusy())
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
}

DigitalStorage::Outcome DigitalStorage::Execute(Packets::Request const& request)
{
    switch (request.Action)
    {
        case Packets::Action::Store:
            return StoreOne(request.ItemLowGUID);
        case Packets::Action::StoreAll:
            return StoreAll();
        case Packets::Action::Favorite:
            return ToggleFavorite(request.ItemLowGUID);
        case Packets::Action::Merge:
            Restack();
            return {};
        case Packets::Action::Expand:
            return Expand(request.Count);
        default:
            break;
    }

    auto itr = _stacks.find(request.ItemLowGUID);
    if (itr == _stacks.end())
        return Refuse("That item is no longer in your storage.");

    switch (request.Action)
    {
        case Packets::Action::Withdraw:
            return Withdraw(itr, request);
        case Packets::Action::Split:
            return Split(itr, request.Count);
        case Packets::Action::SetTag:
            itr->second.Tag = CleanTag(request.Text);
            _changedStacks.insert(itr->first);
            return {};
        case Packets::Action::Use:
            return Use(itr);
        case Packets::Action::Equip:
            return Equip(itr);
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
    Item* item = nullptr;
    VisitBagItems(_owner, [&](Item* bagItem)
    {
        if (bagItem->GetGUID().GetCounter() == guid)
            item = bagItem;
    });

    if (!item)
        return Refuse("That item is no longer in your bags.");

    if (std::string_view const refusal = GetStoreRefusal(item); !refusal.empty())
        return Refuse(refusal);

    // RefillBags would take it back within a second
    uint32 const entry = item->GetEntry();
    uint32 const left = _owner->GetItemCount(entry) - GetItemCount(entry) - item->GetCount();
    if (left < MIN_CARRIED_AMMO && entry == _owner->GetUInt32Value(PLAYER_AMMO_ID))
        return Refuse("That is the ammunition you are using.");
    if (!left && IsOnActionBar(entry))
        return Refuse("That item is on your action bar.");

    if (!StoreFromBags(item))
        return Refuse("Your storage is full.");

    return {};
}

DigitalStorage::Outcome DigitalStorage::ToggleFavorite(ObjectGuid::LowType guid)
{
    Item const* item = nullptr;
    if (auto itr = _stacks.find(guid); itr != _stacks.end())
        item = itr->second.Object;
    else
        VisitBagItems(_owner, [&](Item const* bagItem)
        {
            if (bagItem->GetGUID().GetCounter() == guid)
                item = bagItem;
        });

    if (!item)
        return Refuse("You do not have that item any more.");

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

DigitalStorage::Outcome DigitalStorage::StoreAll()
{
    std::vector<Item*> items;
    VisitBagItems(_owner, [&](Item* item)
    {
        if (CanLeaveBagsUnasked(item, true))
            items.push_back(item);
    });

    if (items.empty())
        return Refuse("There is nothing to store.");

    bool isFull = false;
    for (Item* item : items)
        isFull |= !StoreFromBags(item);

    return isFull ? Refuse("Your storage is full.") : Outcome();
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
    InventoryResult const result = TakeOut(itr, request.Count, bag, slot, taken);
    return result == EQUIP_ERR_OK ? Outcome() : Refuse(Describe(result));
}

DigitalStorage::Outcome DigitalStorage::Split(StackMap::iterator itr, uint32 count)
{
    Item* item = itr->second.Object;
    if (!count || count >= item->GetCount())
        return Refuse("You cannot split it like that.");

    if (!GetFreeStacks())
        return Refuse("Your storage is full.");

    Item* part = CopyPart(item, count);
    if (!part)
        return Refuse("You cannot split it like that.");

    item->SetCount(item->GetCount() - count);
    MarkChanged(item);
    AddStack(part, itr->second.Tag);
    return {};
}

void DigitalStorage::Restack()
{
    std::vector<ObjectGuid::LowType> guids;
    for (auto const& [entry, stacks] : _stacksByEntry)
        if (stacks.size() > 1)
            guids.insert(guids.end(), stacks.begin(), stacks.end());

    for (ObjectGuid::LowType guid : guids)
    {
        auto itr = _stacks.find(guid);
        Item* item = itr->second.Object;
        uint32 const left = MergeInto(itr->second.Tag, item);
        if (left == item->GetCount())
            continue;

        if (left)
        {
            item->SetCount(left);
            MarkChanged(item);
        }
        else
            DiscardItem(RemoveStack(itr));
    }
}

DigitalStorage::Outcome DigitalStorage::Expand(uint32 quotedPrice)
{
    uint32 const slots = GetNextUpgradeSlots();
    if (!slots)
        return Refuse("Your storage cannot grow any further.");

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
    Item* item = itr->second.Object;
    ItemTemplate const* itemTemplate = item->GetTemplate();
    if (itemTemplate->GetInventoryType() != INVTYPE_NON_EQUIP)
        return Equip(itr);

    if (!IsUsable(itemTemplate) && !itemTemplate->GetPageText())
        return Refuse("That item cannot be used.");

    if (InventoryResult const result = _owner->CanUseItem(item); result != EQUIP_ERR_OK)
        return Refuse(Describe(result));

    if (itemTemplate->HasFlag(ITEM_FLAG_HAS_LOOT) && itemTemplate->GetLockID() && item->IsLocked())
        return Refuse("It is locked. Take it out of the storage first.");

    // One that could not be used the last time is still in the bags. Without this every click would fill another slot.
    // The client goes by the entry too.
    if (_owner->GetItemByEntry(item->GetEntry()))
        return {};

    Item* taken = nullptr;
    return TakeToFreeSlot(itr, 1, taken);
}

DigitalStorage::Outcome DigitalStorage::Equip(StackMap::iterator itr)
{
    Item* item = itr->second.Object;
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
        MoveScope scope(_isMoving);
        uint16 dest;
        InventoryResult const result = _owner->CanEquipItem(NULL_SLOT, dest, item, !item->IsBag());
        // without a free slot for a bag the core says that it cannot be equipped at all
        if (item->IsBag() && (result == EQUIP_ERR_NO_SLOT_AVAILABLE || result == EQUIP_ERR_NOT_EQUIPPABLE))
            return Refuse("All your bag slots are taken.");
        if (result != EQUIP_ERR_OK)
            return Refuse(Describe(result));
    }

    Item* taken = nullptr;
    if (Outcome outcome = TakeToFreeSlot(itr, 0, taken); outcome.Status != Packets::Status::Ok)
        return outcome;

    ObjectGuid const guid = taken->GetGUID();

    WorldPackets::Item::AutoEquipItem packet{ WorldPacket(CMSG_AUTOEQUIP_ITEM) };
    packet.PackSlot = taken->GetBagSlot();
    packet.Slot = taken->GetSlot();
    _owner->GetSession()->HandleAutoEquipItemOpcode(packet);

    taken = _owner->GetItemByGuid(guid);
    return taken && Player::IsInventoryPos(taken->GetPos()) ? Refuse("It could not be equipped and is in your bags now.") : Outcome();
}

DigitalStorage::Outcome DigitalStorage::Sell(StackMap::iterator itr, uint32 count, ObjectGuid vendorGuid)
{
    Creature* vendor = _owner->GetNPCIfCanInteractWith(vendorGuid, UNIT_NPC_FLAG_VENDOR);
    if (!vendor)
        return Refuse("You are too far away from the merchant.");

    if ((vendor->GetCreatureTemplate()->flags_extra & CREATURE_FLAG_EXTRA_NO_SELL_VENDOR) || !itr->second.Object->GetSellPrice(true))
        return Refuse("The merchant does not want that item.");

    Item* taken = nullptr;
    if (Outcome outcome = TakeToFreeSlot(itr, count, taken); outcome.Status != Packets::Status::Ok)
        return outcome;

    WorldPackets::Item::SellItem packet{ WorldPacket(CMSG_SELL_ITEM) };
    packet.VendorGUID = vendorGuid;
    packet.ItemGUID = taken->GetGUID();
    _owner->GetSession()->HandleSellItemOpcode(packet);

    return _owner->GetItemByGuid(packet.ItemGUID) ? Refuse("The merchant did not take it. It is in your bags now.") : Outcome();
}

DigitalStorage::Outcome DigitalStorage::Destroy(StackMap::iterator itr, uint32 count)
{
    Item const* item = itr->second.Object;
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
    _isPagePending = false;

    if (!IsActive())
    {
        _owner->SendDirectMessage(page.Write());
        return;
    }

    page.Capacity = IsUnlimited() ? Packets::UNLIMITED : _capacity;
    page.Used = uint32(_stacks.size());
    page.UpgradeSlots = GetNextUpgradeSlots();
    page.UpgradePrice = page.UpgradeSlots ? sWorld->getIntConfig(CONFIG_DIGITAL_STORAGE_UPGRADE_COST) : 0;

    struct Candidate
    {
        ObjectGuid::LowType Guid;
        Stack const* Stored;
        ItemTemplate const* Template;
        Packets::Category Category;
        std::string Name;
        bool Favorite;
    };

    WorldSession const* session = _owner->GetSession();
    std::wstring search;
    Utf8toWStr(_browse->Search, search);
    wstrToLower(search);

    std::vector<Candidate> candidates;
    candidates.reserve(_stacks.size());
    for (auto const& [guid, stack] : _stacks)
    {
        Candidate candidate{ .Guid = guid, .Stored = &stack, .Template = stack.Object->GetTemplate(), .Category = StoredItemText::GetCategory(stack.Object->GetTemplate()), .Name = GetDisplayName(stack.Object, session),
            .Favorite = _favorites.contains(stack.Object->GetEntry()) };
        if (_browse->Category == Packets::Category::Favorite ? !_favorites.contains(stack.Object->GetEntry()) : _browse->Category != Packets::Category::All && _browse->Category != candidate.Category)
            continue;

        if (!search.empty() && !Utf8FitTo(candidate.Name, search) && !Utf8FitTo(stack.Tag, search) && std::to_string(candidate.Template->GetId()) != _browse->Search)
            continue;

        candidates.push_back(std::move(candidate));
    }

    page.Total = uint32(candidates.size());
    page.Offset = _browse->Offset;
    if (page.Offset >= page.Total)
        page.Offset = page.Total ? (page.Total - 1) / _browse->PageSize * _browse->PageSize : 0;

    auto compare = [this](Candidate const& left, Candidate const& right)
    {
        if (left.Favorite != right.Favorite)
            return left.Favorite;

        switch (_browse->Sort)
        {
            case Packets::SortOrder::Quality:
                if (left.Template->GetQuality() != right.Template->GetQuality())
                    return left.Template->GetQuality() > right.Template->GetQuality();
                break;
            case Packets::SortOrder::Count:
                if (left.Stored->Object->GetCount() != right.Stored->Object->GetCount())
                    return left.Stored->Object->GetCount() > right.Stored->Object->GetCount();
                break;
            case Packets::SortOrder::Category:
                if (left.Category != right.Category)
                    return left.Category < right.Category;
                break;
            case Packets::SortOrder::Tag:
                // without a tag last
                if (left.Stored->Tag != right.Stored->Tag)
                    return left.Stored->Tag.empty() == right.Stored->Tag.empty() ? left.Stored->Tag < right.Stored->Tag : right.Stored->Tag.empty();
                break;
            case Packets::SortOrder::ItemLevel:
                if (left.Template->GetBaseItemLevel() != right.Template->GetBaseItemLevel())
                    return left.Template->GetBaseItemLevel() > right.Template->GetBaseItemLevel();
                break;
            default:
                break;
        }

        return std::tie(left.Name, left.Guid) < std::tie(right.Name, right.Guid);
    };

    std::size_t const end = std::min<std::size_t>(std::size_t(page.Offset) + _browse->PageSize, candidates.size());
    std::ranges::partial_sort(candidates, candidates.begin() + end, compare);

    for (std::size_t i = page.Offset; i < end; ++i)
    {
        Candidate& candidate = candidates[i];
        Item const* item = candidate.Stored->Object;

        Packets::PageRow& row = page.Rows.emplace_back();
        row.ItemLowGUID = candidate.Guid;
        row.Entry = item->GetEntry();
        row.Count = item->GetCount();
        row.Quality = uint8(candidate.Template->GetQuality());
        row.Favorite = candidate.Favorite;
        row.Category = candidate.Category;
        row.InventoryType = uint8(candidate.Template->GetInventoryType());
        row.Soulbound = item->IsSoulBound();
        row.Durability = item->GetUInt32Value(ITEM_FIELD_DURABILITY);
        row.MaxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
        row.Link = GetLink(item, _owner->GetLevel());
        row.Name = std::move(candidate.Name);
        row.Icon = GetIconName(candidate.Template);
        row.Tag = candidate.Stored->Tag;
    }

    _owner->SendDirectMessage(page.Write());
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

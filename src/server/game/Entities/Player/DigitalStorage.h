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

#ifndef TRINITY_DIGITALSTORAGE_H
#define TRINITY_DIGITALSTORAGE_H

#include "DatabaseEnvFwd.h"
#include "DigitalStoragePackets.h"
#include "ItemDefines.h"
#include "ObjectGuid.h"
#include "Optional.h"
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class Bag;
class Item;
class Player;
class WorldSession;
struct ItemTemplate;
enum InventoryResult : uint8;

/// How the storages without bag slots describe an item to the client, which has no object for it.
namespace StoredItemText
{
    std::string GetDisplayName(Item const* item, WorldSession const* session);
    /// Only the "item:..." part.
    std::string GetLink(Item const* item, uint8 level);
    std::string GetIconName(ItemTemplate const* itemTemplate);
    std::string_view Describe(InventoryResult result);
    /// The filter of the window that an item belongs to.
    WorldPackets::DigitalStorage::Category GetCategory(ItemTemplate const* itemTemplate);
}

/// The player sees one inventory without a limit: what is in the bag slots, where one hidden bag takes the place of all others,
/// and what is kept here.
/// Items of a player that have no bag slot. They are the same Item objects as in the bags and count as carried,
/// but they are not in the world and never in the update queue of the player: the queue deletes what has no slot.
class TC_GAME_API DigitalStorage
{
public:
    static constexpr uint32 MAX_STACK_COUNT = 1000;
    static constexpr std::size_t MAX_TAG_LENGTH = 24;
    static constexpr std::size_t MAX_FAVORITES = 1000;
    static constexpr uint32 MIN_CARRIED_AMMO = 10;
    /// The hidden bag. Every character gets one and never sees it.
    static constexpr uint32 INVENTORY_BAG = 996005;

    /// This item stays in its slot, because the caller still needs it there.
    class TC_GAME_API KeepInBags
    {
    public:
        KeepInBags(DigitalStorage& storage, Item const* item) : _items(storage._keptItems) { _items->push_back(item); }
        ~KeepInBags() { _items->pop_back(); }

        KeepInBags(KeepInBags const&) = delete;
        KeepInBags& operator=(KeepInBags const&) = delete;

    private:
        std::shared_ptr<std::vector<Item const*>> _items;   ///< a script can log the player out meanwhile
    };

    explicit DigitalStorage(Player* owner);
    ~DigitalStorage();

    DigitalStorage(DigitalStorage const&) = delete;
    DigitalStorage& operator=(DigitalStorage const&) = delete;

    void LoadFromDB(PreparedQueryResult capacity, PreparedQueryResult items, PreparedQueryResult favorites);
    void SaveToDB(CharacterDatabaseTransaction trans);
    static void DeleteFromDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid);

    // What the player carries here. Nothing while the storage is switched off.
    uint32 GetItemCount(uint32 entry, Item const* skipItem = nullptr) const;
    uint32 GetItemCountWithLimitCategory(uint32 limitCategory, Item const* skipItem) const;
    bool HasTotemCategory(uint32 totemCategory) const;
    bool HasDamagedItems() const;
    /// Returns the destroyed amount.
    uint32 DestroyItemCount(uint32 entry, uint32 count);

    WorldPackets::DigitalStorage::CraftSource GetCraftSource() const { return _craftSource; }

    /// Moves items out of the bags until this amount fits. Returns true if at least one slot became free.
    bool MakeRoom(ItemTemplate const* incoming, uint32 count, Item const* incomingItem, bool acceptLess);

    bool Contains(Item const* item) const;
    /// Has to be called after changing a stored item, instead of Item::SetState.
    void MarkChanged(Item* item);

    template<typename Visitor>
    void VisitItems(Visitor const& visit) const
    {
        for (auto const& [guid, stack] : _stacks)
            visit(stack.Object);
    }

    // Also the rules of the account bank
    /// Returns why the item has to stay in the bags, or an empty text.
    std::string_view GetStoreRefusal(Item const* item, bool isForBank = false) const;
    static bool CanMerge(Item const* into, Item const* from);
    /// Item::CloneItem leaves out enchantments, charges, durability and text.
    Item* CopyPart(Item const* source, uint32 count) const;
    bool IsOwnerBusy(bool allowTrade = false) const;

    void Update();
    /// What the player took out of a bank or the storage is not put away again: materials until the player tidies up or
    /// stores them. When others need room nothing of it goes for a short while, and after that it goes last.
    void KeepWithdrawn(uint32 entry);
    /// The client forgets everything when it leaves the world.
    void OnClientEnteredWorld();
    void HandleRequest(WorldPackets::DigitalStorage::Request const& request);
    void SetMailbox(ObjectGuid guid) { _mailbox = guid; }

private:
    struct Stack
    {
        Item* Object = nullptr;
        std::string Tag;
    };

    struct Browse
    {
        uint32 Offset = 0;
        uint8 PageSize = 0;
        WorldPackets::DigitalStorage::Category Category = WorldPackets::DigitalStorage::Category::All;
        WorldPackets::DigitalStorage::SortOrder Sort = WorldPackets::DigitalStorage::SortOrder::Name;
        std::string Search;
    };

    /// What a request ended with. The message is empty if all went well.
    struct Outcome
    {
        WorldPackets::DigitalStorage::Status Status = WorldPackets::DigitalStorage::Status::Ok;
        std::string Message;
    };

    enum class BagResult : uint8
    {
        Moved,                                              ///< all of it, or a part when no moves are left
        NoPlace,                                            ///< too many items have to stay in a slot
        Later
    };

    using StackMap = std::unordered_map<ObjectGuid::LowType, Stack>;

    static Outcome Refuse(std::string_view message);

    bool IsActive() const;
    /// The size that was bought is kept meanwhile, for when there is a limit again.
    static bool IsUnlimited();
    uint32 GetFreeStacks() const;
    uint32 GetNextUpgradeSlots() const;

    // Rules
    bool IsOnActionBar(uint32 entry) const;
    bool IsUsedBySpell(Item const* item) const;
    /// For items the player did not point at.
    bool CanLeaveBagsUnasked(Item const* item, bool allowUsable) const;
    bool WasJustWithdrawn(uint32 entry) const;
    /// For an item in the bags or on the keyring. Worn items and the hidden bag are not found.
    Item* FindCarried(ObjectGuid::LowType guid) const;
    /// How much of an item from the bags goes into stacks that are already here.
    uint32 GetRoomInStacks(Item const* item) const;

    // Moves. All of them leave the player and the storage in a state that can be saved.
    void AddStack(Item* item, std::string tag);
    Item* RemoveStack(StackMap::iterator itr);
    /// The item is gone for the player and is deleted from the database with the next save.
    void DiscardItem(Item* item);
    /// Adds this amount of the item to a stored one that is the same. Returns what is left of it.
    uint32 FillUp(Item* target, Item const* item, uint32 count);
    /// Returns what is left of the item after filling up the stacks that are the same.
    uint32 MergeInto(std::string_view tag, Item const* item);
    bool StoreFromBags(Item* item);
    /// Takes at most one normal stack. If it does not fit, nothing has changed.
    InventoryResult TakeOut(StackMap::iterator itr, uint32 count, uint8 bag, uint8 slot, Item*& taken);
    /// For actions of the normal item handlers, they need the item alone in a slot.
    Outcome TakeToFreeSlot(StackMap::iterator itr, uint32 count, Item*& taken);
    void DestroyPart(StackMap::iterator itr, uint32 count);
    /// Brings back what the player has at hand: ammunition and items on the action bars.
    void RefillBags();
    void OnContentChanged();

    // One inventory
    /// The hidden bag can only be used if the world database knows it.
    static bool IsInventoryBagKnown();
    Bag* GetInventoryBag() const;
    bool EquipInventoryBag();
    /// Puts away what belongs in the storage and in the hidden bag. Does a part of it if there is a lot.
    void Tidy();
    /// Stops when no moves are left. Returns false if the storage was full.
    bool StoreMaterials(uint32& moves);
    /// Empties a worn bag and takes it off.
    BagResult PutAwayBag(Bag* bag, uint32& moves);
    /// Once per login.
    void ExplainWornBags();
    std::vector<uint16> GetFreePlaces(Bag const* except) const;
    /// The client gets the item as a new one, else it would keep the old slot for an item that is on the cursor.
    void LiftItem(Item* item);
    bool MoveTo(Item* item, uint16 place);

    // Requests
    Outcome Execute(WorldPackets::DigitalStorage::Request const& request);
    Outcome StoreOne(ObjectGuid::LowType guid);
    /// For an item in the storage or in the bags.
    Outcome ToggleFavorite(ObjectGuid::LowType guid);
    Outcome TidyUp();
    Outcome Withdraw(StackMap::iterator itr, WorldPackets::DigitalStorage::Request const& request);
    Outcome Split(StackMap::iterator itr, uint32 count);
    void Restack();
    Outcome Expand(uint32 quotedPrice);
    Outcome SetCraftSource(uint32 source);
    Outcome Use(StackMap::iterator itr);
    Outcome Equip(StackMap::iterator itr);
    Outcome Sell(StackMap::iterator itr, uint32 count, ObjectGuid vendorGuid);
    Outcome Destroy(StackMap::iterator itr, uint32 count);

    // Messages
    void SendPage(uint32 requestId, Outcome const& outcome);
    void SendCounts();
    bool IsRequestTooSoon();

    Player* const _owner;
    uint32 _capacity;
    WorldPackets::DigitalStorage::CraftSource _craftSource;
    bool _isLoaded;
    bool _areSettingsChanged;
    bool _isMoving;                                         ///< no overflow while the storage itself moves items
    std::shared_ptr<std::vector<Item const*>> const _keptItems;

    StackMap _stacks;
    std::map<uint32 /*entry*/, std::vector<ObjectGuid::LowType>> _stacksByEntry;
    std::unordered_map<uint32 /*entry*/, uint32 /*ms*/> _withdrawTimes;
    std::unordered_set<uint32 /*entry*/> _takenOut;         ///< by the player, so these materials stay in the bags
    bool _areWornBagsExplained;
    ObjectGuid _mailbox;                                    ///< the last one the player opened
    /// Entries that come first in the list. The mark is not on the item, so it survives every move.
    std::unordered_set<uint32> _favorites;

    // Changes since the last save
    std::unordered_set<ObjectGuid::LowType> _changedStacks;
    std::unordered_set<ObjectGuid::LowType> _removedStacks;
    std::unordered_set<ObjectGuid::LowType> _discardedItems;
    std::unordered_set<uint32 /*entry*/> _changedFavorites;

    /// Merged and destroyed items. Callers of the item functions can still hold them, so they live until the next update.
    std::vector<Item*> _garbage;

    // Client
    bool _isAnnounced;
    bool _isPagePending;
    bool _areCountsPending;
    bool _areFavoritesPending;
    bool _isCraftSourcePending;
    Optional<Browse> _browse;
    Optional<std::vector<WorldPackets::DigitalStorage::StoredCount>> _sentCounts;
    uint32 _lastRefillTime;
    uint32 _requestWindowStart;
    uint32 _requestsInWindow;
};

#endif // TRINITY_DIGITALSTORAGE_H

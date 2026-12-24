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

#ifndef TRINITY_ACCOUNTBANK_H
#define TRINITY_ACCOUNTBANK_H

#include "AccountBankPackets.h"
#include "DatabaseEnvFwd.h"
#include "ObjectGuid.h"
#include <array>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class Item;
class Player;
enum InventoryResult : uint8;

/// The bank that all characters of a game account share, in place of the bank of each character. An account has one character online at most, so that one holds
/// the items. They are the same Item objects as in the bags, but not in the world, nobody owns them and they do not
/// count as carried.
class TC_GAME_API AccountBank
{
public:
    static constexpr uint8 SLOTS_PER_TAB = 252;
    /// The bank gets another tab whenever the last one is used. This is over a million slots, only there to refuse nonsense in the database.
    static constexpr uint16 MAX_TABS = 4000;

    explicit AccountBank(Player* owner);
    ~AccountBank();

    AccountBank(AccountBank const&) = delete;
    AccountBank& operator=(AccountBank const&) = delete;

    void LoadFromDB(PreparedQueryResult result);
    void SaveToDB(CharacterDatabaseTransaction trans);
    /// What is bound to a deleted character goes with it, unless every character may take it.
    static void HandleCharacterDeleted(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid);

    /// Has to be called after changing an item in here, instead of Item::SetState.
    void MarkChanged(Item* item);

    template<typename Visitor>
    void VisitItems(Visitor const& visit) const
    {
        for (Tab const& tab : _tabs)
            for (Slot const& slot : tab)
                if (slot.Object)
                    visit(slot.Object);
    }

    /// While it is, the bank of the character itself can only be emptied.
    bool IsActive() const;
    bool IsIntoOldBank(uint16 src, uint16 dst) const;
    /// The same for two items that change places. Joining a stack outside the old bank is no such change.
    InventoryResult CheckOldBankSwap(uint16 src, uint16 dst) const;

    void Update();
    /// The client forgets everything when it leaves the world.
    void OnClientEnteredWorld();
    void HandleRequest(WorldPackets::AccountBank::Request const& request, bool isAtBanker);
    /// Moves what the character still has in its own bank to this one. What has no place here stays where it is.
    void TakeOverOldBank();

    /// What the owner can take, as far as crafting may use it from here.
    uint32 GetReagentCount(uint32 entry) const;
    /// Returns how many there were to destroy.
    uint32 DestroyReagents(uint32 entry, uint32 count);

private:
    struct Slot
    {
        Item* Object = nullptr;
        ObjectGuid::LowType BoundTo = 0;                    ///< the only character that can take it, 0: everyone
        bool IsBlocked = false;                             ///< an item that could not be loaded still has this place in the database
    };

    using Tab = std::array<Slot, SLOTS_PER_TAB>;

    /// What a request ended with. The message is empty if all went well.
    struct Outcome
    {
        WorldPackets::AccountBank::Status Status = WorldPackets::AccountBank::Status::Ok;
        std::string Message;
    };

    /// Where an item goes: into stacks that are the same, and the rest into a free slot.
    struct Plan
    {
        struct Part
        {
            Slot* Target = nullptr;
            uint32 Count = 0;
        };

        std::vector<Part> Parts;
        uint32 Total = 0;
        std::string_view Refusal;                           ///< empty if there is a place

        void Add(Slot& target, uint32 count);
    };

    static Outcome Refuse(std::string_view message);

    bool IsUsedForCrafting() const;
    std::string_view GetStoreRefusal(Item const* item) const;
    bool CanTake(Slot const& slot) const;

    /// Returns nullptr if there is no such place.
    Slot* GetSlot(uint16 tab, uint8 slot);
    /// Keeps one empty tab behind the last one in use. Returns how many tabs the client can see.
    uint16 GrowTabs();
    /// Returns nullptr if the item is not in the place where the client saw it.
    Slot* FindSource(WorldPackets::AccountBank::Request const& request);

    static uint32 GetRoomInStack(Slot const& into, Item const* item, ObjectGuid::LowType boundTo);
    /// Without a slot it goes anywhere in the bank.
    Plan MakePlan(uint16 destTab, uint8 destSlot, Slot const& source, uint32 count);
    void MarkTabChanged(Slot const* slot);

    void OnItemChanged(ObjectGuid::LowType guid);

    // Moves. All of them leave the player and the bank in a state that can be saved.
    void Put(Slot& target, Item* item, ObjectGuid::LowType boundTo);
    Item* Clear(Slot& slot);
    /// The item is in no slot any more and is deleted from the database with the next save.
    void Discard(Item* item);
    void Carry(Plan const& plan, Item* item, ObjectGuid::LowType boundTo);
    /// For an item in the bags or in the digital storage. Returns why nothing has moved, or an empty text.
    std::string_view PutIn(Item* item, uint32 count, uint16 destTab, uint8 destSlot);
    /// All of it, or what a copy was made of.
    void TakeOut(Slot& source, uint32 count);
    /// For more than a slot of the bags can hold. Returns false, and moves nothing, if it cannot be stored.
    bool MoveToStorage(Slot& source, uint32 count);
    /// Returns false, and moves nothing, if there is no place for all of it.
    bool TakeOver(Item* item);

    // Requests
    Outcome Execute(WorldPackets::AccountBank::Request const& request);
    Outcome Deposit(WorldPackets::AccountBank::Request const& request);
    Outcome Withdraw(WorldPackets::AccountBank::Request const& request);
    Outcome Move(WorldPackets::AccountBank::Request const& request);
    Outcome Sort();
    Outcome DepositMaterials();

    void ForgetCharacter(ObjectGuid::LowType playerGuid, bool keepItems);
    void SendReagentCounts();
    void SendTab(uint32 requestId, uint16 tabId, Outcome const& outcome);
    bool IsRequestTooSoon();

    Player* const _owner;
    bool _isLoaded;
    std::deque<Tab> _tabs;                                  ///< a deque, because slots are pointed at while it grows
    std::set<uint16> _changedTabs;                          ///< by the request that is carried out

    // Changes since the last save
    std::unordered_set<ObjectGuid::LowType> _changedItems;  ///< also those that left
    std::unordered_set<ObjectGuid::LowType> _discardedItems;

    // Client
    bool _isAnnounced;
    bool _isOldBankChecked;
    bool _areCountsPending;
    bool _isSentForCrafting = false;
    std::map<uint32 /*entry*/, uint32 /*count*/> _sentCounts;
    uint32 _requestWindowStart;
    uint32 _requestsInWindow;
};

#endif // TRINITY_ACCOUNTBANK_H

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

#ifndef TRINITY_BAG_H
#define TRINITY_BAG_H

// (CONTAINER_END - CONTAINER_FIELD_SLOT_1) / 2. The original client knows 36 slots, ours has the same size as the server.
// Slot 255 is NULL_SLOT, so 254 is the last size that leaves every slot number of a bag usable in an uint8 loop.
#define MAX_BAG_SIZE 254

#include "Item.h"

static_assert(CONTAINER_END - CONTAINER_FIELD_SLOT_1 == MAX_BAG_SIZE * 2, "Every bag slot needs an update field");

class TC_GAME_API Bag : public Item
{
    public:
        Bag();
        ~Bag();

        void AddToWorld() override;
        void RemoveFromWorld() override;

        /// Also takes over the number of slots, but keeps slots that hold an item.
        bool SyncWithTemplate() override;
        /// Number of slots up to and including the last one that holds an item.
        uint32 GetOccupiedSize() const;

        bool Create(ObjectGuid::LowType guidlow, uint32 itemid, Player const* owner) override;

        void StoreItem(uint8 slot, Item* pItem, bool update);
        void RemoveItem(uint8 slot, bool update);

        Item* GetItemByPos(uint8 slot) const;
        uint32 GetItemCount(uint32 item, Item* eItem = nullptr) const;
        uint32 GetItemCountWithLimitCategory(uint32 limitCategory, Item* skipItem = nullptr) const;

        uint8 GetSlotByItemGUID(ObjectGuid guid) const;
        bool IsEmpty() const;
        uint32 GetFreeSlots() const;
        uint32 GetBagSize() const { return GetUInt32Value(CONTAINER_FIELD_NUM_SLOTS); }

        // DB operations
        // overwrite virtual Item::SaveToDB
        void SaveToDB(CharacterDatabaseTransaction trans) override;
        // overwrite virtual Item::LoadFromDB
        bool LoadFromDB(ObjectGuid::LowType guid, ObjectGuid owner_guid, Field* fields, uint32 entry) override;
        // overwrite virtual Item::DeleteFromDB
        void DeleteFromDB(CharacterDatabaseTransaction trans) override;

        void BuildCreateUpdateBlockForPlayer(UpdateData* data, Player* target) const override;

        std::string GetDebugInfo() const override;

    protected:
        void SetBagSize(uint32 numSlots) { SetUInt32Value(CONTAINER_FIELD_NUM_SLOTS, numSlots); }
        void SetSlot(uint32 slot, ObjectGuid guid) { SetGuidValue(CONTAINER_FIELD_SLOT_1 + slot * 2, guid); }

        // Bag Storage space
        Item* m_bagslot[MAX_BAG_SIZE];
};

inline Item* NewItemOrBag(ItemTemplate const* proto)
{
    return (proto->GetInventoryType() == INVTYPE_BAG) ? new Bag : new Item;
}

#endif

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

#ifndef DigitalStoragePackets_h__
#define DigitalStoragePackets_h__

#include "InventoryArrangement.h"
#include "Packet.h"
#include "ObjectGuid.h"
#include <unordered_set>
#include <vector>

/// Not part of the original protocol: client and server were extended together. Text is UTF-8 and zero-terminated.
namespace WorldPackets
{
    namespace DigitalStorage
    {
        constexpr uint8 PROTOCOL_VERSION = 3;
        constexpr std::size_t MAX_TEXT_LENGTH = 80;
        constexpr uint32 UNLIMITED = 0xFFFFFFFF;            ///< as the capacity of a page

        enum class Action : uint8
        {
            Browse      = 0,
            Store       = 1,
            StoreAll    = 2,
            Withdraw    = 3,
            Split       = 4,
            Merge       = 5,
            Expand      = 6,
            Favorite    = 7,
            Retired     = 8,                                ///< was SetTag, always refused
            Use         = 9,
            Equip       = 10,
            Sell        = 11,
            Destroy     = 12,
            CraftSource = 13,                               ///< the count is a CraftSource
            Place       = 14,                               ///< the count is the slot, the bag the group
            SetGroup    = 15,                               ///< the count is the group, 0 for none
            SaveGroup   = 16,                               ///< the count is the group, 0 for a new one. Without a text it is deleted
            MoveGroup   = 17,                               ///< the count is the group, the item GUID the one it goes in front of, 0: last
            KeepOrder   = 18,                               ///< the sort of the request gives every item a new slot
            SellJunk    = 19,

            Max
        };

        /// Where crafting takes its materials from first. The others follow in this order: bags, storage, account bank.
        enum class CraftSource : uint8
        {
            Bags        = 0,
            Storage     = 1,
            AccountBank = 2,

            Max
        };

        enum class Category : uint8
        {
            All         = 0,
            Equipment   = 1,
            Consumable  = 2,
            Material    = 3,
            Other       = 4,
            Favorite    = 5,
            New         = 6,
            Quest       = 7,

            Max
        };

        enum class SortOrder : uint8
        {
            Name        = 0,
            Quality     = 1,
            Count       = 2,
            Type        = 3,
            Retired     = 4,                                ///< was the tag, not valid any more
            ItemLevel   = 5,
            Own         = 6,                                ///< the slots the player chose

            Max
        };

        enum class Status : uint8
        {
            Ok          = 0,
            Unavailable = 1,
            Busy        = 2,
            Refused     = 3
        };

        enum class RequestFlags : uint8
        {
            None        = 0,
            Reverse     = 1,
            NoGaps      = 2,                                ///< no rows for empty slots
            NewLast     = 4                                 ///< new items go behind the last one, not to the first empty slot
        };

        class Request final : public ClientPacket
        {
        public:
            explicit Request(WorldPacket&& packet) : ClientPacket(CMSG_DIGITAL_STORAGE, std::move(packet)) { }

            void Read() override;

            bool IsValid() const;
            bool HasFlag(RequestFlags flag) const { return (uint8(Flags) & uint8(flag)) != 0; }

            uint8 Version = 0;
            DigitalStorage::Action Action = DigitalStorage::Action::Browse;
            uint32 RequestID = 0;                           ///< never 0, that marks a page nobody asked for
            uint32 ItemLowGUID = 0;
            uint32 Count = 0;                               ///< the quoted price for Expand, the entry for Use and Equip without a GUID
            uint32 Offset = 0;
            uint8 PageSize = 0;
            DigitalStorage::Category Category = DigitalStorage::Category::All;
            SortOrder Sort = SortOrder::Name;
            uint8 DestBag = 0;
            uint8 DestSlot = 0;
            ObjectGuid Target;                              ///< vendor for Sell, unit for Use
            std::string Text;                               ///< the name for SaveGroup
            std::string Search;
            RequestFlags Flags = RequestFlags::None;
        };

        class Hello final : public ServerPacket
        {
        public:
            Hello() : ServerPacket(SMSG_DIGITAL_STORAGE, 3) { }

            WorldPacket const* Write() override;

            bool Enabled = false;
        };

        struct PageRow
        {
            uint32 ItemLowGUID = 0;                         ///< 0: an empty slot, then nothing else is sent
            uint32 Entry = 0;
            uint32 Count = 0;
            uint8 Quality = 0;
            bool Favorite = false;
            DigitalStorage::Category Category = DigitalStorage::Category::Other;
            uint8 InventoryType = 0;
            bool Soulbound = false;
            uint32 Durability = 0;
            uint32 MaxDurability = 0;
            std::string Link;                               ///< only the "item:..." part
            std::string Name;
            std::string Icon;
            uint32 NewSerial = 0;                           ///< higher for what was received later, 0: not new
            uint32 Slot = 0;                                ///< in its group
        };

        /// How much of the filtered list belongs to a group. The parts follow each other in the list.
        struct PagePart
        {
            uint8 GroupId = 0;                              ///< 0: what is in no group
            uint32 Rows = 0;                                ///< with the empty slots
            uint32 Items = 0;
        };

        class Page final : public ServerPacket
        {
        public:
            Page() : ServerPacket(SMSG_DIGITAL_STORAGE, 8 * 1024) { }

            WorldPacket const* Write() override;

            uint32 RequestID = 0;
            uint32 Capacity = 0;
            uint32 Used = 0;
            uint32 Total = 0;                               ///< rows after filters
            uint32 Offset = 0;
            uint32 UpgradePrice = 0;
            uint32 UpgradeSlots = 0;                        ///< 0: as large as it gets
            DigitalStorage::Status Status = DigitalStorage::Status::Ok;
            std::string Message;
            std::vector<PageRow> Rows;                      ///< at most 255
            uint32 Items = 0;                               ///< after filters, without the empty slots
            std::vector<PagePart> Parts;
        };

        /// The stored items are not what they were. A window that is open asks for its page again.
        class Changed final : public ServerPacket
        {
        public:
            Changed() : ServerPacket(SMSG_DIGITAL_STORAGE, 2) { }

            WorldPacket const* Write() override;
        };

        /// The groups in the order of the list.
        class Arrangement final : public ServerPacket
        {
        public:
            Arrangement(bool hasOwnOrder, std::vector<InventoryArrangement::Group> const& groups)
                : ServerPacket(SMSG_DIGITAL_STORAGE, 4 + groups.size() * 16), HasOwnOrder(hasOwnOrder), Groups(groups) { }

            WorldPacket const* Write() override;

            bool HasOwnOrder;
            std::vector<InventoryArrangement::Group> const& Groups;
        };

        struct StoredCount
        {
            uint32 Entry = 0;
            uint32 Count = 0;
            uint32 TotemCategory = 0;

            bool operator==(StoredCount const& right) const = default;
        };

        class Counts final : public ServerPacket
        {
        public:
            explicit Counts(std::vector<StoredCount> const& entries) : ServerPacket(SMSG_DIGITAL_STORAGE, 4 + entries.size() * 12), Entries(entries) { }

            WorldPacket const* Write() override;

            std::vector<StoredCount> const& Entries;
        };

        class Crafting final : public ServerPacket
        {
        public:
            explicit Crafting(CraftSource source) : ServerPacket(SMSG_DIGITAL_STORAGE, 3), Source(source) { }

            WorldPacket const* Write() override;

            CraftSource Source;
        };

        /// All of them, after every change.
        class Favorites final : public ServerPacket
        {
        public:
            explicit Favorites(std::unordered_set<uint32> const& entries) : ServerPacket(SMSG_DIGITAL_STORAGE, 4 + entries.size() * 4), Entries(entries) { }

            WorldPacket const* Write() override;

            std::unordered_set<uint32> const& Entries;
        };
    }
}

#endif // DigitalStoragePackets_h__

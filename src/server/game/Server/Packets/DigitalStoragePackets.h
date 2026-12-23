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

#include "Packet.h"
#include "ObjectGuid.h"
#include <unordered_set>
#include <vector>

/// Not part of the original protocol: client and server were extended together. Text is UTF-8 and zero-terminated.
namespace WorldPackets
{
    namespace DigitalStorage
    {
        constexpr uint8 PROTOCOL_VERSION = 1;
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
            SetTag      = 8,
            Use         = 9,
            Equip       = 10,
            Sell        = 11,
            Destroy     = 12,
            CraftSource = 13,                               ///< the count is a CraftSource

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

            Max
        };

        enum class SortOrder : uint8
        {
            Name        = 0,
            Quality     = 1,
            Count       = 2,
            Category    = 3,
            Tag         = 4,
            ItemLevel   = 5,

            Max
        };

        enum class Status : uint8
        {
            Ok          = 0,
            Unavailable = 1,
            Busy        = 2,
            Refused     = 3
        };

        class Request final : public ClientPacket
        {
        public:
            explicit Request(WorldPacket&& packet) : ClientPacket(CMSG_DIGITAL_STORAGE, std::move(packet)) { }

            void Read() override;

            bool IsValid() const;

            uint8 Version = 0;
            DigitalStorage::Action Action = DigitalStorage::Action::Browse;
            uint32 RequestID = 0;                           ///< never 0, that marks a page nobody asked for
            uint32 ItemLowGUID = 0;
            uint32 Count = 0;                               ///< the quoted price for Expand
            uint32 Offset = 0;
            uint8 PageSize = 0;
            DigitalStorage::Category Category = DigitalStorage::Category::All;
            SortOrder Sort = SortOrder::Name;
            uint8 DestBag = 0;
            uint8 DestSlot = 0;
            ObjectGuid Target;                              ///< vendor for Sell, unit for Use
            std::string Text;                               ///< the tag for SetTag
            std::string Search;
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
            uint32 ItemLowGUID = 0;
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
            std::string Tag;
        };

        class Page final : public ServerPacket
        {
        public:
            Page() : ServerPacket(SMSG_DIGITAL_STORAGE, 8 * 1024) { }

            WorldPacket const* Write() override;

            uint32 RequestID = 0;
            uint32 Capacity = 0;
            uint32 Used = 0;
            uint32 Total = 0;                               ///< after filters
            uint32 Offset = 0;
            uint32 UpgradePrice = 0;
            uint32 UpgradeSlots = 0;                        ///< 0: as large as it gets
            DigitalStorage::Status Status = DigitalStorage::Status::Ok;
            std::string Message;
            std::vector<PageRow> Rows;                      ///< at most 255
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

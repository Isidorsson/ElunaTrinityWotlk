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

#ifndef AccountBankPackets_h__
#define AccountBankPackets_h__

#include "Packet.h"
#include <map>
#include <set>
#include <string>
#include <vector>

namespace WorldPackets
{
    namespace AccountBank
    {
        constexpr uint8 PROTOCOL_VERSION = 2;

        enum class Action : uint8
        {
            Open        = 0,
            Deposit     = 1,
            Withdraw    = 2,
            Move        = 3,
            Sort        = 4,
            DepositMaterials = 5,                           ///< everything the character does not need at hand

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
            explicit Request(WorldPacket&& packet) : ClientPacket(CMSG_ACCOUNT_BANK, std::move(packet)) { }

            void Read() override;

            /// Not whether tabs and slots exist, that is for the bank to say.
            bool IsValid() const;

            uint8 Version = 0;
            AccountBank::Action Action = AccountBank::Action::Open;
            uint32 RequestID = 0;                           ///< never 0
            uint16 View = 0;                                ///< the tab to answer with
            uint16 Tab = 0;
            uint8 Slot = 0;
            uint32 ItemLowGUID = 0;
            uint32 Count = 0;                               ///< 0: all
            uint8 Bag = 0;                                  ///< with BagSlot, both 255: the item has no slot, or any place will do
            uint8 BagSlot = 0;
            uint16 DestTab = 0;
            uint8 DestSlot = 0;                             ///< 255: anywhere in the bank
        };

        class Hello final : public ServerPacket
        {
        public:
            Hello() : ServerPacket(SMSG_ACCOUNT_BANK, 6) { }

            WorldPacket const* Write() override;

            bool Enabled = false;
            uint16 Tabs = 0;
            uint8 SlotsPerTab = 0;
        };

        struct TabRow
        {
            uint8 Slot = 0;
            uint32 ItemLowGUID = 0;
            uint32 Entry = 0;
            uint32 Count = 0;
            uint8 Quality = 0;
            uint8 Category = 0;     ///< of DigitalStorage::Category, for the filters: the client may not know the item
            bool Soulbound = false;
            bool CanTake = false;
            uint32 Durability = 0;
            uint32 MaxDurability = 0;
            std::string Link;                               ///< only the "item:..." part
            std::string Name;
            std::string Icon;
            std::string BoundTo;                            ///< name of a character, or empty
        };

        class Tab final : public ServerPacket
        {
        public:
            Tab() : ServerPacket(SMSG_ACCOUNT_BANK, 8 * 1024) { }

            WorldPacket const* Write() override;

            uint32 RequestID = 0;
            uint16 TabId = 0;
            uint16 Tabs = 0;                                ///< how many there are now: the bank grows
            uint32 Stacks = 0;                              ///< in all tabs
            AccountBank::Status Status = AccountBank::Status::Ok;
            std::string Message;
            std::set<uint16> Changed;                       ///< tabs that are not what they were before the request
            std::vector<TabRow> Rows;                       ///< only filled slots
        };

        /// How much of every item crafting can take from here. All of them, after every change.
        class Counts final : public ServerPacket
        {
        public:
            explicit Counts(std::map<uint32 /*entry*/, uint32 /*count*/> const& entries) : ServerPacket(SMSG_ACCOUNT_BANK, 4 + entries.size() * 8), Entries(entries) { }

            WorldPacket const* Write() override;

            std::map<uint32, uint32> const& Entries;
        };
    }
}

#endif // AccountBankPackets_h__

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

#include "AccountBankPackets.h"

namespace WorldPackets
{
    namespace AccountBank
    {
        enum class MessageType : uint8
        {
            Hello       = 0,
            Tab         = 1,
            Counts      = 2
        };

        void Request::Read()
        {
            _worldPacket >> Version;
            Action = AccountBank::Action(_worldPacket.read<uint8>());
            _worldPacket >> RequestID;
            _worldPacket >> View;
            _worldPacket >> Tab;
            _worldPacket >> Slot;
            _worldPacket >> ItemLowGUID;
            _worldPacket >> Count;
            _worldPacket >> Bag;
            _worldPacket >> BagSlot;
            _worldPacket >> DestTab;
            _worldPacket >> DestSlot;
        }

        bool Request::IsValid() const
        {
            return Version == PROTOCOL_VERSION
                && Action < AccountBank::Action::Max
                && RequestID != 0
                && _worldPacket.rpos() == _worldPacket.size();
        }

        WorldPacket const* Hello::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Hello);
            _worldPacket << uint8(Enabled);
            _worldPacket << uint16(Tabs);
            _worldPacket << uint8(SlotsPerTab);

            return &_worldPacket;
        }

        ByteBuffer& operator<<(ByteBuffer& data, TabRow const& row)
        {
            data << uint8(row.Slot);
            data << uint32(row.ItemLowGUID);
            data << uint32(row.Entry);
            data << uint32(row.Count);
            data << uint8(row.Quality);
            data << uint8(row.Category);
            data << uint8(row.Soulbound);
            data << uint8(row.CanTake);
            data << uint32(row.Durability);
            data << uint32(row.MaxDurability);
            data << row.Link;
            data << row.Name;
            data << row.Icon;
            data << row.BoundTo;

            return data;
        }

        WorldPacket const* Tab::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Tab);
            _worldPacket << uint32(RequestID);
            _worldPacket << uint16(TabId);
            _worldPacket << uint16(Tabs);
            _worldPacket << uint32(Stacks);
            _worldPacket << uint8(Status);
            _worldPacket << Message;
            _worldPacket << uint16(Changed.size());
            for (uint16 tab : Changed)
                _worldPacket << uint16(tab);

            _worldPacket << uint8(Rows.size());
            for (TabRow const& row : Rows)
                _worldPacket << row;

            return &_worldPacket;
        }

        WorldPacket const* Counts::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Counts);
            _worldPacket << uint16(Entries.size());
            for (auto const& [entry, count] : Entries)
            {
                _worldPacket << uint32(entry);
                _worldPacket << uint32(count);
            }

            return &_worldPacket;
        }
    }
}

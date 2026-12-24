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

#include "DigitalStoragePackets.h"

namespace WorldPackets
{
    namespace DigitalStorage
    {
        enum class MessageType : uint8
        {
            Hello       = 0,
            Page        = 1,
            Counts      = 2,
            Favorites   = 3,
            Crafting    = 4,
            Arrangement = 5,
            Changed     = 6
        };

        void Request::Read()
        {
            _worldPacket >> Version;
            if (Version != PROTOCOL_VERSION)
                return;

            Action = DigitalStorage::Action(_worldPacket.read<uint8>());
            _worldPacket >> RequestID;
            _worldPacket >> ItemLowGUID;
            _worldPacket >> Count;
            _worldPacket >> Offset;
            _worldPacket >> PageSize;
            Category = DigitalStorage::Category(_worldPacket.read<uint8>());
            Sort = SortOrder(_worldPacket.read<uint8>());
            _worldPacket >> DestBag;
            _worldPacket >> DestSlot;
            _worldPacket >> Target;
            _worldPacket >> Text;
            _worldPacket >> Search;
            Flags = RequestFlags(_worldPacket.read<uint8>());
        }

        bool Request::IsValid() const
        {
            return Version == PROTOCOL_VERSION
                && Action < DigitalStorage::Action::Max
                && RequestID != 0
                && PageSize != 0
                && Category < DigitalStorage::Category::Max
                && Sort < SortOrder::Max
                && Sort != SortOrder::Retired
                && Text.size() <= MAX_TEXT_LENGTH
                && Search.size() <= MAX_TEXT_LENGTH
                && _worldPacket.rpos() == _worldPacket.size();
        }

        WorldPacket const* Hello::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Hello);
            _worldPacket << uint8(Enabled);

            return &_worldPacket;
        }

        ByteBuffer& operator<<(ByteBuffer& data, PageRow const& row)
        {
            data << uint32(row.ItemLowGUID);
            if (!row.ItemLowGUID)
                return data;

            data << uint32(row.Entry);
            data << uint32(row.Count);
            data << uint8(row.Quality);
            data << uint8(row.Favorite);
            data << uint8(row.Category);
            data << uint8(row.InventoryType);
            data << uint8(row.Soulbound);
            data << uint32(row.Durability);
            data << uint32(row.MaxDurability);
            data << row.Link;
            data << row.Name;
            data << row.Icon;
            data << uint32(row.NewSerial);
            data << uint32(row.Slot);

            return data;
        }

        WorldPacket const* Page::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Page);
            _worldPacket << uint32(RequestID);
            _worldPacket << uint32(Capacity);
            _worldPacket << uint32(Used);
            _worldPacket << uint32(Total);
            _worldPacket << uint32(Offset);
            _worldPacket << uint32(UpgradePrice);
            _worldPacket << uint32(UpgradeSlots);
            _worldPacket << uint8(Status);
            _worldPacket << Message;
            _worldPacket << uint8(Rows.size());
            for (PageRow const& row : Rows)
                _worldPacket << row;

            _worldPacket << uint32(Items);
            _worldPacket << uint8(Parts.size());
            for (PagePart const& part : Parts)
            {
                _worldPacket << uint8(part.GroupId);
                _worldPacket << uint32(part.Rows);
                _worldPacket << uint32(part.Items);
            }

            return &_worldPacket;
        }

        WorldPacket const* Changed::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Changed);

            return &_worldPacket;
        }

        WorldPacket const* Arrangement::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Arrangement);
            _worldPacket << uint8(HasOwnOrder);
            _worldPacket << uint8(Groups.size());
            for (InventoryArrangement::Group const& group : Groups)
            {
                _worldPacket << uint8(group.Id);
                _worldPacket << group.Name;
            }

            return &_worldPacket;
        }

        WorldPacket const* Counts::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Counts);
            _worldPacket << uint16(Entries.size());
            for (StoredCount const& stored : Entries)
            {
                _worldPacket << uint32(stored.Entry);
                _worldPacket << uint32(stored.Count);
                _worldPacket << uint32(stored.TotemCategory);
            }

            return &_worldPacket;
        }

        WorldPacket const* Crafting::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Crafting);
            _worldPacket << uint8(Source);

            return &_worldPacket;
        }

        WorldPacket const* Favorites::Write()
        {
            _worldPacket << uint8(PROTOCOL_VERSION);
            _worldPacket << uint8(MessageType::Favorites);
            _worldPacket << uint16(Entries.size());
            for (uint32 entry : Entries)
                _worldPacket << uint32(entry);

            return &_worldPacket;
        }
    }
}

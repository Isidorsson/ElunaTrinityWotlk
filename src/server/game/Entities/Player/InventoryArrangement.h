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

#ifndef TRINITY_INVENTORYARRANGEMENT_H
#define TRINITY_INVENTORYARRANGEMENT_H

#include "DatabaseEnvFwd.h"
#include "Define.h"
#include "ObjectGuid.h"
#include "Optional.h"
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct ItemTemplate;

/// The order and the groups a player gave the inventory. It only knows what an item is called here, not where it is,
/// so nothing that is moved, worn or put in a bank loses its place.
class TC_GAME_API InventoryArrangement
{
public:
    static constexpr std::size_t MAX_GROUPS = 40;
    static constexpr std::size_t MAX_NAME_LENGTH = 24;
    /// The part of the list with everything that is in no group.
    static constexpr uint8 NO_GROUP = 0;

    /// What has a place of its own. Stacks that can be joined share the place of their entry, everything else has one by its GUID.
    /// One of the two numbers is always 0.
    struct Key
    {
        uint32 Entry = 0;
        ObjectGuid::LowType Item = 0;

        bool operator==(Key const& right) const = default;
    };

    struct Group
    {
        uint8 Id = NO_GROUP;
        std::string Name;
    };

    static bool IsMergeable(ItemTemplate const* itemTemplate);
    static Key GetKey(ItemTemplate const* itemTemplate, ObjectGuid::LowType guid);
    /// Removes what would break links in the chat (|), a character dump (\) or the layout.
    static std::string CleanName(std::string const& text);

    void LoadFromDB(PreparedQueryResult groups, PreparedQueryResult members, PreparedQueryResult places);
    void SaveToDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid);
    static void DeleteFromDB(CharacterDatabaseTransaction trans, ObjectGuid::LowType playerGuid);
    bool HasUnsavedChanges() const;

    // Groups, in the order of the list
    std::vector<Group> const& GetGroups() const { return _groups; }
    bool HasGroup(uint8 id) const { return FindGroup(id) != _groups.end(); }
    uint8 GetGroupOf(uint32 entry) const;
    void SetGroupOf(uint32 entry, uint8 id);
    /// The last one of the list. Returns NO_GROUP if there are too many.
    uint8 AddGroup(std::string name);
    void RenameGroup(uint8 id, std::string name);
    void DeleteGroup(uint8 id);
    /// NO_GROUP: behind all others.
    void MoveGroup(uint8 id, uint8 before);

    // Places
    bool HasOwnOrder() const { return !_places.empty(); }
    Optional<int64> GetPlace(Key key) const;
    /// Behind everything else, and with that at the end of its group too.
    void PlaceLast(Key key);
    void PlaceBefore(Key key, Key other);
    /// These come first from now on. What is not among them follows in the order it had.
    void SetOrder(std::vector<Key> const& keys);

private:
    struct KeyHash
    {
        std::size_t operator()(Key const& key) const { return std::hash<uint64>()(uint64(key.Entry) << 32 | key.Item); }
    };

    std::vector<Group>::const_iterator FindGroup(uint8 id) const;
    void MarkOrderOfGroupsChanged();

    void SetPlace(Key key, int64 position);
    void Renumber();

    std::vector<Group> _groups;
    std::unordered_map<uint32 /*entry*/, uint8> _groupByEntry;
    std::unordered_map<Key, int64, KeyHash> _places;
    std::map<int64, Key> _keysByPlace;

    // Changes since the last save
    std::unordered_set<uint8> _changedGroups;               ///< also those that are gone
    std::unordered_set<uint32 /*entry*/> _changedMembers;   ///< also those that left their group
    std::unordered_set<Key, KeyHash> _changedPlaces;
};

#endif // TRINITY_INVENTORYARRANGEMENT_H

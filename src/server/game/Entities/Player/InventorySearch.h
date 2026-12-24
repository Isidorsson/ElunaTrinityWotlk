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

#ifndef TRINITY_INVENTORYSEARCH_H
#define TRINITY_INVENTORYSEARCH_H

#include "Define.h"
#include <string>
#include <string_view>
#include <vector>

struct ItemTemplate;

/// The text in the search field of the inventory. The windows of the banks know the same words, in Lua.
/// All words have to match. A word is a part of the name, the number of the item, or one that stands for a kind of item.
class TC_GAME_API InventorySearch
{
public:
    struct Subject
    {
        ItemTemplate const* Template = nullptr;
        std::string_view Name;
        bool IsSoulbound = false;
        bool IsNew = false;
        bool IsQuestItem = false;
        bool IsFavorite = false;
        bool IsInEquipmentSet = false;                      ///< only looked at if NeedsEquipmentSets
    };

    using Test = bool (*)(Subject const& subject);

    explicit InventorySearch(std::string_view text);

    bool IsEmpty() const { return _words.empty(); }
    /// To look through the equipment sets for every item takes long, and hardly any search asks for it.
    bool NeedsEquipmentSets() const { return _needsEquipmentSets; }
    bool Matches(Subject const& subject) const;

private:
    struct Word
    {
        std::wstring Text;
        uint32 Entry = 0;                                   ///< 0: not a number
        Test IsKind = nullptr;                              ///< for a word that is known
        wchar_t Comparison = 0;                             ///< for "level>40"
        bool IsItemLevel = false;
        uint32 Level = 0;
    };

    static void ParseLevel(Word& word);
    static bool FitsLevel(Word const& word, ItemTemplate const* itemTemplate);
    static bool IsInName(Word const& word, std::wstring_view name);

    std::vector<Word> _words;
    bool _needsEquipmentSets;
};

/// Where an item goes when the list is sorted by type: the lowest first. Good things come first among those of one type.
TC_GAME_API uint64 GetInventoryTypeOrder(ItemTemplate const* itemTemplate);

#endif // TRINITY_INVENTORYSEARCH_H

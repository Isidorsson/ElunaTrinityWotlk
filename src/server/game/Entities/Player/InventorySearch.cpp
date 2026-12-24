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

#include "InventorySearch.h"
#include "ItemTemplate.h"
#include "StringConvert.h"
#include "Util.h"
#include <algorithm>
#include <cwctype>
#include <unordered_map>

namespace
{
    using Subject = InventorySearch::Subject;

    constexpr uint32 ANY_SUBCLASS = 0xFFFFFFFF;

    constexpr uint32 Of(uint32 subClass)
    {
        return 1u << (subClass % 32);
    }

    template<uint32 Class, uint32 SubClasses = ANY_SUBCLASS>
    bool IsClass(Subject const& subject)
    {
        return subject.Template->GetClass() == Class && (SubClasses & Of(subject.Template->GetSubClass()));
    }

    /// For words that players use for two kinds, such as "cloth": what is made of it and the material.
    template<InventorySearch::Test First, InventorySearch::Test Second>
    bool IsEither(Subject const& subject)
    {
        return First(subject) || Second(subject);
    }

    template<uint32 Quality>
    bool HasQuality(Subject const& subject)
    {
        return subject.Template->GetQuality() == Quality;
    }

    template<InventoryType... Types>
    bool GoesTo(Subject const& subject)
    {
        return ((subject.Template->GetInventoryType() == Types) || ...);
    }

    bool IsKey(Subject const& subject)
    {
        return subject.Template->GetClass() == ITEM_CLASS_KEY || (subject.Template->GetBagFamily() & BAG_FAMILY_MASK_KEYS);
    }

    bool BindsWhenEquipped(Subject const& subject)
    {
        return subject.Template->GetBonding() == BIND_WHEN_EQUIPED && !subject.IsSoulbound;
    }

    bool IsSoulbound(Subject const& subject) { return subject.IsSoulbound; }
    bool IsNew(Subject const& subject) { return subject.IsNew; }
    bool IsFavorite(Subject const& subject) { return subject.IsFavorite; }
    bool IsQuestItem(Subject const& subject) { return subject.IsQuestItem; }
    bool IsInEquipmentSet(Subject const& subject) { return subject.IsInEquipmentSet; }

    constexpr InventorySearch::Test IS_CLOTH = IsEither<IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_CLOTH)>, IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_CLOTH)>>;
    constexpr InventorySearch::Test IS_LEATHER = IsEither<IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_LEATHER)>, IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_LEATHER)>>;
    constexpr InventorySearch::Test IS_SHIELD = IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_SHIELD) | Of(ITEM_SUBCLASS_ARMOR_BUCKLER)>;
    constexpr InventorySearch::Test IS_AXE = IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_AXE) | Of(ITEM_SUBCLASS_WEAPON_AXE2)>;
    constexpr InventorySearch::Test IS_MACE = IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_MACE) | Of(ITEM_SUBCLASS_WEAPON_MACE2)>;
    constexpr InventorySearch::Test IS_SWORD = IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_SWORD) | Of(ITEM_SUBCLASS_WEAPON_SWORD2)>;
    constexpr InventorySearch::Test IS_STAFF = IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_STAFF)>;
    constexpr InventorySearch::Test IS_FOOD = IsClass<ITEM_CLASS_CONSUMABLE, Of(ITEM_SUBCLASS_FOOD_DRINK)>;
    constexpr InventorySearch::Test IS_ORE = IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_METAL_STONE)>;
    constexpr InventorySearch::Test IS_BAG = IsEither<IsClass<ITEM_CLASS_CONTAINER>, IsClass<ITEM_CLASS_QUIVER>>;
    constexpr InventorySearch::Test IS_OFF_HAND = GoesTo<INVTYPE_SHIELD, INVTYPE_HOLDABLE, INVTYPE_WEAPONOFFHAND>;
    constexpr InventorySearch::Test IS_TWO_HAND = GoesTo<INVTYPE_2HWEAPON>;
    constexpr InventorySearch::Test IS_RELIC = GoesTo<INVTYPE_RELIC>;

    std::unordered_map<std::wstring_view, InventorySearch::Test> const KnownWords =
    {
        // quality
        { L"junk",       HasQuality<ITEM_QUALITY_POOR> },
        { L"poor",       HasQuality<ITEM_QUALITY_POOR> },
        { L"gray",       HasQuality<ITEM_QUALITY_POOR> },
        { L"grey",       HasQuality<ITEM_QUALITY_POOR> },
        { L"common",     HasQuality<ITEM_QUALITY_NORMAL> },
        { L"white",      HasQuality<ITEM_QUALITY_NORMAL> },
        { L"uncommon",   HasQuality<ITEM_QUALITY_UNCOMMON> },
        { L"green",      HasQuality<ITEM_QUALITY_UNCOMMON> },
        { L"rare",       HasQuality<ITEM_QUALITY_RARE> },
        { L"blue",       HasQuality<ITEM_QUALITY_RARE> },
        { L"epic",       HasQuality<ITEM_QUALITY_EPIC> },
        { L"purple",     HasQuality<ITEM_QUALITY_EPIC> },
        { L"legendary",  HasQuality<ITEM_QUALITY_LEGENDARY> },
        { L"orange",     HasQuality<ITEM_QUALITY_LEGENDARY> },
        { L"artifact",   HasQuality<ITEM_QUALITY_ARTIFACT> },
        { L"heirloom",   HasQuality<ITEM_QUALITY_HEIRLOOM> },

        // where it is worn
        { L"head",       GoesTo<INVTYPE_HEAD> },
        { L"helm",       GoesTo<INVTYPE_HEAD> },
        { L"helmet",     GoesTo<INVTYPE_HEAD> },
        { L"hat",        GoesTo<INVTYPE_HEAD> },
        { L"neck",       GoesTo<INVTYPE_NECK> },
        { L"necklace",   GoesTo<INVTYPE_NECK> },
        { L"amulet",     GoesTo<INVTYPE_NECK> },
        { L"shoulder",   GoesTo<INVTYPE_SHOULDERS> },
        { L"shoulders",  GoesTo<INVTYPE_SHOULDERS> },
        { L"back",       GoesTo<INVTYPE_CLOAK> },
        { L"cloak",      GoesTo<INVTYPE_CLOAK> },
        { L"cape",       GoesTo<INVTYPE_CLOAK> },
        { L"chest",      GoesTo<INVTYPE_CHEST, INVTYPE_ROBE> },
        { L"robe",       GoesTo<INVTYPE_CHEST, INVTYPE_ROBE> },
        { L"shirt",      GoesTo<INVTYPE_BODY> },
        { L"tabard",     GoesTo<INVTYPE_TABARD> },
        { L"wrist",      GoesTo<INVTYPE_WRISTS> },
        { L"wrists",     GoesTo<INVTYPE_WRISTS> },
        { L"bracer",     GoesTo<INVTYPE_WRISTS> },
        { L"bracers",    GoesTo<INVTYPE_WRISTS> },
        { L"hand",       GoesTo<INVTYPE_HANDS> },
        { L"hands",      GoesTo<INVTYPE_HANDS> },
        { L"glove",      GoesTo<INVTYPE_HANDS> },
        { L"gloves",     GoesTo<INVTYPE_HANDS> },
        { L"waist",      GoesTo<INVTYPE_WAIST> },
        { L"belt",       GoesTo<INVTYPE_WAIST> },
        { L"leg",        GoesTo<INVTYPE_LEGS> },
        { L"legs",       GoesTo<INVTYPE_LEGS> },
        { L"pants",      GoesTo<INVTYPE_LEGS> },
        { L"feet",       GoesTo<INVTYPE_FEET> },
        { L"foot",       GoesTo<INVTYPE_FEET> },
        { L"boot",       GoesTo<INVTYPE_FEET> },
        { L"boots",      GoesTo<INVTYPE_FEET> },
        { L"ring",       GoesTo<INVTYPE_FINGER> },
        { L"rings",      GoesTo<INVTYPE_FINGER> },
        { L"finger",     GoesTo<INVTYPE_FINGER> },
        { L"trinket",    GoesTo<INVTYPE_TRINKET> },
        { L"trinkets",   GoesTo<INVTYPE_TRINKET> },
        { L"offhand",    IS_OFF_HAND },
        { L"off-hand",   IS_OFF_HAND },
        { L"twohand",    IS_TWO_HAND },
        { L"two-hand",   IS_TWO_HAND },
        { L"2h",         IS_TWO_HAND },
        { L"ranged",     GoesTo<INVTYPE_RANGED, INVTYPE_RANGEDRIGHT, INVTYPE_THROWN> },

        // armor
        { L"armor",      IsClass<ITEM_CLASS_ARMOR> },
        { L"armour",     IsClass<ITEM_CLASS_ARMOR> },
        { L"cloth",      IS_CLOTH },
        { L"leather",    IS_LEATHER },
        { L"mail",       IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_MAIL)> },
        { L"plate",      IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_PLATE)> },
        { L"shield",     IS_SHIELD },
        { L"shields",    IS_SHIELD },
        { L"relic",      IS_RELIC },
        { L"libram",     IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_LIBRAM)> },
        { L"idol",       IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_IDOL)> },
        { L"totem",      IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_TOTEM)> },
        { L"sigil",      IsClass<ITEM_CLASS_ARMOR, Of(ITEM_SUBCLASS_ARMOR_SIGIL)> },

        // weapons
        { L"weapon",     IsClass<ITEM_CLASS_WEAPON> },
        { L"weapons",    IsClass<ITEM_CLASS_WEAPON> },
        { L"axe",        IS_AXE },
        { L"axes",       IS_AXE },
        { L"mace",       IS_MACE },
        { L"maces",      IS_MACE },
        { L"sword",      IS_SWORD },
        { L"swords",     IS_SWORD },
        { L"dagger",     IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_DAGGER)> },
        { L"daggers",    IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_DAGGER)> },
        { L"staff",      IS_STAFF },
        { L"staves",     IS_STAFF },
        { L"polearm",    IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_POLEARM) | Of(ITEM_SUBCLASS_WEAPON_SPEAR)> },
        { L"fist",       IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_FIST_WEAPON)> },
        { L"bow",        IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_BOW)> },
        { L"crossbow",   IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_CROSSBOW)> },
        { L"gun",        IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_GUN)> },
        { L"wand",       IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_WAND)> },
        { L"thrown",     IsClass<ITEM_CLASS_WEAPON, Of(ITEM_SUBCLASS_WEAPON_THROWN)> },

        // other kinds
        { L"potion",     IsClass<ITEM_CLASS_CONSUMABLE, Of(ITEM_SUBCLASS_POTION)> },
        { L"potions",    IsClass<ITEM_CLASS_CONSUMABLE, Of(ITEM_SUBCLASS_POTION)> },
        { L"elixir",     IsClass<ITEM_CLASS_CONSUMABLE, Of(ITEM_SUBCLASS_ELIXIR)> },
        { L"flask",      IsClass<ITEM_CLASS_CONSUMABLE, Of(ITEM_SUBCLASS_FLASK)> },
        { L"scroll",     IsClass<ITEM_CLASS_CONSUMABLE, Of(ITEM_SUBCLASS_SCROLL)> },
        { L"food",       IS_FOOD },
        { L"drink",      IS_FOOD },
        { L"bandage",    IsClass<ITEM_CLASS_CONSUMABLE, Of(ITEM_SUBCLASS_BANDAGE)> },
        { L"recipe",     IsClass<ITEM_CLASS_RECIPE> },
        { L"recipes",    IsClass<ITEM_CLASS_RECIPE> },
        { L"gem",        IsClass<ITEM_CLASS_GEM> },
        { L"gems",       IsClass<ITEM_CLASS_GEM> },
        { L"herb",       IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_HERB)> },
        { L"herbs",      IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_HERB)> },
        { L"ore",        IS_ORE },
        { L"metal",      IS_ORE },
        { L"meat",       IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_MEAT)> },
        { L"elemental",  IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_ELEMENTAL)> },
        { L"enchanting", IsClass<ITEM_CLASS_TRADE_GOODS, Of(ITEM_SUBCLASS_ENCHANTING)> },
        { L"reagent",    IsClass<ITEM_CLASS_REAGENT> },
        { L"reagents",   IsClass<ITEM_CLASS_REAGENT> },
        { L"glyph",      IsClass<ITEM_CLASS_GLYPH> },
        { L"glyphs",     IsClass<ITEM_CLASS_GLYPH> },
        { L"bag",        IS_BAG },
        { L"bags",       IS_BAG },
        { L"key",        IsKey },
        { L"keys",       IsKey },
        { L"quest",      IsQuestItem },

        // what the player knows about it
        { L"soulbound",  IsSoulbound },
        { L"bound",      IsSoulbound },
        { L"boe",        BindsWhenEquipped },
        { L"new",        IsNew },
        { L"set",        IsInEquipmentSet },
        { L"favorite",   IsFavorite },
        { L"favorites",  IsFavorite },
        { L"favourite",  IsFavorite }
    };

    bool IsLetter(wchar_t letter)
    {
        return letter > L'\x7F' || std::iswalnum(letter);
    }

    enum class TypeGroup : uint8
    {
        Equipment,
        Consumable,
        Material,
        Quest,
        Other
    };

    TypeGroup GetTypeGroup(ItemTemplate const* itemTemplate)
    {
        switch (itemTemplate->GetClass())
        {
            case ITEM_CLASS_WEAPON:
            case ITEM_CLASS_ARMOR:
                return TypeGroup::Equipment;
            case ITEM_CLASS_CONSUMABLE:
                return TypeGroup::Consumable;
            case ITEM_CLASS_TRADE_GOODS:
            case ITEM_CLASS_REAGENT:
            case ITEM_CLASS_GEM:
                return TypeGroup::Material;
            case ITEM_CLASS_QUEST:
                return TypeGroup::Quest;
            default:
                return TypeGroup::Other;
        }
    }

    uint8 GetSlotOrder(InventoryType inventoryType)
    {
        switch (inventoryType)
        {
            case INVTYPE_WEAPON:
            case INVTYPE_2HWEAPON:
            case INVTYPE_WEAPONMAINHAND:
            case INVTYPE_WEAPONOFFHAND:
                return 0;
            case INVTYPE_RANGED:
            case INVTYPE_RANGEDRIGHT:
            case INVTYPE_THROWN:
            case INVTYPE_RELIC:
                return 1;
            case INVTYPE_SHIELD:
            case INVTYPE_HOLDABLE:
                return 2;
            case INVTYPE_HEAD:
                return 3;
            case INVTYPE_NECK:
                return 4;
            case INVTYPE_SHOULDERS:
                return 5;
            case INVTYPE_CLOAK:
                return 6;
            case INVTYPE_CHEST:
            case INVTYPE_ROBE:
                return 7;
            case INVTYPE_WRISTS:
                return 8;
            case INVTYPE_HANDS:
                return 9;
            case INVTYPE_WAIST:
                return 10;
            case INVTYPE_LEGS:
                return 11;
            case INVTYPE_FEET:
                return 12;
            case INVTYPE_FINGER:
                return 13;
            case INVTYPE_TRINKET:
                return 14;
            default:
                return 15;
        }
    }
}

InventorySearch::InventorySearch(std::string_view text) : _needsEquipmentSets(false)
{
    std::wstring all;
    if (!Utf8toWStr(text, all))
        return;

    wstrToLower(all);
    for (std::size_t begin = all.find_first_not_of(L' '); begin != std::wstring::npos;)
    {
        std::size_t const end = std::min(all.find(L' ', begin), all.size());

        Word& word = _words.emplace_back();
        word.Text = all.substr(begin, end - begin);
        if (auto itr = KnownWords.find(word.Text); itr != KnownWords.end())
        {
            word.IsKind = itr->second;
            _needsEquipmentSets |= word.IsKind == &IsInEquipmentSet;
        }
        else if (std::string number; std::ranges::all_of(word.Text, [](wchar_t letter) { return letter >= L'0' && letter <= L'9'; }) && WStrToUtf8(word.Text, number))
            word.Entry = Trinity::StringTo<uint32>(number).value_or(0);
        else
            ParseLevel(word);

        begin = all.find_first_not_of(L' ', end);
    }
}

void InventorySearch::ParseLevel(Word& word)
{
    std::size_t const position = word.Text.find_first_of(L"<>=");
    if (position == std::wstring::npos)
        return;

    std::wstring_view const name = std::wstring_view(word.Text).substr(0, position);
    if (name != L"level" && name != L"ilvl")
        return;

    std::string number;
    if (!WStrToUtf8(std::wstring_view(word.Text).substr(position + 1), number))
        return;

    // without a number it is plain text
    if (Optional<uint32> const level = Trinity::StringTo<uint32>(number))
    {
        word.Comparison = word.Text[position];
        word.IsItemLevel = name == L"ilvl";
        word.Level = *level;
    }
}

bool InventorySearch::FitsLevel(Word const& word, ItemTemplate const* itemTemplate)
{
    uint32 const level = word.IsItemLevel ? itemTemplate->GetBaseItemLevel() : uint32(std::max(itemTemplate->GetRequiredLevel(), 0));
    switch (word.Comparison)
    {
        case L'<':
            return level < word.Level;
        case L'>':
            return level > word.Level;
        case L'=':
            return level == word.Level;
        default:
            return false;
    }
}

bool InventorySearch::IsInName(Word const& word, std::wstring_view name)
{
    if (!word.IsKind)
        return name.find(word.Text) != std::wstring_view::npos;

    // "ring" has to find rings and not everything with "string" in its name
    for (std::size_t position = name.find(word.Text); position != std::wstring_view::npos; position = name.find(word.Text, position + 1))
        if (!position || !IsLetter(name[position - 1]))
            return true;

    return false;
}

bool InventorySearch::Matches(Subject const& subject) const
{
    // The name is only needed for words that nothing else fits
    std::wstring name;
    bool isNameKnown = false;
    return std::ranges::all_of(_words, [&](Word const& word)
    {
        if (word.IsKind && word.IsKind(subject))
            return true;

        if ((word.Entry && word.Entry == subject.Template->GetId()) || FitsLevel(word, subject.Template))
            return true;

        if (!isNameKnown)
        {
            isNameKnown = true;
            if (Utf8toWStr(subject.Name, name))
                wstrToLower(name);
        }

        return IsInName(word, name);
    });
}

uint64 GetInventoryTypeOrder(ItemTemplate const* itemTemplate)
{
    // Kinds of materials and of other things only differ in both numbers: gems and trade goods count from 0 each
    TypeGroup const group = GetTypeGroup(itemTemplate);
    uint16 const kind = group == TypeGroup::Equipment ? GetSlotOrder(itemTemplate->GetInventoryType()) : uint16(itemTemplate->GetClass() << 8 | uint8(itemTemplate->GetSubClass()));

    uint64 order = AsUnderlyingType(group);
    order = order << 16 | kind;
    order = order << 8 | uint8(~uint8(itemTemplate->GetQuality()));
    order = order << 32 | uint32(~itemTemplate->GetBaseItemLevel());
    return order;
}

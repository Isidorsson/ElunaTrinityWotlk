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

#include "LiveReloadItems.h"
#include "AccountBank.h"
#include "Bag.h"
#include "DigitalStorage.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemEnchantmentMgr.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "StringFormat.h"
#include "World.h"
#include "WorldSession.h"

namespace LiveReload
{
    namespace
    {
        // Every client handles all packets of a batch in one frame
        constexpr std::size_t MAX_ITEMS_PER_CLIENT = 500;

        std::string JoinFirst(std::vector<std::string> const& texts)
        {
            constexpr std::size_t MAX_TEXTS = 5;

            std::string result;
            for (std::size_t i = 0; i < std::min(texts.size(), MAX_TEXTS); ++i)
                result += (i ? ", " : "") + texts[i];

            if (texts.size() > MAX_TEXTS)
                result += Trinity::StringFormat(" and {} more", texts.size() - MAX_TEXTS);

            return result;
        }

        struct Column
        {
            char const* Name;
            int64 InDatabase;
            int64 Used;
        };

        /// The columns where validation replaced the value from the database, or an empty text.
        std::string DescribeReplaced(uint32 entry, std::vector<Column> const& columns)
        {
            std::string result;
            for (Column const& column : columns)
                if (column.InDatabase != column.Used)
                    result += Trinity::StringFormat("{}{} {}", result.empty() ? "" : " + ", column.Name, column.InDatabase);

            return result.empty() ? result : Trinity::StringFormat("{} ({})", entry, result);
        }

        std::string DescribeDbcColumns(Field* fields, ItemTemplate const& used)
        {
            return DescribeReplaced(used.ItemId,
            {
                { "class", fields[1].GetUInt8(), used.Class },
                { "SoundOverrideSubclass", fields[3].GetInt8(), used.SoundOverrideSubclass },
                { "displayid", fields[5].GetUInt32(), used.DisplayInfoID },
                { "InventoryType", fields[12].GetUInt8(), used.InventoryType },
                { "Material", fields[108].GetInt8(), used.Material },
                { "sheath", fields[109].GetUInt8(), used.Sheath }
            });
        }

        std::string DescribeInvalidColumns(Field* fields, ItemTemplate const& used)
        {
            return DescribeReplaced(used.ItemId,
            {
                { "subclass", fields[2].GetUInt8(), used.SubClass },
                { "Quality", fields[6].GetUInt8(), used.Quality },
                { "BuyCount", fields[9].GetUInt8(), used.BuyCount },
                { "RequiredSkill", fields[17].GetUInt16(), used.RequiredSkill },
                { "requiredspell", fields[19].GetUInt32(), used.RequiredSpell },
                { "RequiredReputationFaction", fields[22].GetUInt16(), used.RequiredReputationFaction },
                { "maxcount", fields[24].GetInt32(), used.MaxCount },
                { "stackable", fields[25].GetInt32(), used.Stackable },
                { "ContainerSlots", fields[26].GetUInt8(), used.ContainerSlots },
                { "StatsCount", fields[27].GetUInt8(), used.StatsCount },
                { "spellid_1", fields[66].GetInt32(), used.Effects[0].SpellID },
                { "spellid_2", fields[73].GetInt32(), used.Effects[1].SpellID },
                { "spellid_3", fields[80].GetInt32(), used.Effects[2].SpellID },
                { "spellid_4", fields[87].GetInt32(), used.Effects[3].SpellID },
                { "spellid_5", fields[94].GetInt32(), used.Effects[4].SpellID },
                { "RandomProperty", int32(fields[110].GetUInt32()), used.RandomProperty },
                { "RandomSuffix", fields[111].GetInt32(), used.RandomSuffix },
                { "itemset", fields[113].GetUInt32(), used.ItemSet },
                { "BagFamily", fields[117].GetUInt32(), used.BagFamily },
                { "FoodType", fields[134].GetUInt8(), used.FoodType },
                { "ItemLimitCategory", fields[130].GetInt16(), int32(used.ItemLimitCategory) },
                { "HolidayId", fields[131].GetUInt32(), used.HolidayId }
            });
        }

        bool HasSameObtainSpells(ItemTemplate const& left, ItemTemplate const& right)
        {
            auto getSpell = [](ItemEffect const& effect) { return effect.TriggerType == ITEM_SPELLTRIGGER_ON_NO_DELAY_USE ? effect.SpellID : 0; };
            return std::ranges::equal(left.Effects, right.Effects, std::ranges::equal_to(), getSpell, getSpell);
        }

        /// Used charges stay used.
        int32 GetNewCharges(int32 charges, int32 oldMaximum, int32 newMaximum)
        {
            if (charges == oldMaximum)
                return newMaximum;

            if (!newMaximum)
                return charges;

            // Item::GetSellPrice pays by charges / maximum, so more than the maximum or another sign gives a wrong price
            int32 const count = std::min(std::abs(charges), std::abs(newMaximum));
            return newMaximum < 0 ? -count : count;
        }

        /// Everything in slots that are saved with the player: worn, bags, bank, keyring and currencies.
        template<typename Visitor>
        void VisitStoredItems(Player const* player, Visitor const& visit)
        {
            for (uint8 slot = PLAYER_SLOT_START; slot < PLAYER_SLOT_END; ++slot)
            {
                Item* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
                if (!item)
                    continue;

                visit(item);

                if (Bag const* bag = player->GetBagByPos(slot))
                    for (uint32 bagSlot = 0; bagSlot < bag->GetBagSize(); ++bagSlot)
                        if (Item* content = bag->GetItemByPos(bagSlot))
                            visit(content);
            }
        }
    }

    bool ItemReload::Load(Report& report)
    {
        QueryResult result = ObjectMgr::QueryItemTemplates();
        if (!result)
        {
            report.Refused("item_template: the table is empty");
            return false;
        }

        std::size_t const knownRows = sObjectMgr->GetItemTemplateSources().size();
        if (result->GetRowCount() < knownRows / 2)
        {
            report.Refused(Trinity::StringFormat("item_template: only {} of {} rows are left. If an import is still running it is applied when it is done", result->GetRowCount(), knownRows));
            return false;
        }

        LoadNotes notes;
        std::unordered_set<uint32> rows;
        rows.reserve(result->GetRowCount());
        do
        {
            Field* fields = result->Fetch();
            rows.insert(fields[0].GetUInt32());
            LoadRow(fields, notes);
        } while (result->NextRow());

        FindDeletedRows(rows, report);

        if (!notes.NeedsItemDbc.empty())
            report.Refused("item_template: these columns are taken from Item.dbc, change them there: " + JoinFirst(notes.NeedsItemDbc));
        if (!notes.InvalidValues.empty())
            report.Refused("item_template: invalid values were replaced: " + JoinFirst(notes.InvalidValues));
        if (!notes.UnknownScripts.empty())
            report.NeedsRestart("item_template: script names that were not used at startup: " + JoinFirst(notes.UnknownScripts));
        if (!notes.BagTypeChanges.empty())
            report.NeedsRestart("item_template: turning an item into a bag or a bag into an item: " + JoinFirst(notes.BagTypeChanges));
        if (_loaded.empty())
            report.Applied("item_template: no item has changed");

        return true;
    }

    void ItemReload::LoadRow(Field* fields, LoadNotes& notes)
    {
        uint32 const entry = fields[0].GetUInt32();
        ItemTemplateSource const source = ObjectMgr::GetItemTemplateSource(fields);
        ItemTemplateSource const* oldSource = sObjectMgr->GetItemTemplateSource(entry);
        if (oldSource && *oldSource == source)
            return;

        // An item and its new random enchantment group are often saved together, and the group has to be known first
        bool const isRowNew = !oldSource || oldSource->Row != source.Row;
        if (isRowNew && !_randomEnchantsLoaded && (fields[110].GetStringView() != "0" || fields[111].GetStringView() != "0"))
        {
            LoadRandomEnchantmentsTable();
            _randomEnchantsLoaded = true;
        }

        LoadedTemplate& loaded = _loaded[entry];
        loaded.Source = source;
        sObjectMgr->ReadItemTemplate(fields, loaded.Template);
        _changedEntries.insert(entry);

        if (!oldSource || oldSource->DbcColumns != source.DbcColumns)
            if (std::string columns = DescribeDbcColumns(fields, loaded.Template); !columns.empty())
                notes.NeedsItemDbc.push_back(std::move(columns));

        if (isRowNew)
        {
            if (std::string columns = DescribeInvalidColumns(fields, loaded.Template); !columns.empty())
                notes.InvalidValues.push_back(std::move(columns));

            if (std::string const scriptName = fields[132].GetString(); !scriptName.empty() && !loaded.Template.ScriptId)
                notes.UnknownScripts.push_back(Trinity::StringFormat("{} ({})", entry, scriptName));
        }

        // Item::ToBag casts by inventory type, but existing objects keep the class they were created with
        if (ItemTemplate const* live = sObjectMgr->GetItemTemplate(entry))
        {
            if ((live->InventoryType == INVTYPE_BAG) != (loaded.Template.InventoryType == INVTYPE_BAG))
            {
                loaded.Template.InventoryType = live->InventoryType;
                notes.BagTypeChanges.push_back(std::to_string(entry));
            }
        }
    }

    void ItemReload::FindDeletedRows(std::unordered_set<uint32> const& rows, Report& report)
    {
        for (auto const& [entry, source] : sObjectMgr->GetItemTemplateSources())
            if (!rows.contains(entry))
                _deletedEntries.push_back(entry);

        if (_deletedEntries.empty())
            return;

        std::vector<std::string> entries;
        std::ranges::transform(_deletedEntries, std::back_inserter(entries), [](uint32 entry) { return std::to_string(entry); });
        report.NeedsRestart("item_template: deleted items stay usable until then: " + JoinFirst(entries));

        if (std::ranges::find(_deletedEntries, DigitalStorage::INVENTORY_BAG) != _deletedEntries.end())
            report.NeedsRestart(Trinity::StringFormat("item_template: WARNING, {} is the hidden bag that every character keeps the inventory in. Put the row back before the restart "
                "(sql/updates/world/3.3.5/2026_12_24_00_world.sql), else the bag of every character is lost and what was in it goes to the storage or the mailbox.", DigitalStorage::INVENTORY_BAG));
    }

    void ItemReload::Commit(Report& report)
    {
        for (uint32 entry : _deletedEntries)
            sObjectMgr->ForgetItemTemplateSource(entry);

        if (_loaded.empty())
            return;

        std::vector<Player*> const players = GetConnectedPlayers();
        KeepOccupiedBagSlots(players, report);
        std::vector<Player*> const obtainSpellUsers = RemoveObtainSpells(players);

        std::vector<AffectedItem> const items = FindAffectedItems(players);
        for (AffectedItem const& item : items)
            UpdateFromOldTemplate(item);

        bool const changesItemSetNames = ChangesItemSetNames();
        std::size_t newCount = 0;
        std::vector<std::string> entries;
        for (auto& [entry, loaded] : _loaded)
        {
            newCount += sObjectMgr->GetItemTemplate(entry) ? 0 : 1;
            entries.push_back(std::to_string(entry));
            sObjectMgr->OverwriteItemTemplate(std::move(loaded.Template), loaded.Source);
        }
        _loaded.clear();

        for (AffectedItem const& item : items)
        {
            bool const isSynced = item.Target->SyncWithTemplate();
            bool const hasNewBonus = item.Target->UpdateSocketBonus();
            if (isSynced || hasNewBonus)
                MarkChanged(item);
        }

        for (Player* player : obtainSpellUsers)
            player->CastAllObtainSpells();

        CheckHandsLater(players);

        if (changesItemSetNames)
            sObjectMgr->LoadItemSetNames();

        report.Applied(Trinity::StringFormat("item_template: {} changed, {} new ({})", entries.size() - newCount, newCount, JoinFirst(entries)));
        if (_changedEntries.size() > MAX_ITEMS_PER_CLIENT)
            report.Applied(Trinity::StringFormat("item_template: that is more than {} items, so clients get only those their character owns. Old tooltips of the others stay until the client's Cache folder is deleted", MAX_ITEMS_PER_CLIENT));
    }

    void ItemReload::KeepOccupiedBagSlots(std::vector<Player*> const& players, Report& report)
    {
        std::vector<std::string> kept;
        for (Player const* player : players)
        {
            VisitStoredItems(player, [&](Item* item)
            {
                Bag const* bag = item->ToBag();
                auto itr = bag ? _loaded.find(bag->GetEntry()) : _loaded.end();
                if (itr == _loaded.end() || itr->second.Template.ContainerSlots >= bag->GetOccupiedSize())
                    return;

                itr->second.Template.ContainerSlots = bag->GetOccupiedSize();
                kept.push_back(Trinity::StringFormat("{} ({} slots, bag of {})", bag->GetEntry(), bag->GetOccupiedSize(), player->GetName()));
            });
        }

        if (!kept.empty())
            report.NeedsRestart("item_template: bags keep the slots that hold items: " + JoinFirst(kept));
    }

    std::vector<Player*> ItemReload::RemoveObtainSpells(std::vector<Player*> const& players) const
    {
        std::unordered_set<uint32> changedSpells;
        for (auto const& [entry, loaded] : _loaded)
            if (ItemTemplate const* live = sObjectMgr->GetItemTemplate(entry))
                if (!HasSameObtainSpells(*live, loaded.Template))
                    changedSpells.insert(entry);

        std::vector<Player*> users;
        if (changedSpells.empty())
            return users;

        for (Player* player : players)
        {
            if (!player->IsInWorld() || !player->IsAlive())
                continue;

            // removing an aura can run a script that destroys items
            std::vector<ObjectGuid> items;
            VisitStoredItems(player, [&](Item* item)
            {
                if (changedSpells.contains(item->GetEntry()) && Player::IsInventoryPos(item->GetPos()))
                    items.push_back(item->GetGUID());
            });

            for (ObjectGuid guid : items)
                if (Item* item = player->GetItemByGuid(guid))
                    player->ApplyItemObtainSpells(item, false);

            if (!items.empty())
                users.push_back(player);
        }

        return users;
    }

    std::vector<ItemReload::AffectedItem> ItemReload::FindAffectedItems(std::vector<Player*> const& players) const
    {
        std::vector<AffectedItem> items;
        auto add = [&](Item* item, Player* owner, bool isStored, bool isInDigitalStorage = false, bool isInAccountBank = false)
        {
            // a wrapped item has the entry of the wrapping paper and gets its own values back when it is opened
            if (item && !item->IsWrapped() && (_changedEntries.contains(item->GetEntry()) || item->HasGemOf(_changedEntries)))
                items.push_back({ .Target = item, .Owner = owner, .IsStored = isStored, .IsInDigitalStorage = isInDigitalStorage, .IsInAccountBank = isInAccountBank });
        };

        for (Player* player : players)
        {
            VisitStoredItems(player, [&](Item* item) { add(item, player, true); });
            player->GetDigitalStorage()->VisitItems([&](Item* item) { add(item, player, false, true); });
            player->GetAccountBank()->VisitItems([&](Item* item) { add(item, player, false, false, true); });

            for (uint32 slot = BUYBACK_SLOT_START; slot < BUYBACK_SLOT_END; ++slot)
                add(player->GetItemFromBuyBackSlot(slot), player, false);

            for (auto const& [guid, item] : player->mMitems)
                add(item, player, false);
        }

        return items;
    }

    void ItemReload::UpdateFromOldTemplate(AffectedItem const& affected) const
    {
        Item* item = affected.Target;
        auto itr = _loaded.find(item->GetEntry());
        ItemTemplate const* oldTemplate = item->GetTemplate();
        if (itr == _loaded.end() || !oldTemplate)
            return;

        ItemTemplate const& newTemplate = itr->second.Template;
        bool isChanged = false;

        for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
        {
            int32 const charges = item->GetSpellCharges(i);
            int32 const newCharges = GetNewCharges(charges, oldTemplate->Effects[i].Charges, newTemplate.Effects[i].Charges);
            if (charges == newCharges)
                continue;

            item->SetSpellCharges(i, newCharges);
            isChanged = true;
        }

        // the same rules as in Item::LoadFromDB
        if (item->IsSoulBound() && newTemplate.GetBonding() == NO_BIND)
        {
            item->RemoveItemFlag(ITEM_FIELD_FLAG_SOULBOUND);
            isChanged = true;
        }

        if ((newTemplate.Duration == 0) != (item->GetUInt32Value(ITEM_FIELD_DURATION) == 0))
        {
            if (affected.IsStored)
                affected.Owner->RemoveItemDurations(item);

            item->SetExpiration(newTemplate.Duration);
            isChanged = true;

            if (affected.IsStored)
                affected.Owner->AddItemDurations(item);
        }

        if (isChanged)
            MarkChanged(affected);
    }

    void ItemReload::MarkChanged(AffectedItem const& affected)
    {
        // items in the mail and the buyback list must not get into the save queue, it deletes what has no slot
        if (affected.IsStored)
            affected.Target->SetState(ITEM_CHANGED, affected.Owner);
        else if (affected.IsInDigitalStorage)
            affected.Owner->GetDigitalStorage()->MarkChanged(affected.Target);
        else if (affected.IsInAccountBank)
            affected.Owner->GetAccountBank()->MarkChanged(affected.Target);
    }

    // A changed weapon type can forbid the off-hand item and starts or ends the penalty of Titan's Grip
    void ItemReload::CheckHandsLater(std::vector<Player*> const& players) const
    {
        for (Player* player : players)
        {
            auto isChanged = [&](uint8 slot)
            {
                Item const* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
                return item && _changedEntries.contains(item->GetEntry());
            };

            if (!isChanged(EQUIPMENT_SLOT_MAINHAND) && !isChanged(EQUIPMENT_SLOT_OFFHAND))
                continue;

            // not now: taking an item off while item mods are suspended removes its stats twice
            player->m_Events.AddEventAtOffset([player]
            {
                player->AutoUnequipOffhandIfNeed();
                player->CheckTitanGripPenalty();
            }, 1ms);
        }
    }

    bool ItemReload::ChangesItemSetNames() const
    {
        for (auto const& [entry, loaded] : _loaded)
        {
            if (!loaded.Template.ItemSet && !sObjectMgr->GetItemSetNameEntry(entry))
                continue;

            ItemTemplate const* live = sObjectMgr->GetItemTemplate(entry);
            if (!live || live->Name1 != loaded.Template.Name1 || live->InventoryType != loaded.Template.InventoryType)
                return true;
        }

        return false;
    }

    void ItemReload::SendToClients() const
    {
        if (_changedEntries.empty())
            return;

        for (auto const& [accountId, session] : sWorld->GetAllSessions())
        {
            Player const* player = session->GetPlayer();
            if (!player)
                continue;

            std::unordered_set<uint32> owned;
            bool const sendAll = _changedEntries.size() <= MAX_ITEMS_PER_CLIENT;
            if (!sendAll)
            {
                auto addOwned = [&](Item const* item)
                {
                    if (_changedEntries.contains(item->GetEntry()))
                        owned.insert(item->GetEntry());
                };
                VisitStoredItems(player, addOwned);
                player->GetDigitalStorage()->VisitItems(addOwned);
                player->GetAccountBank()->VisitItems(addOwned);
            }

            for (uint32 entry : sendAll ? _changedEntries : owned)
                if (ItemTemplate const* itemTemplate = sObjectMgr->GetItemTemplate(entry))
                    session->SendPacket(&itemTemplate->QueryData[session->GetSessionDbLocaleIndex()]);
        }
    }
}

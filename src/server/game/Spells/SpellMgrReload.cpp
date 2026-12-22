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

#include "SpellMgr.h"
#include "DBCStores.h"
#include "Log.h"
#include "SpellInfo.h"
#include "StringFormat.h"
#include "Timer.h"
#include <algorithm>

SpellStoreUpdate::SpellStoreUpdate() = default;
SpellStoreUpdate::SpellStoreUpdate(SpellStoreUpdate&&) noexcept = default;
SpellStoreUpdate::~SpellStoreUpdate() = default;

namespace
{
    // Values that a handler uses as an index or looks up without a check
    std::string DescribeUnsafeEffect(SpellInfo const& spellInfo)
    {
        for (SpellEffectInfo const& effect : spellInfo.GetEffects())
        {
            if ((effect.IsAura(SPELL_AURA_ADD_FLAT_MODIFIER) || effect.IsAura(SPELL_AURA_ADD_PCT_MODIFIER)) && uint32(effect.MiscValue) >= MAX_SPELLMOD)
                return Trinity::StringFormat("Spell {}, effect {}: spell modifier {} does not exist, the highest one is {}",
                    spellInfo.Id, uint32(effect.EffectIndex), effect.MiscValue, MAX_SPELLMOD - 1);

            if (effect.IsAura(SPELL_AURA_MOD_SHAPESHIFT) && !sSpellShapeshiftFormStore.LookupEntry(effect.MiscValue))
                return Trinity::StringFormat("Spell {}, effect {}: form {} is not in SpellShapeshiftForm.dbc",
                    spellInfo.Id, uint32(effect.EffectIndex), effect.MiscValue);
        }

        return {};
    }
}

std::string SpellMgr::FindInvalidSpellEntry()
{
    struct LimitedField
    {
        char const* Name;
        uint32 Value;
        uint32 Limit;
    };

    for (SpellEntry const* spellEntry : sSpellStore)
    {
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            LimitedField const fields[] =
            {
                { "Effect",                spellEntry->Effect[i],                TOTAL_SPELL_EFFECTS },
                { "EffectAura",            spellEntry->EffectAura[i],            TOTAL_AURAS },
                { "EffectImplicitTargetA", spellEntry->EffectImplicitTargetA[i], TOTAL_SPELL_TARGETS },
                { "EffectImplicitTargetB", spellEntry->EffectImplicitTargetB[i], TOTAL_SPELL_TARGETS }
            };

            for (LimitedField const& field : fields)
                if (field.Value >= field.Limit)
                    return Trinity::StringFormat("Spell {}, effect {}: {} is {}, the highest possible value is {}",
                        spellEntry->ID, uint32(i), field.Name, field.Value, field.Limit - 1);
        }
    }

    return {};
}

SpellStoreUpdate SpellMgr::PrepareSpellStoreUpdate()
{
    uint32 const oldMSTime = getMSTime();

    SpellStoreUpdate update;
    update.Error = FindInvalidSpellEntry();
    if (!update.Error.empty())
        return update;

    // The loaders below look up spells through the members of this class
    SpellInfoMap otherSpells;
    SpellChainMap otherChains;
    otherSpells.swap(mSpellInfoMap);
    otherChains.swap(mSpellChains);

    LoadSpellInfos();
    update.Error = FindSpellChainLoop();
    SpellLinkedMap links;
    ReadSpellLinked(links);

    otherSpells.swap(mSpellInfoMap);
    otherChains.swap(mSpellChains);

    CollectSpellDifferences(otherSpells, update);
    CollectRelinkedSpells(links, update);

    TC_LOG_INFO("server.loading", ">> Compared {} spells in {} ms", otherSpells.size(), GetMSTimeDiffToNow(oldMSTime));
    return update;
}

// Every loader that writes to SpellInfo, in the order of the server start
void SpellMgr::LoadSpellInfos()
{
    LoadSpellInfoStore();
    LoadSpellInfoCorrections();
    LoadSkillLineAbilityMap();
    LoadSpellInfoCustomAttributes();
    LoadSpellInfoDiminishing();
    LoadSpellInfoImmunities();
    LoadSpellRanks();
    LoadSpellInfoSpellSpecificAndAuraState();
    LoadSpellAreas();
}

// Loaders and combat code follow a chain until its end
std::string SpellMgr::FindSpellChainLoop() const
{
    for (auto const& [spellId, node] : mSpellChains)
    {
        std::size_t length = 0;
        for (SpellInfo const* next = node.next; next; next = next->ChainEntry ? next->ChainEntry->next : nullptr)
            if (++length > mSpellChains.size())
                return Trinity::StringFormat("The ranks of spell {} never end, check spell_ranks and Talent.dbc", spellId);
    }

    return {};
}

void SpellMgr::CollectSpellDifferences(SpellInfoMap const& loadedSpells, SpellStoreUpdate& update) const
{
    for (uint32 spellId = 0; spellId < std::max<std::size_t>(loadedSpells.size(), mSpellInfoMap.size()); ++spellId)
    {
        std::unique_ptr<SpellInfo> loaded(spellId < loadedSpells.size() ? loadedSpells[spellId] : nullptr);
        if (!update.Error.empty())
            continue;

        SpellInfo const* live = GetSpellInfo(spellId);
        if (live && (!loaded || sSpellStore.IsRemoved(spellId)))
            update.Missing.push_back(spellId);

        if (!loaded || (live && live->HasSameData(*loaded)))
            continue;

        loaded->ChainEntry = nullptr;                       // the chains it was loaded with are temporary
        update.Error = DescribeUnsafeEffect(*loaded);
        (live ? update.Changed : update.Added).insert(spellId);
        update.Loaded.push_back(std::move(loaded));
    }
}

void SpellMgr::CollectRelinkedSpells(SpellLinkedMap const& loadedLinks, SpellStoreUpdate& update) const
{
    auto collect = [&](SpellLinkedMap const& links, SpellLinkedMap const& otherLinks)
    {
        for (auto const& [trigger, effects] : links)
        {
            // the other types do nothing that the end of an aura has to undo
            if (trigger <= SPELL_LINK_AURA)
                continue;

            auto itr = otherLinks.find(trigger);
            if (itr == otherLinks.end() || !std::ranges::is_permutation(effects, itr->second))
                update.Relinked.insert(trigger - SPELL_LINK_AURA);
        }
    };

    collect(loadedLinks, mSpellLinkedMap);
    collect(mSpellLinkedMap, loadedLinks);
}

void SpellMgr::ApplySpellStoreUpdate(SpellStoreUpdate& update)
{
    mSpellInfoMap.resize(std::max<std::size_t>(mSpellInfoMap.size(), sSpellStore.GetNumRows()), nullptr);

    for (std::unique_ptr<SpellInfo>& loaded : update.Loaded)
    {
        if (SpellInfo* live = mSpellInfoMap[loaded->Id])
            live->AdoptFrom(*loaded);
        else
        {
            uint32 const spellId = loaded->Id;
            mSpellInfoMap[spellId] = loaded.release();
        }
    }

    update.Loaded.clear();
}

void SpellMgr::ReloadSpellData()
{
    LoadSpellRanks();
    LoadSpellRequired();
    LoadSpellGroups();
    LoadSpellLearnSkills();                                 // must be after LoadSpellRanks
    LoadSpellLearnSpells();
    LoadSpellProcs();
    LoadSpellBonuses();
    LoadSpellThreats();
    LoadSpellGroupStackRules();
    LoadSpellEnchantProcData();
    LoadPetLevelupSpellMap();
    LoadPetDefaultSpells();
    LoadSpellAreas();
    LoadSpellPetAuras();
    LoadSpellTargetPositions();
    LoadEnchantCustomAttr();
    LoadSpellLinked();
}

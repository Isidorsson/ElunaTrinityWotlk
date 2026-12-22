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

#include "LiveReloadSpellsDetail.h"
#include "DBCStores.h"
#include "Pet.h"
#include "Player.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "World.h"
#include <utility>

namespace LiveReload::Spells
{
namespace
{
    // Learning and casting change the spell map
    std::vector<uint32> GetKnownSpells(Player const* player)
    {
        std::vector<uint32> spells;
        for (auto const& [spellId, spell] : player->GetSpellMap())
            if (spell.state != PLAYERSPELL_REMOVED && !spell.disabled)
                spells.push_back(spellId);

        return spells;
    }

    bool KnowsHigherRank(Player const* player, uint32 spellId)
    {
        for (uint32 next = sSpellMgr->GetNextSpellInChain(spellId); next; next = sSpellMgr->GetNextSpellInChain(next))
            if (player->HasSpell(next))
                return true;

        return false;
    }

    // As at login, see Player::AddSpell
    void CastPassives(Player* player, std::vector<uint32> const& knownSpells, IdSet const& spells)
    {
        for (uint32 spellId : knownSpells)
        {
            if (!spells.contains(spellId) || player->HasAura(spellId))
                continue;

            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
            if (!spellInfo || !spellInfo->IsPassive())
                continue;

            // login casts the ranks in order and each one replaces the one before
            if (!spellInfo->IsPassiveStackableWithRanks() && KnowsHigherRank(player, spellId))
                continue;

            if (player->HandlePassiveSpellLearn(spellInfo))
                player->CastSpell(player, spellId, true);
        }
    }

    void LearnDependentSpells(Player* player, std::vector<uint32> const& knownSpells)
    {
        for (uint32 spellId : knownSpells)
        {
            SpellLearnSpellMapBounds const bounds = sSpellMgr->GetSpellLearnSpellMapBounds(spellId);
            for (auto itr = bounds.first; itr != bounds.second; ++itr)
                if (SpellLearnSpellNode const& node = itr->second; !node.AutoLearned && node.Active && !player->HasSpell(node.Spell))
                    player->LearnSpell(node.Spell, true);
        }
    }

    void LearnSkillSpells(Player* player, IdSet const& skillLines)
    {
        for (uint32 skillLine : skillLines)
            if (player->HasSkill(skillLine))
                player->LearnSkillRewardedSpells(skillLine, player->GetPureSkillValue(skillLine));
    }

    void RefreshPetAuras(Player* player, std::vector<uint32> const& knownSpells, PetAuraSpells const& oldPetAuras)
    {
        if (Pet* pet = player->GetPet())
            if (auto itr = oldPetAuras.find(player); itr != oldPetAuras.end())
                for (uint32 spellId : itr->second)
                    pet->RemoveAurasDueToSpell(spellId);

        for (uint32 spellId : knownSpells)
        {
            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
            if (!spellInfo || !spellInfo->IsPassive())
                continue;

            for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
                if (PetAura const* petAura = sSpellMgr->GetPetAura(spellId, i))
                    player->AddPetAura(petAura);
        }

        // those that came from other effects than passive spells
        if (Pet* pet = player->GetPet())
            pet->CastPetAuras(true);
    }

    void RefreshPet(Pet* pet, PlayerRefresh const& refresh)
    {
        std::vector<uint32> spells;
        for (auto const& [spellId, spell] : pet->m_spells)
            if (spell.state != PETSPELL_REMOVED && refresh.Spells.contains(spellId))
                spells.push_back(spellId);

        // As in Pet::addSpell
        for (uint32 spellId : spells)
            if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId))
                if (spellInfo->IsPassive() && (!spellInfo->CasterAuraState || pet->HasAuraState(AuraStateType(spellInfo->CasterAuraState))))
                    pet->CastSpell(pet, spellId, true);

        if (!refresh.SkillLines.empty())
        {
            pet->InitLevelupSpellsForLevel();
            pet->LearnPetPassives();
        }

        // The owner may have lost a bonus to the talent points. This also sends the talents.
        if (pet->getPetType() == HUNTER_PET && (refresh.TalentsChanged || !refresh.Spells.empty()))
            pet->InitTalentForLevel();
    }

    void RefreshPlayer(Player* player, PlayerRefresh const& refresh)
    {
        std::vector<uint32> const knownSpells = GetKnownSpells(player);
        CastPassives(player, knownSpells, refresh.Spells);
        LearnDependentSpells(player, knownSpells);
        LearnSkillSpells(player, refresh.SkillLines);
        CastGlyphSpells(player);

        uint32 zone, area;
        player->GetZoneAndAreaId(zone, area);
        player->UpdateZoneDependentAuras(zone);
        player->UpdateAreaDependentAuras(area);

        if (refresh.TalentsChanged)
            player->SendTalentsInfoData(false);

        if (Pet* pet = player->GetPet())
            RefreshPet(pet, refresh);

        RefreshPetAuras(player, knownSpells, refresh.OldPetAuras);
    }
}

OffhandCheckPause::OffhandCheckPause() : _wasEnabled(sWorld->getBoolConfig(CONFIG_OFFHAND_CHECK_AT_SPELL_UNLEARN))
{
    sWorld->setBoolConfig(CONFIG_OFFHAND_CHECK_AT_SPELL_UNLEARN, false);
}

OffhandCheckPause::~OffhandCheckPause()
{
    sWorld->setBoolConfig(CONFIG_OFFHAND_CHECK_AT_SPELL_UNLEARN, _wasEnabled);
}

void OffhandCheckPause::CheckLater(Player* player) const
{
    if (_wasEnabled)
        player->m_Events.AddEventAtOffset([player] { player->AutoUnequipOffhandIfNeed(); }, 1ms);
}

void CastGlyphSpells(Player* player)
{
    for (uint8 slot = 0; slot < MAX_GLYPH_SLOT_INDEX; ++slot)
    {
        GlyphPropertiesEntry const* glyph = sGlyphPropertiesStore.LookupEntry(player->GetGlyph(player->GetActiveTalentGroup(), slot));
        GlyphSlotEntry const* glyphSlot = sGlyphSlotStore.LookupEntry(player->GetGlyphSlot(slot));
        if (glyph && glyphSlot && glyph->GlyphSlotFlags == glyphSlot->Type && !player->HasAura(glyph->SpellID))
            player->CastSpell(player, glyph->SpellID, true);
    }
}

PetAuraSpells GetPetAuraSpells()
{
    PetAuraSpells result;
    for (Player* player : GetPlayers())
        if (Pet* pet = player->GetPet())
            for (PetAura const* petAura : player->m_petAuras)
                if (uint32 const spellId = petAura->GetAura(pet->GetEntry()))
                    result[player].insert(spellId);

    return result;
}

void RefreshPlayers(PlayerRefresh const& refresh)
{
    OffhandCheckPause pause;
    for (Player* player : GetPlayers())
    {
        if (!player->IsInWorld())
            continue;

        RefreshPlayer(player, refresh);
        pause.CheckLater(player);
    }
}
}

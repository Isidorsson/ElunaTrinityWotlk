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
#include "Creature.h"
#include "CreatureData.h"
#include "DBCStores.h"
#include "LiveReloadDbc.h"
#include "Pet.h"
#include "Player.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include <algorithm>
#include <utility>

namespace LiveReload::Spells
{
namespace
{
    /// Player classes and pet families, as in TalentTab.dbc
    struct TreeUsers
    {
        uint32 ClassMask = 0;
        uint32 PetMask = 0;

        bool HasAnyOf(TreeUsers const& other) const { return (ClassMask & other.ClassMask) || (PetMask & other.PetMask); }
    };

    struct TalentRank
    {
        uint32 SpellId;
        uint32 TalentId;
        std::size_t Rank;
        TreeUsers Users;
    };

    // Of records that are already overwritten while their rebuild was refused or is still to come
    std::vector<TalentRank> oldRanks;

    TreeUsers GetTreeUsers(TalentEntry const* talent)
    {
        TalentTabEntry const* tab = sTalentTabStore.LookupEntry(talent->TabID);
        return tab ? TreeUsers{ tab->ClassMask, tab->PetTalentMask } : TreeUsers{};
    }

    bool IsInTree(uint32 spellId, uint32 talentId, std::size_t rank, TreeUsers const& user)
    {
        TalentEntry const* talent = sTalentStore.LookupEntry(talentId);
        return talent && talent->SpellRank[rank] == spellId && GetTreeUsers(talent).HasAnyOf(user);
    }

    // Tier, column, prerequisites and ranks added behind this one do not matter. Two talents may also have changed places.
    bool IsLostFor(TalentRank const& old, TreeUsers const& user)
    {
        if (!old.Users.HasAnyOf(user) || IsInTree(old.SpellId, old.TalentId, old.Rank, user))
            return false;

        TalentSpellPos const* newPos = GetTalentSpellPos(old.SpellId);
        return !newPos || newPos->rank != old.Rank || !IsInTree(old.SpellId, newPos->talent_id, old.Rank, user);
    }

    IdSet FindLostSpells(TreeUsers const& user)
    {
        IdSet spells;
        for (TalentRank const& old : oldRanks)
            if (IsLostFor(old, user))
                spells.insert(old.SpellId);

        return spells;
    }

    bool ResetPet(Player* player)
    {
        Pet* pet = player->GetPet();
        if (!pet || pet->getPetType() != HUNTER_PET || !pet->m_usedTalentCount)
            return false;

        CreatureFamilyEntry const* family = sCreatureFamilyStore.LookupEntry(pet->GetCreatureTemplate()->family);
        if (!family || family->PetTalentType < 0)
            return false;

        IdSet lost = FindLostSpells({ .PetMask = 1u << family->PetTalentType });
        std::erase_if(lost, [&](uint32 spellId) { return !pet->HasSpell(spellId); });
        if (lost.empty())
            return false;

        // the reset only knows the ranks of the new records
        uint32 const usedPoints = pet->m_usedTalentCount;
        for (uint32 spellId : lost)
            pet->unlearnSpell(spellId, false);

        // it also does nothing without spent points, and counts them by the new ranks
        pet->m_usedTalentCount = usedPoints;
        player->ResetPetTalents();
        pet->m_usedTalentCount = 0;
        return true;
    }

    // As in Player::ResetTalents, which only knows the ranks of the new records
    void UnlearnRank(Player* player, uint32 spellId)
    {
        player->RemoveSpell(spellId, true);
        if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId))
            for (SpellEffectInfo const& effect : spellInfo->GetEffects())
                if (effect.IsEffect(SPELL_EFFECT_LEARN_SPELL) && effect.TriggerSpell)
                    player->RemoveSpell(effect.TriggerSpell, true);
    }

    std::vector<uint32> RemoveFromSpec(Player* player, uint8 group, IdSet const& lost)
    {
        std::vector<uint32> removed;
        for (auto& [spellId, state] : *player->GetTalentMap(group))
        {
            if (state == PLAYERSPELL_REMOVED || !lost.contains(spellId))
                continue;

            state = PLAYERSPELL_REMOVED;
            removed.push_back(spellId);
        }

        return removed;
    }

    bool ResetPlayer(Player* player, uint32& changedInactiveSpecs)
    {
        IdSet const lost = FindLostSpells({ .ClassMask = player->GetClassMask() });
        if (lost.empty())
            return false;

        // nothing of an inactive spec is applied, and its points are counted when it becomes active
        for (uint8 group = 0; group < player->GetTalentGroupsCount(); ++group)
            if (group != player->GetActiveTalentGroup() && !RemoveFromSpec(player, group, lost).empty())
                ++changedInactiveSpecs;

        std::vector<uint32> const removed = RemoveFromSpec(player, player->GetActiveTalentGroup(), lost);
        if (removed.empty())
            return false;

        uint32 const usedPoints = player->GetUsedTalentCount();
        for (uint32 spellId : removed)
            UnlearnRank(player, spellId);

        // the reset does nothing without spent points, and counts them by the new ranks
        player->SetUsedTalentCount(std::max(usedPoints, 1u));
        player->ResetTalents(true);
        player->SetUsedTalentCount(0);
        return true;
    }
}

void RememberTalentRanks(DbcStage const& stage)
{
    for (uint32 talentId : stage.GetChangedIds("Talent.dbc"))
        if (TalentEntry const* talent = sTalentStore.LookupEntry(talentId))
            for (std::size_t rank = 0; rank < talent->SpellRank.size(); ++rank)
                if (uint32 const spellId = talent->SpellRank[rank])
                    oldRanks.push_back({ spellId, talentId, rank, GetTreeUsers(talent) });
}

void ResetLostTalents(Report& report)
{
    if (oldRanks.empty())
        return;

    OffhandCheckPause pause;
    uint32 resetPlayers = 0;
    uint32 resetPets = 0;
    uint32 changedInactiveSpecs = 0;
    for (Player* player : GetPlayers())
    {
        if (!player->IsInWorld())
            continue;

        if (ResetPet(player))
            ++resetPets;

        if (ResetPlayer(player, changedInactiveSpecs))
        {
            pause.CheckLater(player);
            ++resetPlayers;
        }
    }

    oldRanks.clear();

    if (resetPlayers || resetPets)
        report.Applied(Trinity::StringFormat("Talent.dbc: talents of {} players and {} pets reset, a rank they had is gone", resetPlayers, resetPets));
    if (changedInactiveSpecs)
        report.Applied(Trinity::StringFormat("Talent.dbc: {} inactive specs lost a talent, the points are free when the spec is used again", changedInactiveSpecs));
}
}

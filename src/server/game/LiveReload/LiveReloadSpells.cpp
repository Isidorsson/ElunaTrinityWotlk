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

#include "LiveReloadSpells.h"
#include "DBCStores.h"
#include "LiveReloadDbc.h"
#include "LiveReloadSpellsDetail.h"
#include "ObjectMgr.h"
#include "ScriptMgr.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include <optional>
#include <utility>

using namespace LiveReload;

namespace
{
    constexpr std::size_t MAX_LISTED_SPELLS = 5;

    // What committed DBC records mean for players. Kept while rebuilds are refused, the next save shows no change of them.
    struct FollowUps
    {
        Spells::IdSet SkillLines;
        bool TalentsChanged = false;
    };

    FollowUps pendingFollowUps;
    std::optional<Spells::PlayerRefresh> pendingRefresh;    // of the last rebuild, until RefreshPlayers

    void RememberFollowUps(DbcStage const& stage)
    {
        for (uint32 id : stage.GetChangedIds("SkillLineAbility.dbc"))
            if (SkillLineAbilityEntry const* ability = sSkillLineAbilityStore.LookupEntry(id))
                pendingFollowUps.SkillLines.insert(ability->SkillLine);

        if (!stage.GetChangedIds("Talent.dbc").empty() || !stage.GetChangedIds("TalentTab.dbc").empty())
            pendingFollowUps.TalentsChanged = true;
    }

    // Each spell once, a later rebuild finds it missing again
    void ReportMissingSpells(std::vector<uint32> const& missing, Report& report)
    {
        static Spells::IdSet reported;

        std::string ids;
        std::size_t count = 0;
        for (uint32 spellId : missing)
            if (reported.insert(spellId).second && ++count <= MAX_LISTED_SPELLS)
                ids += (ids.empty() ? "" : ", ") + std::to_string(spellId);

        if (!count)
            return;

        if (count > MAX_LISTED_SPELLS)
            ids += Trinity::StringFormat(" and {} more", count - MAX_LISTED_SPELLS);

        report.NeedsRestart(Trinity::StringFormat("Removed spells {}: kept until restart; characters would lose them at login after a restart", ids));
    }

    void ReportResult(SpellStoreUpdate const& update, uint32 removedAuras, Report& report)
    {
        report.Applied(Trinity::StringFormat("Spells: {} changed, {} new, {} auras removed", update.Changed.size(), update.Added.size(), removedAuras));
        if (!update.Relinked.empty())
            report.Applied(Trinity::StringFormat("spell_linked_spell: other auras are tied to {} spells", update.Relinked.size()));

        ReportMissingSpells(update.Missing, report);
    }

    void KeepOldSpells(std::string const& reason, Report& report)
    {
        sSpellMgr->LoadSpellAreas();                        // the comparison left it with new spells
        report.Refused("Spells: " + reason + ". The old spells stay in use");
    }

    void ReloadStores(SpellStoreUpdate& update)
    {
        sSpellMgr->ApplySpellStoreUpdate(update);
        sSpellMgr->ReloadSpellData();
        sObjectMgr->LoadSpellScriptNames();
        sObjectMgr->ValidateSpellScripts();
        sScriptMgr->ReloadSpellSummary();
    }
}

std::set<std::string> const& SpellReload::GetTables()
{
    static std::set<std::string> const tables =
    {
        "spell_area", "spell_bonus_data", "spell_custom_attr", "spell_enchant_proc_data", "spell_group", "spell_group_stack_rules",
        "spell_learn_spell", "spell_linked_spell", "spell_pet_auras", "spell_proc", "spell_ranks", "spell_required",
        "spell_target_position", "spell_threat"
    };

    return tables;
}

bool SpellReload::Rebuild(DbcStage const& stage, Plan& plan, Report& report)
{
    RememberFollowUps(stage);
    pendingRefresh.reset();

    SpellStoreUpdate update = sSpellMgr->PrepareSpellStoreUpdate();
    if (!update.Error.empty())
    {
        KeepOldSpells(update.Error, report);
        return false;
    }

    // an aura undoes its links with the rows in use when it ends, so relinked ones have to go before these change
    Spells::PlayerRefresh refresh;
    refresh.Spells = update.Changed;
    refresh.Spells.insert(update.Relinked.begin(), update.Relinked.end());
    refresh.OldPetAuras = Spells::GetPetAuraSpells();

    Spells::ActiveSpellRemover remover(refresh.Spells);
    if (!remover.Run())
    {
        KeepOldSpells("an aura or cast of a changed spell starts again whenever it is stopped", report);
        remover.RestoreCreatureAuras();
        Spells::RefreshPlayers(refresh);
        return false;
    }

    ReloadStores(update);
    remover.RestoreCreatureAuras();
    Spells::ResetLostTalents(report);
    Spells::AddTablesOfSpells(update.Changed, update.Added, plan, report);
    ReportResult(update, remover.GetRemovedAuraCount(), report);

    refresh.Spells.insert(update.Added.begin(), update.Added.end());
    FollowUps followUps = std::exchange(pendingFollowUps, {});
    refresh.SkillLines = std::move(followUps.SkillLines);
    refresh.TalentsChanged = followUps.TalentsChanged;
    pendingRefresh = std::move(refresh);
    return true;
}

void SpellReload::RefreshPlayers(Report& /*report*/)
{
    if (std::optional<Spells::PlayerRefresh> const refresh = std::exchange(pendingRefresh, std::nullopt))
        Spells::RefreshPlayers(*refresh);
}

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

#include "LiveReloadDbcData.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "SpellAuraDefines.h"
#include "SpellDefines.h"
#include "StringFormat.h"
#include "World.h"
#include "WorldSession.h"
#include <algorithm>

using namespace LiveReload;

namespace
{
    using Check = std::string (*)(DbcStageData const& data, StagedFile const& file);

    /// Calls check(id, record) for changed and new records until one returns a problem.
    template<class T, class RecordCheck>
    std::string CheckWritten(StagedFile const& file, RecordCheck&& check)
    {
        for (uint32 id : file.GetWrittenIds())
            if (std::string problem = check(id, *file.Lookup<T>(id)); !problem.empty())
                return problem;

        return "";
    }

    bool HasPlayers()
    {
        return std::ranges::any_of(sWorld->GetAllSessions(), [](auto const& session) { return session.second->GetPlayer() != nullptr; });
    }

    std::string CheckSpell(DbcStageData const& data, StagedFile const& file)
    {
        return CheckWritten<SpellEntry>(file, [&](uint32 id, SpellEntry const& spell) -> std::string
        {
            for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                if (spell.Effect[i] >= TOTAL_SPELL_EFFECTS)
                    return Trinity::StringFormat("spell {} has the unknown effect {}", id, spell.Effect[i]);
                if (spell.EffectAura[i] >= TOTAL_AURAS)
                    return Trinity::StringFormat("spell {} has the unknown aura {}", id, spell.EffectAura[i]);
                if ((spell.EffectAura[i] == SPELL_AURA_ADD_FLAT_MODIFIER || spell.EffectAura[i] == SPELL_AURA_ADD_PCT_MODIFIER)
                    && uint32(spell.EffectMiscValue[i]) >= MAX_SPELLMOD)
                    return Trinity::StringFormat("spell {} has the unknown spell modifier {}", id, spell.EffectMiscValue[i]);
                if (spell.EffectImplicitTargetA[i] >= TOTAL_SPELL_TARGETS || spell.EffectImplicitTargetB[i] >= TOTAL_SPELL_TARGETS)
                    return Trinity::StringFormat("spell {} has an unknown target ({}, {})", id, spell.EffectImplicitTargetA[i], spell.EffectImplicitTargetB[i]);
                if (spell.EffectAura[i] == SPELL_AURA_MOD_SHAPESHIFT
                    && !data.Lookup("SpellShapeshiftForm.dbc", sSpellShapeshiftFormStore, uint32(spell.EffectMiscValue[i])))
                    return Trinity::StringFormat("spell {} uses the shapeshift form {}, which does not exist", id, spell.EffectMiscValue[i]);
            }

            return "";
        });
    }

    std::string CheckAchievementCriteria(DbcStageData const& /*data*/, StagedFile const& file)
    {
        return CheckWritten<AchievementCriteriaEntry>(file, [](uint32 id, AchievementCriteriaEntry const& criteria) -> std::string
        {
            if (criteria.Type >= ACHIEVEMENT_CRITERIA_TYPE_TOTAL)
                return Trinity::StringFormat("criteria {} has the unknown type {}", id, criteria.Type);

            for (auto const& requirement : criteria.AdditionalRequirements)
                if (requirement.Type >= ACHIEVEMENT_CRITERIA_CONDITION_MAX)
                    return Trinity::StringFormat("criteria {} has the unknown condition {}", id, requirement.Type);

            if (criteria.StartTimer && criteria.StartEvent >= ACHIEVEMENT_TIMED_TYPE_MAX)
                return Trinity::StringFormat("criteria {} has the unknown start event {}", id, criteria.StartEvent);

            return "";
        });
    }

    std::string CheckTaxiPathNodes(DbcStageData const& data, StagedFile const& file)
    {
        uint32 pathCount = sTaxiPathStore.GetNumRows();
        if (StagedFile const* paths = data.Find("TaxiPath.dbc"))
            pathCount = std::max(pathCount, paths->Fresh->GetNumRows());

        std::map<uint32, std::set<uint32>> nodesByPath;
        for (uint32 id = 0; id < file.Fresh->GetNumRows(); ++id)
            if (TaxiPathNodeEntry const* node = file.Lookup<TaxiPathNodeEntry>(id))
                nodesByPath[node->PathID].insert(node->NodeIndex);

        for (auto const& [path, nodes] : nodesByPath)
        {
            if (path >= pathCount)
                return Trinity::StringFormat("path {} is not in TaxiPath.dbc", path);
            if (*nodes.rbegin() != nodes.size() - 1)
                return Trinity::StringFormat("the nodes of path {} are not numbered from 0 without gaps", path);
        }

        return "";
    }

    std::string CheckTaxiNodes(DbcStageData const& /*data*/, StagedFile const& file)
    {
        constexpr uint32 bitsPerField = sizeof(TaxiMask::value_type) * 8;

        if (file.Fresh->HasEntry(0))
            return "id 0 is not possible";

        // Every player has a mask of the size the node store had at login
        uint32 const rows = std::max(file.Fresh->GetNumRows(), sTaxiNodesStore.GetNumRows());
        if (rows > sTaxiNodesMask.size() * bitsPerField && HasPlayers())
            return Trinity::StringFormat("nodes above {} can only be added while no player is online", sTaxiNodesMask.size() * bitsPerField);

        return "";
    }

    // Players who have the old rank would lose it
    std::string CheckTalents(DbcStageData const& data, StagedFile const& file)
    {
        return CheckWritten<TalentEntry>(file, [&](uint32 id, TalentEntry const& talent) -> std::string
        {
            TalentEntry const* live = sTalentStore.LookupEntry(id);
            for (uint32 rank = 0; rank < MAX_TALENT_RANK; ++rank)
                if (uint32 const spellId = talent.SpellRank[rank]; spellId && !(live && live->SpellRank[rank] == spellId)
                    && !data.Lookup("Spell.dbc", sSpellStore, spellId))
                    return Trinity::StringFormat("talent {} uses the spell {}, which does not exist", id, spellId);

            return "";
        });
    }

    std::string CheckTalentTabs(DbcStageData const& /*data*/, StagedFile const& file)
    {
        return CheckWritten<TalentTabEntry>(file, [](uint32 id, TalentTabEntry const& tab) -> std::string
        {
            if ((tab.ClassMask & CLASSMASK_ALL_PLAYABLE) && tab.OrderIndex >= MAX_TALENT_TABS)
                return Trinity::StringFormat("tab {} has the position {}, the highest one is {}", id, tab.OrderIndex, MAX_TALENT_TABS - 1);

            return "";
        });
    }

    std::string CheckPvPDifficulties(DbcStageData const& /*data*/, StagedFile const& file)
    {
        return CheckWritten<PvPDifficultyEntry>(file, [](uint32 id, PvPDifficultyEntry const& entry) -> std::string
        {
            if (entry.RangeIndex >= MAX_BATTLEGROUND_BRACKETS)
                return Trinity::StringFormat("record {} has the bracket {}, the highest one is {}", id, entry.RangeIndex, MAX_BATTLEGROUND_BRACKETS - 1);

            return "";
        });
    }

    std::string CheckSummonProperties(DbcStageData const& /*data*/, StagedFile const& file)
    {
        return CheckWritten<SummonPropertiesEntry>(file, [](uint32 id, SummonPropertiesEntry const& entry) -> std::string
        {
            if (entry.Slot >= MAX_SUMMON_SLOT)
                return Trinity::StringFormat("record {} has the slot {}, the highest one is {}", id, entry.Slot, MAX_SUMMON_SLOT - 1);

            return "";
        });
    }

    std::string CheckDungeonExpansions(DbcStageData const& /*data*/, StagedFile const& file)
    {
        return CheckWritten<LFGDungeonExpansionEntry>(file, [](uint32 id, LFGDungeonExpansionEntry const& entry) -> std::string
        {
            if (entry.ExpansionLevel >= MAX_EXPANSIONS)
                return Trinity::StringFormat("record {} has the expansion {}, the highest one is {}", id, entry.ExpansionLevel, MAX_EXPANSIONS - 1);

            return "";
        });
    }

    std::string CheckTitles(DbcStageData const& /*data*/, StagedFile const& file)
    {
        return CheckWritten<CharTitlesEntry>(file, [](uint32 id, CharTitlesEntry const& title) -> std::string
        {
            if (title.MaskID >= MAX_TITLE_INDEX)
                return Trinity::StringFormat("title {} has the bit {}, the highest one is {}", id, title.MaskID, MAX_TITLE_INDEX - 1);

            return "";
        });
    }

    std::string CheckCreatureDisplays(DbcStageData const& data, StagedFile const& file)
    {
        return CheckWritten<CreatureDisplayInfoEntry>(file, [&](uint32 id, CreatureDisplayInfoEntry const& display) -> std::string
        {
            if (!data.Lookup("CreatureModelData.dbc", sCreatureModelDataStore, display.ModelID))
                return Trinity::StringFormat("display {} uses the model {}, which is not in CreatureModelData.dbc", id, display.ModelID);

            return "";
        });
    }

    template<class T>
    std::string CheckNamePatterns(DbcStageData const& /*data*/, StagedFile const& file)
    {
        return CheckWritten<T>(file, [](uint32 id, T const& entry) -> std::string
        {
            if (!IsValidNamePattern(entry.Name, entry.Language))
                return Trinity::StringFormat("record {} is not a valid pattern or has the unknown language {}", id, entry.Language);

            return "";
        });
    }

    // Nearly everything here ends in an ASSERT or an access outside of an array when it is wrong
    std::map<std::string, Check> const Checks =
    {
        { "Achievement_Criteria.dbc", &CheckAchievementCriteria },
        { "CharTitles.dbc",           &CheckTitles },
        { "CreatureDisplayInfo.dbc",  &CheckCreatureDisplays },
        { "LFGDungeonExpansion.dbc",  &CheckDungeonExpansions },
        { "NamesProfanity.dbc",       &CheckNamePatterns<NamesProfanityEntry> },
        { "NamesReserved.dbc",        &CheckNamePatterns<NamesReservedEntry> },
        { "PvpDifficulty.dbc",        &CheckPvPDifficulties },
        { "Spell.dbc",                &CheckSpell },
        { "SummonProperties.dbc",     &CheckSummonProperties },
        { "Talent.dbc",               &CheckTalents },
        { "TalentTab.dbc",            &CheckTalentTabs },
        { "TaxiNodes.dbc",            &CheckTaxiNodes },
        { "TaxiPathNode.dbc",         &CheckTaxiPathNodes }
    };

    /// Puts the value in use back into the fresh records. Returns the ids where the file has another one.
    template<class T, class Value>
    std::vector<uint32> KeepField(StagedFile const& file, DBCStorage<T> const& live, Value T::* field)
    {
        std::vector<uint32> kept;
        for (uint32 id : file.Changes.Changed)
        {
            T* fresh = const_cast<T*>(file.Lookup<T>(id));
            Value const value = live.LookupEntry(id)->*field;
            if (fresh->*field == value)
                continue;

            fresh->*field = value;
            kept.push_back(id);
        }

        return kept;
    }

    // Spawned vehicles counted their usable seats when they were created
    std::vector<uint32> KeepSeatAccess(StagedFile const& file)
    {
        constexpr uint32 accessFlags = VEHICLE_SEAT_FLAG_CAN_ENTER_OR_EXIT | VEHICLE_SEAT_FLAG_CAN_CONTROL
            | VEHICLE_SEAT_FLAG_SHOULD_USE_VEH_SEAT_EXIT_ANIM_ON_VOLUNTARY_EXIT;

        std::vector<uint32> kept;
        for (uint32 id : file.Changes.Changed)
        {
            VehicleSeatEntry* fresh = const_cast<VehicleSeatEntry*>(file.Lookup<VehicleSeatEntry>(id));
            VehicleSeatEntry const* live = sVehicleSeatStore.LookupEntry(id);
            if (fresh->CanEnterOrExit() == live->CanEnterOrExit())
                continue;

            fresh->Flags = (fresh->Flags & ~accessFlags) | (live->Flags & accessFlags);
            kept.push_back(id);
        }

        return kept;
    }
}

void LiveReload::KeepFixedValues(StagedFile& file, Report& report)
{
    std::string const name = file.Info->Name;
    std::vector<uint32> kept;
    std::string value;
    if (name == "Map.dbc")
    {
        // Loaded maps, instance saves and groups were created for the type the map had
        kept = KeepField(file, sMapStore, &MapEntry::InstanceType);
        value = "the instance type of map ";
    }
    else if (name == "Faction.dbc")
    {
        // Online players store their reputation by this index
        kept = KeepField(file, sFactionStore, &FactionEntry::ReputationIndex);
        value = "the reputation index of faction ";
    }
    else if (name == "VehicleSeat.dbc")
    {
        kept = KeepSeatAccess(file);
        value = "whether players can enter or leave seat ";
    }

    if (kept.empty())
        return;

    report.NeedsRestart(name + ": " + value + FormatIds(kept));
    file.Changes = file.Info->Store->Compare(*file.Fresh);
}

std::string LiveReload::FindProblem(DbcStageData const& data, StagedFile const& file)
{
    auto itr = Checks.find(file.Info->Name);
    return itr != Checks.end() ? itr->second(data, file) : "";
}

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
#include "DatabaseEnv.h"
#include "LiveReloadTables.h"
#include "StringFormat.h"
#include <algorithm>

namespace LiveReload::Spells
{
namespace
{
    /// A table and the rows of it that name a spell of a list. {0} is the list with commas, {1} with |.
    struct SpellColumn
    {
        char const* Table;
        char const* Condition;
        bool CopiesValues = false;                          // needed for changed spells too, not only for new ones
    };

    SpellColumn const SpellColumns[] =
    {
        { "creature_template_addon", "auras REGEXP '(^| )({1})( |$)'" },
        { "creature_template_spell", "Spell IN ({0})" },
        { "disables", "sourceType = 0 AND entry IN ({0})" },
        // the attack power of equip spells is part of the template
        { "item_template", "requiredspell IN ({0}) OR spellid_1 IN ({0}) OR spellid_2 IN ({0}) OR spellid_3 IN ({0}) OR spellid_4 IN ({0}) OR spellid_5 IN ({0})", true },
        { "npc_spellclick_spells", "spell_id IN ({0})" },
        { "player_factionchange_spells", "alliance_id IN ({0}) OR horde_id IN ({0})" },
        { "playercreateinfo_cast_spell", "spell IN ({0})" },
        { "playercreateinfo_spell_custom", "Spell IN ({0})" },
        { "quest_template", "RewardSpell IN ({0}) OR RewardDisplaySpell IN ({0})" },
        { "quest_template_addon", "SourceSpellID IN ({0})" },
        { "skill_discovery_template", "spellId IN ({0}) OR reqSpell IN ({0})" },
        { "skill_extra_item_template", "spellId IN ({0}) OR requiredSpecialization IN ({0})" },
        { "skill_perfect_item_template", "spellId IN ({0}) OR requiredSpecialization IN ({0})" },
        // actions 11, 28, 85, 86, 134 and the events with a spell in the first parameter, 13 has it in the third
        { "smart_scripts", "(action_type IN (11, 28, 85, 86, 134) AND action_param1 IN ({0})) "
            "OR (event_type IN (8, 16, 23, 24, 31, 83, 84, 85, 89, 90) AND event_param1 IN ({0})) OR (event_type = 13 AND event_param3 IN ({0}))" },
        { "spell_loot_template", "Entry IN ({0})" },
        { "trainer_spell", "SpellId IN ({0}) OR ReqAbility1 IN ({0}) OR ReqAbility2 IN ({0}) OR ReqAbility3 IN ({0})" }
    };

    std::string Join(IdSet const& ids, char separator)
    {
        std::string result;
        for (uint32 id : ids)
        {
            if (!result.empty())
                result += separator;
            result += std::to_string(id);
        }

        return result;
    }

    bool HasRowsWith(SpellColumn const& column, std::string const& commaList, std::string const& patternList)
    {
        std::string const condition = fmt::format(fmt::runtime(column.Condition), commaList, patternList);
        return WorldDatabase.Query(Trinity::StringFormat("SELECT 1 FROM {} WHERE {} LIMIT 1", column.Table, condition).c_str()) != nullptr;
    }

    void FindTables(IdSet const& spells, bool onlyCopies, std::set<std::string>& tables)
    {
        if (spells.empty())
            return;

        std::string const commaList = Join(spells, ',');
        std::string const patternList = Join(spells, '|');
        for (SpellColumn const& column : SpellColumns)
            if ((column.CopiesValues || !onlyCopies) && !tables.contains(column.Table) && HasRowsWith(column, commaList, patternList))
                tables.insert(column.Table);
    }
}

void AddTablesOfSpells(IdSet const& changed, IdSet const& added, Plan& plan, Report& report)
{
    std::set<std::string> tables;
    FindTables(added, false, tables);
    FindTables(changed, true, tables);
    tables.insert("conditions");                            // implicit target conditions are a part of SpellInfo

    // The manager has already checked the tables of the plan
    Plan additions;
    for (std::string const& table : tables)
        if (!plan.Tables.contains(table) && TableReload::GetKind(table))
            additions.Tables.insert(table);

    TableReload::Check(additions, report);
    plan.Tables.merge(additions.Tables);
}
}

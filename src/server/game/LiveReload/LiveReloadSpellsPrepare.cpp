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
#include "Player.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "StringFormat.h"

using namespace LiveReload;

namespace
{
    Spells::IdSet GetChangedIdSet(DbcStage const& stage, char const* file)
    {
        std::vector<uint32> const ids = stage.GetChangedIds(file);
        return Spells::IdSet(ids.begin(), ids.end());
    }

    bool HasEffectWithValue(Aura const* aura, AuraType type, Spells::IdSet const& miscValues)
    {
        for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (AuraEffect const* effect = aura->GetEffect(i))
                if (effect->GetAuraType() == type && miscValues.contains(uint32(effect->GetMiscValue())))
                    return true;

        return false;
    }

    // The end of these auras takes away the spells and stats listed in the record
    uint32 RemoveAurasOfRecords(AuraType type, Spells::IdSet const& records)
    {
        if (records.empty())
            return 0;

        uint32 count = 0;
        for (Unit* unit : Spells::SpellUsers::Collect().Units)
        {
            if (!unit->IsInWorld())
                continue;

            std::vector<Aura*> auras;
            for (auto const& [spellId, aura] : unit->GetOwnedAuras())
                if (HasEffectWithValue(aura, type, records))
                    auras.push_back(aura);

            for (Aura* aura : auras)
                unit->RemoveOwnedAura(aura);

            count += auras.size();
        }

        return count;
    }

    void RemoveChangedGlyphs(Spells::IdSet const& glyphs)
    {
        if (glyphs.empty())
            return;

        for (Player* player : Spells::GetPlayers())
        {
            bool usesAny = false;
            for (uint8 slot = 0; slot < MAX_GLYPH_SLOT_INDEX; ++slot)
            {
                uint32 const glyphId = player->GetGlyph(player->GetActiveTalentGroup(), slot);
                if (!glyphs.contains(glyphId))
                    continue;

                usesAny = true;
                if (GlyphPropertiesEntry const* glyph = sGlyphPropertiesStore.LookupEntry(glyphId))
                    player->RemoveAurasDueToSpell(glyph->SpellID);
            }

            // a change of this file alone does not rebuild the spells, so nothing else would cast the new ones
            if (usesAny)
                player->m_Events.AddEventAtOffset([player] { Spells::CastGlyphSpells(player); }, 1ms);
        }
    }
}

void SpellReload::PrepareDbcCommit(DbcStage const& stage, Report& report)
{
    uint32 const forms = RemoveAurasOfRecords(SPELL_AURA_MOD_SHAPESHIFT, GetChangedIdSet(stage, "SpellShapeshiftForm.dbc"));
    if (forms)
        report.Applied(Trinity::StringFormat("SpellShapeshiftForm.dbc: {} units left a changed form", forms));

    RemoveAurasOfRecords(SPELL_AURA_OVERRIDE_SPELLS, GetChangedIdSet(stage, "OverrideSpellData.dbc"));
    RemoveChangedGlyphs(GetChangedIdSet(stage, "GlyphProperties.dbc"));
    Spells::RememberTalentRanks(stage);
}

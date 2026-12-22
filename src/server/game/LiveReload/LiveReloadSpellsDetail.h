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

#ifndef TRINITYCORE_LIVE_RELOAD_SPELLS_DETAIL_H
#define TRINITYCORE_LIVE_RELOAD_SPELLS_DETAIL_H

#include "LiveReload.h"
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Creature;
class DynamicObject;
class Player;
class Unit;

namespace LiveReload
{
    class DbcStage;
}

/// Shared by the LiveReloadSpells*.cpp files only.
namespace LiveReload::Spells
{
    using IdSet = std::unordered_set<uint32>;

    /// Everything on the maps that can cast or carry an aura. Removed objects stay allocated until the
    /// next map update, so the pointers may be used within one reload after a check of IsInWorld.
    struct SpellUsers
    {
        std::vector<Player*> Players;
        std::vector<Unit*> Units;                   // with the players
        std::vector<DynamicObject*> DynamicObjects;

        static SpellUsers Collect();
    };

    std::vector<Player*> GetPlayers();

    /// Ends every use of some spells. An aura is taken off with the values its spell has at that moment,
    /// one that stays on a unit while they change leaves wrong stats or broken lists behind.
    class ActiveSpellRemover
    {
    public:
        explicit ActiveSpellRemover(IdSet const& spells) : _spells(spells) { }

        /// Returns false if some aura or cast comes back each time.
        bool Run();

        uint32 GetRemovedAuraCount() const { return _removedAuras; }

        /// Gives creatures the auras back they have because of their template, spawn or totem spell.
        void RestoreCreatureAuras() const;

    private:
        bool RemoveFrom(Unit* unit);
        bool InterruptCasts(Unit* unit) const;
        bool RemoveOwnedAuras(Unit* unit);
        bool RemoveAppliedAuras(Unit* unit) const;

        IdSet const& _spells;
        uint32 _removedAuras = 0;
        std::unordered_set<Creature*> _creatures;   // that lost auras
    };

    /// Unlearning a spell can take a weapon off. The bonuses of worn items are suspended during a reload,
    /// they would be removed twice.
    class OffhandCheckPause
    {
    public:
        OffhandCheckPause();
        ~OffhandCheckPause();
        OffhandCheckPause(OffhandCheckPause const&) = delete;
        OffhandCheckPause& operator=(OffhandCheckPause const&) = delete;

        /// Makes up for the check after the reload.
        void CheckLater(Player* player) const;

    private:
        bool _wasEnabled;
    };

    /// Casts the spells of all active glyphs whose aura is missing.
    void CastGlyphSpells(Player* player);

    /// The pet aura spells that players gave their pets before spell_pet_auras was loaded again
    using PetAuraSpells = std::unordered_map<Player*, IdSet>;
    PetAuraSpells GetPetAuraSpells();

    struct PlayerRefresh
    {
        IdSet Spells;                               // changed and new
        IdSet SkillLines;                           // of changed and new records in SkillLineAbility.dbc
        bool TalentsChanged = false;
        PetAuraSpells OldPetAuras;
    };

    /// Brings back what a player or pet has permanently because of the spells it knows, and adds what is new.
    void RefreshPlayers(PlayerRefresh const& refresh);

    /// Keeps the ranks of all talents in a staged Talent.dbc as they are before the commit. Adds to what it
    /// remembers until ResetLostTalents uses it.
    void RememberTalentRanks(DbcStage const& stage);

    /// Resets the talents of players and pets who own a remembered rank that their trees no longer have.
    /// Saves the players, so it may only run when nothing can refuse the new spells anymore.
    void ResetLostTalents(Report& report);

    /// Adds the tables whose loader copied values of these spells or skipped rows because a spell did not exist.
    void AddTablesOfSpells(IdSet const& changed, IdSet const& added, Plan& plan, Report& report);
}

#endif // TRINITYCORE_LIVE_RELOAD_SPELLS_DETAIL_H

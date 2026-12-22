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

/*
 * Neutral characters: a character that belongs to neither side.
 *
 * - Other players are enemies, on both sides, unless they are in the same group or guild.
 * - The people of the other side leave them alone (yellow), and are friendly inside the capitals.
 * - No fights below Neutral.MinFightLevel, and none in Dalaran and Shattrath as for everybody.
 *
 * The choice is one bit in characters.extra_flags. All settings are in worldserver.conf ("Neutral.*").
 */

#include "Player.h"
#include "CharacterCache.h"
#include "DatabaseEnv.h"
#include "DBCStores.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "ReputationMgr.h"
#include "World.h"
#include "WorldSession.h"
#include <algorithm>
#include <set>

namespace
{
    // First faction template of each side, only used to show a player as an enemy to their own side
    enum NeutralFactionTemplates
    {
        FACTION_TEMPLATE_HUMAN = 1,
        FACTION_TEMPLATE_ORC   = 2
    };

    // Factions of the people of one side, found through their faction templates
    std::vector<uint32> FindFactionsOfSide(uint32 team)
    {
        uint32 const sideMask = team == ALLIANCE ? FACTION_MASK_ALLIANCE : FACTION_MASK_HORDE;
        uint32 const otherMask = team == ALLIANCE ? FACTION_MASK_HORDE : FACTION_MASK_ALLIANCE;

        // the factions of the players themselves are never changed
        std::set<uint32> skip = { 0 };
        for (ChrRacesEntry const* race : sChrRacesStore)
            if (FactionTemplateEntry const* playerFaction = sFactionTemplateStore.LookupEntry(race->FactionID))
                skip.insert(playerFaction->Faction);

        std::set<uint32> found;
        for (FactionTemplateEntry const* entry : sFactionTemplateStore)
        {
            if (entry->FactionGroup & FACTION_MASK_MONSTER)
                continue;

            if (entry->FactionGroup & otherMask)            // used by both sides, for example people to escort
                skip.insert(entry->Faction);
            else if (entry->FactionGroup & sideMask || (entry->FriendGroup & sideMask && entry->EnemyGroup & otherMask))
                found.insert(entry->Faction);
        }

        std::vector<uint32> factions;
        std::set_difference(found.begin(), found.end(), skip.begin(), skip.end(), std::back_inserter(factions));
        return factions;
    }

    std::vector<uint32> const& GetFactionsOfSide(uint32 team)
    {
        static std::vector<uint32> const alliance = FindFactionsOfSide(ALLIANCE);
        static std::vector<uint32> const horde = FindFactionsOfSide(HORDE);
        return team == ALLIANCE ? alliance : horde;
    }

    bool IsZoneFlagged(uint32 zoneId, uint32 flag)
    {
        AreaTableEntry const* zone = sAreaTableStore.LookupEntry(zoneId);
        return zone && (zone->Flags & flag);
    }
}

bool Player::IsNeutral() const
{
    return (m_ExtraFlags & PLAYER_EXTRA_NEUTRAL) && sWorld->getBoolConfig(CONFIG_NEUTRAL_ENABLE);
}

bool Player::IsNeutralHere() const
{
    if (!IsNeutral() || IsGameMaster())
        return false;

    // battlegrounds, arenas and Wintergrasp are fought side against side
    if (Map const* map = FindMap())
        if (map->IsBattlegroundOrArena())
            return false;

    return !IsZoneFlagged(GetZoneId(), AREA_FLAG_WINTERGRASP);
}

void Player::SetNeutral(bool on)
{
    if (on)
        m_ExtraFlags |= PLAYER_EXTRA_NEUTRAL;
    else
        m_ExtraFlags &= ~PLAYER_EXTRA_NEUTRAL;

    sCharacterCache->UpdateCharacterNeutral(GetGUID(), on);

    if (!IsInWorld())
        return;

    UpdateNeutralReactions(GetZoneId());
    RefreshPlayerRelations();
}

/*static*/ bool Player::CanMixSides(ObjectGuid const& first, ObjectGuid const& second)
{
    return sWorld->getBoolConfig(CONFIG_NEUTRAL_ENABLE) &&
        (sCharacterCache->IsCharacterNeutral(first) || sCharacterCache->IsCharacterNeutral(second));
}

NeutralRelation Player::GetNeutralRelation(Player const* other) const
{
    if (other == this || IsGameMaster() || other->IsGameMaster())
        return NeutralRelation::None;

    if (!IsNeutralHere() && !other->IsNeutralHere())
        return NeutralRelation::None;

    if (IsInRaidWith(other) || (GetGuildId() && GetGuildId() == other->GetGuildId()))
        return NeutralRelation::Friend;

    uint8 const minLevel = sWorld->getIntConfig(CONFIG_NEUTRAL_MIN_FIGHT_LEVEL);
    if (GetLevel() < minLevel || other->GetLevel() < minLevel)
        return NeutralRelation::Friend;

    if (!sWorld->getBoolConfig(CONFIG_NEUTRAL_FIGHT_IN_CAPITALS) &&
        (IsZoneFlagged(GetZoneId(), AREA_FLAG_CAPITAL) || IsZoneFlagged(other->GetZoneId(), AREA_FLAG_CAPITAL)))
        return NeutralRelation::Friend;

    return NeutralRelation::Enemy;
}

uint32 Player::GetFactionShownTo(Player const* viewer, uint32 faction) const
{
    switch (GetNeutralRelation(viewer))
    {
        case NeutralRelation::Friend:
            return viewer->GetFaction();
        case NeutralRelation::Enemy:
            return viewer->GetTeam() == ALLIANCE ? FACTION_TEMPLATE_ORC : FACTION_TEMPLATE_HUMAN;
        default:
            return faction;
    }
}

uint32 Player::GetChannelTeam(AreaTableEntry const* zone) const
{
    // a neutral character hears the General and Trade channels of the side that owns the land
    if (zone && IsNeutral())
    {
        if (zone->FactionGroupMask == AREATEAM_ALLY)
            return ALLIANCE;
        if (zone->FactionGroupMask == AREATEAM_HORDE)
            return HORDE;
    }

    return GetTeam();
}

void Player::UpdateNeutralReactions(uint32 zoneId, bool send /*= true*/)
{
    std::map<uint32, ReputationRank> reactions;

    // instances keep the usual sides, their fights are made for them
    if (IsNeutral() && !IsZoneFlagged(zoneId, AREA_FLAG_WINTERGRASP) && !(FindMap() && FindMap()->Instanceable()))
    {
        ReputationRank const rank = IsZoneFlagged(zoneId, AREA_FLAG_CAPITAL) ? REP_FRIENDLY : REP_NEUTRAL;
        for (uint32 factionId : GetFactionsOfSide(GetTeam() == ALLIANCE ? HORDE : ALLIANCE))
            reactions.emplace(factionId, rank);
    }

    if (GetReputationMgr().SetNeutralReactions(std::move(reactions)) && send)
        GetReputationMgr().SendForceReactions();
}

void Player::RefreshPlayerRelations()
{
    if (!IsInWorld() || !sWorld->getBoolConfig(CONFIG_NEUTRAL_ENABLE))
        return;

    // the client gets faction and PvP flags of another player as they look from its own side
    auto resend = [](Player* player)
    {
        player->ForceValuesUpdateAtIndex(UNIT_FIELD_BYTES_2);
        player->ForceValuesUpdateAtIndex(UNIT_FIELD_FACTIONTEMPLATE);
        for (Unit* unit : player->m_Controlled)
        {
            unit->ForceValuesUpdateAtIndex(UNIT_FIELD_BYTES_2);
            unit->ForceValuesUpdateAtIndex(UNIT_FIELD_FACTIONTEMPLATE);
        }
    };

    bool const neutral = (m_ExtraFlags & PLAYER_EXTRA_NEUTRAL) != 0;
    bool any = neutral;
    for (ObjectGuid const& guid : m_clientGUIDs)
    {
        if (!guid.IsPlayer())
            continue;

        Player* other = ObjectAccessor::GetPlayer(*this, guid);
        if (!other || (!neutral && !other->IsNeutral()))
            continue;

        any = true;
        resend(other);
    }

    if (any)
        resend(this);
}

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

#include "LiveReloadTablesDetail.h"
#include "LiveReloadTables.h"

namespace LiveReload
{
namespace Tables
{
std::map<std::string, TableInfo> const& GetRegistry()
{
    // The database also has mirrors of DBC files nobody reads.
    static std::map<std::string, TableInfo> const registry =
    {
        { "access_requirement",                 { Step::AccessRequirements, Kind::Database } },
        { "achievement_criteria_data",          { Step::AchievementCriteriaData, Kind::Database } },
        { "achievement_reward",                 { Step::AchievementRewards, Kind::Database } },
        { "achievement_reward_locale",          { Step::AchievementRewardLocales, Kind::Database } },
        { "areatrigger_involvedrelation",       { Step::QuestAreaTriggers, Kind::Database } },
        { "areatrigger_scripts",                { Step::AreaTriggerScripts, Kind::Database } },
        { "areatrigger_tavern",                 { Step::TavernAreaTriggers, Kind::Database } },
        { "areatrigger_teleport",               { Step::AreaTriggerTeleports, Kind::Database } },
        { "battleground_template",              { Step::BattlegroundTemplates, Kind::Database } },
        // battlemaster_entry and npc_spellclick_spells: their loaders strip npcflags, only creature_template brings them back
        { "battlemaster_entry",                 { Step::CreatureTemplates, Kind::Database } },
        { "broadcast_text",                     { Step::BroadcastTexts, Kind::Database } },
        { "broadcast_text_locale",              { Step::BroadcastTexts, Kind::Database } },
        { "conditions",                         { Step::Conditions, Kind::Database } },
        { "creature_classlevelstats",           { Step::CreatureClassLevelStats, Kind::Templates } },
        { "creature_default_trainer",           { Step::Trainers, Kind::Database } },
        { "creature_equip_template",            { Step::CreatureEquipment, Kind::Templates } },
        { "creature_loot_template",             { Step::LootCreature, Kind::Database } },
        { "creature_model_info",                { Step::CreatureModelInfo, Kind::Templates } },
        { "creature_movement_override",         { Step::CreatureMovementOverrides, Kind::Database } },
        { "creature_onkill_reputation",         { Step::ReputationOnKill, Kind::Database } },
        { "creature_questender",                { Step::CreatureQuestRelations, Kind::Database } },
        { "creature_questitem",                 { Step::CreatureQuestItems, Kind::Database } },
        { "creature_queststarter",              { Step::CreatureQuestRelations, Kind::Database } },
        { "creature_summon_groups",             { Step::CreatureSummonGroups, Kind::Database } },
        { "creature_template",                  { Step::CreatureTemplates, Kind::Templates } },
        { "creature_template_addon",            { Step::CreatureTemplateAddons, Kind::Templates } },
        { "creature_template_locale",           { Step::CreatureLocales, Kind::Database } },
        { "creature_template_movement",         { Step::CreatureTemplates, Kind::Templates } },
        { "creature_template_resistance",       { Step::CreatureTemplates, Kind::Templates } },
        { "creature_template_spell",            { Step::CreatureTemplates, Kind::Templates } },
        { "creature_text",                      { Step::CreatureTexts, Kind::Database } },
        { "creature_text_locale",               { Step::CreatureTextLocales, Kind::Database } },
        { "disables",                           { Step::Disables, Kind::Database } },
        { "disenchant_loot_template",           { Step::LootDisenchant, Kind::Database } },
        { "event_scripts",                      { Step::EventScripts, Kind::Database } },
        { "exploration_basexp",                 { Step::ExplorationXp, Kind::Database } },
        { "fishing_loot_template",              { Step::LootFishing, Kind::Database } },
        { "game_event_seasonal_questrelation",  { Step::Quests, Kind::Templates } },
        { "game_tele",                          { Step::GameTeleports, Kind::Database } },
        { "game_weather",                       { Step::Weather, Kind::Database } },
        { "gameobject_loot_template",           { Step::LootGameObject, Kind::Database } },
        { "gameobject_overrides",               { Step::GameObjectOverrides, Kind::Templates } },
        { "gameobject_questender",              { Step::GameObjectQuestRelations, Kind::Database } },
        { "gameobject_questitem",               { Step::GameObjectQuestItems, Kind::Database } },
        { "gameobject_queststarter",            { Step::GameObjectQuestRelations, Kind::Database } },
        { "gameobject_template",                { Step::GameObjectTemplates, Kind::Templates } },
        { "gameobject_template_addon",          { Step::GameObjectTemplateAddons, Kind::Templates } },
        { "gameobject_template_locale",         { Step::GameObjectLocales, Kind::Database } },
        { "gossip_menu",                        { Step::Conditions, Kind::Database } },
        { "gossip_menu_option",                 { Step::Conditions, Kind::Database } },
        { "gossip_menu_option_locale",          { Step::GossipMenuOptionLocales, Kind::Database } },
        { "graveyard_zone",                     { Step::Graveyards, Kind::Database } },
        { "instance_encounters",                { Step::InstanceEncounters, Kind::Database } },
        { "instance_template",                  { Step::InstanceTemplates, Kind::Database } },
        { "item_enchantment_template",          { Step::ItemEnchantments, Kind::Database } },
        { "item_loot_template",                 { Step::LootItem, Kind::Database } },
        { "item_set_names",                     { Step::ItemSetNames, Kind::Database } },
        { "item_set_names_locale",              { Step::ItemSetNames, Kind::Database } },
        { "item_template",                      { Step::ItemTemplates, Kind::Items } },
        { "item_template_locale",               { Step::ItemLocales, Kind::Database } },
        { "lfg_dungeon_rewards",                { Step::LfgRewards, Kind::Database } },
        { "lfg_dungeon_template",               { Step::LfgDungeons, Kind::Database } },
        { "mail_level_reward",                  { Step::MailLevelRewards, Kind::Database } },
        { "mail_loot_template",                 { Step::LootMail, Kind::Database } },
        { "milling_loot_template",              { Step::LootMilling, Kind::Database } },
        { "npc_spellclick_spells",              { Step::CreatureTemplates, Kind::Database } },
        { "npc_text",                           { Step::NpcTexts, Kind::Database } },
        { "npc_text_locale",                    { Step::NpcTextLocales, Kind::Database } },
        { "npc_vendor",                         { Step::Vendors, Kind::Database } },
        { "page_text",                          { Step::PageTexts, Kind::Database } },
        { "page_text_locale",                   { Step::PageTextLocales, Kind::Database } },
        { "pet_levelstats",                     { Step::PetLevelStats, Kind::Database } },
        { "pickpocketing_loot_template",        { Step::LootPickpocketing, Kind::Database } },
        { "player_classlevelstats",             { Step::PlayerInfo, Kind::Database } },
        { "player_factionchange_achievement",   { Step::FactionChangeAchievements, Kind::Database } },
        { "player_factionchange_items",         { Step::FactionChangeItems, Kind::Database } },
        { "player_factionchange_quests",        { Step::FactionChangeQuests, Kind::Database } },
        { "player_factionchange_reputations",   { Step::FactionChangeReputations, Kind::Database } },
        { "player_factionchange_spells",        { Step::FactionChangeSpells, Kind::Database } },
        { "player_factionchange_titles",        { Step::FactionChangeTitles, Kind::Database } },
        { "player_levelstats",                  { Step::PlayerInfo, Kind::Database } },
        { "player_totem_model",                 { Step::PlayerTotemModels, Kind::Database } },
        { "player_xp_for_level",                { Step::PlayerInfo, Kind::Database } },
        { "playercreateinfo",                   { Step::PlayerInfo, Kind::Database } },
        { "playercreateinfo_action",            { Step::PlayerInfo, Kind::Database } },
        { "playercreateinfo_cast_spell",        { Step::PlayerInfo, Kind::Database } },
        { "playercreateinfo_item",              { Step::PlayerInfo, Kind::Database } },
        { "playercreateinfo_skills",            { Step::PlayerInfo, Kind::Database } },
        { "playercreateinfo_spell_custom",      { Step::PlayerInfo, Kind::Database } },
        { "points_of_interest",                 { Step::PointsOfInterest, Kind::Database } },
        { "points_of_interest_locale",          { Step::PointOfInterestLocales, Kind::Database } },
        { "prospecting_loot_template",          { Step::LootProspecting, Kind::Database } },
        { "quest_details",                      { Step::Quests, Kind::Templates } },
        { "quest_greeting",                     { Step::QuestGreetings, Kind::Database } },
        { "quest_greeting_locale",              { Step::QuestGreetingLocales, Kind::Database } },
        { "quest_mail_sender",                  { Step::Quests, Kind::Templates } },
        { "quest_offer_reward",                 { Step::Quests, Kind::Templates } },
        { "quest_offer_reward_locale",          { Step::QuestOfferRewardLocales, Kind::Database } },
        { "quest_poi",                          { Step::QuestPoi, Kind::Database } },
        { "quest_poi_points",                   { Step::QuestPoi, Kind::Database } },
        { "quest_request_items",                { Step::Quests, Kind::Templates } },
        { "quest_request_items_locale",         { Step::QuestRequestItemsLocales, Kind::Database } },
        { "quest_template",                     { Step::Quests, Kind::Templates } },
        { "quest_template_addon",               { Step::Quests, Kind::Templates } },
        { "quest_template_locale",              { Step::QuestLocales, Kind::Database } },
        { "reference_loot_template",            { Step::LootReference, Kind::Database } },
        { "reputation_reward_rate",             { Step::ReputationRewardRates, Kind::Database } },
        { "reputation_spillover_template",      { Step::ReputationSpillover, Kind::Database } },
        { "skill_discovery_template",           { Step::SkillDiscovery, Kind::Database } },
        { "skill_extra_item_template",          { Step::SkillExtraItems, Kind::Database } },
        { "skill_fishing_base_level",           { Step::SkillFishing, Kind::Database } },
        { "skill_perfect_item_template",        { Step::SkillPerfectItems, Kind::Database } },
        { "skinning_loot_template",             { Step::LootSkinning, Kind::Database } },
        { "smart_scripts",                      { Step::SmartScripts, Kind::Database } },
        { "spell_area",                         { Step::SpellRebuild, Kind::Spells } },
        { "spell_bonus_data",                   { Step::SpellBonuses, Kind::Database } },
        { "spell_custom_attr",                  { Step::SpellRebuild, Kind::Spells } },
        { "spell_enchant_proc_data",            { Step::SpellEnchantProcs, Kind::Database } },
        { "spell_group",                        { Step::SpellGroups, Kind::Database } },
        { "spell_group_stack_rules",            { Step::SpellGroups, Kind::Database } },
        { "spell_learn_spell",                  { Step::SpellLearnSpells, Kind::Database } },
        { "spell_linked_spell",                 { Step::SpellRebuild, Kind::Spells } },
        { "spell_loot_template",                { Step::LootSpell, Kind::Database } },
        { "spell_pet_auras",                    { Step::SpellRebuild, Kind::Spells } },
        { "spell_proc",                         { Step::SpellProcs, Kind::Database } },
        { "spell_ranks",                        { Step::SpellRebuild, Kind::Spells } },
        { "spell_required",                     { Step::SpellRequired, Kind::Database } },
        { "spell_script_names",                 { Step::SpellScriptNames, Kind::Database } },
        { "spell_target_position",              { Step::SpellTargetPositions, Kind::Database } },
        { "spell_threat",                       { Step::SpellThreats, Kind::Database } },
        { "trainer",                            { Step::Trainers, Kind::Database } },
        { "trainer_locale",                     { Step::Trainers, Kind::Database } },
        { "trainer_spell",                      { Step::Trainers, Kind::Database } },
        { "trinity_string",                     { Step::TrinityStrings, Kind::Database } },
        { "vehicle_accessory",                  { Step::VehicleAccessories, Kind::Database } },
        { "vehicle_seat_addon",                 { Step::VehicleSeatAddons, Kind::Database } },
        { "vehicle_template",                   { Step::VehicleTemplates, Kind::Database } },
        { "vehicle_template_accessory",         { Step::VehicleTemplateAccessories, Kind::Database } },
        { "waypoint_data",                      { Step::Waypoints, Kind::Database } },
        { "waypoint_scripts",                   { Step::WaypointScripts, Kind::Database } }
    };

    return registry;
}
}

Optional<Kind> TableReload::GetKind(std::string const& table)
{
    auto itr = Tables::GetRegistry().find(table);
    if (itr == Tables::GetRegistry().end())
        return {};

    return itr->second.Type;
}

std::vector<std::string> TableReload::GetTables()
{
    // the manager asks for the tables at startup, the only time when all of them are known to be good
    Tables::GetFilledTables();

    std::vector<std::string> tables;
    for (auto const& [table, info] : Tables::GetRegistry())
        tables.push_back(table);

    return tables;
}

std::set<std::string> const& TableReload::GetRestartOnlyTables()
{
    // their loaders add to what is there, or running objects hold pointers into their stores
    static std::set<std::string> const tables =
    {
        "battlefield_template",
        "command",
        "game_event",
        "game_event_arena_seasons",
        "game_event_battleground_holiday",
        "game_event_condition",
        "game_event_creature",
        "game_event_creature_quest",
        "game_event_gameobject",
        "game_event_gameobject_quest",
        "game_event_model_equip",
        "game_event_npc_vendor",
        "game_event_npcflag",
        "game_event_pool",
        "game_event_prerequisite",
        "game_event_quest_condition",
        "holiday_dates",
        "instance_spawn_groups",
        "outdoorpvp_template",
        "pet_name_generation",
        "pool_members",
        "pool_template",
        "quest_pool_members",
        "quest_pool_template",
        "script_spline_chain_meta",
        "script_spline_chain_waypoints",
        "spawn_group_template",
        "transports",
        "warden_checks"
    };

    return tables;
}

std::set<std::string> const& TableReload::GetUnwatchedTables()
{
    static std::set<std::string> const tables =
    {
        "creature",
        "creature_addon",
        "creature_formations",
        "gameobject",
        "gameobject_addon",
        "linked_respawn",
        "spawn_group"
    };

    return tables;
}
}

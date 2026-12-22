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
#include "AchievementMgr.h"
#include "BattlegroundMgr.h"
#include "ConditionMgr.h"
#include "CreatureTextMgr.h"
#include "DisableMgr.h"
#include "GameEventMgr.h"
#include "ItemEnchantmentMgr.h"
#include "LFGMgr.h"
#include "LootMgr.h"
#include "ObjectMgr.h"
#include "SkillDiscovery.h"
#include "SkillExtraItems.h"
#include "SmartScriptMgr.h"
#include "SpellMgr.h"
#include "WeatherMgr.h"
#include <array>

namespace LiveReload::Tables
{
namespace
{
    struct StepInfo
    {
        Loader Load = nullptr;
        std::vector<Step> FollowUps;        // later steps only, their data is lost or outdated after this one
    };

    using StepInfos = std::array<StepInfo, std::size_t(Step::Max)>;

    void SetTemplateSteps(StepInfos& infos)
    {
        auto set = [&infos](Step step, Loader load, std::vector<Step> followUps = {}) { infos[std::size_t(step)] = { load, std::move(followUps) }; };

        set(Step::CreatureModelInfo, [] { sObjectMgr->LoadCreatureModelInfo(); });
        set(Step::GameObjectTemplates, [] { sObjectMgr->LoadGameObjectTemplate(); },
            { Step::GameObjectTemplateAddons, Step::GameObjectQuestRelations, Step::GameObjectsForQuests, Step::SmartScripts, Step::GameObjectQueries });
        set(Step::GameObjectTemplateAddons, [] { sObjectMgr->LoadGameObjectTemplateAddons(); });
        set(Step::GameObjectOverrides, [] { sObjectMgr->LoadGameObjectOverrides(); });
        set(Step::GameObjectLocales, [] { sObjectMgr->LoadGameObjectLocales(); }, { Step::GameObjectQueries });
        // flags the loaders below set or remove, and rows they skipped because of the old template
        set(Step::CreatureTemplates, []
        {
            sObjectMgr->LoadCreatureTemplates();
            sSpellMgr->LoadPetDefaultSpells();              // copies of the spells in the templates
        },
            { Step::CreatureTemplateAddons, Step::CreatureMovementOverrides, Step::CreatureQuestRelations, Step::SpellClicks, Step::InstanceEncounters,
              Step::BattleMasters, Step::Trainers, Step::Vendors, Step::SmartScripts, Step::CreatureQueries });
        set(Step::CreatureTemplateAddons, [] { sObjectMgr->LoadCreatureTemplateAddons(); });
        set(Step::CreatureLocales, [] { sObjectMgr->LoadCreatureLocales(); }, { Step::CreatureQueries });
        set(Step::CreatureEquipment, [] { sObjectMgr->LoadEquipmentTemplates(); });
        set(Step::CreatureMovementOverrides, [] { sObjectMgr->LoadCreatureMovementOverrides(); });
        set(Step::CreatureClassLevelStats, [] { sObjectMgr->LoadCreatureClassLevelStats(); });
        set(Step::CreatureSummonGroups, [] { sObjectMgr->LoadTempSummons(); });
        set(Step::GameObjectQuestItems, [] { sObjectMgr->LoadGameObjectQuestItems(); }, { Step::GameObjectsForQuests, Step::GameObjectQueries });
        set(Step::CreatureQuestItems, [] { sObjectMgr->LoadCreatureQuestItems(); }, { Step::CreatureQueries });
        set(Step::SpellClicks, [] { sObjectMgr->LoadNPCSpellClickSpells(); });
        set(Step::VehicleTemplates, [] { sObjectMgr->LoadVehicleTemplate(); });
        set(Step::VehicleTemplateAccessories, [] { sObjectMgr->LoadVehicleTemplateAccessories(); });
        set(Step::VehicleAccessories, [] { sObjectMgr->LoadVehicleAccessories(); });
        set(Step::VehicleSeatAddons, [] { sObjectMgr->LoadVehicleSeatAddon(); });
        set(Step::InstanceEncounters, [] { sObjectMgr->LoadInstanceEncounters(); });
        set(Step::GameObjectsForQuests, [] { sObjectMgr->LoadGameObjectForQuests(); });
        set(Step::BattleMasters, [] { sBattlegroundMgr->LoadBattleMastersEntry(); });
        set(Step::SmartScripts, [] { sSmartScriptMgr->LoadSmartAIFromDB(); });
        set(Step::CreatureQueries, [] { sObjectMgr->InitializeQueriesData(QUERY_DATA_CREATURES); });
        set(Step::GameObjectQueries, [] { sObjectMgr->InitializeQueriesData(QUERY_DATA_GAMEOBJECTS); });
    }

    void SetQuestSteps(StepInfos& infos)
    {
        auto set = [&infos](Step step, Loader load, std::vector<Step> followUps = {}) { infos[std::size_t(step)] = { load, std::move(followUps) }; };

        set(Step::Quests, []
        {
            sObjectMgr->LoadQuests();
            DisableMgr::CheckQuestDisables();
            sGameEventMgr->LoadSeasonalQuestRelations();
        }, { Step::CreatureQuestRelations, Step::GameObjectQuestRelations, Step::QuestGreetings, Step::SpellAreas, Step::QuestAreaTriggers,
             Step::GameObjectsForQuests, Step::Conditions, Step::EventScripts, Step::SmartScripts, Step::QuestQueries });
        set(Step::QuestPoi, [] { sObjectMgr->LoadQuestPOI(); }, { Step::QuestPoiQueries });
        set(Step::QuestLocales, [] { sObjectMgr->LoadQuestLocales(); }, { Step::QuestQueries });
        set(Step::QuestOfferRewardLocales, [] { sObjectMgr->LoadQuestOfferRewardLocale(); });
        set(Step::QuestRequestItemsLocales, [] { sObjectMgr->LoadQuestRequestItemsLocale(); });
        set(Step::CreatureQuestRelations, []
        {
            sObjectMgr->LoadCreatureQuestStarters();
            sObjectMgr->LoadCreatureQuestEnders();
            sGameEventMgr->ReapplyCreatureQuestStarters();
        });
        set(Step::GameObjectQuestRelations, []
        {
            sObjectMgr->LoadGameobjectQuestStarters();
            sObjectMgr->LoadGameobjectQuestEnders();
            sGameEventMgr->ReapplyGameObjectQuestStarters();
        }, { Step::GameObjectsForQuests });
        set(Step::QuestGreetings, [] { sObjectMgr->LoadQuestGreetings(); });
        set(Step::QuestGreetingLocales, [] { sObjectMgr->LoadQuestGreetingLocales(); });
        set(Step::QuestAreaTriggers, [] { sObjectMgr->LoadQuestAreaTriggers(); });
        set(Step::QuestQueries, [] { sObjectMgr->InitializeQueriesData(QUERY_DATA_QUESTS); });
        set(Step::QuestPoiQueries, [] { sObjectMgr->InitializeQueriesData(QUERY_DATA_POIS); });
    }

    void SetTextAndItemSteps(StepInfos& infos)
    {
        auto set = [&infos](Step step, Loader load, std::vector<Step> followUps = {}) { infos[std::size_t(step)] = { load, std::move(followUps) }; };

        set(Step::TrinityStrings, [] { sObjectMgr->LoadTrinityStrings(); });
        // the locales are stored inside of the texts
        set(Step::BroadcastTexts, []
        {
            sObjectMgr->LoadBroadcastTexts();
            sObjectMgr->LoadBroadcastTextLocales();
        }, { Step::NpcTexts, Step::Conditions, Step::CreatureTexts });
        set(Step::PageTexts, [] { sObjectMgr->LoadPageTexts(); });
        set(Step::PageTextLocales, [] { sObjectMgr->LoadPageTextLocales(); });
        set(Step::NpcTexts, [] { sObjectMgr->LoadGossipText(); }, { Step::Conditions });
        set(Step::NpcTextLocales, [] { sObjectMgr->LoadNpcTextLocales(); });
        set(Step::ItemLocales, [] { sObjectMgr->LoadItemLocales(); }, { Step::ItemQueries });
        set(Step::ItemEnchantments, [] { LoadRandomEnchantmentsTable(); });
        set(Step::ItemSetNames, []
        {
            sObjectMgr->LoadItemSetNames();
            sObjectMgr->LoadItemSetNameLocales();
        });
        set(Step::PointsOfInterest, [] { sObjectMgr->LoadPointsOfInterest(); });
        set(Step::PointOfInterestLocales, [] { sObjectMgr->LoadPointOfInterestLocales(); });
        set(Step::GossipMenuOptionLocales, [] { sObjectMgr->LoadGossipMenuItemsLocales(); });
        set(Step::CreatureTexts, [] { sCreatureTextMgr->LoadCreatureTexts(); });
        set(Step::CreatureTextLocales, [] { sCreatureTextMgr->LoadCreatureTextLocales(); });
        set(Step::ItemQueries, [] { sObjectMgr->InitializeQueriesData(QUERY_DATA_ITEMS); });
    }

    void SetSpellSteps(StepInfos& infos)
    {
        auto set = [&infos](Step step, Loader load, std::vector<Step> followUps = {}) { infos[std::size_t(step)] = { load, std::move(followUps) }; };

        // the lists of implicit target conditions belong to the spells
        set(Step::SpellRebuild, nullptr, { Step::Conditions });
        set(Step::SpellRequired, [] { sSpellMgr->LoadSpellRequired(); });
        set(Step::SpellLearnSpells, [] { sSpellMgr->LoadSpellLearnSpells(); });
        set(Step::SpellGroups, []
        {
            sSpellMgr->LoadSpellGroups();
            sSpellMgr->LoadSpellGroupStackRules();
        });
        set(Step::SpellProcs, [] { sSpellMgr->LoadSpellProcs(); });
        set(Step::SpellBonuses, [] { sSpellMgr->LoadSpellBonuses(); });
        set(Step::SpellThreats, [] { sSpellMgr->LoadSpellThreats(); });
        set(Step::SpellEnchantProcs, [] { sSpellMgr->LoadSpellEnchantProcData(); });
        set(Step::SpellAreas, [] { sSpellMgr->LoadSpellAreas(); });
        set(Step::SpellTargetPositions, [] { sSpellMgr->LoadSpellTargetPositions(); });
        set(Step::SpellScriptNames, []
        {
            sObjectMgr->LoadSpellScriptNames();
            sObjectMgr->ValidateSpellScripts();
        });
    }

    void SetLootSteps(StepInfos& infos)
    {
        auto set = [&infos](Step step, Loader load, std::vector<Step> followUps = { Step::Conditions }) { infos[std::size_t(step)] = { load, std::move(followUps) }; };

        set(Step::LootCreature, [] { LoadLootTemplates_Creature(); LootTemplates_Creature.CheckLootRefs(); });
        set(Step::LootFishing, [] { LoadLootTemplates_Fishing(); LootTemplates_Fishing.CheckLootRefs(); });
        set(Step::LootGameObject, [] { LoadLootTemplates_Gameobject(); LootTemplates_Gameobject.CheckLootRefs(); }, { Step::GameObjectsForQuests, Step::Conditions });
        set(Step::LootItem, [] { LoadLootTemplates_Item(); LootTemplates_Item.CheckLootRefs(); });
        set(Step::LootMail, [] { LoadLootTemplates_Mail(); LootTemplates_Mail.CheckLootRefs(); });
        set(Step::LootMilling, [] { LoadLootTemplates_Milling(); LootTemplates_Milling.CheckLootRefs(); });
        set(Step::LootPickpocketing, [] { LoadLootTemplates_Pickpocketing(); LootTemplates_Pickpocketing.CheckLootRefs(); });
        set(Step::LootSkinning, [] { LoadLootTemplates_Skinning(); LootTemplates_Skinning.CheckLootRefs(); });
        set(Step::LootDisenchant, [] { LoadLootTemplates_Disenchant(); LootTemplates_Disenchant.CheckLootRefs(); });
        set(Step::LootProspecting, [] { LoadLootTemplates_Prospecting(); LootTemplates_Prospecting.CheckLootRefs(); });
        set(Step::LootSpell, [] { LoadLootTemplates_Spell(); LootTemplates_Spell.CheckLootRefs(); });
        set(Step::LootReference, [] { LoadLootTemplates_Reference(); }, { Step::GameObjectsForQuests, Step::Conditions });
    }

    void SetWorldSteps(StepInfos& infos)
    {
        auto set = [&infos](Step step, Loader load, std::vector<Step> followUps = {}) { infos[std::size_t(step)] = { load, std::move(followUps) }; };

        set(Step::ReputationRewardRates, [] { sObjectMgr->LoadReputationRewardRate(); });
        set(Step::ReputationOnKill, [] { sObjectMgr->LoadReputationOnKill(); });
        set(Step::ReputationSpillover, [] { sObjectMgr->LoadReputationSpilloverTemplate(); });
        set(Step::Weather, [] { WeatherMgr::LoadWeatherData(); });
        set(Step::Disables, []
        {
            DisableMgr::LoadDisables();
            DisableMgr::CheckQuestDisables();
        }, { Step::BattlegroundTemplates });
        set(Step::AreaTriggerTeleports, [] { sObjectMgr->LoadAreaTriggerTeleports(); }, { Step::LfgDungeons });
        set(Step::AccessRequirements, [] { sObjectMgr->LoadAccessRequirements(); });
        set(Step::TavernAreaTriggers, [] { sObjectMgr->LoadTavernAreaTriggers(); });
        set(Step::AreaTriggerScripts, [] { sObjectMgr->LoadAreaTriggerScripts(); });
        set(Step::LfgDungeons, [] { sLFGMgr->LoadLFGDungeons(); });
        set(Step::InstanceTemplates, [] { sObjectMgr->LoadInstanceTemplate(); });
        set(Step::LfgRewards, [] { sLFGMgr->LoadRewards(); });
        set(Step::Graveyards, [] { sObjectMgr->LoadGraveyardZones(); });
        set(Step::BattlegroundTemplates, [] { sBattlegroundMgr->LoadBattlegroundTemplates(); });
        set(Step::GameTeleports, [] { sObjectMgr->LoadGameTele(); });
        // the default trainers point to the trainers
        set(Step::Trainers, []
        {
            sObjectMgr->LoadTrainers();
            sObjectMgr->LoadCreatureDefaultTrainers();
        }, { Step::Conditions });
        set(Step::Vendors, []
        {
            sObjectMgr->LoadVendors();
            sGameEventMgr->ReapplyVendorItems();
        });
        set(Step::Conditions, [] { sConditionMgr->LoadConditions(true); });
        set(Step::EventScripts, [] { sObjectMgr->LoadEventScripts(); });
        set(Step::WaypointScripts, [] { sObjectMgr->LoadWaypointScripts(); });
    }

    void SetPlayerSteps(StepInfos& infos)
    {
        auto set = [&infos](Step step, Loader load) { infos[std::size_t(step)] = { load, {} }; };

        set(Step::PlayerInfo, [] { sObjectMgr->LoadPlayerInfo(); });
        set(Step::PlayerTotemModels, [] { sObjectMgr->LoadPlayerTotemModels(); });
        set(Step::ExplorationXp, [] { sObjectMgr->LoadExplorationBaseXP(); });
        set(Step::PetLevelStats, [] { sObjectMgr->LoadPetLevelInfo(); });
        set(Step::MailLevelRewards, [] { sObjectMgr->LoadMailLevelRewards(); });
        set(Step::SkillDiscovery, [] { LoadSkillDiscoveryTable(); });
        set(Step::SkillExtraItems, [] { LoadSkillExtraItemTable(); });
        set(Step::SkillPerfectItems, [] { LoadSkillPerfectItemTable(); });
        set(Step::SkillFishing, [] { sObjectMgr->LoadFishingBaseSkillLevel(); });
        set(Step::AchievementCriteriaData, [] { sAchievementMgr->LoadAchievementCriteriaData(); });
        set(Step::AchievementRewards, [] { sAchievementMgr->LoadRewards(); });
        set(Step::AchievementRewardLocales, [] { sAchievementMgr->LoadRewardLocales(); });
        set(Step::FactionChangeAchievements, [] { sObjectMgr->LoadFactionChangeAchievements(); });
        set(Step::FactionChangeItems, [] { sObjectMgr->LoadFactionChangeItems(); });
        set(Step::FactionChangeQuests, [] { sObjectMgr->LoadFactionChangeQuests(); });
        set(Step::FactionChangeReputations, [] { sObjectMgr->LoadFactionChangeReputations(); });
        set(Step::FactionChangeSpells, [] { sObjectMgr->LoadFactionChangeSpells(); });
        set(Step::FactionChangeTitles, [] { sObjectMgr->LoadFactionChangeTitles(); });
    }

    StepInfo const& GetStepInfo(Step step)
    {
        static StepInfos const infos = []
        {
            StepInfos result;
            SetTemplateSteps(result);
            SetQuestSteps(result);
            SetTextAndItemSteps(result);
            SetSpellSteps(result);
            SetLootSteps(result);
            SetWorldSteps(result);
            SetPlayerSteps(result);
            return result;
        }();

        return infos[std::size_t(step)];
    }
}

Loader GetLoader(Step step)
{
    return GetStepInfo(step).Load;
}

StepSet GetSteps(std::string const& table)
{
    StepSet steps;
    auto itr = GetRegistry().find(table);
    if (itr == GetRegistry().end())
        return steps;

    steps.set(std::size_t(itr->second.FirstStep));
    // follow-ups come later, so one pass finds the follow-ups of follow-ups too
    for (std::size_t i = std::size_t(itr->second.FirstStep); i < steps.size(); ++i)
        if (steps.test(i))
            for (Step followUp : GetStepInfo(Step(i)).FollowUps)
                steps.set(std::size_t(followUp));

    return steps;
}
}

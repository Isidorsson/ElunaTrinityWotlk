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

#include "DBCStores.h"
#include "DBCFileLoader.h"
#include "DBCfmt.h"
#include "Containers.h"
#include "Errors.h"
#include "IteratorPair.h"
#include "Log.h"
#include "ObjectDefines.h"
#include "Optional.h"
#include "Regex.h"
#include "SharedDefines.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "Util.h"
#include <boost/filesystem/operations.hpp>
#include <algorithm>
#include <map>

// temporary hack until includes are sorted out (don't want to pull in Windows.h)
#ifdef GetClassName
#undef GetClassName
#endif

typedef std::map<uint16, uint32> AreaFlagByAreaID;
typedef std::map<uint32, uint32> AreaFlagByMapID;
typedef std::map<std::pair<uint32, Difficulty>, MapDifficultyEntry const*> MapDifficultyMap;
typedef std::tuple<int16, int8, int32> WMOAreaTableKey;
typedef std::map<WMOAreaTableKey, WMOAreaTableEntry const*> WMOAreaInfoByTripple;

DBCStorage <AreaTableEntry> sAreaTableStore(AreaTableEntryfmt);
DBCStorage <AreaGroupEntry> sAreaGroupStore(AreaGroupEntryfmt);

static WMOAreaInfoByTripple sWMOAreaInfoByTripple;

DBCStorage <AchievementEntry> sAchievementStore(Achievementfmt);
DBCStorage <AchievementCriteriaEntry> sAchievementCriteriaStore(AchievementCriteriafmt);
DBCStorage <AreaTriggerEntry> sAreaTriggerStore(AreaTriggerEntryfmt);
DBCStorage <AuctionHouseEntry> sAuctionHouseStore(AuctionHouseEntryfmt);
DBCStorage <BankBagSlotPricesEntry> sBankBagSlotPricesStore(BankBagSlotPricesEntryfmt);
DBCStorage <BannedAddOnsEntry> sBannedAddOnsStore(BannedAddOnsfmt);
DBCStorage <BattlemasterListEntry> sBattlemasterListStore(BattlemasterListEntryfmt);
DBCStorage <BarberShopStyleEntry> sBarberShopStyleStore(BarberShopStyleEntryfmt);
DBCStorage <CharacterFacialHairStylesEntry> sCharacterFacialHairStylesStore(CharacterFacialHairStylesfmt);
std::unordered_map<uint32, CharacterFacialHairStylesEntry const*> sCharFacialHairMap;
DBCStorage <CharSectionsEntry> sCharSectionsStore(CharSectionsEntryfmt);
std::unordered_multimap<uint32, CharSectionsEntry const*> sCharSectionMap;
DBCStorage <CharStartOutfitEntry> sCharStartOutfitStore(CharStartOutfitEntryfmt);
std::map<uint32, CharStartOutfitEntry const*> sCharStartOutfitMap;
DBCStorage <CharTitlesEntry> sCharTitlesStore(CharTitlesEntryfmt);
DBCStorage <ChatChannelsEntry> sChatChannelsStore(ChatChannelsEntryfmt);
DBCStorage <ChrClassesEntry> sChrClassesStore(ChrClassesEntryfmt);
DBCStorage <ChrRacesEntry> sChrRacesStore(ChrRacesEntryfmt);
DBCStorage <CinematicCameraEntry> sCinematicCameraStore(CinematicCameraEntryfmt);
DBCStorage <CinematicSequencesEntry> sCinematicSequencesStore(CinematicSequencesEntryfmt);
DBCStorage <CreatureDisplayInfoEntry> sCreatureDisplayInfoStore(CreatureDisplayInfofmt);
DBCStorage <CreatureDisplayInfoExtraEntry> sCreatureDisplayInfoExtraStore(CreatureDisplayInfoExtrafmt);
DBCStorage <CreatureFamilyEntry> sCreatureFamilyStore(CreatureFamilyfmt);
DBCStorage <CreatureModelDataEntry> sCreatureModelDataStore(CreatureModelDatafmt);
DBCStorage <CreatureSpellDataEntry> sCreatureSpellDataStore(CreatureSpellDatafmt);
DBCStorage <CreatureTypeEntry> sCreatureTypeStore(CreatureTypefmt);
DBCStorage <CurrencyTypesEntry> sCurrencyTypesStore(CurrencyTypesfmt);

DBCStorage <DestructibleModelDataEntry> sDestructibleModelDataStore(DestructibleModelDatafmt);
DBCStorage <DungeonEncounterEntry> sDungeonEncounterStore(DungeonEncounterfmt);
DBCStorage <DurabilityQualityEntry> sDurabilityQualityStore(DurabilityQualityfmt);
DBCStorage <DurabilityCostsEntry> sDurabilityCostsStore(DurabilityCostsfmt);

DBCStorage <EmotesEntry> sEmotesStore(EmotesEntryfmt);
DBCStorage <EmotesTextEntry> sEmotesTextStore(EmotesTextEntryfmt);
typedef std::tuple<uint32, uint32, uint32> EmotesTextSoundKey;
static std::map<EmotesTextSoundKey, EmotesTextSoundEntry const*> sEmotesTextSoundMap;
DBCStorage <EmotesTextSoundEntry> sEmotesTextSoundStore(EmotesTextSoundEntryfmt);

typedef std::map<uint32, SimpleFactionsList> FactionTeamMap;
static FactionTeamMap sFactionTeamMap;
DBCStorage <FactionEntry> sFactionStore(FactionEntryfmt);
DBCStorage <FactionTemplateEntry> sFactionTemplateStore(FactionTemplateEntryfmt);

// Used exclusively for data validation
DBCStorage <GameObjectArtKitEntry> sGameObjectArtKitStore(GameObjectArtKitfmt);

DBCStorage <GameObjectDisplayInfoEntry> sGameObjectDisplayInfoStore(GameObjectDisplayInfofmt);
DBCStorage <GemPropertiesEntry> sGemPropertiesStore(GemPropertiesEntryfmt);
DBCStorage <GlyphPropertiesEntry> sGlyphPropertiesStore(GlyphPropertiesfmt);
DBCStorage <GlyphSlotEntry> sGlyphSlotStore(GlyphSlotfmt);

DBCStorage <GtBarberShopCostBaseEntry>    sGtBarberShopCostBaseStore(GtBarberShopCostBasefmt);
DBCStorage <GtCombatRatingsEntry>         sGtCombatRatingsStore(GtCombatRatingsfmt);
DBCStorage <GtChanceToMeleeCritBaseEntry> sGtChanceToMeleeCritBaseStore(GtChanceToMeleeCritBasefmt);
DBCStorage <GtChanceToMeleeCritEntry>     sGtChanceToMeleeCritStore(GtChanceToMeleeCritfmt);
DBCStorage <GtChanceToSpellCritBaseEntry> sGtChanceToSpellCritBaseStore(GtChanceToSpellCritBasefmt);
DBCStorage <GtChanceToSpellCritEntry>     sGtChanceToSpellCritStore(GtChanceToSpellCritfmt);
DBCStorage <GtNPCManaCostScalerEntry>     sGtNPCManaCostScalerStore(GtNPCManaCostScalerfmt);
DBCStorage <GtOCTClassCombatRatingScalarEntry> sGtOCTClassCombatRatingScalarStore(GtOCTClassCombatRatingScalarfmt);
DBCStorage <GtOCTRegenHPEntry>            sGtOCTRegenHPStore(GtOCTRegenHPfmt);
//DBCStorage <GtOCTRegenMPEntry>            sGtOCTRegenMPStore(GtOCTRegenMPfmt);  -- not used currently
DBCStorage <GtRegenHPPerSptEntry>         sGtRegenHPPerSptStore(GtRegenHPPerSptfmt);
DBCStorage <GtRegenMPPerSptEntry>         sGtRegenMPPerSptStore(GtRegenMPPerSptfmt);

DBCStorage <HolidaysEntry>                sHolidaysStore(Holidaysfmt);

DBCStorage <ItemEntry>                    sItemStore(Itemfmt);
DBCStorage <ItemBagFamilyEntry>           sItemBagFamilyStore(ItemBagFamilyfmt);
//DBCStorage <ItemCondExtCostsEntry> sItemCondExtCostsStore(ItemCondExtCostsEntryfmt);
//DBCStorage <ItemDisplayInfoEntry> sItemDisplayInfoStore(ItemDisplayTemplateEntryfmt); -- not used currently
DBCStorage <ItemExtendedCostEntry> sItemExtendedCostStore(ItemExtendedCostEntryfmt);
DBCStorage <ItemLimitCategoryEntry> sItemLimitCategoryStore(ItemLimitCategoryEntryfmt);
DBCStorage <ItemRandomPropertiesEntry> sItemRandomPropertiesStore(ItemRandomPropertiesfmt);
DBCStorage <ItemRandomSuffixEntry> sItemRandomSuffixStore(ItemRandomSuffixfmt);
DBCStorage <ItemSetEntry> sItemSetStore(ItemSetEntryfmt);

DBCStorage <LFGDungeonEntry> sLFGDungeonStore(LFGDungeonEntryfmt);
DBCStorage <LFGDungeonExpansionEntry> sLFGDungeonExpansionStore(LFGDungeonExpansionfmt);
DBCStorage <LightEntry> sLightStore(LightEntryfmt);
DBCStorage <LiquidTypeEntry> sLiquidTypeStore(LiquidTypefmt);
DBCStorage <LockEntry> sLockStore(LockEntryfmt);

DBCStorage <MailTemplateEntry> sMailTemplateStore(MailTemplateEntryfmt);
DBCStorage <MapEntry> sMapStore(MapEntryfmt);

// DBC used only for initialization sMapDifficultyMap at startup.
DBCStorage <MapDifficultyEntry> sMapDifficultyStore(MapDifficultyEntryfmt); // only for loading
static MapDifficultyMap sMapDifficultyMap;

DBCStorage <MovieEntry> sMovieStore(MovieEntryfmt);

DBCStorage<NamesProfanityEntry> sNamesProfanityStore(NamesProfanityEntryfmt);
DBCStorage<NamesReservedEntry> sNamesReservedStore(NamesReservedEntryfmt);
typedef std::array<std::vector<Trinity::wregex>, TOTAL_LOCALES> NameValidationRegexContainer;
NameValidationRegexContainer NamesProfaneValidators;
NameValidationRegexContainer NamesReservedValidators;

DBCStorage <OverrideSpellDataEntry> sOverrideSpellDataStore(OverrideSpellDatafmt);

DBCStorage <PowerDisplayEntry> sPowerDisplayStore(PowerDisplayfmt);
DBCStorage <PvPDifficultyEntry> sPvPDifficultyStore(PvPDifficultyfmt);

DBCStorage <QuestSortEntry> sQuestSortStore(QuestSortEntryfmt);
DBCStorage <QuestXPEntry>   sQuestXPStore(QuestXPfmt);
DBCStorage <QuestFactionRewEntry>  sQuestFactionRewardStore(QuestFactionRewardfmt);
DBCStorage <RandPropPointsEntry> sRandPropPointsStore(RandPropPointsfmt);
DBCStorage <ScalingStatDistributionEntry> sScalingStatDistributionStore(ScalingStatDistributionfmt);
DBCStorage <ScalingStatValuesEntry> sScalingStatValuesStore(ScalingStatValuesfmt);

DBCStorage <SkillLineEntry> sSkillLineStore(SkillLinefmt);
DBCStorage <SkillLineAbilityEntry> sSkillLineAbilityStore(SkillLineAbilityfmt);
DBCStorage <SkillRaceClassInfoEntry> sSkillRaceClassInfoStore(SkillRaceClassInfofmt);
std::unordered_map<uint32, std::vector<SkillLineAbilityEntry const*>> SkillLineAbilitiesBySkill;
SkillRaceClassInfoMap SkillRaceClassInfoBySkill;

DBCStorage <SkillTiersEntry> sSkillTiersStore(SkillTiersfmt);

DBCStorage <SoundEntriesEntry> sSoundEntriesStore(SoundEntriesfmt);

DBCStorage <SpellItemEnchantmentEntry> sSpellItemEnchantmentStore(SpellItemEnchantmentfmt);
DBCStorage <SpellItemEnchantmentConditionEntry> sSpellItemEnchantmentConditionStore(SpellItemEnchantmentConditionfmt);
DBCStorage <SpellEntry> sSpellStore(SpellEntryfmt);
PetFamilySpellsStore sPetFamilySpellsStore;

DBCStorage <SpellCastTimesEntry> sSpellCastTimesStore(SpellCastTimefmt);
DBCStorage <SpellCategoryEntry> sSpellCategoryStore(SpellCategoryfmt);
DBCStorage <SpellDifficultyEntry> sSpellDifficultyStore(SpellDifficultyfmt);
DBCStorage <SpellDurationEntry> sSpellDurationStore(SpellDurationfmt);
DBCStorage <SpellFocusObjectEntry> sSpellFocusObjectStore(SpellFocusObjectfmt);
DBCStorage <SpellRadiusEntry> sSpellRadiusStore(SpellRadiusfmt);
DBCStorage <SpellRangeEntry> sSpellRangeStore(SpellRangefmt);
DBCStorage <SpellRuneCostEntry> sSpellRuneCostStore(SpellRuneCostfmt);
DBCStorage <SpellShapeshiftFormEntry> sSpellShapeshiftFormStore(SpellShapeshiftFormfmt);
DBCStorage <SpellVisualEntry> sSpellVisualStore(SpellVisualfmt);
DBCStorage <StableSlotPricesEntry> sStableSlotPricesStore(StableSlotPricesfmt);
DBCStorage <SummonPropertiesEntry> sSummonPropertiesStore(SummonPropertiesfmt);
DBCStorage <TalentEntry> sTalentStore(TalentEntryfmt);
TalentSpellPosMap sTalentSpellPosMap;
std::unordered_set<uint32> sPetTalentSpells;
DBCStorage <TalentTabEntry> sTalentTabStore(TalentTabEntryfmt);

// store absolute bit position for first rank for talent inspect
static uint32 sTalentTabPages[MAX_CLASSES][3];

DBCStorage <TaxiNodesEntry> sTaxiNodesStore(TaxiNodesEntryfmt);
TaxiMask sTaxiNodesMask;
TaxiMask sOldContinentsNodesMask;
TaxiMask sHordeTaxiNodesMask;
TaxiMask sAllianceTaxiNodesMask;
TaxiMask sDeathKnightTaxiNodesMask;

// DBC used only for initialization sTaxiPathSetBySource at startup.
TaxiPathSetBySource sTaxiPathSetBySource;
DBCStorage <TaxiPathEntry> sTaxiPathStore(TaxiPathEntryfmt);

// DBC used only for initialization sTaxiPathNodeStore at startup.
TaxiPathNodesByPath sTaxiPathNodesByPath;
static DBCStorage <TaxiPathNodeEntry> sTaxiPathNodeStore(TaxiPathNodeEntryfmt);

DBCStorage <TeamContributionPointsEntry> sTeamContributionPointsStore(TeamContributionPointsfmt);
DBCStorage <TotemCategoryEntry> sTotemCategoryStore(TotemCategoryEntryfmt);
DBCStorage <TransportAnimationEntry> sTransportAnimationStore(TransportAnimationfmt);
DBCStorage <TransportRotationEntry> sTransportRotationStore(TransportRotationfmt);
DBCStorage <VehicleEntry> sVehicleStore(VehicleEntryfmt);
DBCStorage <VehicleSeatEntry> sVehicleSeatStore(VehicleSeatEntryfmt);
DBCStorage <WMOAreaTableEntry> sWMOAreaTableStore(WMOAreaTableEntryfmt);
DBCStorage <WorldMapAreaEntry> sWorldMapAreaStore(WorldMapAreaEntryfmt);
DBCStorage <WorldMapOverlayEntry> sWorldMapOverlayStore(WorldMapOverlayEntryfmt);
DBCStorage <WorldSafeLocsEntry> sWorldSafeLocsStore(WorldSafeLocsEntryfmt);

namespace
{
    // One bit per locale with its own folder of DBC files
    uint32 AvailableDbcLocales = 0xFFFFFFFF;
}

std::vector<DBCFileInfo> const& GetDBCFiles()
{
    static std::vector<DBCFileInfo> const files =
    {
        { .Name = "AreaTable.dbc", .Store = &sAreaTableStore, .RequiredId = 4987 }, // last area added in 3.3.5a
        { "Achievement_Criteria.dbc", &sAchievementCriteriaStore },
        { "AreaTrigger.dbc", &sAreaTriggerStore },
        { "AreaGroup.dbc", &sAreaGroupStore },
        { "AuctionHouse.dbc", &sAuctionHouseStore },
        { "BankBagSlotPrices.dbc", &sBankBagSlotPricesStore },
        { "BannedAddOns.dbc", &sBannedAddOnsStore },
        { "BattlemasterList.dbc", &sBattlemasterListStore },
        { "BarberShopStyle.dbc", &sBarberShopStyleStore },
        { "CharacterFacialHairStyles.dbc", &sCharacterFacialHairStylesStore },
        { "CharSections.dbc", &sCharSectionsStore },
        { .Name = "CharStartOutfit.dbc", .Store = &sCharStartOutfitStore, .IsEditedByServer = true },
        { .Name = "CharTitles.dbc", .Store = &sCharTitlesStore, .RequiredId = 177 }, // last char title added in 3.3.5a
        { "ChatChannels.dbc", &sChatChannelsStore },
        { "ChrClasses.dbc", &sChrClassesStore },
        { "ChrRaces.dbc", &sChrRacesStore },
        { "CinematicCamera.dbc", &sCinematicCameraStore },
        { "CinematicSequences.dbc", &sCinematicSequencesStore },
        { "CreatureDisplayInfo.dbc", &sCreatureDisplayInfoStore },
        { "CreatureDisplayInfoExtra.dbc", &sCreatureDisplayInfoExtraStore },
        { "CreatureFamily.dbc", &sCreatureFamilyStore },
        { "CreatureModelData.dbc", &sCreatureModelDataStore },
        { "CreatureSpellData.dbc", &sCreatureSpellDataStore },
        { "CreatureType.dbc", &sCreatureTypeStore },
        { "CurrencyTypes.dbc", &sCurrencyTypesStore },
        { "DestructibleModelData.dbc", &sDestructibleModelDataStore },
        { "DungeonEncounter.dbc", &sDungeonEncounterStore },
        { "DurabilityCosts.dbc", &sDurabilityCostsStore },
        { "DurabilityQuality.dbc", &sDurabilityQualityStore },
        { "Emotes.dbc", &sEmotesStore },
        { "EmotesText.dbc", &sEmotesTextStore },
        { "EmotesTextSound.dbc", &sEmotesTextSoundStore },
        { "Faction.dbc", &sFactionStore },
        { "FactionTemplate.dbc", &sFactionTemplateStore },
        { "GameObjectArtKit.dbc", &sGameObjectArtKitStore },
        { .Name = "GameObjectDisplayInfo.dbc", .Store = &sGameObjectDisplayInfoStore, .IsEditedByServer = true },
        { .Name = "GemProperties.dbc", .Store = &sGemPropertiesStore, .RequiredId = 1629 }, // last gem property added in 3.3.5a
        { "GlyphProperties.dbc", &sGlyphPropertiesStore },
        { "GlyphSlot.dbc", &sGlyphSlotStore },
        { "gtBarberShopCostBase.dbc", &sGtBarberShopCostBaseStore },
        { "gtCombatRatings.dbc", &sGtCombatRatingsStore },
        { "gtChanceToMeleeCritBase.dbc", &sGtChanceToMeleeCritBaseStore },
        { "gtChanceToMeleeCrit.dbc", &sGtChanceToMeleeCritStore },
        { "gtChanceToSpellCritBase.dbc", &sGtChanceToSpellCritBaseStore },
        { "gtChanceToSpellCrit.dbc", &sGtChanceToSpellCritStore },
        { "gtNPCManaCostScaler.dbc", &sGtNPCManaCostScalerStore },
        { "gtOCTClassCombatRatingScalar.dbc", &sGtOCTClassCombatRatingScalarStore },
        { "gtOCTRegenHP.dbc", &sGtOCTRegenHPStore },
        //{ "gtOCTRegenMP.dbc", &sGtOCTRegenMPStore }, -- not used currently
        { "gtRegenHPPerSpt.dbc", &sGtRegenHPPerSptStore },
        { "gtRegenMPPerSpt.dbc", &sGtRegenMPPerSptStore },
        { .Name = "Holidays.dbc", .Store = &sHolidaysStore, .IsEditedByServer = true },
        { .Name = "Item.dbc", .Store = &sItemStore, .RequiredId = 56806 }, // last client known item added in 3.3.5a
        { "ItemBagFamily.dbc", &sItemBagFamilyStore },
        //{ "ItemDisplayInfo.dbc", &sItemDisplayInfoStore }, -- not used currently
        //{ "ItemCondExtCosts.dbc", &sItemCondExtCostsStore },
        { .Name = "ItemExtendedCost.dbc", .Store = &sItemExtendedCostStore, .RequiredId = 2997 }, // last item extended cost added in 3.3.5a
        { "ItemLimitCategory.dbc", &sItemLimitCategoryStore },
        { "ItemRandomProperties.dbc", &sItemRandomPropertiesStore },
        { "ItemRandomSuffix.dbc", &sItemRandomSuffixStore },
        { "ItemSet.dbc", &sItemSetStore },
        { "LFGDungeons.dbc", &sLFGDungeonStore },
        { "LFGDungeonExpansion.dbc", &sLFGDungeonExpansionStore },
        { "Light.dbc", &sLightStore },
        { "LiquidType.dbc", &sLiquidTypeStore },
        { .Name = "Lock.dbc", .Store = &sLockStore, .IsEditedByServer = true },
        { "MailTemplate.dbc", &sMailTemplateStore },
        { .Name = "Map.dbc", .Store = &sMapStore, .RequiredId = 724 }, // last map added in 3.3.5a
        { "MapDifficulty.dbc", &sMapDifficultyStore },
        { "Movie.dbc", &sMovieStore },
        { "NamesProfanity.dbc", &sNamesProfanityStore },
        { "NamesReserved.dbc", &sNamesReservedStore },
        { "OverrideSpellData.dbc", &sOverrideSpellDataStore },
        { "PowerDisplay.dbc", &sPowerDisplayStore },
        { "PvpDifficulty.dbc", &sPvPDifficultyStore },
        { "QuestXP.dbc", &sQuestXPStore },
        { "QuestFactionReward.dbc", &sQuestFactionRewardStore },
        { "QuestSort.dbc", &sQuestSortStore },
        { "RandPropPoints.dbc", &sRandPropPointsStore },
        { "ScalingStatDistribution.dbc", &sScalingStatDistributionStore },
        { "ScalingStatValues.dbc", &sScalingStatValuesStore },
        { "SkillLine.dbc", &sSkillLineStore },
        { .Name = "SkillLineAbility.dbc", .Store = &sSkillLineAbilityStore, .IsEditedByServer = true },
        { "SkillRaceClassInfo.dbc", &sSkillRaceClassInfoStore },
        { "SkillTiers.dbc", &sSkillTiersStore },
        { "SoundEntries.dbc", &sSoundEntriesStore },
        { "SpellCastTimes.dbc", &sSpellCastTimesStore },
        { "SpellCategory.dbc", &sSpellCategoryStore },
        { "SpellDuration.dbc", &sSpellDurationStore },
        { "SpellFocusObject.dbc", &sSpellFocusObjectStore },
        { "SpellItemEnchantment.dbc", &sSpellItemEnchantmentStore },
        { "SpellItemEnchantmentCondition.dbc", &sSpellItemEnchantmentConditionStore },
        { "SpellRadius.dbc", &sSpellRadiusStore },
        { "SpellRange.dbc", &sSpellRangeStore },
        { "SpellRuneCost.dbc", &sSpellRuneCostStore },
        { "SpellShapeshiftForm.dbc", &sSpellShapeshiftFormStore },
        { "SpellVisual.dbc", &sSpellVisualStore },
        { "StableSlotPrices.dbc", &sStableSlotPricesStore },
        { .Name = "SummonProperties.dbc", .Store = &sSummonPropertiesStore, .IsEditedByServer = true },
        { "Talent.dbc", &sTalentStore },
        { "TalentTab.dbc", &sTalentTabStore },
        { .Name = "TaxiNodes.dbc", .Store = &sTaxiNodesStore, .IsEditedByServer = true },
        { "TaxiPath.dbc", &sTaxiPathStore },
        { "TaxiPathNode.dbc", &sTaxiPathNodeStore },
        { "TeamContributionPoints.dbc", &sTeamContributionPointsStore },
        { "TotemCategory.dbc", &sTotemCategoryStore },
        { "TransportAnimation.dbc", &sTransportAnimationStore },
        { "TransportRotation.dbc", &sTransportRotationStore },
        { "Vehicle.dbc", &sVehicleStore },
        { "VehicleSeat.dbc", &sVehicleSeatStore },
        { "WMOAreaTable.dbc", &sWMOAreaTableStore },
        { "WorldMapArea.dbc", &sWorldMapAreaStore },
        { "WorldMapOverlay.dbc", &sWorldMapOverlayStore },
        { "WorldSafeLocs.dbc", &sWorldSafeLocsStore },
        { .Name = "Achievement.dbc", .Store = &sAchievementStore, .IsEditedByServer = true,
            .OverlayTable = "achievement_dbc", .OverlayFormat = CustomAchievementfmt, .OverlayIndex = CustomAchievementIndex },
        { .Name = "Spell.dbc", .Store = &sSpellStore, .RequiredId = 80864, // last added spell in 3.3.5a
            .OverlayTable = "spell_dbc", .OverlayFormat = CustomSpellEntryfmt, .OverlayIndex = CustomSpellEntryIndex },
        { .Name = "SpellDifficulty.dbc", .Store = &sSpellDifficultyStore,
            .OverlayTable = "spelldifficulty_dbc", .OverlayFormat = CustomSpellDifficultyfmt, .OverlayIndex = CustomSpellDifficultyIndex }
    };

    return files;
}

bool LoadDBCFile(DBCFileInfo const& file, DBCStorageBase& target, std::string const& dataPath, std::string& error)
{
    // A damaged file that is saved while the server runs must not replace good data
    DBCLoadMode const mode = &target == file.Store ? DBCLoadMode::Tolerant : DBCLoadMode::Strict;
    std::string const dbcPath = dataPath + "dbc/";
    if (!target.Load((dbcPath + file.Name).c_str(), mode, error))
        return false;

    // a locale that lacks a later file is no longer available, but its texts of this file are in use
    static std::map<DBCStorageBase const*, uint32> usedLocales;
    uint32 const locales = mode == DBCLoadMode::Tolerant ? AvailableDbcLocales : usedLocales[file.Store];
    for (uint8 i = 0; i < TOTAL_LOCALES; ++i)
    {
        if (!(locales & (1 << i)))
            continue;

        std::string const localizedName = dbcPath + localeNames[i] + '/' + file.Name;
        std::string problem;
        if (target.LoadStringsFrom(localizedName.c_str(), mode, problem))
        {
            usedLocales[file.Store] |= 1 << i;
            continue;
        }

        if (mode == DBCLoadMode::Strict)
        {
            error = std::string("the translation in dbc/") + localeNames[i] + " can not be used: " + problem;
            return false;
        }

        // An unusable file leaves only its own texts untranslated
        boost::system::error_code ignored;
        if (!boost::filesystem::exists(localizedName, ignored))
            AvailableDbcLocales &= ~(1 << i);               // mark as not available for speedup next checks
    }

    return !file.OverlayTable || target.LoadFromDB(file.OverlayTable, file.OverlayFormat, file.OverlayIndex, mode, error);
}

static void RebuildFacialHairMap()
{
    sCharFacialHairMap.clear();
    for (CharacterFacialHairStylesEntry const* entry : sCharacterFacialHairStylesStore.GetCurrentRecords())
        if (entry->RaceID && ((1 << (entry->RaceID - 1)) & RACEMASK_ALL_PLAYABLE) != 0) // ignore nonplayable races
            sCharFacialHairMap.insert({ entry->RaceID | (entry->SexID << 8) | (entry->VariationID << 16), entry });
}

static void RebuildCharSectionMap()
{
    sCharSectionMap.clear();
    for (CharSectionsEntry const* entry : sCharSectionsStore.GetCurrentRecords())
        if (entry->RaceID && ((1 << (entry->RaceID - 1)) & RACEMASK_ALL_PLAYABLE) != 0) // ignore nonplayable races
            sCharSectionMap.insert({ entry->BaseSection | (entry->SexID << 8) | (entry->RaceID << 16), entry });
}

static uint32 GetStartOutfitKey(CharStartOutfitEntry const* outfit)
{
    return outfit->RaceID | (outfit->ClassID << 8) | (outfit->SexID << 16);
}

static void RebuildStartOutfitMap()
{
    sCharStartOutfitMap.clear();
    for (CharStartOutfitEntry const* outfit : sCharStartOutfitStore.GetCurrentRecords())
        sCharStartOutfitMap[GetStartOutfitKey(outfit)] = outfit;
}

static void RebuildEmotesTextSoundMap()
{
    sEmotesTextSoundMap.clear();
    for (EmotesTextSoundEntry const* entry : sEmotesTextSoundStore.GetCurrentRecords())
        sEmotesTextSoundMap[EmotesTextSoundKey(entry->EmotesTextID, entry->RaceID, entry->SexID)] = entry;
}

static void RebuildFactionTeamMap()
{
    sFactionTeamMap.clear();
    for (FactionEntry const* faction : sFactionStore.GetCurrentRecords())
    {
        if (faction->ParentFactionID)
        {
            SimpleFactionsList& flist = sFactionTeamMap[faction->ParentFactionID];
            flist.push_back(faction->ID);
        }
    }
}

static void CorrectGameObjectDisplayInfo()
{
    for (GameObjectDisplayInfoEntry const* info : sGameObjectDisplayInfoStore)
    {
        if (info->GeoBoxMax.X < info->GeoBoxMin.X)
            std::swap(*(float*)(&info->GeoBoxMax.X), *(float*)(&info->GeoBoxMin.X));
        if (info->GeoBoxMax.Y < info->GeoBoxMin.Y)
            std::swap(*(float*)(&info->GeoBoxMax.Y), *(float*)(&info->GeoBoxMin.Y));
        if (info->GeoBoxMax.Z < info->GeoBoxMin.Z)
            std::swap(*(float*)(&info->GeoBoxMax.Z), *(float*)(&info->GeoBoxMin.Z));
    }
}

static void RebuildMapDifficultyMap()
{
    sMapDifficultyMap.clear();

    // Players may be inside of an instance whose difficulty was removed
    for (MapDifficultyEntry const* entry : sMapDifficultyStore.GetRemovedRecords())
        sMapDifficultyMap[{ entry->MapID, Difficulty(entry->Difficulty) }] = entry;
    for (MapDifficultyEntry const* entry : sMapDifficultyStore.GetCurrentRecords())
        sMapDifficultyMap[{ entry->MapID, Difficulty(entry->Difficulty) }] = entry;
}

static Optional<Trinity::wregex> CompileNamePattern(char const* pattern, int32 language)
{
    std::wstring wpattern;
    if (language < -1 || language >= TOTAL_LOCALES || !Utf8toWStr(pattern, wpattern))
        return {};

    try
    {
        return Trinity::wregex(wpattern, Trinity::regex::perl | Trinity::regex::icase | Trinity::regex::optimize);
    }
    catch (std::runtime_error const&)
    {
        return {};
    }
}

bool IsValidNamePattern(char const* pattern, int32 language)
{
    return CompileNamePattern(pattern, language).has_value();
}

template<class T>
static void RebuildNameValidators(DBCStorage<T> const& store, NameValidationRegexContainer& validators)
{
    for (std::vector<Trinity::wregex>& patterns : validators)
        patterns.clear();

    for (T const* entry : store.GetCurrentRecords())
    {
        Optional<Trinity::wregex> const pattern = CompileNamePattern(entry->Name, entry->Language);
        ASSERT(pattern, "Invalid name pattern '%s' (language %d)", entry->Name, entry->Language);

        if (entry->Language != -1)
            validators[entry->Language].push_back(*pattern);
        else
            for (std::vector<Trinity::wregex>& patterns : validators)
                patterns.push_back(*pattern);
    }
}

static void RebuildSkillRaceClassInfoMap()
{
    SkillRaceClassInfoBySkill.clear();
    for (SkillRaceClassInfoEntry const* entry : sSkillRaceClassInfoStore.GetCurrentRecords())
        if (sSkillLineStore.LookupEntry(entry->SkillID))
            SkillRaceClassInfoBySkill.emplace(entry->SkillID, entry);
}

static void RebuildSkillLineAbilityMaps()
{
    sPetFamilySpellsStore.clear();
    SkillLineAbilitiesBySkill.clear();

    std::vector<CreatureFamilyEntry const*> const families = sCreatureFamilyStore.GetCurrentRecords();
    for (SkillLineAbilityEntry const* skillLine : sSkillLineAbilityStore.GetCurrentRecords())
    {
        SpellEntry const* spellInfo = sSpellStore.LookupEntry(skillLine->Spell);
        if (spellInfo && spellInfo->Attributes & SPELL_ATTR0_PASSIVE)
        {
            for (CreatureFamilyEntry const* cFamily : families)
            {
                if (skillLine->SkillLine != cFamily->SkillLine[0] && skillLine->SkillLine != cFamily->SkillLine[1])
                    continue;
                if (spellInfo->SpellLevel)
                    continue;

                if (skillLine->AcquireMethod != SKILL_LINE_ABILITY_LEARNED_ON_SKILL_LEARN)
                    continue;

                sPetFamilySpellsStore[cFamily->ID].insert(spellInfo->ID);
            }
        }

        SkillLineAbilitiesBySkill[skillLine->SkillLine].push_back(skillLine);
    }
}

static void RebuildSpellDifficultySearcher()
{
    sSpellMgr->ClearSpellDifficultyIds();
    for (SpellDifficultyEntry const* spellDiff : sSpellDifficultyStore.GetCurrentRecords())
    {
        SpellDifficultyEntry newEntry;
        memset(newEntry.DifficultySpellID, 0, 4*sizeof(uint32));
        for (uint8 x = 0; x < MAX_DIFFICULTY; ++x)
        {
            if (spellDiff->DifficultySpellID[x] <= 0 || !sSpellStore.LookupEntry(spellDiff->DifficultySpellID[x]))
            {
                if (spellDiff->DifficultySpellID[x] > 0)//don't show error if spell is <= 0, not all modes have spells and there are unknown negative values
                    TC_LOG_ERROR("sql.sql", "spelldifficulty_dbc: spell {} at field id:{} at spellid{} does not exist in SpellStore (spell.dbc), loaded as 0", spellDiff->DifficultySpellID[x], spellDiff->ID, x);
                newEntry.DifficultySpellID[x] = 0;//spell was <= 0 or invalid, set to 0
            }
            else
                newEntry.DifficultySpellID[x] = spellDiff->DifficultySpellID[x];
        }
        if (newEntry.DifficultySpellID[0] <= 0 || newEntry.DifficultySpellID[1] <= 0)//id0-1 must be always set!
            continue;

        for (uint8 x = 0; x < MAX_DIFFICULTY; ++x)
            if (newEntry.DifficultySpellID[x])
                sSpellMgr->SetSpellDifficultyId(uint32(newEntry.DifficultySpellID[x]), spellDiff->ID);
    }
}

static void AddTalents(std::vector<TalentEntry const*> const& talents)
{
    for (TalentEntry const* talentInfo : talents)
    {
        TalentTabEntry const* talentTab = sTalentTabStore.LookupEntry(talentInfo->TabID);
        for (uint8 j = 0; j < MAX_TALENT_RANK; ++j)
        {
            if (talentInfo->SpellRank[j])
            {
                sTalentSpellPosMap[talentInfo->SpellRank[j]] = TalentSpellPos(talentInfo->ID, j);
                if (talentTab && talentTab->PetTalentMask)
                    sPetTalentSpells.insert(talentInfo->SpellRank[j]);
            }
        }
    }
}

static void AddTalentTabs(std::vector<TalentTabEntry const*> const& tabs)
{
    for (TalentTabEntry const* talentTabInfo : tabs)
    {
        // prevent memory corruption; otherwise cls will become 12 below
        if ((talentTabInfo->ClassMask & CLASSMASK_ALL_PLAYABLE) == 0)
            continue;

        // store class talent tab pages
        for (uint32 cls = 1; cls < MAX_CLASSES; ++cls)
            if (talentTabInfo->ClassMask & (1 << (cls - 1)))
                sTalentTabPages[cls][talentTabInfo->OrderIndex] = talentTabInfo->ID;
    }
}

static void RebuildTalentMaps()
{
    sTalentSpellPosMap.clear();
    sPetTalentSpells.clear();
    memset(sTalentTabPages, 0, sizeof(sTalentTabPages));

    // Online players may still know a removed talent
    AddTalents(sTalentStore.GetRemovedRecords());
    AddTalents(sTalentStore.GetCurrentRecords());

    // prepare fast data access to bit pos of talent ranks for use at inspecting
    AddTalentTabs(sTalentTabStore.GetRemovedRecords());
    AddTalentTabs(sTalentTabStore.GetCurrentRecords());
}

bool IsScriptedTaxiPath(TaxiPathNodeList const& nodes)
{
    return !nodes.empty() && nodes[0] && nodes[0]->NodeIndex != 0;
}

static void RebuildTaxiPaths()
{
    // A script that takes over a path of the file adds its own start and end, those of the file lead to it as well
    sTaxiPathSetBySource.clear();
    for (TaxiPathEntry const* current : sTaxiPathStore.GetCurrentRecords())
        for (TaxiPathEntry const* entry : { sTaxiPathStore.LookupOriginal(current->ID), current })
            sTaxiPathSetBySource[entry->FromTaxiNode][entry->ToTaxiNode] = TaxiPathBySourceAndDestination(entry->ID, entry->Cost);

    uint32 const pathCount = sTaxiPathStore.GetNumRows();
    TaxiPathNodesByPath nodesByPath(pathCount);             // 0 and some other indexes not used
    for (TaxiPathNodeEntry const* entry : sTaxiPathNodeStore.GetCurrentRecords())
    {
        if (entry->PathID >= pathCount)
            continue;

        TaxiPathNodeList& nodes = nodesByPath[entry->PathID];
        if (nodes.size() <= entry->NodeIndex)
            nodes.resize(entry->NodeIndex + 1);

        nodes[entry->NodeIndex] = entry;
    }

    // Scripts add their nodes only to this container
    if (sTaxiPathNodesByPath.size() < pathCount)
        sTaxiPathNodesByPath.resize(pathCount);
    for (uint32 i = 0; i < pathCount; ++i)
        if (!nodesByPath[i].empty() && !IsScriptedTaxiPath(sTaxiPathNodesByPath[i]))
            sTaxiPathNodesByPath[i] = std::move(nodesByPath[i]);
}

static std::set<uint32> GetSpellTaxiPaths()
{
    std::set<uint32> spellPaths;
    for (SpellEntry const* sInfo : sSpellStore)
        for (uint8 j = 0; j < MAX_SPELL_EFFECTS; ++j)
            if (sInfo->Effect[j] == SPELL_EFFECT_SEND_TAXI)
                spellPaths.insert(sInfo->EffectMiscValue[j]);

    return spellPaths;
}

static bool HasOnlySpellPaths(uint32 nodeId, std::set<uint32> const& spellPaths)
{
    TaxiPathSetBySource::const_iterator src_i = sTaxiPathSetBySource.find(nodeId);
    if (src_i == sTaxiPathSetBySource.end() || src_i->second.empty())
        return false;

    for (auto const& [destination, path] : src_i->second)
        if (path.price || !spellPaths.contains(path.ID))
            return false;

    return true;
}

// The masks take their size from sTaxiNodesStore. Players have masks of the same size.
static void ResizeTaxiMasks()
{
    sTaxiNodesMask = {};
    sOldContinentsNodesMask = {};
    sHordeTaxiNodesMask = {};
    sAllianceTaxiNodesMask = {};
    sDeathKnightTaxiNodesMask = {};
}

// Initialize global taxinodes mask
// include existed nodes that have at least single not spell base (scripted) path
static void RebuildTaxiMasks()
{
    for (TaxiMask* mask : { &sTaxiNodesMask, &sOldContinentsNodesMask, &sHordeTaxiNodesMask, &sAllianceTaxiNodesMask, &sDeathKnightTaxiNodesMask })
        std::fill(mask->begin(), mask->end(), 0);

    std::set<uint32> const spellPaths = GetSpellTaxiPaths();
    for (uint32 id = 1; id < sTaxiNodesStore.GetNumRows(); ++id)
    {
        TaxiNodesEntry* node = const_cast<TaxiNodesEntry*>(sTaxiNodesStore.LookupEntry(id));

        // nodes added by scripts have ids that do not match their position
        if (!node || node->ID != id || sTaxiNodesStore.IsRemoved(id) || HasOnlySpellPaths(id, spellPaths))
            continue;

        // valid taxi network node
        uint32 field = uint32((id - 1) / (sizeof(TaxiMask::value_type) * 8));
        TaxiMask::value_type submask = TaxiMask::value_type(1 << ((id - 1) % (sizeof(TaxiMask::value_type) * 8)));
        if (field >= sTaxiNodesMask.size())
            break;

        sTaxiNodesMask[field] |= submask;

        // the masks depend on the mounts in the file, not on the one set below
        uint32 const* mounts = sTaxiNodesStore.LookupOriginal(id)->MountCreatureID;
        if (mounts[0] && mounts[0] != 32981)
            sHordeTaxiNodesMask[field] |= submask;
        if (mounts[1] && mounts[1] != 32981)
            sAllianceTaxiNodesMask[field] |= submask;
        if (mounts[0] == 32981 || mounts[1] == 32981)
            sDeathKnightTaxiNodesMask[field] |= submask;

        // old continent node (+ nodes virtually at old continents, check explicitly to avoid loading map files for zone info)
        if (node->ContinentID < 2 || id == 82 || id == 83 || id == 93 || id == 94)
            sOldContinentsNodesMask[field] |= submask;

        // fix DK node at Ebon Hold and Shadow Vault flight master
        if (id == 315 || id == 333)
            node->MountCreatureID[1] = 32981;
    }
}

static void RebuildWMOAreaMap()
{
    sWMOAreaInfoByTripple.clear();
    for (WMOAreaTableEntry const* entry : sWMOAreaTableStore.GetCurrentRecords())
        sWMOAreaInfoByTripple[WMOAreaTableKey(entry->WMOID, entry->NameSetID, entry->WMOGroupID)] = entry;
}

namespace
{
    /// A lookup table or correction that is built from the records of some files
    struct DBCContainer
    {
        void (*Rebuild)();
        std::vector<std::string> Files;
    };

    // Later ones may use the result of earlier ones
    std::vector<DBCContainer> const DBCContainers =
    {
        { &RebuildFacialHairMap,           { "CharacterFacialHairStyles.dbc" } },
        { &RebuildCharSectionMap,          { "CharSections.dbc" } },
        { &RebuildStartOutfitMap,          { "CharStartOutfit.dbc" } },
        { &RebuildEmotesTextSoundMap,      { "EmotesTextSound.dbc" } },
        { &RebuildFactionTeamMap,          { "Faction.dbc" } },
        { &CorrectGameObjectDisplayInfo,   { "GameObjectDisplayInfo.dbc" } },
        { &RebuildMapDifficultyMap,        { "MapDifficulty.dbc" } },
        { [] { RebuildNameValidators(sNamesProfanityStore, NamesProfaneValidators); }, { "NamesProfanity.dbc" } },
        { [] { RebuildNameValidators(sNamesReservedStore, NamesReservedValidators); }, { "NamesReserved.dbc" } },
        { &RebuildSkillRaceClassInfoMap,   { "SkillRaceClassInfo.dbc", "SkillLine.dbc" } },
        { &RebuildSkillLineAbilityMaps,    { "SkillLineAbility.dbc", "Spell.dbc", "CreatureFamily.dbc" } },
        { &RebuildSpellDifficultySearcher, { "SpellDifficulty.dbc", "Spell.dbc" } },
        { &RebuildTalentMaps,              { "Talent.dbc", "TalentTab.dbc" } },
        { &RebuildTaxiPaths,               { "TaxiPath.dbc", "TaxiPathNode.dbc" } },
        { &RebuildTaxiMasks,               { "TaxiNodes.dbc", "TaxiPath.dbc", "Spell.dbc" } },
        { &RebuildWMOAreaMap,              { "WMOAreaTable.dbc" } }
    };
}

void RebuildDBCContainers(std::set<std::string> const& changedFiles)
{
    for (DBCContainer const& container : DBCContainers)
        if (std::ranges::any_of(container.Files, [&](std::string const& file) { return changedFiles.contains(file); }))
            container.Rebuild();
}

// playercreateinfo_item can take items out of an outfit, that has to survive a new version of the file
static void MergeStartOutfits(DBCStorageBase const& fresh, DBCStorageChanges const& changes)
{
    std::multimap<uint32, int32> removedItems;
    for (uint32 id = 0; id < sCharStartOutfitStore.GetNumRows(); ++id)
        if (CharStartOutfitEntry const* outfit = sCharStartOutfitStore.LookupEntry(id))
            for (uint8 slot = 0; slot < MAX_OUTFIT_ITEMS; ++slot)
                if (int32 const item = sCharStartOutfitStore.LookupOriginal(id)->ItemID[slot]; item && !outfit->ItemID[slot])
                    removedItems.emplace(GetStartOutfitKey(outfit), item);

    sCharStartOutfitStore.Merge(fresh, changes, DBCMergeMode::Overwrite);

    for (std::vector<uint32> const* ids : { &changes.Changed, &changes.Added })
    {
        for (uint32 id : *ids)
        {
            CharStartOutfitEntry* outfit = const_cast<CharStartOutfitEntry*>(sCharStartOutfitStore.LookupEntry(id));
            for (auto const& [key, item] : Trinity::Containers::MapEqualRange(removedItems, GetStartOutfitKey(outfit)))
                if (int32* slot = std::find(outfit->ItemID, outfit->ItemID + MAX_OUTFIT_ITEMS, item); slot != outfit->ItemID + MAX_OUTFIT_ITEMS)
                    *slot = 0;
        }
    }
}

void MergeDBCFile(DBCFileInfo const& file, DBCStorageBase const& fresh, DBCStorageChanges const& changes)
{
    if (file.Store == &sCharStartOutfitStore)
        MergeStartOutfits(fresh, changes);
    // Flying players and transports finish the path they have, a mix of old and new nodes could send them anywhere
    else if (file.Store == &sTaxiPathNodeStore)
        file.Store->Merge(fresh, changes, DBCMergeMode::Replace);
    else
        file.Store->Merge(fresh, changes, DBCMergeMode::Overwrite);

    if (file.Store == &sTaxiNodesStore)
        ResizeTaxiMasks();
}

static void CheckDBCFiles(std::vector<std::string> const& problems, std::string const& dataPath)
{
    std::size_t const fileCount = GetDBCFiles().size();
    if (problems.size() >= fileCount)
    {
        TC_LOG_ERROR("misc", "Incorrect DataDir value in worldserver.conf or ALL required *.dbc files ({}) not found by path: {}dbc", fileCount, dataPath);
        exit(1);
    }

    if (!problems.empty())
    {
        std::string str;
        for (std::string const& problem : problems)
            str += problem + "\n";

        TC_LOG_ERROR("misc", "Some required *.dbc files ({} from {}) not found or not compatible:\n{}", problems.size(), fileCount, str);
        exit(1);
    }

    // Check loaded DBC files proper version
    for (DBCFileInfo const& file : GetDBCFiles())
    {
        if (file.RequiredId && !file.Store->HasEntry(file.RequiredId))
        {
            TC_LOG_ERROR("misc", "You have _outdated_ DBC files. Please extract correct versions from current using client. ({} has no record {})", file.Name, file.RequiredId);
            exit(1);
        }
    }
}

void LoadDBCStores(const std::string& dataPath)
{
    uint32 oldMSTime = getMSTime();

    std::vector<std::string> problems;
    std::set<std::string> fileNames;
    for (DBCFileInfo const& file : GetDBCFiles())
    {
        // compatibility format and C++ structure sizes
        uint32 const formatSize = DBCFileLoader::GetFormatRecordSize(file.Store->GetFormat());
        ASSERT(formatSize == file.Store->GetRecordSize(), "Size of '%s' set by format string (%u) not equal size of C++ structure (%u).",
            file.Name, formatSize, file.Store->GetRecordSize());

        std::string error;
        if (!LoadDBCFile(file, *file.Store, dataPath, error))
            problems.push_back(std::string(file.Name) + ": " + error);
        else if (file.IsEditedByServer)
            file.Store->KeepOriginals();

        fileNames.insert(file.Name);
    }

    CheckDBCFiles(problems, dataPath);

    for (PvPDifficultyEntry const* entry : sPvPDifficultyStore)
        ASSERT(entry->RangeIndex < MAX_BATTLEGROUND_BRACKETS, "PvpDifficulty bracket (%d) exceeded max allowed value (%d)", entry->RangeIndex, MAX_BATTLEGROUND_BRACKETS);

    ResizeTaxiMasks();
    RebuildDBCContainers(fileNames);

    TC_LOG_INFO("server.loading", ">> Initialized {} data stores in {} ms", GetDBCFiles().size(), GetMSTimeDiffToNow(oldMSTime));
}

SimpleFactionsList const* GetFactionTeamList(uint32 faction)
{
    FactionTeamMap::const_iterator itr = sFactionTeamMap.find(faction);
    if (itr != sFactionTeamMap.end())
        return &itr->second;

    return nullptr;
}

char const* GetPetName(uint32 petfamily, uint32 dbclang)
{
    if (!petfamily)
        return nullptr;
    CreatureFamilyEntry const* pet_family = sCreatureFamilyStore.LookupEntry(petfamily);
    if (!pet_family)
        return nullptr;
    return pet_family->Name[dbclang];
}

TalentSpellPos const* GetTalentSpellPos(uint32 spellId)
{
    TalentSpellPosMap::const_iterator itr = sTalentSpellPosMap.find(spellId);
    if (itr == sTalentSpellPosMap.end())
        return nullptr;

    return &itr->second;
}

uint32 GetTalentSpellCost(uint32 spellId)
{
    if (TalentSpellPos const* pos = GetTalentSpellPos(spellId))
        return pos->rank+1;

    return 0;
}

WMOAreaTableEntry const* GetWMOAreaTableEntryByTripple(int32 rootid, int32 adtid, int32 groupid)
{
    auto i = sWMOAreaInfoByTripple.find(WMOAreaTableKey(int16(rootid), int8(adtid), groupid));
    if (i != sWMOAreaInfoByTripple.end())
        return i->second;

    return nullptr;
}

char const* GetRaceName(uint8 race, uint8 locale)
{
    ChrRacesEntry const* raceEntry = sChrRacesStore.LookupEntry(race);
    return raceEntry ? raceEntry->Name[locale] : nullptr;
}

char const* GetClassName(uint8 class_, uint8 locale)
{
    ChrClassesEntry const* classEntry = sChrClassesStore.LookupEntry(class_);
    return classEntry ? classEntry->Name[locale] : nullptr;
}

uint32 GetVirtualMapForMapAndZone(uint32 mapid, uint32 zoneId)
{
    if (mapid != 530 && mapid != 571)                        // speed for most cases
        return mapid;

    if (WorldMapAreaEntry const* wma = sWorldMapAreaStore.LookupEntry(zoneId))
        return wma->DisplayMapID >= 0 ? wma->DisplayMapID : wma->MapID;

    return mapid;
}

ContentLevels GetContentLevelsForMapAndZone(uint32 mapid, uint32 zoneId)
{
    mapid = GetVirtualMapForMapAndZone(mapid, zoneId);
    if (mapid < 2)
        return CONTENT_1_60;

    MapEntry const* mapEntry = sMapStore.LookupEntry(mapid);
    if (!mapEntry)
        return CONTENT_1_60;

    switch (mapEntry->Expansion())
    {
        default: return CONTENT_1_60;
        case 1:  return CONTENT_61_70;
        case 2:  return CONTENT_71_80;
    }
}

bool IsTotemCategoryCompatibleWith(uint32 itemTotemCategoryId, uint32 requiredTotemCategoryId)
{
    if (requiredTotemCategoryId == 0)
        return true;
    if (itemTotemCategoryId == 0)
        return false;

    TotemCategoryEntry const* itemEntry = sTotemCategoryStore.LookupEntry(itemTotemCategoryId);
    if (!itemEntry)
        return false;
    TotemCategoryEntry const* reqEntry = sTotemCategoryStore.LookupEntry(requiredTotemCategoryId);
    if (!reqEntry)
        return false;

    if (itemEntry->TotemCategoryType != reqEntry->TotemCategoryType)
        return false;

    return (itemEntry->TotemCategoryMask & reqEntry->TotemCategoryMask) == reqEntry->TotemCategoryMask;
}

void Zone2MapCoordinates(float& x, float& y, uint32 zone)
{
    WorldMapAreaEntry const* maEntry = sWorldMapAreaStore.LookupEntry(zone);

    // if not listed then map coordinates (instance)
    if (!maEntry)
        return;

    std::swap(x, y);                                         // at client map coords swapped
    x = x * ((maEntry->LocBottom - maEntry->LocTop) / 100) + maEntry->LocTop;
    y = y * ((maEntry->LocRight - maEntry->LocLeft) / 100) + maEntry->LocLeft;      // client y coord from top to down
}

void Map2ZoneCoordinates(float& x, float& y, uint32 zone)
{
    WorldMapAreaEntry const* maEntry = sWorldMapAreaStore.LookupEntry(zone);

    // if not listed then map coordinates (instance)
    if (!maEntry)
        return;

    x = (x - maEntry->LocTop) / ((maEntry->LocBottom - maEntry->LocTop) / 100);
    y = (y - maEntry->LocLeft) / ((maEntry->LocRight - maEntry->LocLeft) / 100);    // client y coord from top to down
    std::swap(x, y);                                         // client have map coords swapped
}

MapDifficultyEntry const* GetMapDifficultyData(uint32 mapId, Difficulty difficulty)
{
    return Trinity::Containers::MapGetValuePtr(sMapDifficultyMap, { mapId, difficulty });
}

MapDifficultyEntry const* GetDownscaledMapDifficultyData(uint32 mapId, Difficulty &difficulty)
{
    uint32 tmpDiff = difficulty;
    MapDifficultyEntry const* mapDiff = GetMapDifficultyData(mapId, Difficulty(tmpDiff));
    if (!mapDiff)
    {
        if (tmpDiff > RAID_DIFFICULTY_25MAN_NORMAL) // heroic, downscale to normal
            tmpDiff -= 2;
        else
            tmpDiff -= 1;   // any non-normal mode for raids like tbc (only one mode)

        // pull new data
        mapDiff = GetMapDifficultyData(mapId, Difficulty(tmpDiff)); // we are 10 normal or 25 normal
        if (!mapDiff)
        {
            tmpDiff -= 1;
            mapDiff = GetMapDifficultyData(mapId, Difficulty(tmpDiff)); // 10 normal
        }
    }

    difficulty = Difficulty(tmpDiff);
    return mapDiff;
}

PvPDifficultyEntry const* GetBattlegroundBracketByLevel(uint32 mapid, uint32 level)
{
    PvPDifficultyEntry const* maxEntry = nullptr;              // used for level > max listed level case
    for (uint32 i = 0; i < sPvPDifficultyStore.GetNumRows(); ++i)
    {
        if (PvPDifficultyEntry const* entry = sPvPDifficultyStore.LookupEntry(i))
        {
            // skip unrelated and too-high brackets
            if (entry->MapID != mapid || entry->MinLevel > level)
                continue;

            // exactly fit
            if (entry->MaxLevel >= level)
                return entry;

            // remember for possible out-of-range case (search higher from existed)
            if (!maxEntry || maxEntry->MaxLevel < entry->MaxLevel)
                maxEntry = entry;
        }
    }

    return maxEntry;
}

PvPDifficultyEntry const* GetBattlegroundBracketById(uint32 mapid, BattlegroundBracketId id)
{
    for (uint32 i = 0; i < sPvPDifficultyStore.GetNumRows(); ++i)
        if (PvPDifficultyEntry const* entry = sPvPDifficultyStore.LookupEntry(i))
            if (entry->MapID == mapid && entry->GetBracketId() == id)
                return entry;

    return nullptr;
}

uint32 const* GetTalentTabPages(uint8 cls)
{
    return sTalentTabPages[cls];
}

uint32 GetLiquidFlags(uint32 liquidType)
{
    if (LiquidTypeEntry const* liq = sLiquidTypeStore.LookupEntry(liquidType))
        return 1 << liq->SoundBank;

    return 0;
}

CharacterFacialHairStylesEntry const* GetCharFacialHairEntry(uint8 race, uint8 gender, uint8 facialHairID)
{
    auto itr = sCharFacialHairMap.find(uint32(race) | uint32(gender << 8) | uint32(facialHairID << 16));
    if (itr == sCharFacialHairMap.end())
        return nullptr;

    return itr->second;
}

CharSectionsEntry const* GetCharSectionEntry(uint8 race, CharSectionType genType, uint8 gender, uint8 type, uint8 color)
{
    uint32 const key = uint32(genType) | uint32(gender << 8) | uint32(race << 16);
    for (auto const& section : Trinity::Containers::MapEqualRange(sCharSectionMap, key))
    {
        if (section.second->VariationIndex == type && section.second->ColorIndex == color)
            return section.second;
    }

    return nullptr;
}

CharStartOutfitEntry const* GetCharStartOutfitEntry(uint8 race, uint8 class_, uint8 gender)
{
    std::map<uint32, CharStartOutfitEntry const*>::const_iterator itr = sCharStartOutfitMap.find(race | (class_ << 8) | (gender << 16));
    if (itr == sCharStartOutfitMap.end())
        return nullptr;

    return itr->second;
}

/// Returns LFGDungeonEntry for a specific map and difficulty. Will return first found entry if multiple dungeons use the same map (such as Scarlet Monastery)
LFGDungeonEntry const* GetLFGDungeon(uint32 mapId, Difficulty difficulty)
{
    for (uint32 i = 0; i < sLFGDungeonStore.GetNumRows(); ++i)
    {
        LFGDungeonEntry const* dungeon = sLFGDungeonStore.LookupEntry(i);
        if (!dungeon)
            continue;

        if (dungeon->MapID == int32(mapId) && Difficulty(dungeon->Difficulty) == difficulty)
            return dungeon;
    }

    return nullptr;
}

uint32 GetDefaultMapLight(uint32 mapId)
{
    for (int32 i = sLightStore.GetNumRows(); i >= 0; --i)
    {
        LightEntry const* light = sLightStore.LookupEntry(uint32(i));
        if (!light)
            continue;

        if (light->ContinentID == mapId && light->GameCoords.X == 0.0f && light->GameCoords.Y == 0.0f && light->GameCoords.Z == 0.0f)
            return light->ID;
    }

    return 0;
}

std::vector<SkillLineAbilityEntry const*> const* GetSkillLineAbilitiesBySkill(uint32 skillLine)
{
    return Trinity::Containers::MapGetValuePtr(SkillLineAbilitiesBySkill, skillLine);
}

SkillRaceClassInfoEntry const* GetSkillRaceClassInfo(uint32 skill, uint8 race, uint8 class_)
{
    SkillRaceClassInfoBounds bounds = SkillRaceClassInfoBySkill.equal_range(skill);
    for (SkillRaceClassInfoMap::iterator itr = bounds.first; itr != bounds.second; ++itr)
    {
        if (itr->second->RaceMask && !(itr->second->RaceMask & (1 << (race - 1))))
            continue;
        if (itr->second->ClassMask && !(itr->second->ClassMask & (1 << (class_ - 1))))
            continue;

        return itr->second;
    }

    return nullptr;
}

ResponseCodes ValidateName(std::wstring const& name, LocaleConstant locale)
{
    if (locale >= TOTAL_LOCALES)
        return RESPONSE_FAILURE;

    for (Trinity::wregex const& regex : NamesProfaneValidators[locale])
        if (Trinity::regex_search(name, regex))
            return CHAR_NAME_PROFANE;

    // regexes at TOTAL_LOCALES are loaded from NamesReserved which is not locale specific
    for (Trinity::wregex const& regex : NamesReservedValidators[locale])
        if (Trinity::regex_search(name, regex))
            return CHAR_NAME_RESERVED;

    return CHAR_NAME_SUCCESS;
}

EmotesTextSoundEntry const* FindTextSoundEmoteFor(uint32 emote, uint32 race, uint32 gender)
{
    auto itr = sEmotesTextSoundMap.find(EmotesTextSoundKey(emote, race, gender));
    return itr != sEmotesTextSoundMap.end() ? itr->second : nullptr;
}

TaxiMask::TaxiMask()
{
    if (sTaxiNodesStore.GetNumRows())
    {
        _data.resize((sTaxiNodesStore.GetNumRows() + (8 * sizeof(uint64) - 1)) / (8 * sizeof(uint64)) * (sizeof(uint64) / sizeof(value_type)), 0);
        ASSERT((_data.size() % (8 / sizeof(value_type))) == 0, "TaxiMask byte size must be aligned to a multiple of uint64");
    }
}

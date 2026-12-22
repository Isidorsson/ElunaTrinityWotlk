/*
 * The abilities of the Wayfarer (class 10) that need more than their spell record. The records are made by
 * lua_scripts/tools/wayfarer/generate.py. The Feats are counted by the ResourceBarSystem Lua module, which sees every
 * spell that is cast: 81110 is worth one Feat and 81112 five.
 */

#include "ScriptMgr.h"
#include "DBCStores.h"
#include "Player.h"
#include "Spell.h"
#include "SpellAuraEffects.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "SpellScript.h"

enum WayfarerSpells
{
    SPELL_WAYFARER_MIND_DOWN            = 81109,
    SPELL_WAYFARER_HEROIC_CHARGE_BLAST  = 81111,
    SPELL_WAYFARER_AGAINST_THE_ODDS     = 81112
};

// 81105 - Sidestep: a short dash the way the player is moving, or back when standing still
class spell_wayfarer_sidestep : public SpellScript
{
    PrepareSpellScript(spell_wayfarer_sidestep);

    static constexpr float DASH_SPEED = 22.0f;      // yards per second
    static constexpr float DASH_LIFT = 4.0f;        // gives about 0.4 seconds in the air, so about 9 yards

    SpellCastResult CheckCast()
    {
        if (GetCaster()->HasUnitState(UNIT_STATE_ROOT))
            return SPELL_FAILED_ROOTED;
        return SPELL_CAST_OK;
    }

    void Dash()
    {
        Player* player = GetCaster()->ToPlayer();
        if (!player)
            return;

        float forward = float(player->HasUnitMovementFlag(MOVEMENTFLAG_FORWARD)) - float(player->HasUnitMovementFlag(MOVEMENTFLAG_BACKWARD));
        float left = float(player->HasUnitMovementFlag(MOVEMENTFLAG_STRAFE_LEFT)) - float(player->HasUnitMovementFlag(MOVEMENTFLAG_STRAFE_RIGHT));
        if (forward == 0.0f && left == 0.0f)
            forward = -1.0f;

        float angle = player->GetOrientation() + std::atan2(left, forward);
        Position ahead(player->GetPositionX() + std::cos(angle) * 5.0f, player->GetPositionY() + std::sin(angle) * 5.0f, player->GetPositionZ());
        player->JumpTo(DASH_SPEED, DASH_LIFT, true, ahead);
        player->SetFallInformation(0, player->GetPositionZ());
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_wayfarer_sidestep::CheckCast);
        AfterCast += SpellCastFn(spell_wayfarer_sidestep::Dash);
    }
};

// 81107 - Heroic Charge: takes all Mind and gathers it for up to 3 seconds
class spell_wayfarer_heroic_charge : public SpellScript
{
    PrepareSpellScript(spell_wayfarer_heroic_charge);

    static constexpr uint32 LEAST_MIND = 30;

    uint32 _mind = 0;

    SpellCastResult CheckCast()
    {
        if (GetCaster()->GetPower(POWER_FOCUS) < LEAST_MIND)
            return SPELL_FAILED_NO_POWER;
        return SPELL_CAST_OK;
    }

    void RememberMind()
    {
        _mind = GetCaster()->GetPower(POWER_FOCUS);
    }

    void StoreMind()
    {
        if (Aura* aura = GetHitAura())
            if (AuraEffect* effect = aura->GetEffect(EFFECT_0))
                effect->ChangeAmount(int32(_mind));
    }

    void Register() override
    {
        OnCheckCast += SpellCheckCastFn(spell_wayfarer_heroic_charge::CheckCast);
        BeforeCast += SpellCastFn(spell_wayfarer_heroic_charge::RememberMind);
        AfterHit += SpellHitFn(spell_wayfarer_heroic_charge::StoreMind);
    }
};

// 81107 - Heroic Charge: when the gathering ends, on its own or by moving, it strikes for the time and the Mind put in
class spell_wayfarer_heroic_charge_aura : public AuraScript
{
    PrepareAuraScript(spell_wayfarer_heroic_charge_aura);

    // The text of the spell has these numbers too
    static constexpr float DAMAGE_PER_LEVEL = 20.0f;
    static constexpr float DAMAGE_PER_ATTACK_POWER = 2.0f;
    static constexpr float DAMAGE_PER_SPELL_POWER = 2.0f;

    bool Validate(SpellInfo const* /*spellInfo*/) override
    {
        return ValidateSpellInfo({ SPELL_WAYFARER_HEROIC_CHARGE_BLAST, SPELL_WAYFARER_MIND_DOWN });
    }

    void Release(AuraEffect const* effect, AuraEffectHandleModes /*mode*/)
    {
        Unit* caster = GetCaster();
        if (!caster || !caster->IsAlive())
            return;

        Unit* target = GetTarget();
        int32 const longest = GetMaxDuration();
        AuraRemoveMode const how = GetTargetApplication()->GetRemoveMode();
        if (target->IsAlive() && longest > 0 && (how == AURA_REMOVE_BY_EXPIRE || how == AURA_REMOVE_BY_CANCEL))
        {
            float const gathered = how == AURA_REMOVE_BY_EXPIRE ? 1.0f : std::clamp(1.0f - float(GetDuration()) / longest, 0.0f, 1.0f);
            float const full = caster->GetLevel() * DAMAGE_PER_LEVEL + caster->GetTotalAttackPowerValue(BASE_ATTACK) * DAMAGE_PER_ATTACK_POWER
                + caster->SpellBaseDamageBonusDone(SPELL_SCHOOL_MASK_HOLY) * DAMAGE_PER_SPELL_POWER;
            int32 const damage = int32(full * gathered * effect->GetAmount() / 100.0f);
            if (damage > 0)
                caster->CastSpell(target, SPELL_WAYFARER_HEROIC_CHARGE_BLAST, CastSpellExtraArgs(TRIGGERED_FULL_MASK).AddSpellBP0(damage));
        }

        caster->SetPower(POWER_FOCUS, 0);
        caster->CastSpell(caster, SPELL_WAYFARER_MIND_DOWN, true);
    }

    void Register() override
    {
        AfterEffectRemove += AuraEffectRemoveFn(spell_wayfarer_heroic_charge_aura::Release, EFFECT_0, SPELL_AURA_DUMMY, AURA_EFFECT_HANDLE_REAL);
    }
};

// 81108 - Against the Odds: casts 81112 when damage leaves the Wayfarer below 30% health. 81112 stays as long as it
// cannot happen again.
class spell_wayfarer_against_the_odds : public AuraScript
{
    PrepareAuraScript(spell_wayfarer_against_the_odds);

    static constexpr int32 LOW_HEALTH = 30;

    bool CheckProc(ProcEventInfo& /*eventInfo*/)
    {
        Unit* target = GetTarget();
        return target->IsAlive() && target->HealthBelowPct(LOW_HEALTH) && !target->HasAura(SPELL_WAYFARER_AGAINST_THE_ODDS);
    }

    void Register() override
    {
        DoCheckProc += AuraCheckProcFn(spell_wayfarer_against_the_odds::CheckProc);
    }
};

// 81125 - Living Wall: absorbs a part of the maximum health
class spell_wayfarer_living_wall : public AuraScript
{
    PrepareAuraScript(spell_wayfarer_living_wall);

    static constexpr int32 PART_OF_HEALTH = 15;     // percent; the text of the spell has it too

    void CalcAmount(AuraEffect const* /*effect*/, int32& amount, bool& canBeRecalculated)
    {
        canBeRecalculated = false;
        if (Unit* caster = GetCaster())
            amount = int32(caster->CountPctFromMaxHealth(PART_OF_HEALTH));
    }

    void Register() override
    {
        DoEffectCalcAmount += AuraEffectCalcAmountFn(spell_wayfarer_living_wall::CalcAmount, EFFECT_0, SPELL_AURA_SCHOOL_ABSORB);
    }
};

// 81143 - Mind Ward: absorbs more with level, attack power and spell power
class spell_wayfarer_mind_ward : public AuraScript
{
    PrepareAuraScript(spell_wayfarer_mind_ward);

    static constexpr float PER_LEVEL = 6.0f;
    static constexpr float PER_ATTACK_POWER = 0.3f;
    static constexpr float PER_SPELL_POWER = 0.5f;

    void CalcAmount(AuraEffect const* /*effect*/, int32& amount, bool& canBeRecalculated)
    {
        canBeRecalculated = false;
        if (Unit* caster = GetCaster())
            amount += int32(caster->GetLevel() * PER_LEVEL + caster->GetTotalAttackPowerValue(BASE_ATTACK) * PER_ATTACK_POWER
                + caster->SpellBaseDamageBonusDone(GetSpellInfo()->GetSchoolMask()) * PER_SPELL_POWER);
    }

    void Register() override
    {
        DoEffectCalcAmount += AuraEffectCalcAmountFn(spell_wayfarer_mind_ward::CalcAmount, EFFECT_0, SPELL_AURA_SCHOOL_ABSORB);
    }
};

// Teaches the abilities that have a level, at that level: every ability of the Wayfarer skill that is not a talent and not
// known from the start. The levels are in the spell records. A new ability goes on the first free button of the main bar.
class wayfarer_learning : public PlayerScript
{
public:
    wayfarer_learning() : PlayerScript("wayfarer_learning") { }

    void OnLogin(Player* player, bool /*firstLogin*/) override
    {
        Teach(player);
    }

    void OnLevelChanged(Player* player, uint8 /*oldLevel*/) override
    {
        Teach(player);
    }

private:
    static constexpr uint32 SKILL_WAYFARER = 789;
    static constexpr uint8 MAIN_BAR_BUTTONS = 12;

    static void Teach(Player* player)
    {
        if (player->GetClass() != CLASS_WAYFARER)
            return;

        std::vector<SkillLineAbilityEntry const*> const* abilities = GetSkillLineAbilitiesBySkill(SKILL_WAYFARER);
        if (!abilities)
            return;

        bool newButton = false;
        for (SkillLineAbilityEntry const* ability : *abilities)
        {
            SpellInfo const* spell = sSpellMgr->GetSpellInfo(ability->Spell);
            if (!spell || ability->AcquireMethod || GetTalentSpellCost(spell->Id) || spell->SpellLevel > player->GetLevel() || player->HasSpell(spell->Id))
                continue;

            player->LearnSpell(spell->Id, false);
            if (!spell->IsPassive())
                newButton |= AddButton(player, spell->Id);
        }

        if (newButton && player->IsInWorld())
            player->SendInitialActionButtons();
    }

    static bool AddButton(Player* player, uint32 spellId)
    {
        for (uint8 button = 0; button < MAIN_BAR_BUTTONS; ++button)
            if (!player->GetActionButton(button))
                return player->AddActionButton(button, spellId, ACTION_BUTTON_SPELL) != nullptr;
        return false;
    }
};

void AddSC_wayfarer_spell_scripts()
{
    new wayfarer_learning();
    RegisterSpellScript(spell_wayfarer_sidestep);
    RegisterSpellAndAuraScriptPair(spell_wayfarer_heroic_charge, spell_wayfarer_heroic_charge_aura);
    RegisterSpellScript(spell_wayfarer_against_the_odds);
    RegisterSpellScript(spell_wayfarer_living_wall);
    RegisterSpellScript(spell_wayfarer_mind_ward);
}

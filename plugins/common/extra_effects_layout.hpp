// Build-independent location of the game code the ExtraEffects plugin hooks
// (docs/extra-effects.md). Header-only, read-only, no game calls.
//
// Facts (build 526b6ab4 / 0.10.6.1, static analysis; names are ours):
//
//   Effect values are parsed one key at a time by
//     Row* ParseValue(Row* out, const std::string* key, const json* value)      (0x425FC0)
//     Row* ParseSecondary(Row* out, const std::string* key, const json* value)  (0x428740)
//   (Row = {int effect; 8-byte value}; an unknown key gives effect 0 without the
//   value being read). The ability effects converter calls ParseValue with the
//   key and value of a std::map<std::string, json> node:
//     4C 8D 43 40 48 8D 53 20 48 8D 4D DF E8 rel32   lea r8,[rbx+40h]; lea rdx,[rbx+20h]; lea rcx,[rbp-21h]
//   and the amplifier loader (the function referencing
//   "*** Loading amplifiers from mod {}.") calls both:
//     4C 8B C3 48 8D 94 24 F0 00 00 00 48 8D 8C 24 F0 01 00 00 E8 rel32   (ParseValue)
//     4C 8B C3 48 8B D0 48 8D 8C 24 38 01 00 00 E8 rel32                  (ParseSecondary)
//   ParseSecondary maps increase_effect first: C7 07 41 00 00 00.
//
//   UseAbility::update calls the effect dispatcher once per cast (the same
//   site MagicScaling reads):
//     45 8B 09 4D 8B C5 41 8B D6 4C 8B 64 24 ?? 49 8B 4C 24 08 E8 rel32
//     Dispatch(ctx, caster, Ability**, int, ...) -> bool
//
//   The dispatcher's stacker routine (0x351E70, called with ctx, caster and
//   Ability**) collects the ability's `stacker` ids and its `stacker_count`,
//   then for each target and stacker id calls the apply-stacks primitive
//     void ApplyStacks(ctx, const std::string* stacker, int caster, int target,
//                      float extraDuration, int count)            (0x411C30)
//   which itself puts the stacks on the caster when the stacker has
//   `apply_caster`. The routine's call site is unique:
//     89 7C 24 28 F3 0F 11 74 24 20 45 8B CE 45 8B C4 48 8B D6 49 8B CD E8 rel32
//   (the primitive starts 40 55 53 56 57 41 54 41 55 41 56 41 57).
#pragma once

#include "ability_bar_layout.hpp"
#include "dispatch_site.hpp"

#include <cstddef>

namespace soulash_plugins
{
    struct ExtraEffectsLayout
    {
        bool parsersVerified = false;
        bool dispatchVerified = false;
        const char* failure = "not checked";
        const unsigned char* parseValue = nullptr;
        const unsigned char* parseSecondary = nullptr;
        const unsigned char* dispatcher = nullptr;
        const unsigned char* castReturn = nullptr;   // return address of UseAbility's dispatcher call
        bool stacksVerified = false;
        const unsigned char* applyStacks = nullptr;        // ApplyStacks(ctx, stacker*, caster, target, float, count)
        const unsigned char* stackerApplyReturn = nullptr; // return address of the stacker routine's ApplyStacks call
        // Summons and turn_damage_to_stacks (each optional).
        const unsigned char* createSummon = nullptr;       // int CreateSummon(ctx, id*, summoner, float, float, pos*)
        const unsigned char* summonReturn = nullptr;       // return address of the summon routine's CreateSummon call
        const unsigned char* damageStacksReturn = nullptr; // return address of the damage routine's ApplyStacks call
        const unsigned char* magicPower = nullptr;         // int MagicPower(ctx, entity)
    };

    namespace extra_effects_layout_detail
    {
        using ability_bar_layout_detail::Any;
        using ability_bar_layout_detail::Find;
        using ability_bar_layout_detail::InImage;
        using ability_bar_layout_detail::Region;
        using ability_bar_layout_detail::RelTarget;

        inline const unsigned char* Target(const Region& image, const unsigned char* field)
        {
            if (!InImage(image, field, 4)) return nullptr;
            const unsigned char* target = RelTarget(field, field + 4);
            return InImage(image, target, 16) ? target : nullptr;
        }

        template <std::size_t N>
        const unsigned char* CallAfter(const Region& image, const unsigned char* from, std::size_t window,
            const int (&pattern)[N])
        {
            if (from == nullptr || !InImage(image, from, 1)) return nullptr;
            const unsigned char* at = Find(image, from, window, pattern);
            return at == nullptr ? nullptr : Target(image, at + N);
        }
    }

    // amplifierLoader: start of the function referencing
    // "*** Loading amplifiers from mod {}."; useAbilityUpdate: start of the
    // function referencing "UseAbility: Entity {} is casting {}. Applying effects.".
    // Either may be null; each half is verified on its own.
    inline ExtraEffectsLayout LocateExtraEffectsLayout(const unsigned char* image, std::size_t imageSize,
        const unsigned char* amplifierLoader, const unsigned char* useAbilityUpdate)
    {
        using namespace extra_effects_layout_detail;
        ExtraEffectsLayout result;
        if (image == nullptr || imageSize == 0)
        {
            result.failure = "no game image";
            return result;
        }
        const Region region{image, image + imageSize};
        const char* parserFailure = "";

        // --- parsers --------------------------------------------------------------
        static const int abilitySite[] = {0x4C, 0x8D, 0x43, 0x40, 0x48, 0x8D, 0x53, 0x20, 0x48, 0x8D, 0x4D, Any, 0xE8};
        static const int amplifierValue[] = {0x4C, 0x8B, 0xC3, 0x48, 0x8D, 0x94, 0x24, Any, Any, 0x00, 0x00,
            0x48, 0x8D, 0x8C, 0x24, Any, Any, 0x00, 0x00, 0xE8};
        static const int amplifierSecondary[] = {0x4C, 0x8B, 0xC3, 0x48, 0x8B, 0xD0, 0x48, 0x8D, 0x8C, 0x24, Any, Any,
            0x00, 0x00, 0xE8};
        static const int secondaryHead[] = {0xC7, 0x07, 0x41, 0x00, 0x00, 0x00};
        // The parser is the target both shapes agree on: some amplifier-loader
        // call and some ability-converter call (each shape also matches
        // unrelated calls).
        const unsigned char* fromAmplifier = nullptr;
        const unsigned char* fromAbility = nullptr;
        if (amplifierLoader != nullptr && InImage(region, amplifierLoader, 1))
        {
            constexpr std::size_t valueLength = sizeof(amplifierValue) / sizeof(amplifierValue[0]);
            constexpr std::size_t siteLength = sizeof(abilitySite) / sizeof(abilitySite[0]);
            const unsigned char* loaderEnd = amplifierLoader + 0x1000 < region.imageEnd ? amplifierLoader + 0x1000 : region.imageEnd;
            for (const unsigned char* cursor = amplifierLoader; cursor < loaderEnd && fromAbility == nullptr;)
            {
                const unsigned char* at = Find(region, cursor, static_cast<std::size_t>(loaderEnd - cursor), amplifierValue);
                if (at == nullptr) break;
                cursor = at + 1;
                const unsigned char* candidate = Target(region, at + valueLength);
                if (candidate == nullptr) continue;
                for (const unsigned char* scan = region.imageBegin; scan < region.imageEnd;)
                {
                    const unsigned char* site = Find(region, scan, static_cast<std::size_t>(region.imageEnd - scan), abilitySite);
                    if (site == nullptr) break;
                    scan = site + 1;
                    if (Target(region, site + siteLength) == candidate)
                    {
                        fromAmplifier = fromAbility = candidate;
                        break;
                    }
                }
            }
        }
        const unsigned char* secondary = CallAfter(region, amplifierLoader, 0x1000, amplifierSecondary);
        if (fromAbility == nullptr || fromAmplifier == nullptr || fromAbility != fromAmplifier)
        {
            parserFailure = "effect value parser not found (ability and amplifier call sites disagree)";
        }
        else if (secondary == nullptr || Find(region, secondary, 0x100, secondaryHead) == nullptr)
        {
            parserFailure = "secondary value parser not found";
        }
        else
        {
            result.parseValue = fromAbility;
            result.parseSecondary = secondary;
            result.parsersVerified = true;
        }

        // --- the per-cast dispatcher call -------------------------------------
        const char* dispatchFailure = "";
        // dispatch_site.hpp: 0x2000 covered 526b6ab4; 0.10.7 moved the call to +0x113F.
        const unsigned char* call = useAbilityUpdate == nullptr || !InImage(region, useAbilityUpdate, 1) ? nullptr
            : FindDispatchCall(region, useAbilityUpdate, 0x2000);
        const unsigned char* dispatcher = call == nullptr ? nullptr : Target(region, call + 1);
        if (dispatcher == nullptr)
        {
            dispatchFailure = "UseAbility::update: call to the effect dispatcher not found";
        }
        else
        {
            result.dispatcher = dispatcher;
            result.castReturn = call + 5;
            result.dispatchVerified = true;
        }

        // --- the stacker routine's apply-stacks call ----------------------------
        // Unique in the image, its target has the primitive's prologue, and the
        // dispatcher calls the function that contains it (start within 0x400 before).
        static const int stackSite[] = {0x89, 0x7C, 0x24, 0x28, 0xF3, 0x0F, 0x11, 0x74, 0x24, 0x20, 0x45, 0x8B, 0xCE, 0x45,
            0x8B, 0xC4, 0x48, 0x8B, 0xD6, 0x49, 0x8B, 0xCD, 0xE8};
        static const int stacksHead[] = {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57};
        constexpr std::size_t stackLength = sizeof(stackSite) / sizeof(stackSite[0]);
        const unsigned char* stack = result.dispatchVerified
            ? Find(region, region.imageBegin, static_cast<std::size_t>(region.imageEnd - region.imageBegin), stackSite)
            : nullptr;
        const unsigned char* second = stack == nullptr ? nullptr
            : Find(region, stack + 1, static_cast<std::size_t>(region.imageEnd - (stack + 1)), stackSite);
        const unsigned char* apply = stack == nullptr ? nullptr : Target(region, stack + stackLength);
        bool called = false;
        if (apply != nullptr && second == nullptr && Find(region, apply, sizeof(stacksHead) / sizeof(stacksHead[0]), stacksHead) == apply)
        {
            const unsigned char* end = dispatcher + 0x2000 < region.imageEnd ? dispatcher + 0x2000 : region.imageEnd;
            for (const unsigned char* at = dispatcher; at + 5 <= end && !called; ++at)
            {
                if (*at != 0xE8) continue;
                const unsigned char* target = RelTarget(at + 1, at + 5);
                called = target <= stack && stack - target < 0x400;
            }
        }
        if (called)
        {
            result.applyStacks = apply;
            result.stackerApplyReturn = stack + stackLength + 4;
            result.stacksVerified = true;
        }

        // --- summons: the summon routine's CreateSummon call (unique) -----------
        static const int summonSite[] = {0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x20, 0x41, 0x0F, 0x28, 0xD8, 0x44, 0x8B, 0x44, 0x24,
            0x30, 0x48, 0x8D, 0x95, Any, Any, 0x00, 0x00, 0x48, 0x8B, 0xCB, 0xE8};
        static const int summonHead[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x20, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
            0x41, 0x56, 0x41, 0x57};
        constexpr std::size_t summonLength = sizeof(summonSite) / sizeof(summonSite[0]);
        const unsigned char* summon = result.dispatchVerified
            ? Find(region, region.imageBegin, static_cast<std::size_t>(region.imageEnd - region.imageBegin), summonSite)
            : nullptr;
        const unsigned char* summonAgain = summon == nullptr ? nullptr
            : Find(region, summon + 1, static_cast<std::size_t>(region.imageEnd - (summon + 1)), summonSite);
        const unsigned char* create = summon == nullptr ? nullptr : Target(region, summon + summonLength);
        if (create != nullptr && summonAgain == nullptr
            && Find(region, create, sizeof(summonHead) / sizeof(summonHead[0]), summonHead) == create)
        {
            result.createSummon = create;
            result.summonReturn = summon + summonLength + 4;
        }

        // --- turn_damage_to_stacks: the damage routine's ApplyStacks call ---------
        static const int damageSite[] = {0x89, 0x44, 0x24, 0x28, 0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x20, 0x45, 0x8B, 0x4D, 0x00,
            Any, 0x8B, Any, 0x48, 0x8D, 0x95, Any, Any, 0x00, 0x00, 0x49, 0x8B, 0xCC, 0xE8};
        constexpr std::size_t damageLength = sizeof(damageSite) / sizeof(damageSite[0]);
        const unsigned char* damage = result.stacksVerified
            ? Find(region, region.imageBegin, static_cast<std::size_t>(region.imageEnd - region.imageBegin), damageSite)
            : nullptr;
        const unsigned char* damageAgain = damage == nullptr ? nullptr
            : Find(region, damage + 1, static_cast<std::size_t>(region.imageEnd - (damage + 1)), damageSite);
        // mov r8d,r15d on the earlier build, mov r8d,esi on 0.10.7.1.
        // Accept only the two observed encodings and the verified ApplyStacks destination.
        const bool caster = damage && ((damage[14] == 0x45 && damage[16] == 0xC7)
            || (damage[14] == 0x44 && damage[16] == 0xC6));
        if (caster && damageAgain == nullptr && Target(region, damage + damageLength) == result.applyStacks)
        {
            result.damageStacksReturn = damage + damageLength + 4;
        }

        // --- Magic Power getter (as in magic_scaling_layout.hpp) -------------------
        static const int magicBody[] = {0x44, 0x8B, 0xFA, 0x4C, 0x8B, 0xF1, 0xE8, Any, Any, Any, Any,
            0x99, 0x41, 0xB8, 0x1E, 0x00, 0x00, 0x00, 0x2B, 0xC2, 0x49, 0x8B, 0xCE, 0xD1, 0xF8};
        static const int magicHead[] = {0x40, 0x53, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC};
        const unsigned char* body = result.createSummon == nullptr ? nullptr
            : Find(region, region.imageBegin, static_cast<std::size_t>(region.imageEnd - region.imageBegin), magicBody);
        const unsigned char* magic = body == nullptr || body - region.imageBegin < 0x20 ? nullptr : body - 0x20;
        if (magic != nullptr && Find(region, magic, sizeof(magicHead) / sizeof(magicHead[0]), magicHead) == magic)
        {
            result.magicPower = magic;
        }

        if (!result.parsersVerified && !result.dispatchVerified)
            result.failure = "neither the parsers nor the cast dispatcher were found";
        else if (!result.parsersVerified)
            result.failure = parserFailure;
        else if (!result.dispatchVerified)
            result.failure = dispatchFailure;
        else
            result.failure = "";
        return result;
    }
}

// Build-independent location of the game code the MagicScaling plugin hooks
// (docs/magic-scaling.md). Header-only, read-only, no game calls: it reads code
// bytes, follows rel32 fields and checks each find against a second one, like
// plugins/common/trigger_layout.hpp.
//
// Facts (build 526b6ab4 / 0.10.6.1, static analysis; names are ours):
//
//   An ability's effects are a vector of 12-byte rows {int effect; value} at
//   Ability+0x160/+0x168 (bleed = 0x2E, knockback = 0x17,
//   knockback_damage_percent = 0x43). UseAbility::update (the function
//   referencing "UseAbility: Entity {} is casting {}. Applying effects.") calls
//   the effect dispatcher:
//     45 8B 09 4D 8B C5 41 8B D6 4C 8B 64 24 ?? 49 8B 4C 24 08 E8 rel32
//                              mov r9d,[r9]; mov r8,r13 (Ability**); mov edx,r14d (caster);
//                              mov r12,[rsp+??]; mov rcx,[r12+8] (game context); call Dispatch
//   and Dispatch calls the per-effect routines, among them bleed and knockback:
//     4D 8B C4 41 8B D7 48 8B CE E8 rel32
//                              mov r8,r12; mov edx,r15d; mov rcx,rsi; call Routine
//   Both routines are Routine(ctx, caster, Ability**, r9d, [rsp+20h] qword,
//   [rsp+28h] dword) and start with 48 8B C4 55 53 56 57 41 54 41 55 41 56 41 57
//   48 8D A8 (mov rax,rsp; push rbp, rbx, rsi, rdi, r12-r15; lea rbp,[rax-...]).
//
//   Bleed routine: scans the ability's rows for bleed (0x2E) and 0x5C:
//     8B 08 83 F9 2E 75 ?? 44 8B 70 04 EB ?? 45 0F B6 E4 83 F9 5C
//   and per target computes bleed = value + bonus + Strength(caster) -
//   Endurance(target) / 2:
//     41 8B D5 49 8B CF E8 rel32(Strength) 8B D8 41 8B D6 49 8B CF E8 rel32(Endurance)
//
//   Knockback routine: scans for knockback (0x17) and knockback_damage_percent
//   (0x43):
//     8B 08 83 F9 17 75 ?? 44 8B 40 04 EB ?? 83 F9 43 75 ?? F3 44 0F 10 48 04
//   and per collision computes damage = max(floor, (Strength(caster) -
//   Endurance(target)) * k) * percent:
//     41 8B D4 49 8B CE E8 rel32(Endurance) 8B D8 44 8B 7C 24 ?? 41 8B D7 49 8B CE
//     E8 rel32(Strength) 2B C3
//
//   The stat getters Stat(ctx, entity) -> int read the Statistics component
//   (type 0x42): Strength `8B 70 08` (mov esi,[rax+8]), Endurance `8B 70 0C`,
//   Intelligence `8B 70 14`. Magic Power(ctx, entity) -> int starts
//     40 53 57 41 56 41 57 48 81 EC ...  (push rbx, rdi, r14, r15; sub rsp,...)
//   and opens with Intelligence / 2:
//     44 8B FA 4C 8B F1 E8 rel32(Intelligence) 99 41 B8 1E 00 00 00 2B C2 49 8B CE D1 F8
//   (mov r15d,edx; mov r14,rcx; call; cdq; mov r8d,1Eh; sub eax,edx; mov rcx,r14; sar eax,1)
//   then adds the magic_power statistic and gear.
#pragma once

#include "ability_bar_layout.hpp"
#include "dispatch_site.hpp"

#include <cstddef>
#include <cstdint>

namespace soulash_plugins
{
    struct MagicScalingLayout
    {
        bool verified = false;          // the shared pieces (getters) were found
        const char* failure = "not checked";
        const unsigned char* strength = nullptr;         // int Strength(ctx, entity)
        const unsigned char* endurance = nullptr;        // int Endurance(ctx, entity)
        const unsigned char* magicPower = nullptr;       // int MagicPower(ctx, entity)
        // Each feature is optional: null when its routine was not found.
        const unsigned char* bleedRoutine = nullptr;     // Bleed(ctx, caster, Ability**, ...)
        const unsigned char* bleedStrengthReturn = nullptr;      // return address of its Strength(caster) call
        const unsigned char* knockbackRoutine = nullptr; // Knockback(ctx, caster, Ability**, ...)
        const unsigned char* knockbackStrengthReturn = nullptr;  // return address of its Strength(caster) call
    };

    namespace magic_scaling_layout_detail
    {
        using ability_bar_layout_detail::Any;
        using ability_bar_layout_detail::Find;
        using ability_bar_layout_detail::InImage;
        using ability_bar_layout_detail::Region;
        using ability_bar_layout_detail::RelTarget;

        constexpr std::size_t DispatchWindow = 0x1000;
        constexpr std::size_t UpdateWindow = 0x2000;
        constexpr std::size_t PrologueSearch = 0x200;
        constexpr std::size_t RoutineWindow = 0x800;
        constexpr std::size_t GetterWindow = 0x80;

        template <std::size_t N>
        bool Has(const Region& image, const unsigned char* from, std::size_t window, const int (&pattern)[N])
        {
            return Find(image, from, window, pattern) != nullptr;
        }

        inline const unsigned char* Target(const Region& image, const unsigned char* field)
        {
            if (!InImage(image, field, 4)) return nullptr;
            const unsigned char* target = RelTarget(field, field + 4);
            return InImage(image, target, 16) ? target : nullptr;
        }

        // First match of `pattern` anywhere in the image.
        template <std::size_t N>
        const unsigned char* FindInImage(const Region& image, const int (&pattern)[N])
        {
            return Find(image, image.imageBegin, static_cast<std::size_t>(image.imageEnd - image.imageBegin), pattern);
        }

        // Whether some `pattern` (ending in E8) within the window calls `expected`.
        template <std::size_t N>
        bool CallsTarget(const Region& image, const unsigned char* from, std::size_t window,
            const int (&pattern)[N], const unsigned char* expected)
        {
            if (from == nullptr || !InImage(image, from, 1)) return false;
            const unsigned char* end = from + window;
            if (end > image.imageEnd) end = image.imageEnd;
            const unsigned char* cursor = from;
            while (cursor < end)
            {
                const unsigned char* at = Find(image, cursor, static_cast<std::size_t>(end - cursor), pattern);
                if (at == nullptr) return false;
                if (Target(image, at + N) == expected) return true;
                cursor = at + 1;
            }
            return false;
        }

        // The routine whose body contains `at`: the nearest preceding
        // "int3 padding + effect routine prologue" within PrologueSearch bytes.
        inline const unsigned char* RoutineStart(const Region& image, const unsigned char* at)
        {
            static const int prologue[] = {0xCC, 0x48, 0x8B, 0xC4, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
                0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xA8};
            constexpr std::size_t length = sizeof(prologue) / sizeof(prologue[0]);
            for (std::size_t back = 0; back <= PrologueSearch; ++back)
            {
                if (at < image.imageBegin + back + 1) break;
                const unsigned char* candidate = at - back - 1;
                if (!InImage(image, candidate, length)) continue;
                bool same = true;
                for (std::size_t i = 0; i < length && same; ++i)
                {
                    same = candidate[i] == prologue[i];
                }
                if (same) return candidate + 1;
            }
            return nullptr;
        }

        // A stat getter reading Statistics+offset early on (mov esi,[rax+offset]).
        inline bool ReadsStatistic(const Region& image, const unsigned char* getter, unsigned char offset)
        {
            const int read[] = {0x8B, 0x70, offset};
            return getter != nullptr && Has(image, getter, GetterWindow, read);
        }
    }

    // image: the mapped game executable. useAbilityUpdate: start of the
    // function referencing the UseAbility cast log string (may be null: then
    // nothing is verified). Bleed and knockback are located independently; the
    // layout is `verified` when the stat getters are known and at least one of
    // the two routines was found and confirmed.
    inline MagicScalingLayout LocateMagicScalingLayout(
        const unsigned char* image, std::size_t imageSize, const unsigned char* useAbilityUpdate)
    {
        using namespace magic_scaling_layout_detail;
        MagicScalingLayout result;
        if (image == nullptr || imageSize == 0)
        {
            result.failure = "no game image";
            return result;
        }
        const Region region{image, image + imageSize};
        if (useAbilityUpdate == nullptr || !InImage(region, useAbilityUpdate, 1))
        {
            result.failure = "UseAbility::update not found";
            return result;
        }

        // --- UseAbility::update -> effect dispatcher ---------------------------
        // dispatch_site.hpp: accepts the 0.10.6.1 and 0.10.7 forms of the call.
        const unsigned char* call = FindDispatchCall(region, useAbilityUpdate, UpdateWindow);
        const unsigned char* dispatcher = call == nullptr ? nullptr : Target(region, call + 1);
        if (dispatcher == nullptr)
        {
            result.failure = "UseAbility::update: call to the effect dispatcher not found";
            return result;
        }
        static const int routineCall[] = {0x4D, 0x8B, 0xC4, 0x41, 0x8B, 0xD7, 0x48, 0x8B, 0xCE, 0xE8};

        // --- bleed --------------------------------------------------------------
        const unsigned char* bleedStrength = nullptr;
        const unsigned char* bleedEndurance = nullptr;
        {
            static const int scan[] = {0x8B, 0x08, 0x83, 0xF9, 0x2E, 0x75, Any, 0x44, 0x8B, 0x70, 0x04, 0xEB, Any,
                0x45, 0x0F, 0xB6, 0xE4, 0x83, 0xF9, 0x5C};
            static const int stats[] = {0x41, 0x8B, 0xD5, 0x49, 0x8B, 0xCF, 0xE8, Any, Any, Any, Any,
                0x8B, 0xD8, 0x41, 0x8B, 0xD6, 0x49, 0x8B, 0xCF, 0xE8};
            const unsigned char* at = FindInImage(region, scan);
            const unsigned char* routine = at == nullptr ? nullptr : RoutineStart(region, at);
            const unsigned char* statSite = routine == nullptr ? nullptr : Find(region, routine, RoutineWindow, stats);
            if (statSite != nullptr && CallsTarget(region, dispatcher, DispatchWindow, routineCall, routine))
            {
                bleedStrength = Target(region, statSite + 7);
                bleedEndurance = Target(region, statSite + sizeof(stats) / sizeof(stats[0]));
                if (bleedStrength != nullptr && bleedEndurance != nullptr)
                {
                    result.bleedRoutine = routine;
                    result.bleedStrengthReturn = statSite + 11;
                }
            }
        }

        // --- knockback ----------------------------------------------------------
        const unsigned char* knockbackStrength = nullptr;
        const unsigned char* knockbackEndurance = nullptr;
        {
            static const int scan[] = {0x8B, 0x08, 0x83, 0xF9, 0x17, 0x75, Any, 0x44, 0x8B, 0x40, 0x04, 0xEB, Any,
                0x83, 0xF9, 0x43, 0x75, Any, 0xF3, 0x44, 0x0F, 0x10, 0x48, 0x04};
            static const int stats[] = {0x41, 0x8B, 0xD4, 0x49, 0x8B, 0xCE, 0xE8, Any, Any, Any, Any,
                0x8B, 0xD8, 0x44, 0x8B, 0x7C, 0x24, Any, 0x41, 0x8B, 0xD7, 0x49, 0x8B, 0xCE, 0xE8, Any, Any, Any, Any,
                0x2B, 0xC3};
            const unsigned char* at = FindInImage(region, scan);
            const unsigned char* routine = at == nullptr ? nullptr : RoutineStart(region, at);
            const unsigned char* statSite = routine == nullptr ? nullptr : Find(region, routine, RoutineWindow, stats);
            if (statSite != nullptr && CallsTarget(region, dispatcher, DispatchWindow, routineCall, routine))
            {
                knockbackEndurance = Target(region, statSite + 7);
                knockbackStrength = Target(region, statSite + 25);
                if (knockbackStrength != nullptr && knockbackEndurance != nullptr)
                {
                    result.knockbackRoutine = routine;
                    result.knockbackStrengthReturn = statSite + 29;
                }
            }
        }

        // --- the getters: both routines must agree, and the code must read the
        // statistics we think it reads ------------------------------------------
        const unsigned char* strength = bleedStrength != nullptr ? bleedStrength : knockbackStrength;
        const unsigned char* endurance = bleedEndurance != nullptr ? bleedEndurance : knockbackEndurance;
        if (bleedStrength != nullptr && knockbackStrength != nullptr
            && (bleedStrength != knockbackStrength || bleedEndurance != knockbackEndurance))
        {
            result.bleedRoutine = result.knockbackRoutine = nullptr;
            result.failure = "bleed and knockback routines call different stat getters";
            return result;
        }
        if (strength == nullptr)
        {
            result.failure = "neither the bleed nor the knockback routine was found";
            return result;
        }
        if (!ReadsStatistic(region, strength, 0x08) || !ReadsStatistic(region, endurance, 0x0C))
        {
            result.bleedRoutine = result.knockbackRoutine = nullptr;
            result.failure = "the Strength / Endurance getters do not read the expected statistics";
            return result;
        }

        static const int magicBody[] = {0x44, 0x8B, 0xFA, 0x4C, 0x8B, 0xF1, 0xE8, Any, Any, Any, Any,
            0x99, 0x41, 0xB8, 0x1E, 0x00, 0x00, 0x00, 0x2B, 0xC2, 0x49, 0x8B, 0xCE, 0xD1, 0xF8};
        static const int magicHead[] = {0x40, 0x53, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC};
        const unsigned char* body = FindInImage(region, magicBody);
        const unsigned char* magic = body == nullptr || body - region.imageBegin < 0x20 ? nullptr : body - 0x20;
        if (magic == nullptr || Find(region, magic, sizeof(magicHead) / sizeof(magicHead[0]), magicHead) != magic
            || !ReadsStatistic(region, Target(region, body + 7), 0x14))
        {
            result.bleedRoutine = result.knockbackRoutine = nullptr;
            result.failure = "Magic Power getter not found";
            return result;
        }

        result.strength = strength;
        result.endurance = endurance;
        result.magicPower = magic;
        result.verified = true;
        if (result.bleedRoutine == nullptr)
        {
            result.failure = "bleed routine not found (bleed_magic unavailable)";
        }
        else if (result.knockbackRoutine == nullptr)
        {
            result.failure = "knockback routine not found (knockback_magic unavailable)";
        }
        else
        {
            result.failure = "";
        }
        return result;
    }
}

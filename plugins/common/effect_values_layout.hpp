// Build-independent location of the two getters the EffectValues plugin hooks
// (docs/effect-values.md). Header-only, read-only, no game calls.
//
// Facts (build 526b6ab4 / 0.10.6.1, static analysis; names are ours):
//
//   An ability's secondary / third value for an effect is asked through
//     std::uint32_t Secondary(int effectId, Ability** ability)   (0x412A20, 10 call sites)
//     std::uint32_t Third(int effectId, Ability** ability)       (0x412B10, 2 call sites)
//   Both walk the ability's socketed amplifier ids (std::vector<std::string>
//   at Ability+0x140/+0x148), look each amplifier up and read its
//   std::map<int, raw32> (+0x98 secondary, +0xA8 third); 0 when none has one.
//   They start
//     48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B 02 8B D9
//     48 8B B0 48 01 00 00 48 8B B8 40 01 00 00
//   and read 4C 8B 80 98 00 00 00 (secondary) / 4C 8B 80 A8 00 00 00 (third).
//
//   The consume_tick_damage routine asks both for effect 0x3F:
//     48 8B D6 B9 3F 00 00 00 E8 rel32(Secondary) 48 8B F0 B8 0A 00 00 00 85 F6
//     ... 49 8B D4 B9 3F 00 00 00 E8 rel32(Third)
//   and the effect_per_stack routine for 0x66:
//     83 3F 66 75 ?? 49 8B D7 B9 66 00 00 00 E8 rel32(Secondary) 48 8B D8 49 8B D7 8B 0F E8 rel32(Third)
#pragma once

#include "ability_bar_layout.hpp"

#include <cstddef>

namespace soulash_plugins
{
    struct EffectValuesLayout
    {
        bool verified = false;
        const char* failure = "not checked";
        const unsigned char* secondary = nullptr;   // std::uint32_t Secondary(int effect, Ability**)
        const unsigned char* third = nullptr;       // std::uint32_t Third(int effect, Ability**)
    };

    namespace effect_values_layout_detail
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
        const unsigned char* FindInImage(const Region& image, const int (&pattern)[N])
        {
            return Find(image, image.imageBegin, static_cast<std::size_t>(image.imageEnd - image.imageBegin), pattern);
        }

        // A getter with the expected head reading the amplifier map at `mapOffset`.
        inline bool IsGetter(const Region& image, const unsigned char* getter, int mapOffset)
        {
            static const int head[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC,
                0x20, 0x48, 0x8B, 0x02, 0x8B, 0xD9, 0x48, 0x8B, 0xB0, 0x48, 0x01, 0x00, 0x00, 0x48, 0x8B, 0xB8, 0x40, 0x01,
                0x00, 0x00};
            const int map[] = {0x4C, 0x8B, 0x80, mapOffset, 0x00, 0x00, 0x00};
            return getter != nullptr && Find(image, getter, sizeof(head) / sizeof(head[0]), head) == getter
                && Find(image, getter, 0x60, map) != nullptr;
        }
    }

    inline EffectValuesLayout LocateEffectValuesLayout(const unsigned char* image, std::size_t imageSize)
    {
        using namespace effect_values_layout_detail;
        EffectValuesLayout result;
        if (image == nullptr || imageSize == 0)
        {
            result.failure = "no game image";
            return result;
        }
        const Region region{image, image + imageSize};

        // consume_tick_damage (0x3F): both getters
        static const int tickSecondary[] = {0x48, 0x8B, 0xD6, 0xB9, 0x3F, 0x00, 0x00, 0x00, 0xE8, Any, Any, Any, Any,
            0x48, 0x8B, 0xF0, 0xB8, 0x0A, 0x00, 0x00, 0x00, 0x85, 0xF6};
        static const int tickThird[] = {0x49, 0x8B, 0xD4, 0xB9, 0x3F, 0x00, 0x00, 0x00, 0xE8};
        const unsigned char* tick = FindInImage(region, tickSecondary);
        const unsigned char* secondary = tick == nullptr ? nullptr : Target(region, tick + 9);
        const unsigned char* thirdAt = tick == nullptr ? nullptr : Find(region, tick, 0x40, tickThird);
        const unsigned char* third = thirdAt == nullptr ? nullptr
            : Target(region, thirdAt + sizeof(tickThird) / sizeof(tickThird[0]));
        if (secondary == nullptr || third == nullptr)
        {
            result.failure = "consume_tick_damage routine: calls to the secondary / third value getters not found";
            return result;
        }
        if (!IsGetter(region, secondary, 0x98) || !IsGetter(region, third, 0xA8))
        {
            result.failure = "secondary / third value getters do not match (amplifier maps at +0x98 / +0xA8)";
            return result;
        }

        // effect_per_stack (0x66): the same two getters
        static const int perStack[] = {0x83, 0x3F, 0x66, 0x75, Any, 0x49, 0x8B, 0xD7, 0xB9, 0x66, 0x00, 0x00, 0x00, 0xE8,
            Any, Any, Any, Any, 0x48, 0x8B, 0xD8, 0x49, 0x8B, 0xD7, 0x8B, 0x0F, 0xE8};
        const unsigned char* stack = FindInImage(region, perStack);
        if (stack == nullptr || Target(region, stack + 14) != secondary
            || Target(region, stack + sizeof(perStack) / sizeof(perStack[0])) != third)
        {
            result.failure = "effect_per_stack routine does not call the same getters";
            return result;
        }

        result.secondary = secondary;
        result.third = third;
        result.verified = true;
        result.failure = "";
        return result;
    }
}

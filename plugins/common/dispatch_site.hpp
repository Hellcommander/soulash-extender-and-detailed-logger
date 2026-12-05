#pragma once

// The call from UseAbility::update to the per-cast effect dispatcher
// (ExtraEffects detours it, MagicScaling finds bleed/knockback through it):
//
//   mov r9d, <4th argument>                  (varies by build, see below)
//   mov r8, r13                              4D 8B C5        Ability**
//   mov edx, r14d                            41 8B D6        caster entity
//   mov r12, [rsp+disp8]                     4C 8B 64 24 xx
//   mov rcx, [r12+8]                         49 8B 4C 24 08  context
//   call dispatcher                          E8 rel32
//
// The 4th-argument load is the only part that changed so far:
//   0.10.6.1 (526b6ab4): mov r9d, [r9]          45 8B 09
//   0.10.7   (48b8f5cf): mov r9d, [rdi+disp32]  44 8B 8F xx xx xx xx
// In 0.10.7 the call also passes three stack arguments and the result is
// used as a bool; the dispatcher detour already forwards eight arguments and
// the full return value, so both builds are served by the same detour.

#include "ability_bar_layout.hpp"

#include <cstddef>

namespace soulash_plugins
{
    namespace dispatch_site_detail
    {
        using ability_bar_layout_detail::Any;
        using ability_bar_layout_detail::Find;
        using ability_bar_layout_detail::InImage;
        using ability_bar_layout_detail::Region;

        inline bool LoadsFourthArgument(const Region& region, const unsigned char* tail)
        {
            // mov r9d, [r9]
            if (InImage(region, tail - 3, 3) && tail[-3] == 0x45 && tail[-2] == 0x8B && tail[-1] == 0x09)
            {
                return true;
            }
            // mov r9d, [rdi+disp32]
            const unsigned char* load = tail - 7;
            return InImage(region, load, 7) && load[0] == 0x44 && load[1] == 0x8B && load[2] == 0x8F;
        }
    }

    // Start of the `call dispatcher` instruction (E8) inside [from, from+window),
    // or null. Only a site whose preceding instruction loads r9d in one of the
    // known ways is accepted.
    inline const unsigned char* FindDispatchCall(
        const ability_bar_layout_detail::Region& region, const unsigned char* from, std::size_t window)
    {
        using namespace dispatch_site_detail;
        static const int tail[] = {0x4D, 0x8B, 0xC5, 0x41, 0x8B, 0xD6, 0x4C, 0x8B, 0x64, 0x24, Any,
            0x49, 0x8B, 0x4C, 0x24, 0x08, 0xE8};
        constexpr std::size_t tailLength = sizeof(tail) / sizeof(tail[0]);
        if (from == nullptr || !InImage(region, from, 1))
        {
            return nullptr;
        }
        const unsigned char* end = static_cast<std::size_t>(region.imageEnd - from) > window ? from + window : region.imageEnd;
        for (const unsigned char* cursor = from; cursor < end;)
        {
            const unsigned char* at = Find(region, cursor, static_cast<std::size_t>(end - cursor), tail, tailLength);
            if (at == nullptr)
            {
                return nullptr;
            }
            if (LoadsFourthArgument(region, at))
            {
                return at + tailLength - 1;
            }
            cursor = at + 1;
        }
        return nullptr;
    }
}

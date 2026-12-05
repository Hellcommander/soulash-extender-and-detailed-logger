// Build-independent location of the game code the AbilityPassives plugin hooks
// and calls (docs/ability-passives.md). Header-only, read-only, no game calls:
// it reads code bytes and follows rel32 fields, like magic_scaling_layout.hpp.
//
// Facts (build 526b6ab4 / 0.10.6.1, static analysis; names are ours). 0.10.7
// (48b8f5cf) recompiled the collector without a frame pointer; same calls,
// offsets and sizes, different bytes: see Shape0107 below.
//
//   Every passive-effect question the game asks goes through one collector,
//     Collect(PassiveSystem*, std::vector<Passive>* out, ctx, entity,
//             int effectId, int9)  -> out          (RVA 0x2A6400, 140+ callers)
//   which returns copies of the entity's passives that carry `effectId`. The
//   on-cast trigger routine calls it for effect 117:
//     C7 44 24 28 09 00 00 00 C7 44 24 20 75 00 00 00 44 8B CF 4C 8B C3 48 8D 54 24 ?? E8 rel32
//   The collector starts
//     40 55 53 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24
//   asks hasComponent(entity, 63) (41 B8 3F 00 00 00 41 8B D1 49 8B CF E8), rebuilds
//   its effect index when dirty:
//     80 7F 68 00 74 08 48 8B CF E8 rel32(Rebuild) 4C 8B 47 70
//   reads the passive table (std::map<std::string, Passive> at system+0x48):
//     48 8B 45 C7 4C 8B 78 48          mov rax,[rbp-39h]; mov r15,[rax+48h]
//   and for each candidate passive runs the game's own condition check, then
//   appends a copy (sizeof(Passive) = 0xB8):
//     4C 8B CF 44 8B C3 49 8B D7 E8 rel32(Check)     Check(_, ctx, entity, Passive*, effectId, int9) -> bool
//     84 C0 74 ?? 48 8B 45 EF 48 3B 45 F7 74 ?? 48 8B D7 48 8B C8 E8 rel32(Copy)
//                                       Passive::Passive(dst, const Passive&)
//     48 81 45 EF B8 00 00 00 EB ?? 4C 8B C7 48 8B D0 48 8D 4D E7 E8 rel32(Grow)
//                                       vector<Passive>::_Emplace_reallocate(vec, where, const Passive&)
//   A second site calls the same Check: 4C 8B CE 44 8B 45 B7 49 8B D5 E8 rel32.
//   Rebuild walks each passive's effect rows: Passive+0xA0/+0xA8 vector of
//   0x70-byte rows whose first int is the effect id:
//     4C 8B BE E0 00 00 00             mov r15,[rsi+0E0h]   (map node +0x40 + 0xA0)
//     49 83 C7 70                      add r15,70h
#pragma once

#include "ability_bar_layout.hpp"

#include <cstddef>
#include <cstdint>

namespace soulash_plugins
{
    // Layout constants the locator confirms in the code it finds.
    constexpr std::uintptr_t PassiveSystemTableOffset = 0x48;   // std::map<std::string, Passive>
    constexpr std::uintptr_t PassiveMapNodeValueOffset = 0x40;  // Passive inside its map node
    constexpr std::uintptr_t PassiveEffectsBeginOffset = 0xA0;  // std::vector<Row> rows
    constexpr std::uintptr_t PassiveEffectsEndOffset = 0xA8;
    constexpr std::size_t PassiveEffectRowSize = 0x70;           // first int = effect id
    constexpr std::size_t PassiveSize = 0xB8;

    struct PassiveCollectorLayout
    {
        bool verified = false;
        const char* failure = "not checked";
        const unsigned char* collector = nullptr;   // Collect(system, out, ctx, entity, effectId, int9) -> out
        const unsigned char* check = nullptr;       // bool Check(_, ctx, entity, const Passive*, effectId, int9)
        const unsigned char* copy = nullptr;        // Passive* Passive::Passive(Passive* dst, const Passive& src)
        const unsigned char* grow = nullptr;        // Passive* vector<Passive>::_Emplace_reallocate(vec*, where, const Passive&)
        const unsigned char* rebuild = nullptr;     // void Rebuild(system)  (index rebuild; only checked)
    };

    namespace ability_passive_layout_detail
    {
        using ability_bar_layout_detail::Any;
        using ability_bar_layout_detail::Find;
        using ability_bar_layout_detail::InImage;
        using ability_bar_layout_detail::Region;
        using ability_bar_layout_detail::RelTarget;

        constexpr std::size_t CollectorWindow = 0x600;
        constexpr std::size_t RebuildWindow = 0x600;

        template <std::size_t N>
        bool Has(const Region& image, const unsigned char* from, std::size_t window, const int (&pattern)[N])
        {
            return from != nullptr && Find(image, from, window, pattern) != nullptr;
        }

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

        // The collector's code in one compiler layout. *Rel: offsets of rel32
        // fields from the start of their pattern.
        struct Shape
        {
            const int* head; std::size_t headLength;
            const int* rebuildSite; std::size_t rebuildSiteLength; std::size_t rebuildRel;
            const int* tableLoad; std::size_t tableLoadLength;
            const int* push; std::size_t pushLength; std::size_t checkRel, copyRel, growRel;
            const int* secondCheck; std::size_t secondCheckLength;   // ends with E8; its target must be Check
        };

        template <std::size_t N>
        constexpr std::size_t Count(const int (&)[N]) { return N; }

        // 526b6ab4 (0.10.6.1): rbp frame, system in rdi.
        inline const Shape& Shape0106()
        {
            static const int head[] = {0x40, 0x55, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
                0x48, 0x8D, 0x6C, 0x24};
            static const int rebuildSite[] = {0x80, 0x7F, 0x68, 0x00, 0x74, 0x08, 0x48, 0x8B, 0xCF, 0xE8,
                Any, Any, Any, Any, 0x4C, 0x8B, 0x47, 0x70};
            static const int tableLoad[] = {0x48, 0x8B, 0x45, 0xC7, 0x4C, 0x8B, 0x78, 0x48};
            static const int push[] = {0x4C, 0x8B, 0xCF, 0x44, 0x8B, 0xC3, 0x49, 0x8B, 0xD7, 0xE8, Any, Any, Any, Any,
                0x84, 0xC0, 0x74, Any, 0x48, 0x8B, 0x45, 0xEF, 0x48, 0x3B, 0x45, 0xF7, 0x74, Any,
                0x48, 0x8B, 0xD7, 0x48, 0x8B, 0xC8, 0xE8, Any, Any, Any, Any,
                0x48, 0x81, 0x45, 0xEF, 0xB8, 0x00, 0x00, 0x00, 0xEB, Any,
                0x4C, 0x8B, 0xC7, 0x48, 0x8B, 0xD0, 0x48, 0x8D, 0x4D, 0xE7, 0xE8};
            static const int secondCheck[] = {0x4C, 0x8B, 0xCE, 0x44, 0x8B, 0x45, 0xB7, 0x49, 0x8B, 0xD5, 0xE8};
            static const Shape shape{head, Count(head), rebuildSite, Count(rebuildSite), 10, tableLoad, Count(tableLoad),
                push, Count(push), 10, 35, 60, secondCheck, Count(secondCheck)};
            return shape;
        }

        // 48b8f5cf (0.10.7): no frame pointer, system in r12, out vector at rsp+0x58.
        //   0x2B0400 collector, 0x2B1D60 check, 0x2B6F00 copy, 0x2B5F50 grow, 0x2AD980 rebuild.
        inline const Shape& Shape0107()
        {
            static const int head[] = {0x40, 0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
                0x48, 0x81, 0xEC};
            static const int rebuildSite[] = {0x41, 0x80, 0x7C, 0x24, 0x68, 0x00, 0x74, 0x08, 0x49, 0x8B, 0xCC, 0xE8,
                Any, Any, Any, Any, 0x4D, 0x8B, 0x44, 0x24, 0x70};
            static const int tableLoad[] = {0x4D, 0x8B, 0x74, 0x24, 0x48};     // mov r14,[r12+48h]
            static const int push[] = {0x4C, 0x8B, 0xCF, 0x45, 0x8B, 0xC6, 0x48, 0x8B, 0x54, 0x24, 0x38, 0x49, 0x8B, 0xCC,
                0xE8, Any, Any, Any, Any, 0x84, 0xC0, 0x74, Any,
                0x48, 0x8B, 0x44, 0x24, 0x60, 0x48, 0x3B, 0x44, 0x24, 0x68, 0x74, Any,
                0x48, 0x8B, 0xD7, 0x48, 0x8B, 0xC8, 0xE8, Any, Any, Any, Any,
                0x48, 0x81, 0x44, 0x24, 0x60, 0xB8, 0x00, 0x00, 0x00, 0xEB, Any,
                0x4C, 0x8B, 0xC7, 0x48, 0x8B, 0xD0, 0x48, 0x8D, 0x4C, 0x24, 0x58, 0xE8};
            static const int secondCheck[] = {0x4C, 0x8B, 0xCE, 0x44, 0x8B, 0x44, 0x24, 0x30, 0x48, 0x8B, 0x54, 0x24, 0x38,
                0x49, 0x8B, 0xCC, 0xE8};
            static const Shape shape{head, Count(head), rebuildSite, Count(rebuildSite), 12, tableLoad, Count(tableLoad),
                push, Count(push), 15, 42, 69, secondCheck, Count(secondCheck)};
            return shape;
        }
    }

    // image: the mapped game executable. Everything is found from the code
    // itself; `verified` only when every piece was found and cross-checked.
    inline PassiveCollectorLayout LocatePassiveCollectorLayout(const unsigned char* image, std::size_t imageSize)
    {
        using namespace ability_passive_layout_detail;
        PassiveCollectorLayout result;
        if (image == nullptr || imageSize == 0)
        {
            result.failure = "no game image";
            return result;
        }
        const Region region{image, image + imageSize};

        // --- the on-cast trigger routine's call (effect 117) -------------------
        static const int callSite[] = {0xC7, 0x44, 0x24, 0x28, 0x09, 0x00, 0x00, 0x00, 0xC7, 0x44, 0x24, 0x20, 0x75, 0x00,
            0x00, 0x00, 0x44, 0x8B, 0xCF, 0x4C, 0x8B, 0xC3, 0x48, 0x8D, 0x54, 0x24, Any, 0xE8};
        constexpr std::size_t callLength = sizeof(callSite) / sizeof(callSite[0]);
        const unsigned char* site = FindInImage(region, callSite);
        const unsigned char* collector = site == nullptr ? nullptr : Target(region, site + callLength);
        if (collector == nullptr)
        {
            result.failure = "call to the passive collector (effect 117) not found";
            return result;
        }

        // --- the collector itself -----------------------------------------------
        // One shape per compiler layout of the same routine. 526b6ab4 (0.10.6.1)
        // has an rbp frame; 48b8f5cf (0.10.7) dropped it (system in r12, locals
        // on rsp), with the same calls, offsets and sizes (docs/ability-passives.md).
        const Shape* shapes[] = {&Shape0106(), &Shape0107()};
        static const int passivesComponent[] = {0x41, 0xB8, 0x3F, 0x00, 0x00, 0x00, 0x41, 0x8B, 0xD1, 0x49, 0x8B, 0xCF, 0xE8};
        const Shape* shape = nullptr;
        for (const Shape* candidate : shapes)
        {
            if (Find(region, collector, candidate->headLength, candidate->head, candidate->headLength) == collector)
            {
                shape = candidate;
                break;
            }
        }
        if (shape == nullptr || !Has(region, collector, 0x60, passivesComponent))
        {
            result.failure = "passive collector prologue does not match";
            return result;
        }
        const unsigned char* rebuildAt = Find(region, collector, 0x100, shape->rebuildSite, shape->rebuildSiteLength);
        const unsigned char* rebuild = rebuildAt == nullptr ? nullptr : Target(region, rebuildAt + shape->rebuildRel);
        static const int rowsBegin[] = {0x4C, 0x8B, 0xBE, 0xE0, 0x00, 0x00, 0x00};
        static const int rowStride[] = {0x49, 0x83, 0xC7, 0x70};
        if (rebuild == nullptr || !Has(region, rebuild, RebuildWindow, rowsBegin)
            || !Has(region, rebuild, RebuildWindow + 0x200, rowStride))
        {
            result.failure = "passive index rebuild (effect rows at Passive+0xA0, 0x70 each) does not match";
            return result;
        }
        if (Find(region, collector, CollectorWindow, shape->tableLoad, shape->tableLoadLength) == nullptr)
        {
            result.failure = "passive table (system+0x48) read not found in the collector";
            return result;
        }
        const unsigned char* pushAt = Find(region, collector, CollectorWindow, shape->push, shape->pushLength);
        if (pushAt == nullptr)
        {
            result.failure = "passive check / copy / append sequence not found in the collector";
            return result;
        }
        const unsigned char* check = Target(region, pushAt + shape->checkRel);
        const unsigned char* copy = Target(region, pushAt + shape->copyRel);
        const unsigned char* grow = Target(region, pushAt + shape->growRel);
        const unsigned char* secondAt = Find(region, collector, 0x800, shape->secondCheck, shape->secondCheckLength);
        if (check == nullptr || copy == nullptr || grow == nullptr || secondAt == nullptr
            || Target(region, secondAt + shape->secondCheckLength) != check)
        {
            result.failure = "passive check / copy / append targets do not agree";
            return result;
        }

        result.collector = collector;
        result.check = check;
        result.copy = copy;
        result.grow = grow;
        result.rebuild = rebuild;
        result.verified = true;
        result.failure = "";
        return result;
    }
}

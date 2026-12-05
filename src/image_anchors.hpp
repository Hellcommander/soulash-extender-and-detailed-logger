#pragma once

// Build-independent anchors in a mapped x64 PE image: functions that reference
// an exact string, and a class's vtable by its MSVC RTTI name. Used by the
// plugin services on the running game and by `native-tests.exe --layouts`
// on any game executable mapped into the test process, so the offline check
// finds exactly what the plugins will find in the game.
//
// Scans use only plain data and are guarded by SEH in case a page is
// unreadable. The function scan needs the image's unwind data to be
// registered with the loader (RtlLookupFunctionEntry): true for the running
// game and for an image loaded with LoadLibraryExW.

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace soulash::image_anchors
{
    constexpr std::size_t MaximumAnchorTextLength = 256;
    constexpr unsigned MaximumStringHits = 16;
    constexpr unsigned MaximumFunctionHits = 256;
    constexpr std::size_t MaximumSections = 24;

    struct SectionView
    {
        const BYTE* start;
        std::size_t size;
        bool executable;
    };

    inline std::size_t CollectSections(const void* image, SectionView (&sections)[MaximumSections])
    {
        const auto* base = static_cast<const BYTE*>(image);
        if (base == nullptr)
        {
            return 0;
        }
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        {
            return 0;
        }
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE
            || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        {
            return 0;
        }
        const IMAGE_SECTION_HEADER* header = IMAGE_FIRST_SECTION(nt);
        std::size_t count = 0;
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections && count < MaximumSections; ++i)
        {
            const DWORD characteristics = header[i].Characteristics;
            if ((characteristics & IMAGE_SCN_MEM_READ) == 0
                || (characteristics & IMAGE_SCN_MEM_DISCARDABLE) != 0)
            {
                continue;
            }
            sections[count].start = base + header[i].VirtualAddress;
            sections[count].size = header[i].Misc.VirtualSize;
            sections[count].executable = (characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
            ++count;
        }
        return count;
    }

    // Finds `text` (plus NUL) in non-executable sections where it begins a
    // string (preceded by NUL or the section start).
    inline unsigned FindExactStrings(
        const SectionView* sections, std::size_t sectionCount,
        const char* text, std::size_t length, const BYTE* (&hits)[MaximumStringHits])
    {
        unsigned count = 0;
        for (std::size_t s = 0; s < sectionCount && count < MaximumStringHits; ++s)
        {
            if (sections[s].executable || sections[s].size < length + 1)
            {
                continue;
            }
            const BYTE* const begin = sections[s].start;
            const BYTE* const last = begin + sections[s].size - (length + 1);
            for (const BYTE* p = begin; p <= last && count < MaximumStringHits; ++p)
            {
                p = static_cast<const BYTE*>(std::memchr(p, text[0], static_cast<std::size_t>(last - p) + 1));
                if (p == nullptr)
                {
                    break;
                }
                if ((p == begin || p[-1] == 0)
                    && std::memcmp(p, text, length + 1) == 0)
                {
                    hits[count++] = p;
                }
            }
        }
        return count;
    }

    // Returns false on a fault while reading the image.
    inline bool ScanFunctionsForStrings(
        const SectionView* sections, std::size_t sectionCount,
        const BYTE* const* strings, unsigned stringCount,
        std::uintptr_t* functions, unsigned& functionCount)
    {
        __try
        {
            for (std::size_t s = 0; s < sectionCount; ++s)
            {
                if (!sections[s].executable || sections[s].size < 8)
                {
                    continue;
                }
                const BYTE* const code = sections[s].start;
                const std::size_t limit = sections[s].size - 7;
                for (std::size_t i = 0; i < limit; ++i)
                {
                    // lea r64, [rip+disp32]: REX.W(+R) 8D /r with mod=00 rm=101
                    if ((code[i] != 0x48 && code[i] != 0x4C) || code[i + 1] != 0x8D
                        || (code[i + 2] & 0xC7) != 0x05)
                    {
                        continue;
                    }
                    std::int32_t displacement;
                    std::memcpy(&displacement, code + i + 3, sizeof(displacement));
                    const BYTE* const target = code + i + 7 + displacement;
                    bool matches = false;
                    for (unsigned k = 0; k < stringCount && !matches; ++k)
                    {
                        matches = strings[k] == target;
                    }
                    if (!matches)
                    {
                        continue;
                    }

                    DWORD64 imageBase = 0;
                    const RUNTIME_FUNCTION* entry = RtlLookupFunctionEntry(
                        reinterpret_cast<DWORD64>(code + i), &imageBase, nullptr);
                    if (entry == nullptr)
                    {
                        continue; // leaf function without unwind data
                    }
                    const std::uintptr_t start =
                        static_cast<std::uintptr_t>(imageBase) + entry->BeginAddress;
                    bool known = false;
                    for (unsigned k = 0; k < functionCount && !known; ++k)
                    {
                        known = functions[k] == start;
                    }
                    if (!known && functionCount < MaximumFunctionHits)
                    {
                        functions[functionCount++] = start;
                    }
                }
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // `functions` must hold MaximumFunctionHits entries. Returns false when the
    // image has no readable sections or faults while being read.
    inline bool FunctionsReferencingString(
        const void* image, const char* text, std::size_t length,
        std::uintptr_t* functions, unsigned& functionCount)
    {
        functionCount = 0;
        SectionView sections[MaximumSections];
        const std::size_t sectionCount = CollectSections(image, sections);
        if (sectionCount == 0)
        {
            return false;
        }
        const BYTE* strings[MaximumStringHits];
        const unsigned stringCount = FindExactStrings(sections, sectionCount, text, length, strings);
        return ScanFunctionsForStrings(sections, sectionCount, strings, stringCount, functions, functionCount);
    }

    // Returns false on a fault while reading the image.
    inline bool ScanRttiVtable(
        const void* image, const SectionView* sections, std::size_t sectionCount,
        const BYTE* typeDescriptor, void*& vtable)
    {
        const auto* base = static_cast<const BYTE*>(image);
        const DWORD descriptorRva = static_cast<DWORD>(typeDescriptor - base);
        void* fallback = nullptr;
        __try
        {
            for (std::size_t s = 0; s < sectionCount; ++s)
            {
                if (sections[s].executable || sections[s].size < 24)
                {
                    continue;
                }
                const BYTE* const data = sections[s].start;
                for (std::size_t i = 12; i + 12 <= sections[s].size; i += 4)
                {
                    DWORD field;
                    std::memcpy(&field, data + i, sizeof(field));
                    if (field != descriptorRva)
                    {
                        continue;
                    }
                    // x64 RTTICompleteObjectLocator: signature, offset,
                    // cdOffset, pTypeDescriptor, pClassDescriptor, pSelf.
                    const BYTE* const locator = data + i - 12;
                    DWORD signature, offset, self;
                    std::memcpy(&signature, locator, sizeof(signature));
                    std::memcpy(&offset, locator + 4, sizeof(offset));
                    std::memcpy(&self, locator + 20, sizeof(self));
                    if (signature != 1 || self != static_cast<DWORD>(locator - base))
                    {
                        continue;
                    }

                    // The vtable stores the locator's address one slot before
                    // the first virtual function pointer.
                    const std::uintptr_t locatorAddress = reinterpret_cast<std::uintptr_t>(locator);
                    for (std::size_t t = 0; t < sectionCount; ++t)
                    {
                        if (sections[t].executable || sections[t].size < 16)
                        {
                            continue;
                        }
                        const BYTE* const table = sections[t].start;
                        for (std::size_t j = 0; j + 16 <= sections[t].size; j += 8)
                        {
                            std::uintptr_t value;
                            std::memcpy(&value, table + j, sizeof(value));
                            if (value == locatorAddress)
                            {
                                void* candidate = const_cast<BYTE*>(table + j + 8);
                                if (offset == 0)
                                {
                                    vtable = candidate;
                                    return true;
                                }
                                if (fallback == nullptr)
                                {
                                    fallback = candidate;
                                }
                            }
                        }
                    }
                }
            }
            vtable = fallback;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // className: a decorated name (".?AVFoo@@") or a plain one, tried as
    // class then struct. `vtable` stays null when the class is not present.
    // Returns false when the image cannot be read.
    inline bool RttiVtable(const void* image, const char* className, void*& vtable)
    {
        vtable = nullptr;
        SectionView sections[MaximumSections];
        const std::size_t sectionCount = CollectSections(image, sections);
        if (sectionCount == 0)
        {
            return false;
        }

        char candidates[2][MaximumAnchorTextLength + 8]{};
        unsigned candidateCount = 0;
        if (std::strncmp(className, ".?A", 3) == 0)
        {
            strcpy_s(candidates[candidateCount++], sizeof(candidates[0]), className);
        }
        else
        {
            sprintf_s(candidates[candidateCount++], sizeof(candidates[0]), ".?AV%s@@", className);
            sprintf_s(candidates[candidateCount++], sizeof(candidates[0]), ".?AU%s@@", className);
        }

        for (unsigned c = 0; c < candidateCount && vtable == nullptr; ++c)
        {
            const BYTE* names[MaximumStringHits];
            const unsigned nameCount = FindExactStrings(
                sections, sectionCount, candidates[c], std::strlen(candidates[c]), names);
            for (unsigned n = 0; n < nameCount && vtable == nullptr; ++n)
            {
                // type_info layout: vftable pointer, spare pointer, name.
                const BYTE* descriptor = names[n] - 16;
                if (descriptor < static_cast<const BYTE*>(image))
                {
                    continue;
                }
                if (!ScanRttiVtable(image, sections, sectionCount, descriptor, vtable))
                {
                    return false;
                }
            }
        }
        return true;
    }
}

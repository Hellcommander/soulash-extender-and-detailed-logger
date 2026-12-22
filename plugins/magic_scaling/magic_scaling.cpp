// MagicScaling: lets an ability's bleed and knockback collision damage scale
// with the caster's Magic Power instead of Strength (docs/magic-scaling.md).
//
// An ability opts in with "bleed_magic": 1 and/or "knockback_magic": 1 in its
// `effects` (read from <mods>\<mod>\abilities\ and, when present, the mod's
// extender\variants\abilities\). The plain game ignores those keys.
//
// Hooks (located per build by plugins/common/magic_scaling_layout.hpp):
//   * the engine's ability bleed routine and ability knockback routine: they
//     note, for the duration of the call, that this caster's Strength should be
//     read as Magic Power when the ability carries the matching key;
//   * the Strength getter: it returns the caster's Magic Power instead, but
//     ONLY when called from the routine's own Strength(caster) call site (the
//     return address is checked), so no other Strength read in the game changes.
// Mode=log (default) installs the hooks and logs what would change; Mode=active
// substitutes. Any fault inside a hook disables the substitution for the rest of
// the session and the game keeps its own value.
#include "plugin_api.h"
#include "../common/ability_bar_layout.hpp"
#include "../common/game_state.hpp"
#include "../common/magic_scaling_layout.hpp"
#include "../common/magic_scaling_rules.hpp"
#include "../common/plugin_status.hpp"

#include <windows.h>
#include <intrin.h>

#include <climits>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma intrinsic(_ReturnAddress)

extern "C" void KnockbackCollisionBridge();
extern "C" { const unsigned char* g_collisionContinuation = nullptr; }

namespace
{
    namespace ms = soulash_plugins::magic_scaling;
    namespace gs = soulash_plugins::game_state;

    constexpr std::size_t MaximumAbilityFile = 256 * 1024;
    constexpr std::size_t MaximumAbilityFiles = 20000;
    constexpr int MaximumDepth = 6;

    using StatFn = int (*)(void* context, unsigned int entity);
    using RoutineFn = std::uint64_t (*)(void* context, unsigned int caster, void* ability, unsigned int fourth,
        void* fifth, std::uint64_t sixth);

    const SoulashExtenderInterface* g_extender = nullptr;
    soulash_plugins::StartupReason g_startupReason;

    // ---- configuration --------------------------------------------------------
    bool g_enabled = true;
    bool g_active = false;          // Mode=active
    unsigned int g_maxLogLines = 200;

    // ---- state ----------------------------------------------------------------
    ms::Index* g_index = nullptr;   // heap: never destroyed at process exit
    std::vector<ms::CollisionRule>* g_collisionRules = nullptr;
    std::vector<ms::SummonPowerRule>* g_summonPowerRules = nullptr;
    StatFn g_magicPowerOriginal = nullptr;
    volatile LONG g_summonPowerFault = 0;
    struct SummonStorage
    {
        unsigned int index;
        std::size_t stride;
        const char* storageRtti;
        const char* componentRtti;
        void* storageVtable = nullptr;
        void* componentVtable = nullptr;
    };
    SummonStorage g_summonStorage[] = {
        {63, gs::SkillsSize0107, ".?AV?$ECStorage@USkills@@@ASEngine@@", ".?AUSkills@@"},
        {68, gs::TagsSize, ".?AV?$ECStorage@UTags@@@ASEngine@@", ".?AUTags@@"},
        {67, 8, ".?AV?$ECStorage@USummon@@@ASEngine@@", ".?AUSummon@@"},
        {44, gs::NameSize, ".?AV?$ECStorage@UName@@@ASEngine@@", ".?AUName@@"},
        {28, gs::HealthSize, ".?AV?$ECStorage@UHealth@@@ASEngine@@", ".?AUHealth@@"},
        {69, 0x10, ".?AV?$ECStorage@UTemporary@@@ASEngine@@", ".?AUTemporary@@"},
    };
    const void* g_effectsStorageVtable = nullptr;
    const void* g_effectsComponentVtable = nullptr;
    const void* (*g_clock)() = nullptr;
    volatile LONG g_collisionReadFault = 0;
    unsigned int g_files = 0;
    unsigned int g_rejected = 0;
    soulash_plugins::MagicScalingLayout g_layout;
    StatFn g_strengthOriginal = nullptr;
    StatFn g_magicPower = nullptr;
    RoutineFn g_bleedOriginal = nullptr;
    RoutineFn g_knockbackOriginal = nullptr;
    volatile bool g_disabled = false;   // after a fault
    volatile LONG g_logLines = 0;
    volatile LONG64 g_substitutions = 0;

    // The routine call this thread is inside of: Strength(caster) from `site`
    // is read as Magic Power. One level is enough (the routines do not nest);
    // the previous value is restored on the way out anyway.
    struct Scope
    {
        const unsigned char* site = nullptr;
        unsigned int caster = 0;
        const char* what = "";
        char ability[96] = "";
    };
    thread_local Scope t_scope;

    void Log(const char* format, ...)
    {
        char line[600];
        va_list args;
        va_start(args, format);
        _vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args);
        va_end(args);
        g_startupReason.Capture(line);
        char prefixed[640];
        _snprintf_s(prefixed, sizeof(prefixed), _TRUNCATE, "MagicScaling: %s", line);
        g_extender->log(prefixed);
    }

    bool LogBudget()
    {
        const LONG used = InterlockedIncrement(&g_logLines);
        if (static_cast<unsigned long>(used) == g_maxLogLines + 1)
        {
            Log("log cap (%u lines) reached; substitutions continue silently", g_maxLogLines);
        }
        return static_cast<unsigned long>(used) <= g_maxLogLines;
    }

    std::uintptr_t Rva(const void* address)
    {
        return address == nullptr ? 0
            : static_cast<std::uintptr_t>(static_cast<const unsigned char*>(address)
                - static_cast<const unsigned char*>(g_extender->gameBase));
    }

    // ---- configuration --------------------------------------------------------
    void ReadConfiguration()
    {
        const std::wstring ini = std::wstring(g_extender->pluginDirectory) + L"MagicScaling.ini";
        const wchar_t* iniPath = ini.c_str();
        g_enabled = GetPrivateProfileIntW(L"MagicScaling", L"Enabled", 1, iniPath) != 0;
        wchar_t mode[32]{};
        GetPrivateProfileStringW(L"MagicScaling", L"Mode", L"log", mode, 32, iniPath);
        g_active = _wcsicmp(mode, L"active") == 0;
        const int lines = GetPrivateProfileIntW(L"MagicScaling", L"MaxLogLines", 200, iniPath);
        g_maxLogLines = lines < 0 ? 0u : static_cast<unsigned int>(lines);
    }

    // ---- rules ----------------------------------------------------------------
    bool ReadFileText(const std::wstring& path, std::size_t limit, std::string& out)
    {
        out.clear();
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        bool ok = GetFileSizeEx(file, &size) != FALSE && size.QuadPart >= 0
            && static_cast<unsigned long long>(size.QuadPart) <= limit;
        if (ok)
        {
            out.resize(static_cast<std::size_t>(size.QuadPart));
            DWORD read = 0;
            ok = out.empty() || (ReadFile(file, &out[0], static_cast<DWORD>(out.size()), &read, nullptr) != FALSE
                && read == out.size());
        }
        CloseHandle(file);
        // UTF-8 byte order mark (some mod files carry one)
        if (ok && out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF
            && static_cast<unsigned char>(out[1]) == 0xBB && static_cast<unsigned char>(out[2]) == 0xBF)
        {
            out.erase(0, 3);
        }
        return ok;
    }

    std::string Narrow(const std::wstring& text)
    {
        std::string out;
        for (wchar_t c : text) out.push_back(c < 0x80 ? static_cast<char>(c) : '?');
        return out;
    }

    void LoadFolder(const std::wstring& folder, const std::string& mod, int depth)
    {
        if (depth > MaximumDepth) return;
        WIN32_FIND_DATAW entry{};
        HANDLE find = FindFirstFileW((folder + L"*").c_str(), &entry);
        if (find == INVALID_HANDLE_VALUE) return;
        do
        {
            if (entry.cFileName[0] == L'.') continue;
            const std::wstring path = folder + entry.cFileName;
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            {
                LoadFolder(path + L"\\", mod, depth + 1);
                continue;
            }
            const std::size_t length = wcslen(entry.cFileName);
            if (length < 5 || _wcsicmp(entry.cFileName + length - 5, L".json") != 0) continue;
            if (g_files >= MaximumAbilityFiles) break;
            ++g_files;
            std::string text;
            std::string error;
            ms::AbilityFlags ability;
            if (!ReadFileText(path, MaximumAbilityFile, text) || !ms::ParseAbility(text, ability, error))
            {
                ++g_rejected;
                continue;
            }
            if (ability.flags != 0 && LogBudget())
            {
                Log("%s: %s%s%s", mod.c_str(), ability.id.c_str(),
                    (ability.flags & ms::BleedMagic) != 0 ? " bleed_magic" : "",
                    (ability.flags & ms::KnockbackMagic) != 0 ? " knockback_magic" : "");
            }
            g_index->Set(ability);
        } while (FindNextFileW(find, &entry) != FALSE);
        FindClose(find);
    }

    std::wstring ModsRoot(const char*& source)
    {
        // The same folder the extender core and Triggers read mod rule files from.
        std::wstring root;
        source = "default";
        wchar_t configured[MAX_PATH]{};
        DWORD length = GetEnvironmentVariableW(L"SOULASH2_MODS_DIRECTORY", configured, MAX_PATH);
        if (length != 0 && length < MAX_PATH)
        {
            root = configured;
            source = "SOULASH2_MODS_DIRECTORY";
        }
        else
        {
            const std::wstring ini = std::wstring(g_extender->gameDirectory) + L"SoulashExtender.ini";
            length = GetPrivateProfileStringW(L"Conditions", L"Directory", L"", configured, MAX_PATH, ini.c_str());
            if (length != 0 && length < MAX_PATH)
            {
                root = configured;
                source = "[Conditions] Directory";
            }
            else
            {
                root = std::wstring(g_extender->gameDirectory) + L"data\\mods";
            }
        }
        if (root.empty() || root.back() != L'\\') root.push_back(L'\\');
        return root;
    }

    // The game loads <mod>\extender\variants\ files only while the Variants
    // plugin is enabled with Mode=active; read them only then, so the keys follow
    // the version of the ability the game actually loaded.
    bool VariantsActive()
    {
        const std::wstring ini = std::wstring(g_extender->pluginDirectory) + L"Variants.ini";
        const std::wstring dll = std::wstring(g_extender->pluginDirectory) + L"Variants.dll";
        if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        if (GetPrivateProfileIntW(L"Variants", L"Enabled", 1, ini.c_str()) == 0) return false;
        wchar_t mode[32]{};
        GetPrivateProfileStringW(L"Variants", L"Mode", L"log", mode, 32, ini.c_str());
        return _wcsicmp(mode, L"active") == 0;
    }

    void LoadAbilities()
    {
        g_index = new ms::Index();
        g_collisionRules = new std::vector<ms::CollisionRule>();
        g_summonPowerRules = new std::vector<ms::SummonPowerRule>();
        const bool variants = VariantsActive();
        Log("extender variants %s", variants
            ? "are loaded by the game (Variants Mode=active): their abilities are read after the base files"
            : "are not loaded by the game (Variants plugin absent, disabled or Mode=log): only base abilities are read");
        const char* source = "";
        const std::wstring root = ModsRoot(source);
        WIN32_FIND_DATAW entry{};
        HANDLE find = FindFirstFileW((root + L"*").c_str(), &entry);
        if (find == INVALID_HANDLE_VALUE)
        {
            Log("no mods folder at %S (%s); no abilities opt in", root.c_str(), source);
            return;
        }
        do
        {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || entry.cFileName[0] == L'.') continue;
            const std::wstring mod = root + entry.cFileName + L"\\";
            const std::string name = Narrow(entry.cFileName);
            // Base files first, then the extender variants (Variants plugin), which win.
            LoadFolder(mod + L"abilities\\", name, 0);
            if (variants) LoadFolder(mod + L"extender\\variants\\abilities\\", name, 0);
            std::string text;
            if (ReadFileText(mod + L"extender\\knockback_collision.json", 4096, text))
            {
                ms::CollisionRule rule;
                std::string error;
                if (!ms::ParseCollisionRule(text, rule, error))
                    Log("%s: invalid knockback_collision.json (%s)", name.c_str(), error.c_str());
                else if (g_collisionRules->size() < 32)
                    g_collisionRules->push_back(std::move(rule));
                else
                    Log("%s: collision rule limit reached", name.c_str());
            }
            if (ReadFileText(mod + L"extender\\summon_magic_power.json", 32768, text))
            {
                std::vector<ms::SummonPowerRule> rules;
                std::string error;
                if (!ms::ParseSummonPowerRules(text, rules, error))
                    Log("%s: invalid summon_magic_power.json (%s)", name.c_str(), error.c_str());
                else if (g_summonPowerRules->size() + rules.size() > 128)
                    Log("%s: summon Magic Power rule limit reached", name.c_str());
                else
                    for (auto& rule : rules) g_summonPowerRules->push_back(std::move(rule));
            }
        } while (FindNextFileW(find, &entry) != FALSE);
        FindClose(find);
        Log("mods folder %S (%s): %u ability file(s) read, %u not abilities; %zu with bleed_magic, %zu with knockback_magic",
            root.c_str(), source, g_files, g_rejected, g_index->Count(ms::BleedMagic), g_index->Count(ms::KnockbackMagic));
    }

    // ---- hooks ----------------------------------------------------------------
    // Plain bodies for __try (no C++ objects with destructors).
    bool GuardedAbilityId(void* abilityRef, char* out, std::size_t size)
    {
        __try
        {
            if (abilityRef == nullptr) return false;
            const void* ability = *static_cast<void* const*>(abilityRef);
            return soulash_plugins::ReadMsvcString(ability, out, size);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool GuardedMagicPower(void* context, unsigned int entity, int& out)
    {
        __try
        {
            out = g_magicPower(context, entity);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    std::uint64_t RunRoutine(RoutineFn original, ms::Flag flag, const unsigned char* site, const char* what,
        void* context, unsigned int caster, void* ability, unsigned int fourth, void* fifth, std::uint64_t sixth)
    {
        const Scope saved = t_scope;
        if (!g_disabled && site != nullptr && !g_index->Empty())
        {
            Scope scope;
            if (GuardedAbilityId(ability, scope.ability, sizeof(scope.ability))
                && (g_index->Flags(scope.ability) & flag) != 0)
            {
                scope.site = site;
                scope.caster = caster;
                scope.what = what;
                t_scope = scope;
            }
        }
        const std::uint64_t result = original(context, caster, ability, fourth, fifth, sixth);
        t_scope = saved;
        return result;
    }

    std::uint64_t BleedDetour(void* context, unsigned int caster, void* ability, unsigned int fourth, void* fifth,
        std::uint64_t sixth)
    {
        return RunRoutine(g_bleedOriginal, ms::BleedMagic, g_layout.bleedStrengthReturn, "bleed",
            context, caster, ability, fourth, fifth, sixth);
    }

    std::uint64_t KnockbackDetour(void* context, unsigned int caster, void* ability, unsigned int fourth, void* fifth,
        std::uint64_t sixth)
    {
        return RunRoutine(g_knockbackOriginal, ms::KnockbackMagic, g_layout.knockbackStrengthReturn, "knockback",
            context, caster, ability, fourth, fifth, sixth);
    }

    __declspec(noinline) int StrengthDetour(void* context, unsigned int entity)
    {
        const void* from = _ReturnAddress();
        const int strength = g_strengthOriginal(context, entity);
        const Scope& scope = t_scope;
        if (scope.site == nullptr || from != scope.site || entity != scope.caster || g_disabled)
        {
            return strength;
        }
        int magic = 0;
        if (!GuardedMagicPower(context, entity, magic))
        {
            g_disabled = true;
            Log("fault while reading Magic Power of entity %u; substitution off for this session", entity);
            return strength;
        }
        const LONG64 count = InterlockedIncrement64(&g_substitutions);
        if (LogBudget())
        {
            Log("%s of '%s' by entity %u: Strength %d -> Magic Power %d%s (#%lld)", scope.what, scope.ability, entity,
                strength, magic, g_active ? "" : " (Mode=log: not applied)", count);
        }
        return ms::ScaledStat(g_active, strength, magic);
    }

    // ---- install --------------------------------------------------------------
    const unsigned char* FirstFunctionReferencing(const char* text)
    {
        void* results[4]{};
        unsigned int count = 0;
        if (!g_extender->findFunctionsReferencingString(g_extender->pluginHandle, text, results, 4, &count) || count == 0)
        {
            return nullptr;
        }
        if (count > 1)
        {
            Log("%u functions reference \"%s\"; using the first", count, text);
        }
        return static_cast<const unsigned char*>(results[0]);
    }

    soulash_plugins::MagicScalingLayout GuardedLocate(const unsigned char* useAbilityUpdate)
    {
        soulash_plugins::MagicScalingLayout layout;
        __try
        {
            const auto* image = static_cast<const unsigned char*>(g_extender->gameBase);
            layout = soulash_plugins::LocateMagicScalingLayout(image, soulash_plugins::MappedImageSize(image),
                useAbilityUpdate);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            layout = soulash_plugins::MagicScalingLayout{};
            layout.failure = "access fault while reading game code";
        }
        return layout;
    }

    template <typename Fn>
    bool Detour(const unsigned char* target, void* detour, Fn& original, const char* what)
    {
        void* trampoline = nullptr;
        if (target == nullptr
            || !g_extender->installDetourAuto(g_extender->pluginHandle, const_cast<unsigned char*>(target), detour, &trampoline))
        {
            Log("detour on the %s refused (see the diagnostics log)", what);
            return false;
        }
        original = reinterpret_cast<Fn>(trampoline);
        return true;
    }

    double ReadCollisionBonus(const void* context, unsigned int target)
    {
        const auto* storage = gs::RegistryStorage(context, gs::TypeEffects);
        if (!storage || gs::Read<const void*>(storage, 0) != g_effectsStorageVtable) return 0.0;
        const gs::GameClock clock = gs::ReadClock(g_clock());
        if (!clock.has) return 0.0;
        const gs::StorageRef effects{storage, gs::EffectsSize, g_effectsComponentVtable};
        std::map<std::string, double> stacks;
        if (!gs::ReadStackers(effects, target, clock, stacks)) return 0.0;
        double bonus = 0.0;
        for (const auto& rule : *g_collisionRules)
        {
            const auto it = stacks.find(rule.stacker);
            if (it != stacks.end()) bonus += ms::CollisionBonus(rule, it->second);
        }
        return bonus;
    }

    double GuardedCollisionBonus(const void* context, unsigned int target)
    {
        __try { return ReadCollisionBonus(context, target); }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedExchange(&g_collisionReadFault, 1);
            return 0.0;
        }
    }

    bool InstallCollision()
    {
        // Pin this in-function bridge to the exact 0.10.7.1 image. The bytes
        // prove the register assignments and the Health getter setup we replay.
        constexpr char build[] = "a9829bf8424a3b2fb47bcfb6c2845a48f55017b06ea255b4ad4838ce75ee28d6";
        if (_stricmp(g_extender->gameExecutableSha256, build) != 0 || !g_layout.knockbackRoutine
            || Rva(g_layout.knockbackRoutine) != 0x34FB70) return false;
        static constexpr unsigned char code[] = {
            0xF3, 0x41, 0x0F, 0x59, 0xF9,       // mulss xmm7, xmm9
            0x49, 0x8B, 0x8E, 0, 1, 0, 0,     // mov rcx, [r14+100h]
            0x41, 0x8B, 0xD4,                  // mov edx, r12d
            0x48, 0x8B, 0x89, 0xE0, 0, 0, 0,  // mov rcx, [rcx+0E0h]
            0xE8, 0x69, 0x85, 0xCD, 0xFF,      // call Health getter
            0x48, 0x8B, 0xD8, 0xF3, 0x0F, 0x10, 0x48, 8, 0xF3, 0x0F, 0x5C, 0xCF
        };
        const auto* base = static_cast<const unsigned char*>(g_extender->gameBase);
        if (std::memcmp(base + 0x35017C, code, sizeof(code)) != 0) return false;
        void* storage = nullptr;
        void* component = nullptr;
        if (!g_extender->findRttiVtable(g_extender->pluginHandle,
                ".?AV?$ECStorage@UEffects@@@ASEngine@@", &storage) || !storage
            || !g_extender->findRttiVtable(g_extender->pluginHandle, ".?AUEffects@@", &component) || !component)
            return false;
        g_effectsStorageVtable = storage;
        g_effectsComponentVtable = component;
        g_clock = reinterpret_cast<const void* (*)()>(base + 0x20990);
        auto* site = const_cast<unsigned char*>(base + 0x350181);
        unsigned char patch[17] = {0xFF, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x90, 0x90, 0x90};
        const auto bridge = &KnockbackCollisionBridge;
        std::memcpy(patch + 6, &bridge, sizeof(bridge));
        g_collisionContinuation = site + sizeof(patch);
        return g_extender->patchMemory(g_extender->pluginHandle, site, patch, sizeof(patch)) != FALSE;
    }

    gs::StorageRef SummonStorageRef(const void* context, const SummonStorage& spec)
    {
        const auto* storage = gs::RegistryStorage(context, spec.index);
        if (!storage || gs::Read<const void*>(storage, 0) != spec.storageVtable) return {};
        return {storage, spec.stride, spec.componentVtable};
    }

    int ReadSummonPower(const void* context, unsigned int holder)
    {
        const auto skills = SummonStorageRef(context, g_summonStorage[0]);
        const auto* skill = gs::FindComponent(skills, holder);
        if (!skill) return 0;
        std::set<std::string> tags;
        if (!gs::ReadTags(SummonStorageRef(context, g_summonStorage[1]), holder, tags)) return 0;
        // Native collector searches Skills+0x38 for the earned passive id.
        // Skills+0x78 is the disabled-passive set on this build.
        std::unordered_map<std::string, int> rates;
        std::set<std::string> seen;
        for (const auto& rule : *g_summonPowerRules)
        {
            bool tagMatch = false;
            for (const auto& tag : rule.holderTags)
                if (tags.count(gs::TagName(tag.c_str())) != 0) { tagMatch = true; break; }
            if (!tagMatch || !gs::FindStringTreeNode(skill + 0x38, rule.passive)
                || gs::FindStringTreeNode(skill + gs::SkillsDisabledPassivesOffset, rule.passive)
                || !seen.insert(rule.passive).second) continue;
            for (const auto& [entity, rate] : rule.summons) rates[entity] += rate;
        }
        if (rates.empty()) return 0;
        const auto summons = SummonStorageRef(context, g_summonStorage[2]);
        const auto names = SummonStorageRef(context, g_summonStorage[3]);
        const auto health = SummonStorageRef(context, g_summonStorage[4]);
        const auto temporary = SummonStorageRef(context, g_summonStorage[5]);
        if (!summons.storage || !names.storage || !health.storage || !temporary.storage) return 0;
        const auto clock = gs::ReadClock(g_clock());
        if (!clock.has) return 0;
        const auto* begin = gs::Read<const std::int32_t*>(summons.storage, gs::StorageIdsBeginOffset);
        const auto* end = gs::Read<const std::int32_t*>(summons.storage, gs::StorageIdsEndOffset);
        if (!begin || end < begin || end - begin > 4096) return 0;
        std::unordered_map<std::string, unsigned int> counts;
        for (auto id = begin; id != end; ++id)
        {
            if (*id <= 0 || !gs::FindComponent(summons, static_cast<unsigned int>(*id))) continue;
            const auto* life = gs::FindComponent(health, static_cast<unsigned int>(*id));
            if (life && !(gs::Read<float>(life, gs::HealthCurrentOffset) > 0.0f)) continue;
            // CreateSummon adds duration to the same game clock and stores the
            // absolute expiry at Temporary+8. Some summons have no expiry.
            const auto* lifetime = gs::FindComponent(temporary, static_cast<unsigned int>(*id));
            if (lifetime && !(gs::Read<float>(lifetime, 8) >= clock.time)) continue;
            std::string name;
            if (gs::ReadDataId(names, *id, name) && rates.count(name) != 0) ++counts[name];
        }
        return ms::SummonPowerBonus(rates, counts);
    }

    int GuardedSummonPower(const void* context, unsigned int holder)
    {
        __try { return ReadSummonPower(context, holder); }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedExchange(&g_summonPowerFault, 1);
            return 0;
        }
    }

    int SummonPowerDetour(void* context, unsigned int holder)
    {
        const int base = g_magicPowerOriginal(context, holder);
        if (g_summonPowerFault || holder == 0) return base;
        try
        {
            const int bonus = GuardedSummonPower(context, holder);
            if (g_summonPowerFault && LogBudget()) Log("summon Magic Power read fault; feature disabled for this session");
            if (bonus > 0 && LogBudget())
                Log("entity %u: active summons add %d Magic Power%s", holder, bonus, g_active ? "" : " (Mode=log: not applied)");
            return !g_active ? base : base > INT_MAX - bonus ? INT_MAX : base + bonus;
        }
        catch (...) { return base; }
    }

    bool InstallSummonPower()
    {
        if (_stricmp(g_extender->gameExecutableSha256,
                "a9829bf8424a3b2fb47bcfb6c2845a48f55017b06ea255b4ad4838ce75ee28d6") != 0
            || Rva(g_layout.magicPower) != 0x716940) return false;
        for (auto& spec : g_summonStorage)
            if (!g_extender->findRttiVtable(g_extender->pluginHandle, spec.storageRtti, &spec.storageVtable)
                || !spec.storageVtable || !g_extender->findRttiVtable(g_extender->pluginHandle,
                    spec.componentRtti, &spec.componentVtable) || !spec.componentVtable) return false;
        g_clock = reinterpret_cast<const void* (*)()>(
            static_cast<const unsigned char*>(g_extender->gameBase) + 0x20990);
        return Detour(g_layout.magicPower, reinterpret_cast<void*>(&SummonPowerDetour), g_magicPowerOriginal,
            "Magic Power getter for summon scaling");
    }

    // Returns the status for the update guard.
    unsigned int Install(char* detail, std::size_t size)
    {
        const unsigned char* useAbility = FirstFunctionReferencing("UseAbility: Entity {} is casting {}. Applying effects.");
        g_layout = GuardedLocate(useAbility);
        if (!g_layout.verified)
        {
            Log("inactive: game build %.8s does not match the verified code (%s); nothing hooked",
                g_extender->gameExecutableSha256[0] == '\0' ? "unknown " : g_extender->gameExecutableSha256,
                g_layout.failure);
            _snprintf_s(detail, size, _TRUNCATE, "%s", g_startupReason.Last());
            return SOULASH_PLUGIN_STATUS_INACTIVE;
        }
        Log("game code located (RVAs): Strength 0x%llX, Endurance 0x%llX, Magic Power 0x%llX, bleed routine 0x%llX "
            "(Strength call returns to 0x%llX), knockback routine 0x%llX (Strength call returns to 0x%llX)%s%s",
            static_cast<unsigned long long>(Rva(g_layout.strength)),
            static_cast<unsigned long long>(Rva(g_layout.endurance)),
            static_cast<unsigned long long>(Rva(g_layout.magicPower)),
            static_cast<unsigned long long>(Rva(g_layout.bleedRoutine)),
            static_cast<unsigned long long>(Rva(g_layout.bleedStrengthReturn)),
            static_cast<unsigned long long>(Rva(g_layout.knockbackRoutine)),
            static_cast<unsigned long long>(Rva(g_layout.knockbackStrengthReturn)),
            g_layout.failure[0] == '\0' ? "" : "; note: ", g_layout.failure);
        const bool wantCollision = !g_collisionRules->empty();
        const bool wantSummonPower = !g_summonPowerRules->empty();
        const bool summonPower = wantSummonPower && InstallSummonPower();
        if (wantSummonPower)
            Log("summon Magic Power: %zu rule(s), %s", g_summonPowerRules->size(),
                summonPower ? (g_active ? "active" : "log only") : "hook unavailable on this build");
        const bool collision = wantCollision && InstallCollision();
        if (wantCollision)
            Log("collision stackers: %zu rule(s), %s", g_collisionRules->size(),
                collision ? (g_active ? "active" : "log only") : "hook unavailable on this build");
        if (g_index->Empty())
        {
            _snprintf_s(detail, size, _TRUNCATE, "collision stackers: %s",
                collision ? (g_active ? "active" : "log only") : (wantCollision ? "unavailable" : "none configured"));
            return (wantCollision && !collision) || (wantSummonPower && !summonPower)
                ? SOULASH_PLUGIN_STATUS_DEGRADED : SOULASH_PLUGIN_STATUS_ACTIVE;
        }
        g_magicPower = reinterpret_cast<StatFn>(const_cast<unsigned char*>(g_layout.magicPower));
        // The getter first: a routine hook without it would only mark scopes.
        if (!Detour(g_layout.strength, reinterpret_cast<void*>(&StrengthDetour), g_strengthOriginal, "Strength getter"))
        {
            _snprintf_s(detail, size, _TRUNCATE, "%s", g_startupReason.Last());
            return SOULASH_PLUGIN_STATUS_INACTIVE;
        }
        const bool bleed = g_index->Count(ms::BleedMagic) != 0 && g_layout.bleedRoutine != nullptr
            && Detour(g_layout.bleedRoutine, reinterpret_cast<void*>(&BleedDetour), g_bleedOriginal, "bleed routine");
        const bool knockback = g_index->Count(ms::KnockbackMagic) != 0 && g_layout.knockbackRoutine != nullptr
            && Detour(g_layout.knockbackRoutine, reinterpret_cast<void*>(&KnockbackDetour), g_knockbackOriginal,
                "knockback routine");
        const bool wantBleed = g_index->Count(ms::BleedMagic) != 0;
        const bool wantKnockback = g_index->Count(ms::KnockbackMagic) != 0;
        _snprintf_s(detail, size, _TRUNCATE, "mode=%s; bleed_magic: %zu abilit%s, %s; knockback_magic: %zu abilit%s, %s",
            g_active ? "active" : "log",
            g_index->Count(ms::BleedMagic), g_index->Count(ms::BleedMagic) == 1 ? "y" : "ies",
            bleed ? "hooked" : (wantBleed ? "NOT available" : "not needed"),
            g_index->Count(ms::KnockbackMagic), g_index->Count(ms::KnockbackMagic) == 1 ? "y" : "ies",
            knockback ? "hooked" : (wantKnockback ? "NOT available" : "not needed"));
        Log("active: game build %.8s, %s", g_extender->gameExecutableSha256[0] == '\0' ? "unknown " : g_extender->gameExecutableSha256,
            detail);
        if ((wantBleed && !bleed) || (wantKnockback && !knockback) || (wantCollision && !collision)
            || (wantSummonPower && !summonPower))
            return SOULASH_PLUGIN_STATUS_DEGRADED;
        return SOULASH_PLUGIN_STATUS_ACTIVE;
    }
}

extern "C" float ScaleKnockbackCollision(const void* context, unsigned int target, float damage) noexcept
{
    if (!(damage > 0) || target == 0 || g_collisionReadFault) return damage;
    try
    {
        const double bonus = GuardedCollisionBonus(context, target);
        if (g_collisionReadFault && LogBudget()) Log("collision stack read fault; feature disabled for this session");
        const float scaled = ms::ScaleCollisionDamage(damage, bonus);
        if (scaled != damage && LogBudget())
            Log("collision damage for target %u: %.2f -> %.2f%s", target, damage, scaled,
                g_active ? "" : " (Mode=log: not applied)");
        return g_active ? scaled : damage;
    }
    catch (...) { return damage; }
}

extern "C" __declspec(dllexport) BOOL WINAPI SoulashExtenderPluginLoad(const SoulashExtenderInterface* extender)
{
    if (extender == nullptr
        || extender->structureSize < SOULASH_EXTENDER_INTERFACE_V3_BASE_SIZE
        || extender->interfaceVersion != SOULASH_EXTENDER_INTERFACE_VERSION
        || extender->gameExecutableSha256 == nullptr
        || extender->gameBase == nullptr || extender->gameDirectory == nullptr || extender->pluginDirectory == nullptr)
    {
        return FALSE;
    }
    g_extender = extender;
    g_startupReason.Begin();
    ReadConfiguration();
    if (!g_enabled)
    {
        Log("disabled: [MagicScaling] Enabled=0 in %SMagicScaling.ini; nothing hooked", extender->pluginDirectory);
        g_startupReason.End();
        soulash_plugins::ReportStatus(extender, SOULASH_PLUGIN_STATUS_DISABLED, "Enabled=0 in MagicScaling.ini");
        return TRUE;
    }
    LoadAbilities();
    char detail[400] = "";
    const unsigned int status = Install(detail, sizeof(detail));
    g_startupReason.End();
    soulash_plugins::ReportStatus(extender, status, detail);
    return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}

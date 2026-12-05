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
#include "../common/magic_scaling_layout.hpp"
#include "../common/magic_scaling_rules.hpp"
#include "../common/plugin_status.hpp"

#include <windows.h>
#include <intrin.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#pragma intrinsic(_ReturnAddress)

namespace
{
    namespace ms = soulash_plugins::magic_scaling;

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
        if (g_index->Empty())
        {
            Log("idle: no ability has bleed_magic or knockback_magic; nothing hooked");
            _snprintf_s(detail, size, _TRUNCATE, "no ability opts in; nothing hooked");
            return SOULASH_PLUGIN_STATUS_ACTIVE;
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
        if ((wantBleed && !bleed) || (wantKnockback && !knockback)) return SOULASH_PLUGIN_STATUS_DEGRADED;
        return SOULASH_PLUGIN_STATUS_ACTIVE;
    }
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

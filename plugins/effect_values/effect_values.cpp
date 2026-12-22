// EffectValues: an ability's own secondary_value / third_value per effect
// (docs/effect-values.md). The game reads those two values only from socketed
// amplifiers (and stackers); with this plugin an ability can carry them itself,
// e.g. consume_tick_damage "heal" 0.25, resistance "frost", effect_per_stack
// "stun" 0.04.
//
// Rules: <mods>\<mod>\extender\ability_values.json (plugins/common/effect_values_rules.hpp).
//
// Hooks (located per build by plugins/common/effect_values_layout.hpp): the two
// getters every effect routine and the tooltip use. The game's own answer
// (from the socketed amplifiers) wins; only when it is 0 ("none") does the
// detour answer with the ability's own value. Nothing is written anywhere.
// Mode=log (default) installs the hooks and logs, once per (ability, effect),
// the value that would be used; Mode=active uses it.
#include "plugin_api.h"
#include "../common/ability_bar_layout.hpp"
#include "../common/effect_values_layout.hpp"
#include "../common/effect_values_rules.hpp"
#include "../common/linked_gameplay.hpp"

#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace
{
    namespace ev = soulash_plugins::effect_values;

    constexpr std::size_t MaximumRuleFile = 512 * 1024;

    using GetterFn = std::uint64_t (*)(int effect, void* ability);

    const SoulashExtenderInterface* g_extender = nullptr;
    soulash_plugins::StartupReason g_startupReason;

    bool g_enabled = true;
    soulash_plugins::LinkedGameplay g_group;
    bool g_linked = false;
    bool g_dataValid = true;
    bool g_active = false;
    unsigned int g_maxLogLines = 200;

    ev::Index* g_index = nullptr;   // heap: never destroyed at process exit
    soulash_plugins::EffectValuesLayout g_layout;
    GetterFn g_secondaryOriginal = nullptr;
    GetterFn g_thirdOriginal = nullptr;
    volatile bool g_disabled = false;
    volatile LONG g_logLines = 0;

    SRWLOCK g_onceLock = SRWLOCK_INIT;
    std::set<std::string>* g_once = nullptr;

    void Log(const char* format, ...)
    {
        char line[600];
        va_list args;
        va_start(args, format);
        _vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args);
        va_end(args);
        g_startupReason.Capture(line);
        char prefixed[640];
        _snprintf_s(prefixed, sizeof(prefixed), _TRUNCATE, "EffectValues: %s", line);
        g_extender->log(prefixed);
    }

    bool LogBudget()
    {
        const LONG used = InterlockedIncrement(&g_logLines);
        if (static_cast<unsigned long>(used) == g_maxLogLines + 1)
        {
            Log("log cap (%u lines) reached; values continue silently", g_maxLogLines);
        }
        return static_cast<unsigned long>(used) <= g_maxLogLines;
    }

    bool FirstTime(const std::string& key)
    {
        AcquireSRWLockExclusive(&g_onceLock);
        const bool inserted = g_once->insert(key).second;
        ReleaseSRWLockExclusive(&g_onceLock);
        return inserted;
    }

    std::uintptr_t Rva(const void* address)
    {
        return address == nullptr ? 0
            : static_cast<std::uintptr_t>(static_cast<const unsigned char*>(address)
                - static_cast<const unsigned char*>(g_extender->gameBase));
    }

    void ReadConfiguration()
    {
        const std::wstring ini = std::wstring(g_extender->pluginDirectory) + L"EffectValues.ini";
        const wchar_t* iniPath = ini.c_str();
        g_enabled = GetPrivateProfileIntW(L"EffectValues", L"Enabled", 1, iniPath) != 0;
        wchar_t mode[32]{};
        GetPrivateProfileStringW(L"EffectValues", L"Mode", L"log", mode, 32, iniPath);
        g_active = _wcsicmp(mode, L"active") == 0;
        g_linked = _wcsicmp(mode, L"linked") == 0;
        const int lines = GetPrivateProfileIntW(L"EffectValues", L"MaxLogLines", 200, iniPath);
        g_maxLogLines = lines < 0 ? 0u : static_cast<unsigned int>(lines);
    }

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

    std::wstring ModsRoot(const char*& source)
    {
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

    void LoadRules()
    {
        g_index = new ev::Index();
        const char* source = "";
        const std::wstring root = ModsRoot(source);
        WIN32_FIND_DATAW entry{};
        HANDLE find = FindFirstFileW((root + L"*").c_str(), &entry);
        if (find == INVALID_HANDLE_VALUE)
        {
            Log("no mods folder at %S (%s); no values", root.c_str(), source);
            return;
        }
        unsigned int files = 0;
        do
        {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || entry.cFileName[0] == L'.') continue;
            const std::wstring path = root + entry.cFileName + L"\\extender\\ability_values.json";
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            const std::string mod = Narrow(entry.cFileName);
            ++files;
            std::string text;
            std::string error;
            ev::FileResult result;
            if (!ReadFileText(path, MaximumRuleFile, text))
            {
                g_dataValid = false;
                Log("%s: extender\\ability_values.json could not be read (missing access or over 512 KB)", mod.c_str());
                continue;
            }
            if (!ev::ParseFile(text, *g_index, result, error))
            {
                g_dataValid = false;
                Log("%s: extender\\ability_values.json rejected: %s", mod.c_str(), error.c_str());
                continue;
            }
            Log("%s: %u value(s) for %u abilit%s%s", mod.c_str(), result.values, result.abilities,
                result.abilities == 1 ? "y" : "ies", result.skipped == 0 ? "" : " (some skipped, see below)");
            for (const std::string& note : result.notes)
            {
                g_dataValid = false;
                if (!LogBudget()) break;
                Log("%s: skipped %s", mod.c_str(), note.c_str());
            }
        } while (FindNextFileW(find, &entry) != FALSE);
        FindClose(find);
        Log("mods folder %S (%s): %u rule file(s), %zu abilit%s, %zu secondary and %zu third value(s)", root.c_str(),
            source, files, g_index->Abilities(), g_index->Abilities() == 1 ? "y" : "ies", g_index->CountSecondary(),
            g_index->CountThird());
    }

    // ---- hooks ----------------------------------------------------------------
    bool GuardedAbilityId(void* abilityRef, char* out, std::size_t size)
    {
        __try
        {
            if (abilityRef == nullptr) return false;
            const void* ability = *static_cast<void* const*>(abilityRef);
            return ability != nullptr && soulash_plugins::ReadMsvcString(ability, out, size);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    std::uint64_t Answer(GetterFn original, bool third, int effect, void* ability)
    {
        const std::uint64_t game = original(effect, ability);
        if (g_disabled || static_cast<std::uint32_t>(game) != 0) return game;
        char id[160];
        if (!GuardedAbilityId(ability, id, sizeof(id))) return game;
        std::uint32_t own = 0;
        const bool has = third ? g_index->Third(id, effect, own) : g_index->Secondary(id, effect, own);
        if (!has) return game;
        if (FirstTime(std::string(third ? "3|" : "2|") + id + "|" + std::to_string(effect)) && LogBudget())
        {
            float asFloat;
            std::memcpy(&asFloat, &own, sizeof(asFloat));
            Log("'%s' effect 0x%X: %s value 0x%08X (int %d / float %g)%s; logged once per ability and effect", id,
                static_cast<unsigned int>(effect), third ? "third" : "secondary", own, static_cast<int>(own),
                static_cast<double>(asFloat), g_active ? "" : " (Mode=log: not used)");
        }
        if (!g_active) return game;
        return (game & 0xFFFFFFFF00000000ull) | own;
    }

    std::uint64_t SecondaryDetour(int effect, void* ability)
    {
        return Answer(g_secondaryOriginal, false, effect, ability);
    }

    std::uint64_t ThirdDetour(int effect, void* ability)
    {
        return Answer(g_thirdOriginal, true, effect, ability);
    }

    // ---- install --------------------------------------------------------------
    soulash_plugins::EffectValuesLayout GuardedLocate()
    {
        soulash_plugins::EffectValuesLayout layout;
        __try
        {
            const auto* image = static_cast<const unsigned char*>(g_extender->gameBase);
            layout = soulash_plugins::LocateEffectValuesLayout(image, soulash_plugins::MappedImageSize(image));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            layout = soulash_plugins::EffectValuesLayout{};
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

    unsigned int Install(char* detail, std::size_t size)
    {
        g_layout = GuardedLocate();
        if (!g_layout.verified)
        {
            Log("inactive: game build %.8s does not match the verified code (%s); nothing hooked",
                g_extender->gameExecutableSha256[0] == '\0' ? "unknown " : g_extender->gameExecutableSha256,
                g_layout.failure);
            _snprintf_s(detail, size, _TRUNCATE, "%s", g_startupReason.Last());
            return SOULASH_PLUGIN_STATUS_INACTIVE;
        }
        Log("game code located (RVAs): secondary value getter 0x%llX, third value getter 0x%llX",
            static_cast<unsigned long long>(Rva(g_layout.secondary)), static_cast<unsigned long long>(Rva(g_layout.third)));
        if (g_index->Empty())
        {
            Log("idle: no mod has extender\\ability_values.json values; nothing hooked");
            _snprintf_s(detail, size, _TRUNCATE, "no values; nothing hooked");
            return SOULASH_PLUGIN_STATUS_ACTIVE;
        }
        const bool wantSecondary = g_index->CountSecondary() != 0;
        const bool wantThird = g_index->CountThird() != 0;
        const bool secondary = wantSecondary
            && Detour(g_layout.secondary, reinterpret_cast<void*>(&SecondaryDetour), g_secondaryOriginal, "secondary value getter");
        const bool third = wantThird
            && Detour(g_layout.third, reinterpret_cast<void*>(&ThirdDetour), g_thirdOriginal, "third value getter");
        _snprintf_s(detail, size, _TRUNCATE, "mode=%s; %zu abilit%s; secondary %s, third %s", g_active ? "active" : "log",
            g_index->Abilities(), g_index->Abilities() == 1 ? "y" : "ies",
            secondary ? "hooked" : (wantSecondary ? "NOT available" : "not needed"),
            third ? "hooked" : (wantThird ? "NOT available" : "not needed"));
        Log("active: game build %.8s, %s", g_extender->gameExecutableSha256[0] == '\0' ? "unknown " : g_extender->gameExecutableSha256,
            detail);
        if ((wantSecondary && !secondary) || (wantThird && !third))
        {
            return secondary || third ? SOULASH_PLUGIN_STATUS_DEGRADED : SOULASH_PLUGIN_STATUS_INACTIVE;
        }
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
    g_once = new std::set<std::string>();
    g_startupReason.Begin();
    ReadConfiguration();
    if (!g_enabled)
    {
        Log("disabled: [EffectValues] Enabled=0 in %SEffectValues.ini; nothing hooked", extender->pluginDirectory);
        g_startupReason.End();
        soulash_plugins::ReportStatus(extender, SOULASH_PLUGIN_STATUS_DISABLED, "Enabled=0 in EffectValues.ini");
        return TRUE;
    }
    LoadRules();
    char detail[400] = "";
    const unsigned int status = Install(detail, sizeof(detail));
    g_startupReason.End();
    soulash_plugins::ReportStatus(extender, status, detail);
    if (g_linked)
        g_group.Join(extender, g_active, status == SOULASH_PLUGIN_STATUS_ACTIVE && g_dataValid, detail);
    return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID)
{
    return TRUE;
}

// ExtraEffects: effect keys the game does not know, made to work
// (docs/extra-effects.md).
//
//   Aliases, applied while the game parses abilities, amplifiers and stackers
//   (detours on the game's effect value parser and secondary value parser):
//     critical_hit -> critical_hit_chance; slow x -> movement_speed x (positive = slower);
//     target_resistance {value: type, secondary_value: x} -> resistance_percent x vs type.
//   Chance effects, rolled on every real cast (detour on the effect dispatcher,
//   only when called from UseAbility::update and never for a queued cast):
//     repeat_chance -> the ability is cast once more; apply_chance
//     "cast_ability_on_hit:<id>" -> <id> is cast (aimed by its own target field).
//   Casting uses the engine's own primitive (an Ability copy pushed onto the
//   caster's queued-ability list), as the Triggers plugin does.
//   Several stackers and triggers per ability: "stackers" (each on the caster or
//   the caster's target), "stacker_target": "self" (the ability's own stacker on
//   the caster: the engine's own application of it is skipped through a detour
//   on its apply-stacks primitive) and "triggers" / "trigger_ability". Stacks use
//   the engine's apply-stacks primitive, after every successful cast.
//
// Mode=log (default): hooks installed; aliases are logged but not applied and
// rolls are logged but nothing is cast. Mode=active applies both.
#include "plugin_api.h"
#include "../common/ability_bar_layout.hpp"
#include "../common/ability_queue.hpp"
#include "../common/extra_effects_layout.hpp"
#include "../common/extra_effects_rules.hpp"
#include "../common/game_state.hpp"
#include "../common/linked_gameplay.hpp"
#include "../common/trigger_layout.hpp"

#include <windows.h>
#include <intrin.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#pragma intrinsic(_ReturnAddress)

namespace
{
    namespace xe = soulash_plugins::extra_effects;
    namespace gs = soulash_plugins::game_state;

    constexpr std::size_t MaximumFile = 2 * 1024 * 1024;
    constexpr std::size_t MaximumAbilityFiles = 20000;
    constexpr int MaximumDepth = 6;
    constexpr std::size_t AbilitySize = 0x198;
    constexpr std::uintptr_t AbilityAmplifiersBegin = 0x140;   // std::vector<std::string> socketed amplifier ids
    constexpr std::uintptr_t AbilityAmplifiersEnd = 0x148;
    constexpr unsigned int MaximumAmplifiers = 16;
    // nlohmann::json: +0 type byte (3 string, 5/6/7 numbers), +8 value.
    constexpr std::uintptr_t JsonNodeOffset = 0x40;            // json inside its std::map node
    constexpr std::uint8_t JsonString = 3;

    using ParseFn = void* (*)(void* out, const void* key, const void* json);
    using DispatchFn = std::uint64_t (*)(void* context, unsigned int caster, void* ability, unsigned int fourth,
        std::uint64_t a5, std::uint64_t a6, std::uint64_t a7, std::uint64_t a8);
    using RegistryFn = void* (*)();
    using MapAtFn = void* (*)(void* registry, void* out, const std::string* key);
    using NewFn = void* (*)(std::size_t);
    using DeleteFn = void (*)(void*, std::size_t);
    using GrowMapFn = void (*)(void* deque);
    using DestructorFn = void (*)(void* ability);
    using ApplyStacksFn = void (*)(void* context, const std::string* stacker, unsigned int caster, unsigned int target,
        float extraDuration, int count);
    using CreateSummonFn = int (*)(void* context, const void* templateId, unsigned int summoner, float fourth, float fifth,
        const void* position);
    using MagicPowerFn = int (*)(void* context, unsigned int entity);

    // The cast in flight when it has summon_magic_stacker (set by the dispatcher detour).
    struct SummonCast
    {
        unsigned int caster = 0;
        const char* ability = "";
        const std::string* stacker = nullptr;
        double ratio = 1.0;
    };

    const SoulashExtenderInterface* g_extender = nullptr;
    soulash_plugins::StartupReason g_startupReason;

    bool g_enabled = true;
    soulash_plugins::LinkedGameplay g_group;
    bool g_linked = false;
    bool g_dataValid = true;
    bool g_active = false;
    const void* g_cleanseStorageVtable = nullptr;
    const void* g_cleanseComponentVtable = nullptr;
    const void* g_transformedStorageVtable = nullptr;
    const void* g_transformedComponentVtable = nullptr;
    bool g_cleanseFault = false;
    bool g_transformedFault = false;
    bool g_aliases = true;
    unsigned int g_maxLogLines = 200;

    xe::Index* g_index = nullptr;
    xe::ChainBudget* g_chains = nullptr;
    soulash_plugins::ExtraEffectsLayout g_layout;
    ParseFn g_parseValueOriginal = nullptr;
    ParseFn g_parseSecondaryOriginal = nullptr;
    DispatchFn g_dispatchOriginal = nullptr;
    RegistryFn g_abilityRegistry = nullptr;
    MapAtFn g_abilityMapAt = nullptr;
    NewFn g_gameNew = nullptr;
    DeleteFn g_gameDelete = nullptr;
    GrowMapFn g_growMap = nullptr;
    DestructorFn g_abilityDestructor = nullptr;
    ApplyStacksFn g_applyStacksOriginal = nullptr;   // trampoline when hooked, else the primitive itself
    bool g_castable = false;                          // the cast primitive was located
    bool g_stackable = false;                         // the apply-stacks primitive was located
    volatile bool g_stacksDisabled = false;
    // Set by the dispatcher detour for the cast in flight: own stacker ids the
    // engine must not apply (stacker_target "self").
    thread_local const std::vector<std::string>* t_suppress = nullptr;
    thread_local const SummonCast* t_summon = nullptr;
    struct TimedCleanseCast
    {
        void* context;
        unsigned int caster;
        const xe::Chances& chances;
    };
    thread_local const TimedCleanseCast* t_timedCleanse = nullptr;
    CreateSummonFn g_createSummonOriginal = nullptr;
    MagicPowerFn g_magicPower = nullptr;
    volatile bool g_summonsDisabled = false;
    bool g_stackCastsHooked = false;
    gs::StorageRef g_abilityUser;
    const void* g_abilityUserStorageVtable = nullptr;
    const void* g_abilityUserComponentVtable = nullptr;
    volatile LONG g_abilityUserState = 0;   // 0 unresolved, 1 resolving, 2 ok, 3 unavailable
    volatile bool g_aliasDisabled = false;
    volatile bool g_castDisabled = false;
    volatile LONG g_logLines = 0;
    volatile LONG g_aliased = 0;
    std::uint64_t g_random = 0;
    unsigned int g_files = 0;

    SRWLOCK g_onceLock = SRWLOCK_INIT;
    std::set<std::string>* g_once = nullptr;

    const std::string* g_criticalName = nullptr;
    const std::string* g_movementName = nullptr;
    const std::string* g_resistanceName = nullptr;

    void Log(const char* format, ...)
    {
        char line[700];
        va_list args;
        va_start(args, format);
        _vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args);
        va_end(args);
        g_startupReason.Capture(line);
        char prefixed[740];
        _snprintf_s(prefixed, sizeof(prefixed), _TRUNCATE, "ExtraEffects: %s", line);
        g_extender->log(prefixed);
    }

    bool LogBudget()
    {
        const LONG used = InterlockedIncrement(&g_logLines);
        if (static_cast<unsigned long>(used) == g_maxLogLines + 1)
        {
            Log("log cap (%u lines) reached; continuing silently", g_maxLogLines);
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
        const std::wstring ini = std::wstring(g_extender->pluginDirectory) + L"ExtraEffects.ini";
        const wchar_t* iniPath = ini.c_str();
        g_enabled = GetPrivateProfileIntW(L"ExtraEffects", L"Enabled", 1, iniPath) != 0;
        g_aliases = GetPrivateProfileIntW(L"ExtraEffects", L"Aliases", 1, iniPath) != 0;
        wchar_t mode[32]{};
        GetPrivateProfileStringW(L"ExtraEffects", L"Mode", L"log", mode, 32, iniPath);
        g_active = _wcsicmp(mode, L"active") == 0;
        g_linked = _wcsicmp(mode, L"linked") == 0;
        const int lines = GetPrivateProfileIntW(L"ExtraEffects", L"MaxLogLines", 200, iniPath);
        g_maxLogLines = lines < 0 ? 0u : static_cast<unsigned int>(lines);
    }

    // ---- data -------------------------------------------------------------------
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

    bool VariantsActive()
    {
        const std::wstring ini = std::wstring(g_extender->pluginDirectory) + L"Variants.ini";
        const std::wstring dll = std::wstring(g_extender->pluginDirectory) + L"Variants.dll";
        if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
        if (GetPrivateProfileIntW(L"Variants", L"Enabled", 1, ini.c_str()) == 0) return false;
        wchar_t mode[32]{};
        GetPrivateProfileStringW(L"Variants", L"Mode", L"log", mode, 32, ini.c_str());
        return _wcsicmp(mode, L"active") == 0 || (g_linked && _wcsicmp(mode, L"linked") == 0);
    }

    void LogChances(const std::string& mod, const char* kind, const std::string& id, const xe::Chances& chances)
    {
        if (chances.Empty() || !LogBudget()) return;
        std::string text;
        if (chances.repeat > 0.0)
        {
            char part[64];
            _snprintf_s(part, _TRUNCATE, "repeat %.0f%%", chances.repeat * 100.0);
            text += part;
        }
        for (const xe::Apply& apply : chances.applies)
        {
            char part[200];
            _snprintf_s(part, _TRUNCATE, "%s%.0f%% cast %s", text.empty() ? "" : ", ", apply.chance * 100.0,
                apply.ability.c_str());
            text += part;
        }
        for (const xe::Stack& stack : chances.stacks)
        {
            char part[220];
            _snprintf_s(part, _TRUNCATE, "%s%.0f%% %d x %s on %s", text.empty() ? "" : ", ", stack.chance * 100.0,
                stack.count, stack.stacker.c_str(), xe::StackTargetName(stack.target));
            text += part;
        }
        for (const std::string& own : chances.suppress)
        {
            text += (text.empty() ? "" : ", ") + std::string("own ") + own + " not on the targets";
        }
        Log("%s: %s %s: %s", mod.c_str(), kind, id.c_str(), text.c_str());
    }

    void LoadAbilityFolder(const std::wstring& folder, const std::string& mod, int depth)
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
                LoadAbilityFolder(path + L"\\", mod, depth + 1);
                continue;
            }
            const std::size_t length = wcslen(entry.cFileName);
            if (length < 5 || _wcsicmp(entry.cFileName + length - 5, L".json") != 0) continue;
            if (g_files >= MaximumAbilityFiles) break;
            ++g_files;
            std::string text;
            std::string error;
            xe::Parsed parsed;
            if (!ReadFileText(path, MaximumFile, text) || !xe::MentionsExtraKeys(text)) continue;
            if (!xe::ParseAbility(text, parsed, error)) continue;
            for (const std::string& note : parsed.notes)
            {
                if (LogBudget()) Log("%s: skipped %s", mod.c_str(), note.c_str());
            }
            LogChances(mod, "ability", parsed.id, parsed.chances);
            g_index->SetAbility(parsed.id, parsed.chances);
        } while (FindNextFileW(find, &entry) != FALSE);
        FindClose(find);
    }

    void LoadAmplifierFile(const std::wstring& path, const std::string& mod)
    {
        std::string text;
        std::string error;
        std::vector<xe::Parsed> parsed;
        if (!ReadFileText(path, MaximumFile, text)) return;
        if (!xe::ParseAmplifiers(text, parsed, error))
        {
            if (LogBudget()) Log("%s: %S not read: %s", mod.c_str(), path.c_str(), error.c_str());
            return;
        }
        for (const xe::Parsed& amplifier : parsed)
        {
            for (const std::string& note : amplifier.notes)
            {
                if (LogBudget()) Log("%s: skipped %s", mod.c_str(), note.c_str());
            }
            LogChances(mod, "amplifier", amplifier.id, amplifier.chances);
            g_index->SetAmplifier(amplifier.id, amplifier.chances);
        }
    }

    void LoadStackerFile(const std::wstring& path, const std::string& mod)
    {
        std::string text;
        std::string error;
        std::vector<xe::StackCasts> rules;
        std::vector<std::string> notes;
        if (!ReadFileText(path, MaximumFile, text)) return;
        if (!xe::ParseStackCasts(text, rules, notes, error))
        {
            if (LogBudget()) Log("%s: %S not read: %s", mod.c_str(), path.c_str(), error.c_str());
            return;
        }
        for (const std::string& note : notes)
        {
            if (LogBudget()) Log("%s: skipped %s", mod.c_str(), note.c_str());
        }
        for (const xe::StackCasts& rule : rules)
        {
            if (LogBudget())
                Log("%s: stacker %s: casts %s once per %d stacks, up to %d times", mod.c_str(), rule.stacker.c_str(),
                    rule.ability.c_str(), rule.perStacks, rule.maxCasts);
            g_index->SetStackCasts(rule);
        }
    }

    void LoadData()
    {
        g_index = new xe::Index();
        const bool variants = VariantsActive();
        const char* source = "";
        const std::wstring root = ModsRoot(source);
        WIN32_FIND_DATAW entry{};
        HANDLE find = FindFirstFileW((root + L"*").c_str(), &entry);
        if (find == INVALID_HANDLE_VALUE)
        {
            Log("no mods folder at %S (%s); no chance effects", root.c_str(), source);
            return;
        }
        do
        {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || entry.cFileName[0] == L'.') continue;
            const std::wstring mod = root + entry.cFileName + L"\\";
            const std::string name = Narrow(entry.cFileName);
            LoadAbilityFolder(mod + L"abilities\\", name, 0);
            const std::wstring variantAmplifiers = mod + L"extender\\variants\\ability_amplifiers.json";
            if (variants && GetFileAttributesW(variantAmplifiers.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                LoadAmplifierFile(variantAmplifiers, name);   // whole-file variant replaces the base file
            }
            else
            {
                LoadAmplifierFile(mod + L"ability_amplifiers.json", name);
            }
            if (variants) LoadAbilityFolder(mod + L"extender\\variants\\abilities\\", name, 0);
            const std::wstring variantStackers = mod + L"extender\\variants\\ability_stackers.json";
            if (variants && GetFileAttributesW(variantStackers.c_str()) != INVALID_FILE_ATTRIBUTES)
                LoadStackerFile(variantStackers, name);   // whole-file variant replaces the base file
            else
                LoadStackerFile(mod + L"ability_stackers.json", name);
        } while (FindNextFileW(find, &entry) != FALSE);
        FindClose(find);
        Log("mods folder %S (%s, extender variants %s): %u ability file(s) read; %zu abilit%s and %zu amplifier(s) "
            "with repeat_chance / apply_chance / stackers / triggers / summon_magic_stacker; %zu stacker(s) with "
            "casts_per_stacks", root.c_str(), source, variants ? "read" : "not read", g_files,
            g_index->Abilities(), g_index->Abilities() == 1 ? "y" : "ies", g_index->Amplifiers(), g_index->StackCastRules());
    }

    // ---- aliases ------------------------------------------------------------------
    // Plain bodies for __try (no C++ objects with destructors).
    bool GuardedKey(const void* key, char* out, std::size_t size)
    {
        __try
        {
            return key != nullptr && soulash_plugins::ReadMsvcString(key, out, size);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // The json member `name` next to `json` in the same JSON object, when `json`
    // is the value of member `ownKey` of a std::map<std::string, json>; else null.
    const void* GuardedSibling(const void* json, const char* ownKey, const char* name)
    {
        __try
        {
            if (json == nullptr) return nullptr;
            const auto* node = static_cast<const unsigned char*>(json) - JsonNodeOffset;
            char key[64];
            if (!soulash_plugins::ReadMsvcString(node + gs::MapNodeKey, key, sizeof(key)) || std::strcmp(key, ownKey) != 0)
            {
                return nullptr;
            }
            // climb to the root (its parent is the map's head, the only node flagged nil)
            const unsigned char* root = node;
            for (int depth = 0; depth < 64; ++depth)
            {
                const auto* parent = gs::Read<const unsigned char*>(root, gs::MapNodeParent);
                if (parent == nullptr) return nullptr;
                if (gs::Read<std::uint8_t>(parent, gs::MapNodeIsNil) != 0) break;
                root = parent;
            }
            const std::size_t nameSize = std::strlen(name);
            const unsigned char* at = root;
            for (int depth = 0; depth < 64; ++depth)
            {
                if (at == nullptr || gs::Read<std::uint8_t>(at, gs::MapNodeIsNil) != 0) return nullptr;
                char candidate[64];
                if (!soulash_plugins::ReadMsvcString(at + gs::MapNodeKey, candidate, sizeof(candidate))) return nullptr;
                const std::size_t candidateSize = std::strlen(candidate);
                int order = std::memcmp(name, candidate, nameSize < candidateSize ? nameSize : candidateSize);
                if (order == 0) order = nameSize < candidateSize ? -1 : (nameSize > candidateSize ? 1 : 0);
                if (order == 0) return at + JsonNodeOffset;
                at = gs::Read<const unsigned char*>(at, order < 0 ? gs::MapNodeLeft : gs::MapNodeRight);
            }
            return nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    std::uint8_t GuardedJsonType(const void* json)
    {
        __try
        {
            return json == nullptr ? 0xFF : *static_cast<const std::uint8_t*>(json);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0xFF;
        }
    }

    void NoteAlias(const char* key, const char* what)
    {
        InterlockedIncrement(&g_aliased);
        if (FirstTime(std::string("alias|") + key + "|" + what) && LogBudget())
        {
            Log("'%s' %s%s (logged once per key)", key, what, g_active ? "" : " (Mode=log: not applied)");
        }
    }

    void* ParseValueDetour(void* out, const void* key, const void* json)
    {
        char name[48];
        if (g_aliasDisabled || !GuardedKey(key, name, sizeof(name))) return g_parseValueOriginal(out, key, json);
        const xe::Alias alias = xe::AliasFor(name);
        switch (alias.kind)
        {
        case xe::AliasKind::Rename:
        {
            const std::string* target = std::strcmp(alias.target, "movement_speed") == 0 ? g_movementName : g_criticalName;
            NoteAlias(name, target == g_movementName ? "read as movement_speed (positive = slower)"
                                                     : "read as critical_hit_chance");
            return g_parseValueOriginal(out, g_active ? target : key, json);
        }
        case xe::AliasKind::SwapWithSecondary:
        {
            const void* amount = GuardedSibling(json, "value", "secondary_value");
            if (amount == nullptr || GuardedJsonType(json) != JsonString)
            {
                if (FirstTime(std::string("alias-bad|") + name) && LogBudget())
                {
                    Log("'%s' needs \"value\": <damage type> and \"secondary_value\": <amount> in an amplifier or "
                        "stacker row; left as an unknown key", name);
                }
                return g_parseValueOriginal(out, key, json);
            }
            NoteAlias(name, "read as resistance_percent (value and secondary_value swapped)");
            return g_parseValueOriginal(out, g_active ? g_resistanceName : key, g_active ? amount : json);
        }
        default:
            return g_parseValueOriginal(out, key, json);
        }
    }

    void* ParseSecondaryDetour(void* out, const void* key, const void* json)
    {
        char name[48];
        if (g_aliasDisabled || !g_active || !GuardedKey(key, name, sizeof(name)))
        {
            return g_parseSecondaryOriginal(out, key, json);
        }
        if (xe::AliasFor(name).kind != xe::AliasKind::SwapWithSecondary) return g_parseSecondaryOriginal(out, key, json);
        const void* type = GuardedSibling(json, "secondary_value", "value");
        if (type == nullptr || GuardedJsonType(type) != JsonString) return g_parseSecondaryOriginal(out, key, json);
        return g_parseSecondaryOriginal(out, g_resistanceName, type);
    }

    // ---- chance effects -----------------------------------------------------------
    void ResolveAbilityUser(const void* context)
    {
        if (InterlockedCompareExchange(&g_abilityUserState, 1, 0) != 0) return;
        const unsigned char* storage = gs::RegistryStorage(context, gs::TypeAbilityUser);
        const bool ok = storage != nullptr && g_abilityUserStorageVtable != nullptr
            && g_abilityUserComponentVtable != nullptr && gs::Read<const void*>(storage, 0) == g_abilityUserStorageVtable;
        if (ok)
        {
            g_abilityUser.storage = storage;
            g_abilityUser.stride = gs::AbilityUserSize;
            g_abilityUser.componentVtable = g_abilityUserComponentVtable;
        }
        Log("AbilityUser storage: %s", ok ? "ok" : "not usable; chance effects off");
        InterlockedExchange(&g_abilityUserState, ok ? 2 : 3);
    }

    struct CastInfo
    {
        bool usable = false;
        bool queued = false;    // a queued / triggered cast (AbilityUser no-triggers flag)
        unsigned int target = 0;   // the caster's current target (0 = none)
        char ability[160] = "";
        char amplifiers[MaximumAmplifiers][96] = {};
        unsigned int amplifierCount = 0;
    };

    bool GuardedCastInfo(void* context, unsigned int caster, void* abilityRef, CastInfo& info)
    {
        __try
        {
            if (g_abilityUserState == 0) ResolveAbilityUser(context);
            if (g_abilityUserState != 2) return true;
            const unsigned char* user = gs::FindComponent(g_abilityUser, caster);
            if (user == nullptr || abilityRef == nullptr) return true;
            info.queued = gs::Read<std::uint8_t>(user, gs::AbilityUserNoTriggersOffset) != 0;
            const auto target = gs::Read<std::int32_t>(user, gs::AbilityUserTargetOffset);
            info.target = target > 0 ? static_cast<unsigned int>(target) : 0;
            const auto* ability = *static_cast<const unsigned char* const*>(abilityRef);
            if (ability == nullptr || !soulash_plugins::ReadMsvcString(ability, info.ability, sizeof(info.ability)))
            {
                return true;
            }
            const auto* begin = gs::Read<const unsigned char*>(ability, AbilityAmplifiersBegin);
            const auto* end = gs::Read<const unsigned char*>(ability, AbilityAmplifiersEnd);
            if (begin != nullptr && end > begin && static_cast<std::size_t>(end - begin) <= MaximumAmplifiers * gs::MsvcStringSize)
            {
                for (const unsigned char* at = begin; at < end && info.amplifierCount < MaximumAmplifiers;
                     at += gs::MsvcStringSize)
                {
                    if (soulash_plugins::ReadMsvcString(at, info.amplifiers[info.amplifierCount], 96)) ++info.amplifierCount;
                }
            }
            info.usable = true;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // The engine's own cast primitive (as in the Triggers plugin).
    bool QueueAbility(unsigned int holder, const std::string& abilityId)
    {
        const unsigned char* user = gs::FindComponent(g_abilityUser, holder);
        if (user == nullptr) return false;
        void* ability = g_gameNew(AbilitySize);
        if (ability == nullptr) return false;
        std::memset(ability, 0, AbilitySize);
        g_abilityMapAt(g_abilityRegistry(), ability, &abilityId);
        char copied[160];
        if (!soulash_plugins::ReadMsvcString(ability, copied, sizeof(copied)) || abilityId != copied)
        {
            g_abilityDestructor(ability);
            g_gameDelete(ability, AbilitySize);
            if (FirstTime("unknown|" + abilityId) && LogBudget())
            {
                Log("ability '%s' is not in the game's ability registry; nothing cast", abilityId.c_str());
            }
            return false;
        }
        auto* queue = reinterpret_cast<soulash_plugins::DequeOfPointers*>(
            const_cast<unsigned char*>(user) + gs::AbilityUserQueueOffset);
        if (queue->mapSize > 0x100000 || queue->size > 0x100000)
        {
            g_abilityDestructor(ability);
            g_gameDelete(ability, AbilitySize);
            return false;
        }
        const bool pushed = soulash_plugins::DequePushBack(*queue, ability,
            [](std::size_t bytes) { return g_gameNew(bytes); },
            [](soulash_plugins::DequeOfPointers& deque) { g_growMap(&deque); });
        if (!pushed)
        {
            g_abilityDestructor(ability);
            g_gameDelete(ability, AbilitySize);
        }
        return pushed;
    }

    bool GuardedQueue(unsigned int holder, const std::string& abilityId, bool& pushed)
    {
        __try
        {
            pushed = QueueAbility(holder, abilityId);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void Cast(unsigned int caster, const char* source, const std::string& what, const std::string& abilityId, double chance)
    {
        bool pushed = false;
        if (g_active)
        {
            if (!GuardedQueue(caster, abilityId, pushed))
            {
                g_castDisabled = true;
                Log("fault while queueing '%s'; chance effects off for this session", abilityId.c_str());
                return;
            }
        }
        if (LogBudget())
        {
            Log("entity %u cast '%s': %s rolled (%.0f%%) -> cast '%s'%s", caster, source, what.c_str(), chance * 100.0,
                abilityId.c_str(), g_active ? (pushed ? "" : " FAILED (see above)") : " (Mode=log: not cast)");
        }
    }

    // ---- stacks -------------------------------------------------------------------
    const unsigned char* FindEffects(void* context, unsigned int entity)
    {
        const auto* storage = gs::RegistryStorage(context, gs::TypeEffects);
        if (!storage || gs::Read<const void*>(storage, 0) != g_cleanseStorageVtable) return nullptr;
        return gs::FindComponent({storage, gs::EffectsSize, g_cleanseComponentVtable}, entity);
    }

    // The verified expiry systems remove these normally on their next update.
    // The game clock starts at zero; -1 is reserved for indefinite timed effects.
    constexpr float ForcedExpiry = -2.0f;

    int ExpireTimedEffects(void* context, unsigned int target, const std::vector<std::string>& abilities)
    {
        __try
        {
            const auto* effects = FindEffects(context, target);
            if (!effects) return 0;
            const auto begin = gs::Read<std::uintptr_t>(effects, 0x08);
            const auto end = gs::Read<std::uintptr_t>(effects, 0x10);
            constexpr std::size_t stride = 0x1A0;
            constexpr std::size_t expiryOffset = 0x198;
            if (!begin || end < begin || (end - begin) % stride != 0 || (end - begin) / stride > 4096)
                return 0;
            int expired = 0;
            for (auto address = begin; address < end; address += stride)
            {
                auto* row = reinterpret_cast<unsigned char*>(address);
                char id[160];
                if (!soulash_plugins::ReadMsvcString(row, id, sizeof(id))
                    || gs::Read<float>(row, expiryOffset) == ForcedExpiry
                    || std::find(abilities.begin(), abilities.end(), id) == abilities.end()) continue;
                if (g_active) std::memcpy(row + expiryOffset, &ForcedExpiry, sizeof(ForcedExpiry));
                ++expired;
            }
            return expired;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_cleanseFault = true;
            return 0;
        }
    }

    bool ExpireTransformation(void* context, unsigned int caster)
    {
        __try
        {
            const auto* storage = gs::RegistryStorage(context, 72);
            if (!storage || gs::Read<const void*>(storage, 0) != g_transformedStorageVtable) return false;
            const auto* transformed = gs::FindComponent({storage, 0x128, g_transformedComponentVtable}, caster);
            if (!transformed) return false;
            if (g_active)
                std::memcpy(const_cast<unsigned char*>(transformed) + 0x120, &ForcedExpiry, sizeof(ForcedExpiry));
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_transformedFault = true;
            return false;
        }
    }

    int ClearSelfStacker(void* context, unsigned int caster, const std::string& id)
    {
        __try
        {
            const auto* effects = FindEffects(context, caster);
            if (!effects) return 0;
            const auto* count = gs::FindStringTreeNode(effects + gs::EffectsStacksMapOffset, id);
            const auto* expiry = gs::FindStringTreeNode(effects + gs::EffectsStackExpiryMapOffset, id);
            if (!count || !expiry) return 0;
            const int old = gs::Read<int>(count, gs::MapNodeValue);
            if (g_active && old > 0)
            {
                // Keep the engine's existing tree nodes. A later application
                // starts from zero and assigns its own new expiry.
                const int zero = 0;
                const float expired = -1.0f;
                std::memcpy(const_cast<unsigned char*>(count) + gs::MapNodeValue, &zero, sizeof(zero));
                std::memcpy(const_cast<unsigned char*>(expiry) + gs::MapNodeValue, &expired, sizeof(expired));
            }
            return old;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            g_cleanseFault = true;
            return 0;
        }
    }

    bool GuardedApplyStacks(void* context, const std::string& stacker, unsigned int caster, unsigned int target, int count)
    {
        __try
        {
            g_applyStacksOriginal(context, &stacker, caster, target, 0.0f, count);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void ApplyStacks(void* context, const CastInfo& info, unsigned int caster, const xe::Stack& stack)
    {
        const unsigned int target = stack.target == xe::StackTarget::Self ? caster : info.target;
        if (target == 0)
        {
            if (LogBudget())
                Log("entity %u cast '%s': %d x %s on target skipped (no current target)", caster, info.ability, stack.count,
                    stack.stacker.c_str());
            return;
        }
        if (g_active && !GuardedApplyStacks(context, stack.stacker, caster, target, stack.count))
        {
            g_stacksDisabled = true;
            Log("fault while applying %s; stackers off for this session", stack.stacker.c_str());
            return;
        }
        if (LogBudget())
        {
            Log("entity %u cast '%s': %d x %s on %s (entity %u)%s", caster, info.ability, stack.count, stack.stacker.c_str(),
                xe::StackTargetName(stack.target), target, g_active ? "" : " (Mode=log: not applied)");
        }
    }

    bool GuardedStackerName(const void* stacker, char* out, std::size_t size)
    {
        __try
        {
            return soulash_plugins::ReadMsvcString(stacker, out, size);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // The engine's apply-stacks primitive. Skips the ability's own stacker when
    // the stacker routine applies it for a cast with stacker_target "self" (the
    // dispatcher detour puts it on the caster instead).
    // turn_damage_to_stacks gave `count` stacks of a casts_per_stacks stacker: the
    // engine casts its ability once; queue the rest.
    void ExtraStackCasts(const std::string* stacker, unsigned int caster, int count)
    {
        char name[160];
        if (!GuardedStackerName(stacker, name, sizeof(name))) return;
        const xe::StackCasts* rule = g_index->FindStackCasts(name);
        if (rule == nullptr) return;
        const int total = xe::CastsForStacks(count, *rule);
        int queued = 0;
        bool failed = false;
        for (int i = 1; i < total; ++i)
        {
            if (!g_chains->Take(caster))
            {
                if (FirstTime("chain|" + rule->stacker) && LogBudget())
                    Log("entity %u: chain limit (%d) reached at stacker %s; remaining casts dropped", caster,
                        xe::MaximumChainCasts, name);
                break;
            }
            if (!g_active)
            {
                ++queued;
                continue;
            }
            bool pushed = false;
            if (!GuardedQueue(caster, rule->ability, pushed))
            {
                g_castDisabled = true;
                Log("fault while queueing '%s'; casts off for this session", rule->ability.c_str());
                return;
            }
            if (!pushed)
            {
                failed = true;
                break;
            }
            ++queued;
        }
        if (LogBudget())
        {
            Log("entity %u: %d stack(s) of %s -> %d cast(s) of '%s' (1 by the game, %d more %s)%s", caster, count, name, total,
                rule->ability.c_str(), queued, g_active ? "queued" : "would be queued; Mode=log: not cast",
                failed ? "; a cast FAILED (see above)" : "");
        }
    }

    __declspec(noinline) void ApplyStacksDetour(void* context, const std::string* stacker, unsigned int caster,
        unsigned int target, float extraDuration, int count)
    {
        const void* from = _ReturnAddress();
        if (from == g_layout.damageStacksReturn && g_layout.damageStacksReturn != nullptr && g_stackCastsHooked
            && !g_castDisabled)
        {
            g_applyStacksOriginal(context, stacker, caster, target, extraDuration, count);
            ExtraStackCasts(stacker, caster, count);
            return;
        }
        const std::vector<std::string>* suppress = t_suppress;
        if (suppress != nullptr && from == g_layout.stackerApplyReturn && !g_stacksDisabled)
        {
            char name[160];
            if (GuardedStackerName(stacker, name, sizeof(name)))
            {
                for (const std::string& own : *suppress)
                {
                    if (own != name) continue;
                    if (!g_active)
                    {
                        if (FirstTime("suppress|" + own) && LogBudget())
                            Log("%s would not be put on entity %u (stacker_target \"self\"; Mode=log: applied as usual)",
                                name, target);
                        break;
                    }
                    return;
                }
            }
        }
        g_applyStacksOriginal(context, stacker, caster, target, extraDuration, count);
        const TimedCleanseCast* cleanse = t_timedCleanse;
        if (!cleanse || from != g_layout.stackerApplyReturn || count <= 0 || g_cleanseFault
            || context != cleanse->context || caster != cleanse->caster) return;
        char name[160];
        if (!GuardedStackerName(stacker, name, sizeof(name)) || cleanse->chances.timedCleanseStacker != name) return;
        const int expired = ExpireTimedEffects(context, target, cleanse->chances.clearTimedAbilities);
        if (g_cleanseFault)
            Log("timed effect cleanse memory fault; cleanses disabled for this session");
        else if (expired > 0 && LogBudget())
            Log("entity %u received '%s': %s %d timed effects", target, name,
                g_active ? "marked for expiry" : "would expire", expired);
    }

    // ---- summons that scale with the summoner's Magic Power -------------------------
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

    void ScaleSummon(void* context, const SummonCast& cast, unsigned int summon)
    {
        int magic = 0;
        if (!GuardedMagicPower(context, cast.caster, magic))
        {
            g_summonsDisabled = true;
            Log("fault while reading Magic Power; summon scaling off for this session");
            return;
        }
        const int stacks = xe::SummonStacks(magic, cast.ratio);
        if (stacks > 0 && g_active && !GuardedApplyStacks(context, *cast.stacker, cast.caster, summon, stacks))
        {
            g_summonsDisabled = true;
            Log("fault while applying %s to a summon; summon scaling off for this session", cast.stacker->c_str());
            return;
        }
        if (LogBudget())
        {
            Log("entity %u cast '%s': summon %u gets %d x %s (Magic Power %d x %.2f)%s", cast.caster, cast.ability, summon,
                stacks, cast.stacker->c_str(), magic, cast.ratio, g_active || stacks <= 0 ? "" : " (Mode=log: not applied)");
        }
    }

    __declspec(noinline) int CreateSummonDetour(void* context, const void* templateId, unsigned int summoner, float fourth,
        float fifth, const void* position)
    {
        const void* from = _ReturnAddress();
        const int created = g_createSummonOriginal(context, templateId, summoner, fourth, fifth, position);
        const SummonCast* cast = t_summon;
        if (created > 0 && cast != nullptr && from == g_layout.summonReturn && cast->caster == summoner && !g_summonsDisabled)
        {
            ScaleSummon(context, *cast, static_cast<unsigned int>(created));
        }
        return created;
    }

    // The ability's extra entries, read before the engine runs the cast.
    bool CollectForCast(void* context, unsigned int caster, void* ability, CastInfo& info, xe::Chances& chances)
    {
        if (!GuardedCastInfo(context, caster, ability, info))
        {
            g_castDisabled = true;
            Log("fault while reading a cast; chance effects and stackers off for this session");
            return false;
        }
        if (!info.usable) return false;
        std::vector<std::string> amplifiers;
        for (unsigned int i = 0; i < info.amplifierCount; ++i) amplifiers.emplace_back(info.amplifiers[i]);
        chances = g_index->Collect(info.ability, amplifiers);
        return !chances.Empty();
    }

    __declspec(noinline) std::uint64_t DispatchDetour(void* context, unsigned int caster, void* ability,
        unsigned int fourth, std::uint64_t a5, std::uint64_t a6, std::uint64_t a7, std::uint64_t a8)
    {
        const void* from = _ReturnAddress();
        if (from != g_layout.castReturn || g_castDisabled)
            return g_dispatchOriginal(context, caster, ability, fourth, a5, a6, a7, a8);
        CastInfo info;
        xe::Chances chances;
        if (!CollectForCast(context, caster, ability, info, chances))
            return g_dispatchOriginal(context, caster, ability, fourth, a5, a6, a7, a8);
        const std::vector<std::string>* previous = t_suppress;
        t_suppress = chances.suppress.empty() ? nullptr : &chances.suppress;
        SummonCast summon;
        const SummonCast* previousSummon = t_summon;
        if (!chances.summonStacker.empty())
        {
            summon.caster = caster;
            summon.ability = info.ability;
            summon.stacker = &chances.summonStacker;
            summon.ratio = chances.summonRatio;
            t_summon = &summon;
        }
        const TimedCleanseCast cleanse{context, caster, chances};
        const TimedCleanseCast* previousCleanse = t_timedCleanse;
        t_timedCleanse = !chances.clearTimedAbilities.empty() && g_cleanseStorageVtable ? &cleanse : nullptr;
        std::uint64_t result = g_dispatchOriginal(context, caster, ability, fourth, a5, a6, a7, a8);
        t_timedCleanse = previousCleanse;
        t_suppress = previous;
        t_summon = previousSummon;
        bool reverting = false;
        if (chances.endSelfTransformation && g_transformedStorageVtable && !g_transformedFault)
        {
            reverting = ExpireTransformation(context, caster);
            if (g_transformedFault)
                Log("transformation expiry memory fault; early reversion disabled for this session");
            if (reverting && LogBudget())
                Log("entity %u cast '%s': %s transformation on the next engine update", caster, info.ability,
                    g_active ? "ends" : "would end");
            // Reversion can be this ability's only effect. A successful linked action counts as a cast.
            if (reverting && g_active && static_cast<std::uint8_t>(result) == 0) result |= 1;
        }
        // UseAbility treats false as a failed cast (it resets the cast and skips the on-cast triggers).
        const bool castSucceeded = static_cast<std::uint8_t>(result) != 0;
        if ((castSucceeded || reverting) && (!chances.endSelfTransformation || reverting)
            && g_cleanseStorageVtable && !g_cleanseFault)
        {
            for (const std::string& id : chances.clearSelfStackers)
            {
                const int removed = ClearSelfStacker(context, caster, id);
                if (g_cleanseFault)
                {
                    Log("stacker cleanse memory fault; cleanses disabled for this session");
                    break;
                }
                if (removed > 0 && LogBudget())
                    Log("entity %u cast '%s': %s %d stacks of %s", caster, info.ability,
                        g_active ? "cleared" : "would clear", removed, id.c_str());
            }
        }
        if (!castSucceeded) return result;
        if (g_stackable && !g_stacksDisabled)
        {
            for (const xe::Stack& stack : chances.stacks)
            {
                if (xe::Rolls(stack.chance, xe::NextUniform(g_random))) ApplyStacks(context, info, caster, stack);
            }
        }
        if (!info.queued) g_chains->RealCast(caster);
        if (!g_castable || !chances.CastsSomething()) return result;
        // repeat_chance only on real casts (a repeat never repeats).
        if (!info.queued && xe::Rolls(chances.repeat, xe::NextUniform(g_random)))
        {
            Cast(caster, info.ability, "repeat_chance", info.ability, chances.repeat);
        }
        for (const xe::Apply& apply : chances.applies)
        {
            if (!xe::Rolls(apply.chance, xe::NextUniform(g_random))) continue;
            // A queued cast (from a trigger or an ability stacker) may chain, within a budget.
            if (info.queued && !g_chains->Take(caster))
            {
                if (FirstTime("chain|" + std::string(info.ability)) && LogBudget())
                {
                    Log("entity %u: chain limit (%d casts from triggered casts since its last own cast) reached at '%s'; "
                        "'%s' not cast", caster, xe::MaximumChainCasts, info.ability, apply.ability.c_str());
                }
                continue;
            }
            // Like the engine's own trigger passives: the queued ability's own target field
            // decides where it goes (the queued-ability consumer switches on it).
            Cast(caster, info.ability, "apply_chance", apply.ability, apply.chance);
        }
        return result;
    }

    // ---- install ------------------------------------------------------------------
    const unsigned char* FirstFunctionReferencing(const char* text)
    {
        void* results[4]{};
        unsigned int count = 0;
        if (!g_extender->findFunctionsReferencingString(g_extender->pluginHandle, text, results, 4, &count) || count == 0)
        {
            return nullptr;
        }
        return static_cast<const unsigned char*>(results[0]);
    }

    soulash_plugins::ExtraEffectsLayout GuardedLocate(const unsigned char* amplifierLoader, const unsigned char* useAbility)
    {
        soulash_plugins::ExtraEffectsLayout layout;
        __try
        {
            const auto* image = static_cast<const unsigned char*>(g_extender->gameBase);
            layout = soulash_plugins::LocateExtraEffectsLayout(image, soulash_plugins::MappedImageSize(image),
                amplifierLoader, useAbility);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            layout = soulash_plugins::ExtraEffectsLayout{};
            layout.failure = "access fault while reading game code";
        }
        return layout;
    }

    soulash_plugins::TriggerLayout GuardedTriggerLocate(const unsigned char* useAbility, const unsigned char* entityAttack,
        const unsigned char* queuedAbility)
    {
        soulash_plugins::TriggerLayout layout;
        __try
        {
            const auto* image = static_cast<const unsigned char*>(g_extender->gameBase);
            layout = soulash_plugins::LocateTriggerLayout(image, soulash_plugins::MappedImageSize(image), useAbility,
                entityAttack, queuedAbility);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            layout = soulash_plugins::TriggerLayout{};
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
        const unsigned char* useAbility = FirstFunctionReferencing("UseAbility: Entity {} is casting {}. Applying effects.");
        const unsigned char* amplifierLoader = FirstFunctionReferencing("*** Loading amplifiers from mod {}.");
        g_layout = GuardedLocate(amplifierLoader, useAbility);
        Log("game code located (RVAs): value parser 0x%llX, secondary value parser 0x%llX, effect dispatcher 0x%llX "
            "(cast call returns to 0x%llX), apply-stacks 0x%llX (stacker routine call returns to 0x%llX)%s%s",
            static_cast<unsigned long long>(Rva(g_layout.parseValue)),
            static_cast<unsigned long long>(Rva(g_layout.parseSecondary)),
            static_cast<unsigned long long>(Rva(g_layout.dispatcher)),
            static_cast<unsigned long long>(Rva(g_layout.castReturn)),
            static_cast<unsigned long long>(Rva(g_layout.applyStacks)),
            static_cast<unsigned long long>(Rva(g_layout.stackerApplyReturn)),
            g_layout.failure[0] == '\0' ? "" : "; note: ", g_layout.failure);

        // aliases: generic, for every mod
        bool aliases = false;
        if (!g_aliases)
        {
            Log("aliases off (Aliases=0)");
        }
        else if (g_layout.parsersVerified)
        {
            aliases = Detour(g_layout.parseValue, reinterpret_cast<void*>(&ParseValueDetour), g_parseValueOriginal,
                          "effect value parser")
                && Detour(g_layout.parseSecondary, reinterpret_cast<void*>(&ParseSecondaryDetour), g_parseSecondaryOriginal,
                    "secondary value parser");
        }

        // chance effects: only when some ability / amplifier has one
        bool chances = false;
        const char* chanceState = "not needed (no repeat_chance / apply_chance / stackers / triggers)";
        if (!g_index->Empty())
        {
            if (_stricmp(g_extender->gameExecutableSha256,
                    "a9829bf8424a3b2fb47bcfb6c2845a48f55017b06ea255b4ad4838ce75ee28d6") == 0)
            {
                void* storage = nullptr;
                void* component = nullptr;
                if (g_extender->findRttiVtable(g_extender->pluginHandle, ".?AV?$ECStorage@UEffects@@@ASEngine@@", &storage)
                    && g_extender->findRttiVtable(g_extender->pluginHandle, ".?AUEffects@@", &component))
                {
                    g_cleanseStorageVtable = storage;
                    g_cleanseComponentVtable = component;
                }
                if (g_index->EndsTransformations()
                    && g_extender->findRttiVtable(g_extender->pluginHandle, ".?AV?$ECStorage@UTransformed@@@ASEngine@@", &storage)
                    && g_extender->findRttiVtable(g_extender->pluginHandle, ".?AUTransformed@@", &component))
                {
                    g_transformedStorageVtable = storage;
                    g_transformedComponentVtable = component;
                }
            }
            const soulash_plugins::TriggerLayout trigger = GuardedTriggerLocate(useAbility,
                FirstFunctionReferencing("EntityAttack: Attacked entity {}"), FirstFunctionReferencing("Queued Ability"));
            void* vtable = nullptr;
            if (g_extender->findRttiVtable(g_extender->pluginHandle, ".?AV?$ECStorage@UAbilityUser@@@ASEngine@@", &vtable))
                g_abilityUserStorageVtable = vtable;
            vtable = nullptr;
            if (g_extender->findRttiVtable(g_extender->pluginHandle, ".?AUAbilityUser@@", &vtable))
                g_abilityUserComponentVtable = vtable;
            g_castable = trigger.verified && trigger.abilityRegistry != nullptr && trigger.abilityMapAt != nullptr
                && trigger.gameNew != nullptr && trigger.dequeGrowMap != nullptr && trigger.abilityDestructor != nullptr
                && trigger.gameDelete != nullptr && g_abilityUserStorageVtable != nullptr
                && g_abilityUserComponentVtable != nullptr;
            g_stackable = g_layout.stacksVerified && g_abilityUserStorageVtable != nullptr
                && g_abilityUserComponentVtable != nullptr;
            if (g_stackable)
                g_applyStacksOriginal = reinterpret_cast<ApplyStacksFn>(const_cast<unsigned char*>(g_layout.applyStacks));
            const bool wantStackCasts = g_index->StackCastRules() > 0 && g_stackable && g_castable
                && g_layout.damageStacksReturn != nullptr;
            const bool wantTimedCleanse = g_index->ClearsTimedOnStacks();
            bool stacksHooked = false;
            if ((g_index->Suppresses() || wantStackCasts || wantTimedCleanse) && g_stackable)
            {
                stacksHooked = Detour(g_layout.applyStacks, reinterpret_cast<void*>(&ApplyStacksDetour), g_applyStacksOriginal,
                    "apply-stacks primitive");
                if (stacksHooked)
                    g_stackCastsHooked = wantStackCasts;
                else
                    g_stackable = false;
            }
            if (wantTimedCleanse && (!stacksHooked || !g_layout.stackerApplyReturn || !g_cleanseStorageVtable))
            {
                g_dataValid = false;
                Log("clear_timed_on_stacker: unavailable on this game build");
            }
            if (g_index->EndsTransformations() && (!g_transformedStorageVtable || !g_cleanseStorageVtable))
            {
                g_dataValid = false;
                Log("end_self_transformation: unavailable on this game build");
            }
            if (g_index->StackCastRules() > 0)
            {
                if (!g_stackCastsHooked) g_dataValid = false;
                Log("casts_per_stacks: %s (turn_damage_to_stacks call returns to 0x%llX)",
                    g_stackCastsHooked ? "hooked"
                        : g_layout.damageStacksReturn == nullptr ? "NOT available (turn_damage_to_stacks call not found)"
                        : "NOT available (apply-stacks or cast primitive not located)",
                    static_cast<unsigned long long>(Rva(g_layout.damageStacksReturn)));
            }
            if (g_index->Summons())
            {
                bool summons = false;
                if (g_stackable && g_layout.createSummon != nullptr && g_layout.magicPower != nullptr)
                {
                    g_magicPower = reinterpret_cast<MagicPowerFn>(const_cast<unsigned char*>(g_layout.magicPower));
                    summons = Detour(g_layout.createSummon, reinterpret_cast<void*>(&CreateSummonDetour),
                        g_createSummonOriginal, "summon creation");
                }
                if (!summons) g_dataValid = false;
                Log("summon_magic_stacker: %s (create summon 0x%llX, called from 0x%llX; Magic Power 0x%llX)",
                    summons ? "hooked"
                        : g_layout.createSummon == nullptr ? "NOT available (summon creation not found)"
                        : g_layout.magicPower == nullptr ? "NOT available (Magic Power getter not found)"
                        : "NOT available (apply-stacks primitive not located or detour refused)",
                    static_cast<unsigned long long>(Rva(g_layout.createSummon)),
                    static_cast<unsigned long long>(Rva(g_layout.summonReturn)),
                    static_cast<unsigned long long>(Rva(g_layout.magicPower)));
            }
            if (!g_layout.dispatchVerified)
            {
                chanceState = "NOT available (cast dispatcher not found)";
            }
            else if (!g_castable && !g_stackable)
            {
                chanceState = "NOT available (neither the engine's cast primitive nor its apply-stacks primitive was located)";
            }
            else
            {
                if (g_castable)
                {
                g_abilityRegistry = reinterpret_cast<RegistryFn>(const_cast<unsigned char*>(trigger.abilityRegistry));
                g_abilityMapAt = reinterpret_cast<MapAtFn>(const_cast<unsigned char*>(trigger.abilityMapAt));
                g_gameNew = reinterpret_cast<NewFn>(const_cast<unsigned char*>(trigger.gameNew));
                g_gameDelete = reinterpret_cast<DeleteFn>(const_cast<unsigned char*>(trigger.gameDelete));
                g_growMap = reinterpret_cast<GrowMapFn>(const_cast<unsigned char*>(trigger.dequeGrowMap));
                g_abilityDestructor = reinterpret_cast<DestructorFn>(const_cast<unsigned char*>(trigger.abilityDestructor));
                }
                chances = Detour(g_layout.dispatcher, reinterpret_cast<void*>(&DispatchDetour), g_dispatchOriginal,
                    "effect dispatcher");
                chanceState = !chances ? "NOT available (detour refused)"
                    : g_castable && g_stackable ? "hooked"
                    : g_castable ? "hooked (stackers NOT available: apply-stacks primitive not located)"
                    : "hooked (casts NOT available: cast primitive not located; stackers only)";
            }
        }
        _snprintf_s(detail, size, _TRUNCATE, "mode=%s; aliases %s; chance effects / stackers / triggers (%zu abilit%s, %zu amplifier(s)) %s",
            g_active ? "active" : "log",
            aliases ? "hooked" : (g_aliases ? "NOT available" : "off"), g_index->Abilities(),
            g_index->Abilities() == 1 ? "y" : "ies", g_index->Amplifiers(), chanceState);
        Log("%s: game build %.8s, %s", aliases || chances ? "active" : "inactive",
            g_extender->gameExecutableSha256[0] == '\0' ? "unknown " : g_extender->gameExecutableSha256, detail);
        const bool wantChances = !g_index->Empty();
        if (!aliases && !chances) return SOULASH_PLUGIN_STATUS_INACTIVE;
        if (wantChances && (!g_castable || !g_stackable)) g_dataValid = false;
        if ((g_aliases && !aliases) || (wantChances && !chances)) return SOULASH_PLUGIN_STATUS_DEGRADED;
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
    g_chains = new xe::ChainBudget();
    g_criticalName = new std::string("critical_hit_chance");
    g_movementName = new std::string("movement_speed");
    g_resistanceName = new std::string("resistance_percent");
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    g_random = static_cast<std::uint64_t>(counter.QuadPart) ^ 0x9E3779B97F4A7C15ull;
    if (g_random == 0) g_random = 1;
    g_startupReason.Begin();
    ReadConfiguration();
    if (!g_enabled)
    {
        Log("disabled: [ExtraEffects] Enabled=0 in %SExtraEffects.ini; nothing hooked", extender->pluginDirectory);
        g_startupReason.End();
        soulash_plugins::ReportStatus(extender, SOULASH_PLUGIN_STATUS_DISABLED, "Enabled=0 in ExtraEffects.ini");
        return TRUE;
    }
    LoadData();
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

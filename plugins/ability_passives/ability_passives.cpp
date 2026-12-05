// AbilityPassives: lets an ability grant ordinary passives while it is on an
// entity (docs/ability-passives.md). A buff, debuff or stacker can then use
// every passive effect the game knows (on_attack_cast, critical_damage,
// trigger_ability_on_cast, damage_negation, ...), not only the effect keys
// abilities themselves support.
//
// Rules: <mods>\<mod>\extender\ability_passives.json (plugins/common/ability_passive_rules.hpp).
//
// Hook (located per build by plugins/common/ability_passive_layout.hpp): the
// game's passive collector, which every passive-effect question goes through.
// After the game's own answer, the detour looks at the entity's active effects
// and live stacks; for each granted passive that carries the asked effect it
// runs the game's own condition check on it and appends a copy with the game's
// own copy / vector code, exactly as the collector does for learned passives.
// Nothing is written to the entity, so nothing reaches a save.
// Mode=log (default) installs the hook and logs what would be added; Mode=active
// adds. Any fault inside the hook turns the additions off for the session.
#include "plugin_api.h"
#include "../common/ability_bar_layout.hpp"
#include "../common/ability_passive_layout.hpp"
#include "../common/ability_passive_rules.hpp"
#include "../common/game_state.hpp"
#include "../common/plugin_status.hpp"

#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace
{
    namespace ap = soulash_plugins::ability_passives;
    namespace gs = soulash_plugins::game_state;

    constexpr std::size_t MaximumRuleFile = 256 * 1024;
    constexpr std::size_t ActiveEffectSize = 0x1A0;          // Effects +0x08/+0x10 element: Ability + end time
    constexpr std::uintptr_t EffectsActiveBeginOffset = 0x08;
    constexpr std::uintptr_t EffectsActiveEndOffset = 0x10;
    constexpr unsigned int MaximumActiveEffects = 256;
    constexpr unsigned int MaximumGranted = 64;
    constexpr unsigned int MaximumTreeDepth = 64;
    constexpr std::size_t MaximumPassiveRows = 64;

    using CollectFn = void* (*)(void* system, void* out, void* context, unsigned int entity, int effectId, int ninth);
    using CheckFn = bool (*)(void* unused, void* context, unsigned int entity, const void* passive, int effectId, int ninth);
    using CopyFn = void* (*)(void* destination, const void* source);
    using GrowFn = void* (*)(void* vector, void* where, const void* source);

    const SoulashExtenderInterface* g_extender = nullptr;
    soulash_plugins::StartupReason g_startupReason;

    // ---- configuration --------------------------------------------------------
    bool g_enabled = true;
    bool g_active = false;          // Mode=active
    unsigned int g_maxLogLines = 200;

    // ---- state ----------------------------------------------------------------
    ap::Index* g_index = nullptr;   // heap: never destroyed at process exit
    soulash_plugins::PassiveCollectorLayout g_layout;
    CollectFn g_collectOriginal = nullptr;
    CheckFn g_check = nullptr;
    CopyFn g_copy = nullptr;
    GrowFn g_grow = nullptr;
    volatile bool g_disabled = false;
    volatile LONG g_logLines = 0;
    volatile LONG64 g_added = 0;

    // Effects storage, resolved on the first call (needs the game context).
    const void* g_effectsStorageVtable = nullptr;
    const void* g_effectsComponentVtable = nullptr;
    gs::StorageRef g_effects;
    volatile LONG g_effectsState = 0;   // 0 unresolved, 1 resolving, 2 ok, 3 unavailable

    // Things logged once (first sighting of a grant / missing passive).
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
        _snprintf_s(prefixed, sizeof(prefixed), _TRUNCATE, "AbilityPassives: %s", line);
        g_extender->log(prefixed);
    }

    bool LogBudget()
    {
        const LONG used = InterlockedIncrement(&g_logLines);
        if (static_cast<unsigned long>(used) == g_maxLogLines + 1)
        {
            Log("log cap (%u lines) reached; grants continue silently", g_maxLogLines);
        }
        return static_cast<unsigned long>(used) <= g_maxLogLines;
    }

    // True the first time `key` is seen.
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

    // ---- configuration --------------------------------------------------------
    void ReadConfiguration()
    {
        const std::wstring ini = std::wstring(g_extender->pluginDirectory) + L"AbilityPassives.ini";
        const wchar_t* iniPath = ini.c_str();
        g_enabled = GetPrivateProfileIntW(L"AbilityPassives", L"Enabled", 1, iniPath) != 0;
        wchar_t mode[32]{};
        GetPrivateProfileStringW(L"AbilityPassives", L"Mode", L"log", mode, 32, iniPath);
        g_active = _wcsicmp(mode, L"active") == 0;
        const int lines = GetPrivateProfileIntW(L"AbilityPassives", L"MaxLogLines", 200, iniPath);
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
        // The same folder the extender core and the other plugins read mod rule files from.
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
        g_index = new ap::Index();
        const char* source = "";
        const std::wstring root = ModsRoot(source);
        WIN32_FIND_DATAW entry{};
        HANDLE find = FindFirstFileW((root + L"*").c_str(), &entry);
        if (find == INVALID_HANDLE_VALUE)
        {
            Log("no mods folder at %S (%s); no grants", root.c_str(), source);
            return;
        }
        unsigned int files = 0;
        do
        {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 || entry.cFileName[0] == L'.') continue;
            const std::wstring path = root + entry.cFileName + L"\\extender\\ability_passives.json";
            if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            const std::string mod = Narrow(entry.cFileName);
            ++files;
            std::string text;
            std::string error;
            ap::FileResult result;
            if (!ReadFileText(path, MaximumRuleFile, text))
            {
                Log("%s: extender\\ability_passives.json could not be read (missing access or over 256 KB)", mod.c_str());
                continue;
            }
            if (!ap::ParseFile(text, mod, *g_index, result, error))
            {
                Log("%s: extender\\ability_passives.json rejected: %s", mod.c_str(), error.c_str());
                continue;
            }
            Log("%s: %u passive grant(s)%s", mod.c_str(), result.grants,
                result.skipped == 0 ? "" : " (some entries skipped, see below)");
            for (const std::string& note : result.notes)
            {
                Log("%s: skipped %s", mod.c_str(), note.c_str());
            }
        } while (FindNextFileW(find, &entry) != FALSE);
        FindClose(find);
        for (const auto& [ability, grants] : g_index->All())
        {
            for (const ap::Grant& grant : grants)
            {
                if (!LogBudget()) break;
                if (grant.minStacks > 1)
                {
                    Log("  %s -> passive %s (active effect, or %d+ stacks; from %s)", ability.c_str(),
                        grant.passive.c_str(), grant.minStacks, grant.mod.c_str());
                }
                else
                {
                    Log("  %s -> passive %s (active effect or stacks; from %s)", ability.c_str(), grant.passive.c_str(),
                        grant.mod.c_str());
                }
            }
        }
        Log("mods folder %S (%s): %u rule file(s), %zu abilit%s granting %zu passive(s)", root.c_str(), source, files,
            g_index->Abilities(), g_index->Abilities() == 1 ? "y" : "ies", g_index->Grants());
    }

    // ---- game memory (callers wrap these in __try) ---------------------------
    // Pointer and length of an MSVC std::string (no copy).
    bool StringView(const unsigned char* object, const char*& data, std::size_t& size)
    {
        const auto length = gs::Read<std::uint64_t>(object, 0x10);
        const auto capacity = gs::Read<std::uint64_t>(object, 0x18);
        if (capacity < 15 || length > capacity || length > 4096) return false;
        data = capacity > 15 ? gs::Read<const char*>(object, 0) : reinterpret_cast<const char*>(object);
        size = static_cast<std::size_t>(length);
        return data != nullptr;
    }

    // std::less<std::string>: byte-wise, then shorter first.
    int Compare(const char* a, std::size_t aSize, const char* b, std::size_t bSize)
    {
        const int byBytes = std::memcmp(a, b, aSize < bSize ? aSize : bSize);
        if (byBytes != 0) return byBytes;
        return aSize < bSize ? -1 : (aSize > bSize ? 1 : 0);
    }

    // Node of std::map<std::string, V> (map object at `map`) whose key equals
    // `key`, or nullptr.
    const unsigned char* FindStringKey(const unsigned char* map, const char* key, std::size_t keySize)
    {
        const auto head = gs::Read<const unsigned char*>(map, 0);
        if (head == nullptr) return nullptr;
        const unsigned char* node = gs::Read<const unsigned char*>(head, gs::MapNodeParent);   // root
        for (unsigned int depth = 0; depth < MaximumTreeDepth; ++depth)
        {
            if (node == nullptr || gs::Read<std::uint8_t>(node, gs::MapNodeIsNil) != 0) return nullptr;
            const char* data = nullptr;
            std::size_t size = 0;
            if (!StringView(node + gs::MapNodeKey, data, size)) return nullptr;
            const int order = Compare(key, keySize, data, size);
            if (order == 0) return node;
            node = gs::Read<const unsigned char*>(node, order < 0 ? gs::MapNodeLeft : gs::MapNodeRight);
        }
        return nullptr;
    }

    // Live stacks of `id` on an Effects component: 0 once its expiry time lies
    // before the entity's last effects tick (as the engine's own code treats it).
    int LiveStacks(const unsigned char* effects, const char* id, std::size_t size)
    {
        const unsigned char* node = FindStringKey(effects + gs::EffectsStacksMapOffset, id, size);
        if (node == nullptr) return 0;
        const int count = gs::Read<std::int32_t>(node, gs::MapNodeValue);
        if (count <= 0) return 0;
        const unsigned char* expiry = FindStringKey(effects + gs::EffectsStackExpiryMapOffset, id, size);
        if (expiry != nullptr && gs::Read<float>(expiry, gs::MapNodeValue) < gs::Read<float>(effects, gs::EffectsLastTickOffset))
        {
            return 0;
        }
        return count;
    }

    bool HasEffectRow(const unsigned char* passive, int effectId)
    {
        const auto begin = gs::Read<const unsigned char*>(passive, soulash_plugins::PassiveEffectsBeginOffset);
        const auto end = gs::Read<const unsigned char*>(passive, soulash_plugins::PassiveEffectsEndOffset);
        if (begin == nullptr || end < begin
            || static_cast<std::size_t>(end - begin) > MaximumPassiveRows * soulash_plugins::PassiveEffectRowSize)
        {
            return false;
        }
        for (const unsigned char* row = begin; row < end; row += soulash_plugins::PassiveEffectRowSize)
        {
            if (gs::Read<std::int32_t>(row, 0) == effectId) return true;
        }
        return false;
    }

    // ---- the hook -------------------------------------------------------------
    struct Pending
    {
        const ap::Grant* grant;
        const char* ability;   // points into the index (stable)
    };

    // Grants that hold for this entity right now (no allocation).
    unsigned int CollectGrants(const unsigned char* effects, Pending* out, unsigned int capacity)
    {
        unsigned int count = 0;
        auto add = [&](const std::string& ability, const ap::Grant& grant) {
            for (unsigned int i = 0; i < count; ++i)
            {
                if (out[i].grant->passive == grant.passive) return;   // one copy per passive
            }
            if (count < capacity) out[count++] = Pending{&grant, ability.c_str()};
        };
        // Active effects (buffs / debuffs with a duration).
        const auto begin = gs::Read<const unsigned char*>(effects, EffectsActiveBeginOffset);
        const auto end = gs::Read<const unsigned char*>(effects, EffectsActiveEndOffset);
        if (begin != nullptr && end > begin
            && static_cast<std::size_t>(end - begin) <= MaximumActiveEffects * ActiveEffectSize)
        {
            for (const unsigned char* effect = begin; effect < end; effect += ActiveEffectSize)
            {
                const char* data = nullptr;
                std::size_t size = 0;
                if (!StringView(effect, data, size) || size == 0 || size >= 256) continue;
                char id[256];
                std::memcpy(id, data, size);
                id[size] = '\0';
                const auto found = g_index->All().find(id);
                if (found == g_index->All().end()) continue;
                for (const ap::Grant& grant : found->second) add(found->first, grant);
            }
        }
        // Stacks: only the abilities some rule names are looked up.
        for (const auto& [ability, grants] : g_index->All())
        {
            const int stacks = LiveStacks(effects, ability.c_str(), ability.size());
            if (stacks <= 0) continue;
            for (const ap::Grant& grant : grants)
            {
                if (ap::Holds(grant, false, stacks)) add(ability, grant);
            }
        }
        return count;
    }

    void ResolveEffects(const void* context)
    {
        if (InterlockedCompareExchange(&g_effectsState, 1, 0) != 0) return;
        const unsigned char* storage = gs::RegistryStorage(context, gs::TypeEffects);
        const bool ok = storage != nullptr && g_effectsStorageVtable != nullptr && g_effectsComponentVtable != nullptr
            && gs::Read<const void*>(storage, 0) == g_effectsStorageVtable;
        if (ok)
        {
            g_effects.storage = storage;
            g_effects.stride = gs::EffectsSize;
            g_effects.componentVtable = g_effectsComponentVtable;
        }
        Log("Effects storage (registry index %u): %s", static_cast<unsigned int>(gs::TypeEffects),
            ok ? "ok" : (storage == nullptr ? "missing; grants unavailable" : "WRONG VTABLE; grants unavailable"));
        InterlockedExchange(&g_effectsState, ok ? 2 : 3);
    }

    struct Found
    {
        const unsigned char* passive;
        const Pending* pending;
    };

    // Plain body for __try. Fills `found` with the granted passives (from the
    // game's table) that carry `effectId`; names of granted passives missing
    // from the table go to `missing`.
    bool GuardedFind(void* system, void* context, unsigned int entity, int effectId, Pending* pending,
        unsigned int& pendingCount, Found* found, unsigned int& foundCount, const char** missing, unsigned int& missingCount)
    {
        __try
        {
            pendingCount = foundCount = missingCount = 0;
            if (g_effectsState == 0) ResolveEffects(context);
            if (g_effectsState != 2) return true;
            const unsigned char* effects = gs::FindComponent(g_effects, entity);
            if (effects == nullptr) return true;
            pendingCount = CollectGrants(effects, pending, MaximumGranted);
            const auto* table = static_cast<const unsigned char*>(system) + soulash_plugins::PassiveSystemTableOffset;
            for (unsigned int i = 0; i < pendingCount; ++i)
            {
                const std::string& id = pending[i].grant->passive;
                const unsigned char* node = FindStringKey(table, id.c_str(), id.size());
                if (node == nullptr)
                {
                    missing[missingCount++] = id.c_str();
                    continue;
                }
                const unsigned char* passive = node + soulash_plugins::PassiveMapNodeValueOffset;
                if (HasEffectRow(passive, effectId)) found[foundCount++] = Found{passive, &pending[i]};
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // Plain body for __try: the game's own condition check, then append a copy.
    // -1 fault, 0 refused by the check, 1 appended.
    int GuardedAppend(void* system, void* out, void* context, unsigned int entity, const unsigned char* passive,
        int effectId, int ninth)
    {
        __try
        {
            if (!g_check(system, context, entity, passive, effectId, ninth)) return 0;
            auto* vector = static_cast<unsigned char*>(out);
            unsigned char* last = gs::Read<unsigned char*>(vector, 8);
            unsigned char* capacityEnd = gs::Read<unsigned char*>(vector, 16);
            if (last != capacityEnd)
            {
                g_copy(last, passive);
                last += soulash_plugins::PassiveSize;
                std::memcpy(vector + 8, &last, sizeof(last));
            }
            else
            {
                g_grow(vector, last, passive);
            }
            return 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    bool GuardedCheck(void* system, void* context, unsigned int entity, const unsigned char* passive, int effectId,
        int ninth, bool& passes)
    {
        __try
        {
            passes = g_check(system, context, entity, passive, effectId, ninth);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void* CollectDetour(void* system, void* out, void* context, unsigned int entity, int effectId, int ninth)
    {
        void* result = g_collectOriginal(system, out, context, entity, effectId, ninth);
        if (g_disabled || g_index->Empty() || out == nullptr || system == nullptr || context == nullptr)
        {
            return result;
        }
        Pending pending[MaximumGranted];
        Found found[MaximumGranted];
        const char* missing[MaximumGranted];
        unsigned int pendingCount = 0;
        unsigned int foundCount = 0;
        unsigned int missingCount = 0;
        if (!GuardedFind(system, context, entity, effectId, pending, pendingCount, found, foundCount, missing, missingCount))
        {
            g_disabled = true;
            Log("fault while reading entity %u's effects or the passive table; grants off for this session", entity);
            return result;
        }
        for (unsigned int i = 0; i < missingCount; ++i)
        {
            if (FirstTime(std::string("missing:") + missing[i]) && LogBudget())
            {
                Log("passive '%s' is granted by an ability but is not in the game's passive table "
                    "(not defined in any loaded passives.json?)", missing[i]);
            }
        }
        for (unsigned int i = 0; i < foundCount; ++i)
        {
            const Found& item = found[i];
            if (!g_active)
            {
                bool passes = false;
                if (!GuardedCheck(system, context, entity, item.passive, effectId, ninth, passes))
                {
                    g_disabled = true;
                    Log("fault in the game's passive condition check; grants off for this session");
                    return result;
                }
                const std::string key = std::string(item.pending->ability) + "|" + item.pending->grant->passive + "|"
                    + std::to_string(effectId) + (passes ? "" : "|refused");
                if (FirstTime(key) && LogBudget())
                {
                    Log("entity %u: '%s' grants passive '%s' for passive effect %d%s (Mode=log: not added; "
                        "logged once per ability, passive and effect)", entity, item.pending->ability,
                        item.pending->grant->passive.c_str(), effectId,
                        passes ? "" : ", but its own conditions refuse it here");
                }
                continue;
            }
            const int appended = GuardedAppend(system, out, context, entity, item.passive, effectId, ninth);
            if (appended < 0)
            {
                g_disabled = true;
                Log("fault while adding passive '%s'; grants off for this session", item.pending->grant->passive.c_str());
                return result;
            }
            if (appended == 1)
            {
                const LONG64 count = InterlockedIncrement64(&g_added);
                const std::string key = std::string(item.pending->ability) + "|" + item.pending->grant->passive + "|"
                    + std::to_string(effectId);
                if (FirstTime(key) && LogBudget())
                {
                    Log("entity %u: '%s' grants passive '%s' for passive effect %d (#%lld; logged once per ability, "
                        "passive and effect)", entity, item.pending->ability, item.pending->grant->passive.c_str(),
                        effectId, count);
                }
            }
        }
        return result;
    }

    // ---- install --------------------------------------------------------------
    soulash_plugins::PassiveCollectorLayout GuardedLocate()
    {
        soulash_plugins::PassiveCollectorLayout layout;
        __try
        {
            const auto* image = static_cast<const unsigned char*>(g_extender->gameBase);
            layout = soulash_plugins::LocatePassiveCollectorLayout(image, soulash_plugins::MappedImageSize(image));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            layout = soulash_plugins::PassiveCollectorLayout{};
            layout.failure = "access fault while reading game code";
        }
        return layout;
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
        Log("game code located (RVAs): passive collector 0x%llX, condition check 0x%llX, copy 0x%llX, append 0x%llX, "
            "index rebuild 0x%llX",
            static_cast<unsigned long long>(Rva(g_layout.collector)), static_cast<unsigned long long>(Rva(g_layout.check)),
            static_cast<unsigned long long>(Rva(g_layout.copy)), static_cast<unsigned long long>(Rva(g_layout.grow)),
            static_cast<unsigned long long>(Rva(g_layout.rebuild)));
        if (g_index->Empty())
        {
            Log("idle: no mod has extender\\ability_passives.json grants; nothing hooked");
            _snprintf_s(detail, size, _TRUNCATE, "no grants; nothing hooked");
            return SOULASH_PLUGIN_STATUS_ACTIVE;
        }
        void* vtable = nullptr;
        if (g_extender->findRttiVtable(g_extender->pluginHandle, ".?AV?$ECStorage@UEffects@@@ASEngine@@", &vtable))
        {
            g_effectsStorageVtable = vtable;
        }
        vtable = nullptr;
        if (g_extender->findRttiVtable(g_extender->pluginHandle, ".?AUEffects@@", &vtable))
        {
            g_effectsComponentVtable = vtable;
        }
        if (g_effectsStorageVtable == nullptr || g_effectsComponentVtable == nullptr)
        {
            Log("inactive: RTTI of the Effects component not found; nothing hooked");
            _snprintf_s(detail, size, _TRUNCATE, "Effects RTTI not found; nothing hooked");
            return SOULASH_PLUGIN_STATUS_INACTIVE;
        }
        g_check = reinterpret_cast<CheckFn>(const_cast<unsigned char*>(g_layout.check));
        g_copy = reinterpret_cast<CopyFn>(const_cast<unsigned char*>(g_layout.copy));
        g_grow = reinterpret_cast<GrowFn>(const_cast<unsigned char*>(g_layout.grow));
        void* trampoline = nullptr;
        if (!g_extender->installDetourAuto(g_extender->pluginHandle, const_cast<unsigned char*>(g_layout.collector),
                reinterpret_cast<void*>(&CollectDetour), &trampoline))
        {
            Log("detour on the passive collector refused (see the diagnostics log)");
            _snprintf_s(detail, size, _TRUNCATE, "%s", g_startupReason.Last());
            return SOULASH_PLUGIN_STATUS_INACTIVE;
        }
        g_collectOriginal = reinterpret_cast<CollectFn>(trampoline);
        _snprintf_s(detail, size, _TRUNCATE, "mode=%s; %zu abilit%s granting %zu passive(s); collector hooked",
            g_active ? "active" : "log", g_index->Abilities(), g_index->Abilities() == 1 ? "y" : "ies", g_index->Grants());
        Log("active: game build %.8s, %s", g_extender->gameExecutableSha256[0] == '\0' ? "unknown " : g_extender->gameExecutableSha256,
            detail);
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
        Log("disabled: [AbilityPassives] Enabled=0 in %SAbilityPassives.ini; nothing hooked", extender->pluginDirectory);
        g_startupReason.End();
        soulash_plugins::ReportStatus(extender, SOULASH_PLUGIN_STATUS_DISABLED, "Enabled=0 in AbilityPassives.ini");
        return TRUE;
    }
    LoadRules();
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

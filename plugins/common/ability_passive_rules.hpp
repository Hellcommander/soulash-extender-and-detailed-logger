// Pure parts of the AbilityPassives plugin (docs/ability-passives.md): which
// abilities grant which passives while they are on an entity. No file-system or
// game access, so everything is unit-tested with synthetic JSON
// (tests/ability_passive_tests.inc).
//
// A mod lists its grants in <mod>\extender\ability_passives.json (a file the
// in-game editor never rewrites):
//
//   {
//     "grants": [
//       { "ability": "my_mod_battle_trance", "passives": ["my_mod_battle_trance_passive"] },
//       { "ability": "my_mod_rage_stack", "passives": ["my_mod_rage_passive"], "min_stacks": 3 }
//     ]
//   }
//
// `ability` is any ability id. The grant holds while that ability is one of the
// entity's active effects (a buff or debuff with a duration) or while the
// entity carries at least `min_stacks` (default 1) live stacks of it (a
// stacker). Each passive is an ordinary passive from some mod's passives.json:
// every passive effect the game knows (on_attack_cast, critical_damage,
// trigger_ability_on_cast, ...) then works for the length of the buff.
#pragma once

#include "conditions.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace soulash_plugins::ability_passives
{
    constexpr std::size_t MaximumPassivesPerGrant = 32;
    constexpr int MaximumMinStacks = 10000;

    struct Grant
    {
        std::string passive;
        int minStacks = 1;
        std::string mod;   // which mod declared it (for the log)
    };

    struct FileResult
    {
        unsigned int grants = 0;     // passive grants added
        unsigned int skipped = 0;    // malformed entries ignored
        std::vector<std::string> notes;
    };

    // Ability id -> the passives it grants. Grants from several mods for the
    // same ability add up; a repeated (ability, passive) pair keeps the lower
    // min_stacks.
    class Index
    {
    public:
        void Add(const std::string& ability, const Grant& grant)
        {
            std::vector<Grant>& list = m_grants[ability];
            for (Grant& existing : list)
            {
                if (existing.passive == grant.passive)
                {
                    if (grant.minStacks < existing.minStacks) existing.minStacks = grant.minStacks;
                    return;
                }
            }
            list.push_back(grant);
            ++m_count;
        }

        const std::vector<Grant>* Find(const char* ability) const
        {
            if (ability == nullptr || m_grants.empty()) return nullptr;
            const auto found = m_grants.find(ability);
            return found == m_grants.end() ? nullptr : &found->second;
        }

        bool Empty() const { return m_grants.empty(); }
        std::size_t Abilities() const { return m_grants.size(); }
        std::size_t Grants() const { return m_count; }
        const std::unordered_map<std::string, std::vector<Grant>>& All() const { return m_grants; }

    private:
        std::unordered_map<std::string, std::vector<Grant>> m_grants;
        std::size_t m_count = 0;
    };

    // Reads one ability_passives.json into `index`. False (with a reason) when
    // the text is not a JSON object with a `grants` array; bad entries inside
    // the array are skipped and noted.
    inline bool ParseFile(const std::string& text, const std::string& mod, Index& index, FileResult& result,
        std::string& error)
    {
        using soulash::conditions::Json;
        result = FileResult{};
        Json root;
        if (!soulash::conditions::ParseJson(text, root, error))
        {
            return false;
        }
        if (root.type != Json::Type::Object)
        {
            error = "not a JSON object";
            return false;
        }
        const Json* grants = root.Find("grants");
        if (grants == nullptr || grants->type != Json::Type::Array)
        {
            error = "no \"grants\" array";
            return false;
        }
        for (std::size_t i = 0; i < grants->items.size(); ++i)
        {
            const Json& entry = grants->items[i];
            const std::string where = "grants[" + std::to_string(i) + "]";
            if (entry.type != Json::Type::Object)
            {
                ++result.skipped;
                result.notes.push_back(where + ": not an object");
                continue;
            }
            const Json* ability = entry.Find("ability");
            if (ability == nullptr || ability->type != Json::Type::String || ability->text.empty())
            {
                ++result.skipped;
                result.notes.push_back(where + ": no string \"ability\"");
                continue;
            }
            int minStacks = 1;
            const Json* stacks = entry.Find("min_stacks");
            if (stacks != nullptr)
            {
                if (stacks->type != Json::Type::Number || stacks->number < 1 || stacks->number > MaximumMinStacks
                    || stacks->number != static_cast<double>(static_cast<int>(stacks->number)))
                {
                    ++result.skipped;
                    result.notes.push_back(where + ": \"min_stacks\" must be a whole number from 1 to 10000");
                    continue;
                }
                minStacks = static_cast<int>(stacks->number);
            }
            const Json* passives = entry.Find("passives");
            if (passives == nullptr || passives->type != Json::Type::Array || passives->items.empty()
                || passives->items.size() > MaximumPassivesPerGrant)
            {
                ++result.skipped;
                result.notes.push_back(where + ": \"passives\" must be an array of 1 to 32 passive ids");
                continue;
            }
            bool allStrings = true;
            for (const Json& passive : passives->items)
            {
                allStrings = allStrings && passive.type == Json::Type::String && !passive.text.empty();
            }
            if (!allStrings)
            {
                ++result.skipped;
                result.notes.push_back(where + ": every passive must be a non-empty string id");
                continue;
            }
            for (const Json& passive : passives->items)
            {
                Grant grant;
                grant.passive = passive.text;
                grant.minStacks = minStacks;
                grant.mod = mod;
                index.Add(ability->text, grant);
                ++result.grants;
            }
        }
        return true;
    }

    // Whether a grant holds for an entity, given whether the ability is one of
    // its active effects and how many live stacks of it the entity carries.
    inline bool Holds(const Grant& grant, bool activeEffect, int liveStacks)
    {
        return activeEffect || liveStacks >= grant.minStacks;
    }
}

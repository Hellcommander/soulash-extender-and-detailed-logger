// Pure parts of the MagicScaling plugin (docs/magic-scaling.md): which
// abilities opt in. No file-system or game access, so everything is unit-tested
// with synthetic JSON (tests/magic_scaling_tests.inc).
//
// An ability opts in with keys in its `effects` map, next to the plain value
// the game itself uses:
//
//   "effects": { "bleed": 15, "bleed_magic": 1, "knockback": 2, "knockback_magic": 1 }
//
// The plain game parses an unknown effects key into a "none" row (effect id 0,
// value 0), so the ability keeps working unchanged without the extender; with
// it, the caster's Magic Power replaces Strength in that ability's bleed
// (bleed = value + bonus + MagicPower - Endurance/2) and in its knockback
// collision damage ((MagicPower - Endurance) * k * percent).
// A key is on when its value is a non-zero number or true.
#pragma once

#include "conditions.hpp"

#include <cstdint>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

namespace soulash_plugins::magic_scaling
{
    enum Flag : std::uint8_t
    {
        BleedMagic = 1,
        KnockbackMagic = 2,
    };

    constexpr char BleedKey[] = "bleed_magic";
    constexpr char KnockbackKey[] = "knockback_magic";

    struct AbilityFlags
    {
        std::string id;
        std::uint8_t flags = 0;
    };

    inline bool KeyOn(const soulash::conditions::Json* value)
    {
        if (value == nullptr) return false;
        if (value->type == soulash::conditions::Json::Type::Bool) return value->boolean;
        if (value->type == soulash::conditions::Json::Type::Number) return value->number != 0;
        return false;
    }

    // Reads one ability file. Returns false (with a reason) when the text is not
    // an ability object with a string id; an ability without the keys is fine
    // and yields flags == 0.
    inline bool ParseAbility(const std::string& text, AbilityFlags& out, std::string& error)
    {
        using soulash::conditions::Json;
        out = AbilityFlags{};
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
        const Json* id = root.Find("id");
        if (id == nullptr || id->type != Json::Type::String || id->text.empty())
        {
            error = "no string \"id\"";
            return false;
        }
        out.id = id->text;
        const Json* effects = root.Find("effects");
        if (effects != nullptr && effects->type == Json::Type::Object)
        {
            if (KeyOn(effects->Find(BleedKey))) out.flags |= BleedMagic;
            if (KeyOn(effects->Find(KnockbackKey))) out.flags |= KnockbackMagic;
        }
        return true;
    }

    // Ability id -> flags. Later files replace earlier ones for the same id
    // (load a mod's extender variant after its base file).
    class Index
    {
    public:
        void Set(const AbilityFlags& ability)
        {
            if (ability.flags == 0)
            {
                m_flags.erase(ability.id);
            }
            else
            {
                m_flags[ability.id] = ability.flags;
            }
        }

        std::uint8_t Flags(const char* id) const
        {
            if (id == nullptr || m_flags.empty()) return 0;
            const auto found = m_flags.find(id);
            return found == m_flags.end() ? 0 : found->second;
        }

        std::size_t Count(Flag flag) const
        {
            std::size_t count = 0;
            for (const auto& entry : m_flags)
            {
                if ((entry.second & flag) != 0) ++count;
            }
            return count;
        }

        bool Empty() const { return m_flags.empty(); }

    private:
        std::unordered_map<std::string, std::uint8_t> m_flags;
    };

    // The Strength value a hooked Strength(caster) call should return.
    inline int ScaledStat(bool active, int strength, int magicPower)
    {
        return active ? magicPower : strength;
    }

    struct CollisionRule
    {
        std::string stacker;
        double bonusPerStack = 0.0;
        unsigned int maxStacks = 0;
    };

    inline bool ParseCollisionRule(const std::string& text, CollisionRule& rule, std::string& error)
    {
        using soulash::conditions::Json;
        Json root;
        if (!soulash::conditions::ParseJson(text, root, error)) return false;
        const auto* spec = root.Find("spec");
        const auto* id = root.Find("stacker");
        const auto* rate = root.Find("bonus_per_stack");
        const auto* cap = root.Find("max_stacks");
        if (root.type != Json::Type::Object || root.members.size() != 4
            || !spec || spec->type != Json::Type::Number || spec->number != 1
            || !id || id->type != Json::Type::String || id->text.empty() || id->text.size() > 128
            || !rate || rate->type != Json::Type::Number || !(rate->number > 0 && rate->number <= 1)
            || !cap || cap->type != Json::Type::Number || !(cap->number >= 1 && cap->number <= 100)
            || std::trunc(cap->number) != cap->number)
        {
            error = "expected spec 1, stacker id, bonus_per_stack in (0,1], and integer max_stacks in [1,100]";
            return false;
        }
        rule = {id->text, rate->number, static_cast<unsigned int>(cap->number)};
        return true;
    }

    inline double CollisionBonus(const CollisionRule& rule, double stacks)
    {
        if (!(stacks > 0)) return 0.0;
        return (stacks < rule.maxStacks ? stacks : rule.maxStacks) * rule.bonusPerStack;
    }

    inline float ScaleCollisionDamage(float damage, double bonus)
    {
        if (!(damage > 0) || !std::isfinite(damage) || !(bonus > 0)) return damage;
        const float scaled = static_cast<float>(static_cast<double>(damage) * (1.0 + bonus));
        return std::isfinite(scaled) ? scaled : damage;
    }

    struct SummonPowerRule
    {
        std::string passive;
        std::vector<std::string> holderTags;
        std::unordered_map<std::string, int> summons;
    };

    inline bool ParseSummonPowerRules(const std::string& text, std::vector<SummonPowerRule>& out, std::string& error)
    {
        using soulash::conditions::Json;
        Json root;
        if (!soulash::conditions::ParseJson(text, root, error)) return false;
        const auto* spec = root.Find("spec");
        const auto* rules = root.Find("rules");
        error = "expected spec 1 and up to 32 passive rules with holder_tags and summons";
        if (root.type != Json::Type::Object || root.members.size() != 2
            || !spec || spec->type != Json::Type::Number || spec->number != 1
            || !rules || rules->type != Json::Type::Array || rules->items.empty() || rules->items.size() > 32) return false;
        auto id = [](const Json* v) { return v && v->type == Json::Type::String && !v->text.empty() && v->text.size() < 128; };
        std::vector<SummonPowerRule> result;
        for (const auto& row : rules->items)
        {
            const auto* passive = row.Find("passive");
            const auto* tags = row.Find("holder_tags");
            const auto* summons = row.Find("summons");
            if (row.type != Json::Type::Object || row.members.size() != 3 || !id(passive)
                || !tags || tags->type != Json::Type::Array || tags->items.empty() || tags->items.size() > 16
                || !summons || summons->type != Json::Type::Object || summons->members.empty()
                || summons->members.size() > 64) return false;
            SummonPowerRule rule;
            rule.passive = passive->text;
            for (const auto& tag : tags->items)
            {
                if (!id(&tag)) return false;
                rule.holderTags.push_back(tag.text);
            }
            for (const auto& [entity, bonus] : summons->members)
            {
                if (entity.empty() || entity.size() >= 128 || bonus.type != Json::Type::Number
                    || !(bonus.number >= 1 && bonus.number <= 100)
                    || std::trunc(bonus.number) != bonus.number) return false;
                rule.summons.emplace(entity, static_cast<int>(bonus.number));
            }
            result.push_back(std::move(rule));
        }
        out = std::move(result);
        error.clear();
        return true;
    }

    constexpr int MaximumSummonPowerBonus = 1000;

    inline int SummonPowerBonus(const std::unordered_map<std::string, int>& rates,
        const std::unordered_map<std::string, unsigned int>& counts)
    {
        std::int64_t bonus = 0;
        for (const auto& [entity, rate] : rates)
        {
            const auto count = counts.find(entity);
            if (count != counts.end()) bonus += static_cast<std::int64_t>(rate) * count->second;
            if (bonus >= MaximumSummonPowerBonus) return MaximumSummonPowerBonus;
        }
        return static_cast<int>(bonus);
    }
}

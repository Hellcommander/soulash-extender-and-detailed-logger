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
#include <string>
#include <unordered_map>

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
}

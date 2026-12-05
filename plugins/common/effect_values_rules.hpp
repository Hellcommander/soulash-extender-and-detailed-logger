// Pure parts of the EffectValues plugin (docs/effect-values.md): an ability's
// own secondary_value / third_value per effect, the two extra values the game
// otherwise reads only from socketed amplifiers (and stackers). No file-system
// or game access, so everything is unit-tested (tests/effect_values_tests.inc).
//
// A mod writes them in <mod>\extender\ability_values.json (a file the in-game
// editor never rewrites, and no clash if the game later accepts the keys in
// ability files itself), in the same shape as an amplifier bonus:
//
//   {
//     "abilities": {
//       "my_mod_blood_drain": {
//         "consume_tick_damage": { "secondary_value": "heal", "third_value": 0.25 }
//       },
//       "my_mod_ice_ward": { "resistance": { "secondary_value": "frost" } },
//       "my_mod_frozen_heart": { "effect_per_stack": { "secondary_value": "stun", "third_value": 0.04 } }
//     }
//   }
//
// The ability must still carry the effect itself in its `effects`; these
// values only complete it. A socketed amplifier that sets the same value wins.
//
// Encodings below are the game's own (build 526b6ab4, secondary parser
// 0x428740, third parser 0x429350): each value is stored as 32 raw bits.
#pragma once

#include "conditions.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace soulash_plugins::effect_values
{
    enum class Encoding : std::uint8_t
    {
        Float,        // a number, stored as float bits
        Int,          // a whole number
        DamageType,   // physical fire frost electricity death nature acid holy true -> 0..9
        Target,       // an ability target ("self" = 5, ...) or its number
        TickKind,     // "heal" -> 4, "damage" -> 10
        EffectName,   // another ability effect key ("bleed", "stun", ...) -> its effect id
    };

    struct SecondarySpec
    {
        const char* effect;
        int id;
        Encoding encoding;
    };

    // The effects whose secondary_value the game parses for amplifiers.
    constexpr SecondarySpec SecondaryEffects[] = {
        {"increase_effect", 0x41, Encoding::Float},
        {"vulnerable", 0x42, Encoding::Target},
        {"resistance", 0x0D, Encoding::DamageType},
        {"resistance_percent", 0x49, Encoding::DamageType},
        {"consume_tick_damage", 0x3F, Encoding::TickKind},
        {"thorns", 0x46, Encoding::Int},
        {"distance_damage", 0x57, Encoding::Int},
        {"magic_deflection", 0x47, Encoding::Int},
        {"pull_target", 0x48, Encoding::Int},
        {"repeat_ability_second_weapon", 0x4A, Encoding::Float},
        {"damage_bonus_percent", 0x40, Encoding::EffectName},
        {"stacker_to_dot", 0x68, Encoding::EffectName},
        {"effect_per_stack", 0x66, Encoding::EffectName},
        {"magic_power_per_entity", 0x52, Encoding::Int},
        {"magic_power_per_tag", 0x6B, Encoding::Int},
        {"stacker", 0x64, Encoding::Int},
        {"turn_damage_to_stacks", 0x67, Encoding::Float},
    };

    struct ThirdSpec
    {
        const char* effect;
        int id;
    };

    // The effects whose third_value (a number) the game parses.
    constexpr ThirdSpec ThirdEffects[] = {
        {"consume_tick_damage", 0x3F},
        {"effect_per_stack", 0x66},
    };

    // Ability effect key -> effect id (the game's effect enum; the ids the
    // EffectName secondaries resolve to, e.g. bleed 0x2E, burn 0x24,
    // poison_effect 0x1B, burning_light 0x6F as in the game's own parser).
    struct EffectId
    {
        const char* name;
        int id;
    };
    constexpr EffectId EffectIds[] = {
        {"light_source", 1}, {"bleed_per_damage", 2}, {"full_vision", 3}, {"heal", 4}, {"fear", 6},
        {"movement_speed", 7}, {"sense", 8}, {"damage_weapon", 9}, {"damage", 10}, {"damage_type", 11},
        {"damage_bonus", 12}, {"resistance", 13}, {"immobilize", 14}, {"aoe_range", 15}, {"aoe_shape", 16},
        {"aoe_break", 17}, {"break_armor", 19}, {"charge", 21}, {"disadvantage", 22}, {"knockback", 23},
        {"lunge", 24}, {"rollback", 25}, {"pierce", 26}, {"poison_effect", 27}, {"chain", 28}, {"hide", 29},
        {"disarm", 30}, {"trade_places", 31}, {"regeneration", 32}, {"hit_self", 33}, {"damage_reduce", 34},
        {"damage_reduce_percent", 35}, {"burn", 36}, {"damage_as_life", 37}, {"corrupt", 38}, {"stun", 39},
        {"power_up", 40}, {"challenge", 41}, {"deflection", 42}, {"neutralize", 44}, {"hide_health", 45},
        {"bleed", 46}, {"revenge_counter", 47}, {"strength", 48}, {"endurance", 49}, {"dexterity", 50},
        {"intelligence", 51}, {"willpower", 52}, {"hit_chance", 53}, {"parry_chance", 54}, {"stamina", 55},
        {"silence", 56}, {"summon_count", 58}, {"sight", 59}, {"construct_item_cost", 60}, {"ally_command", 61},
        {"reset_cooldown_on_kill", 62}, {"damage_bonus_percent", 64}, {"increase_effect", 65}, {"vulnerable", 66},
        {"knockback_damage_percent", 67}, {"burn_stamina", 68}, {"health_for_stamina", 69}, {"thorns", 70},
        {"magic_deflection", 71}, {"pull_target", 72}, {"resistance_percent", 73},
        {"repeat_ability_second_weapon", 74}, {"damage_on_missing_health", 75}, {"attack_speed", 76},
        {"damage_on_missing_stamina", 77}, {"increase_target_cooldown", 78}, {"clear_cooldowns", 79},
        {"magic_power_damage", 80}, {"weapon_damage_to_magic", 81}, {"always_hit", 83},
        {"critical_hit_chance", 84}, {"ability_can_crit", 85}, {"magic_to_weapon_damage", 86},
        {"distance_damage", 87}, {"skill_level_damage", 88}, {"remove_on_next_ability", 89}, {"move_to_side", 90},
        {"ability_damage_multiplier", 91}, {"ignore_party", 92}, {"copy_to_party", 93},
        {"reduce_random_cooldown", 94}, {"dmg_on_cooldown", 95}, {"dmg_per_companion", 96},
        {"damage_from_thorns", 97}, {"cast_heals", 98}, {"stacker", 100}, {"frostbite", 101},
        {"effect_per_stack", 102}, {"turn_damage_to_stacks", 103}, {"stacker_to_dot", 104}, {"stacker_count", 105},
        {"damage_per_stacks", 106}, {"fertility", 109}, {"burning_light", 111}, {"stamina_regen", 112},
        {"magic_power", 113}, {"damage_to_bloodlust", 114}, {"damage_receive_bonus_percent", 115},
    };

    constexpr const char* DamageTypes[] = {"physical", "fire", "frost", "electricity", "death", "nature", "acid",
        "holy", "", "true"};   // index 8 is the game's "None"

    struct NamedValue
    {
        const char* name;
        int value;
    };
    constexpr NamedValue Targets[] = {{"none", 0}, {"any", 1}, {"tile", 2}, {"item", 3}, {"health", 4}, {"self", 5},
        {"random", 18}};

    inline const SecondarySpec* FindSecondary(const std::string& effect)
    {
        for (const SecondarySpec& spec : SecondaryEffects)
        {
            if (effect == spec.effect) return &spec;
        }
        return nullptr;
    }

    inline const ThirdSpec* FindThird(const std::string& effect)
    {
        for (const ThirdSpec& spec : ThirdEffects)
        {
            if (effect == spec.effect) return &spec;
        }
        return nullptr;
    }

    inline std::uint32_t FloatBits(double value)
    {
        const float f = static_cast<float>(value);
        std::uint32_t bits;
        std::memcpy(&bits, &f, sizeof(bits));
        return bits;
    }

    // JSON value -> the 32 raw bits the game stores. False (with a reason)
    // when the value does not fit the effect's encoding.
    inline bool EncodeSecondary(Encoding encoding, const soulash::conditions::Json& value, std::uint32_t& out,
        std::string& error)
    {
        using soulash::conditions::Json;
        const bool isNumber = value.type == Json::Type::Number;
        const bool isWhole = isNumber && value.number == static_cast<double>(static_cast<long long>(value.number))
            && value.number >= -2147483648.0 && value.number <= 2147483647.0;
        switch (encoding)
        {
        case Encoding::Float:
            if (!isNumber) { error = "expects a number"; return false; }
            out = FloatBits(value.number);
            return true;
        case Encoding::Int:
            if (!isWhole) { error = "expects a whole number"; return false; }
            out = static_cast<std::uint32_t>(static_cast<std::int32_t>(value.number));
            return true;
        case Encoding::DamageType:
            if (value.type == Json::Type::String)
            {
                for (std::uint32_t i = 0; i < sizeof(DamageTypes) / sizeof(DamageTypes[0]); ++i)
                {
                    if (DamageTypes[i][0] != '\0' && value.text == DamageTypes[i]) { out = i; return true; }
                }
            }
            error = "expects a damage type (physical, fire, frost, electricity, death, nature, acid, holy, true)";
            return false;
        case Encoding::Target:
            if (isWhole && value.number >= 0) { out = static_cast<std::uint32_t>(value.number); return true; }
            if (value.type == Json::Type::String)
            {
                for (const NamedValue& target : Targets)
                {
                    if (value.text == target.name) { out = static_cast<std::uint32_t>(target.value); return true; }
                }
            }
            error = "expects an ability target (self, any, tile, item, health, random) or its number";
            return false;
        case Encoding::TickKind:
            if (value.type == Json::Type::String && value.text == "heal") { out = 4; return true; }
            if (value.type == Json::Type::String && value.text == "damage") { out = 10; return true; }
            error = "expects \"heal\" or \"damage\"";
            return false;
        case Encoding::EffectName:
            if (value.type == Json::Type::String)
            {
                for (const EffectId& effect : EffectIds)
                {
                    if (value.text == effect.name) { out = static_cast<std::uint32_t>(effect.id); return true; }
                }
            }
            error = "expects an ability effect key (bleed, burn, poison_effect, stun, fear, frostbite, ...)";
            return false;
        }
        error = "unknown encoding";
        return false;
    }

    // One ability's values: effect id -> raw bits.
    struct AbilityValues
    {
        std::unordered_map<int, std::uint32_t> secondary;
        std::unordered_map<int, std::uint32_t> third;
    };

    struct FileResult
    {
        unsigned int abilities = 0;
        unsigned int values = 0;
        unsigned int skipped = 0;
        std::vector<std::string> notes;
    };

    // Ability id -> values. A later file replaces single values of an earlier
    // one (load order = mods folder order).
    class Index
    {
    public:
        AbilityValues& At(const std::string& ability) { return m_abilities[ability]; }

        const AbilityValues* Find(const char* ability) const
        {
            if (ability == nullptr || m_abilities.empty()) return nullptr;
            const auto found = m_abilities.find(ability);
            return found == m_abilities.end() ? nullptr : &found->second;
        }

        // The raw value, or false when the ability has none for that effect.
        bool Secondary(const char* ability, int effect, std::uint32_t& out) const
        {
            const AbilityValues* values = Find(ability);
            if (values == nullptr) return false;
            const auto found = values->secondary.find(effect);
            if (found == values->secondary.end()) return false;
            out = found->second;
            return true;
        }

        bool Third(const char* ability, int effect, std::uint32_t& out) const
        {
            const AbilityValues* values = Find(ability);
            if (values == nullptr) return false;
            const auto found = values->third.find(effect);
            if (found == values->third.end()) return false;
            out = found->second;
            return true;
        }

        bool Empty() const { return m_abilities.empty(); }
        std::size_t Abilities() const { return m_abilities.size(); }
        std::size_t CountSecondary() const
        {
            std::size_t n = 0;
            for (const auto& entry : m_abilities) n += entry.second.secondary.size();
            return n;
        }
        std::size_t CountThird() const
        {
            std::size_t n = 0;
            for (const auto& entry : m_abilities) n += entry.second.third.size();
            return n;
        }

    private:
        std::unordered_map<std::string, AbilityValues> m_abilities;
    };

    // Reads one ability_values.json into `index`. False (with a reason) when
    // the text is not a JSON object with an `abilities` object; bad values
    // inside are skipped and noted.
    inline bool ParseFile(const std::string& text, Index& index, FileResult& result, std::string& error)
    {
        using soulash::conditions::Json;
        result = FileResult{};
        Json root;
        if (!soulash::conditions::ParseJson(text, root, error)) return false;
        if (root.type != Json::Type::Object)
        {
            error = "not a JSON object";
            return false;
        }
        const Json* abilities = root.Find("abilities");
        if (abilities == nullptr || abilities->type != Json::Type::Object)
        {
            error = "no \"abilities\" object";
            return false;
        }
        for (const auto& [abilityId, effects] : abilities->members)
        {
            if (abilityId.empty() || effects.type != Json::Type::Object)
            {
                ++result.skipped;
                result.notes.push_back("'" + abilityId + "': not an object of effects");
                continue;
            }
            bool any = false;
            for (const auto& [effect, values] : effects.members)
            {
                const std::string where = abilityId + "." + effect;
                if (values.type != Json::Type::Object)
                {
                    ++result.skipped;
                    result.notes.push_back(where + ": not an object with secondary_value / third_value");
                    continue;
                }
                const Json* secondary = values.Find("secondary_value");
                const Json* third = values.Find("third_value");
                if (secondary == nullptr && third == nullptr)
                {
                    ++result.skipped;
                    result.notes.push_back(where + ": neither secondary_value nor third_value");
                    continue;
                }
                if (secondary != nullptr)
                {
                    const SecondarySpec* spec = FindSecondary(effect);
                    std::uint32_t raw = 0;
                    std::string reason;
                    if (spec == nullptr)
                    {
                        ++result.skipped;
                        result.notes.push_back(where + ": the game reads no secondary_value for this effect");
                    }
                    else if (!EncodeSecondary(spec->encoding, *secondary, raw, reason))
                    {
                        ++result.skipped;
                        result.notes.push_back(where + ".secondary_value: " + reason);
                    }
                    else
                    {
                        index.At(abilityId).secondary[spec->id] = raw;
                        ++result.values;
                        any = true;
                    }
                }
                if (third != nullptr)
                {
                    const ThirdSpec* spec = FindThird(effect);
                    if (spec == nullptr)
                    {
                        ++result.skipped;
                        result.notes.push_back(where + ": the game reads no third_value for this effect");
                    }
                    else if (third->type != Json::Type::Number)
                    {
                        ++result.skipped;
                        result.notes.push_back(where + ".third_value: expects a number");
                    }
                    else
                    {
                        index.At(abilityId).third[spec->id] = FloatBits(third->number);
                        ++result.values;
                        any = true;
                    }
                }
            }
            if (any) ++result.abilities;
        }
        return true;
    }

    // The getter's answer: the amplifier's value when it gave one (non-zero:
    // the game itself treats 0 as "none"), else the ability's own.
    inline std::uint32_t Merge(std::uint32_t fromAmplifier, bool hasOwn, std::uint32_t own)
    {
        return fromAmplifier != 0 || !hasOwn ? fromAmplifier : own;
    }
}

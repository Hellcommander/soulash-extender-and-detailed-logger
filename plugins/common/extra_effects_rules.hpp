// Pure parts of the ExtraEffects plugin (docs/extra-effects.md): effect keys
// the game does not know, made to work. No file-system or game access, so
// everything is unit-tested (tests/extra_effects_tests.inc).
//
// Aliases (applied while the game parses abilities, amplifiers and stackers):
//   "critical_hit": x                         -> "critical_hit_chance": x
//   "slow": x                                 -> "movement_speed": x (positive = slower; haste is negative)
//   {"effect": "target_resistance", "value": "<damage type>", "secondary_value": x}
//                                             -> resistance_percent x against <damage type>
//
// New mechanics (on a real cast, never on a queued / triggered one):
//   "repeat_chance": x                        -> chance x to cast the ability once more
//   "apply_chance": "cast_ability_on_hit:<id>" with chance as secondary_value
//                                             -> chance to cast <id> (aimed by its own target field)
// In an ability's `effects` they read
//   "repeat_chance": 0.05,
//   "apply_chance": { "value": "cast_ability_on_hit:core_2_overload", "secondary_value": 0.25 }
// (the plain game turns both unknown keys into empty rows without reading
// their values); in an amplifier they are ordinary bonus rows. An ability's own
// values and those of its socketed amplifiers add up.
//
// Several stackers and triggers in one ability (ability `effects` only):
//   "stacker_target": "self"                  -> the ability's own stacker (stacker /
//                                                effects_keys.stacker + stacker_count) goes to
//                                                the caster instead of its targets
//   "stackers": [{"stacker": id, "count": n, "target": "self" | "target", "chance": p}, ...]
//                                             -> more stackers, each with its own target
//   "triggers": [{"ability": id, "chance": p} | "<id>", ...], "trigger_ability": "<id>" | [...]
//                                             -> more abilities cast (aimed by their own target field)
//   "apply_chance" may also be a list.
// Stackers apply on every successful cast (queued ones too, like the native
// stacker). Triggers and apply_chance fire on queued casts too (abilities cast
// by a trigger or an ability stacker), up to MaximumChainCasts per caster
// between its own casts; repeat_chance only on real casts.
#pragma once

#include "conditions.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace soulash_plugins::extra_effects
{
    // ---- aliases --------------------------------------------------------------
    enum class AliasKind : std::uint8_t
    {
        None,
        Rename,             // same value, real key
        SwapWithSecondary,  // value <-> secondary_value, real key (amplifier / stacker rows)
    };

    struct Alias
    {
        AliasKind kind = AliasKind::None;
        const char* target = "";
    };

    inline Alias AliasFor(const char* key)
    {
        if (key == nullptr) return {};
        const std::string name = key;
        if (name == "critical_hit") return {AliasKind::Rename, "critical_hit_chance"};
        if (name == "slow") return {AliasKind::Rename, "movement_speed"};
        if (name == "target_resistance") return {AliasKind::SwapWithSecondary, "resistance_percent"};
        return {};
    }

    // ---- chance effects -------------------------------------------------------
    constexpr char CastOnHitPrefix[] = "cast_ability_on_hit:";
    constexpr double MaximumChance = 1.0;

    struct Apply
    {
        std::string ability;   // cast like a trigger; its own target field aims it
        double chance = 1.0;
    };

    enum class StackTarget : std::uint8_t
    {
        Self,     // the caster
        Target,   // the caster's current target
    };

    constexpr int MaximumStackCount = 1000;
    constexpr std::size_t MaximumListEntries = 16;

    struct Stack
    {
        std::string stacker;
        int count = 1;
        StackTarget target = StackTarget::Target;
        double chance = 1.0;
    };

    struct Chances
    {
        double repeat = 0.0;
        std::vector<Apply> applies;
        std::vector<Stack> stacks;
        std::vector<std::string> suppress;   // own stacker ids the engine must not put on the targets
        std::vector<std::string> clearSelfStackers;
        std::string timedCleanseStacker;
        std::vector<std::string> clearTimedAbilities;
        bool endSelfTransformation = false;
        // Summons this ability creates get floor(caster's Magic Power * summonRatio)
        // stacks of summonStacker (ability files only).
        std::string summonStacker;
        double summonRatio = 1.0;

        bool Empty() const
        {
            return repeat <= 0.0 && applies.empty() && stacks.empty() && suppress.empty()
                && clearSelfStackers.empty() && clearTimedAbilities.empty()
                && !endSelfTransformation && summonStacker.empty();
        }
        bool CastsSomething() const { return repeat > 0.0 || !applies.empty(); }
    };

    inline double ClampChance(double value)
    {
        if (!(value > 0.0)) return 0.0;
        return value > MaximumChance ? MaximumChance : value;
    }

    // "cast_ability_on_hit:<id>" -> id, or empty.
    inline std::string CastOnHitTarget(const std::string& value)
    {
        const std::size_t prefix = sizeof(CastOnHitPrefix) - 1;
        if (value.size() <= prefix || value.compare(0, prefix, CastOnHitPrefix) != 0) return {};
        return value.substr(prefix);
    }

    // One apply_chance: value (string) + optional chance. False with a reason.
    inline bool ReadApply(const soulash::conditions::Json& value, const soulash::conditions::Json* chance, Apply& out,
        std::string& error)
    {
        using soulash::conditions::Json;
        if (value.type != Json::Type::String)
        {
            error = "apply_chance value must be \"cast_ability_on_hit:<ability id>\"";
            return false;
        }
        out.ability = CastOnHitTarget(value.text);
        if (out.ability.empty())
        {
            error = "apply_chance value must be \"cast_ability_on_hit:<ability id>\" (got \"" + value.text + "\")";
            return false;
        }
        out.chance = 1.0;
        if (chance != nullptr)
        {
            if (chance->type != Json::Type::Number || !(chance->number > 0.0))
            {
                error = "apply_chance chance (secondary_value) must be a number above 0";
                return false;
            }
            out.chance = ClampChance(chance->number);
        }
        return true;
    }

    inline const char* StackTargetName(StackTarget target)
    {
        return target == StackTarget::Self ? "self" : "target";
    }

    // "self" / "caster" -> Self; "target" / "targets" / "enemy" / "actor" -> Target.
    inline bool ReadStackTarget(const std::string& text, StackTarget& out)
    {
        if (text == "self" || text == "caster")
        {
            out = StackTarget::Self;
            return true;
        }
        if (text == "target" || text == "targets" || text == "enemy" || text == "actor")
        {
            out = StackTarget::Target;
            return true;
        }
        return false;
    }

    inline bool ReadChance(const soulash::conditions::Json* chance, double& out, std::string& error)
    {
        using soulash::conditions::Json;
        out = 1.0;
        if (chance == nullptr) return true;
        if (chance->type != Json::Type::Number || !(chance->number > 0.0))
        {
            error = "\"chance\" must be a number above 0";
            return false;
        }
        out = ClampChance(chance->number);
        return true;
    }

    // One "stackers" entry.
    inline bool ReadStack(const soulash::conditions::Json& entry, Stack& out, std::string& error)
    {
        using soulash::conditions::Json;
        out = Stack{};
        if (entry.type != Json::Type::Object)
        {
            error = "a \"stackers\" entry must be an object {\"stacker\": id, \"count\": n, \"target\": \"self\" | \"target\"}";
            return false;
        }
        const Json* stacker = entry.Find("stacker");
        if (stacker == nullptr || stacker->type != Json::Type::String || stacker->text.empty())
        {
            error = "a \"stackers\" entry needs a string \"stacker\"";
            return false;
        }
        out.stacker = stacker->text;
        if (const Json* count = entry.Find("count"))
        {
            if (count->type != Json::Type::Number || count->number < 1 || count->number > MaximumStackCount
                || count->number != static_cast<double>(static_cast<int>(count->number)))
            {
                error = out.stacker + ": \"count\" must be a whole number from 1 to 1000";
                return false;
            }
            out.count = static_cast<int>(count->number);
        }
        if (const Json* target = entry.Find("target"))
        {
            if (target->type != Json::Type::String || !ReadStackTarget(target->text, out.target))
            {
                error = out.stacker + ": \"target\" must be \"self\" or \"target\"";
                return false;
            }
        }
        if (!ReadChance(entry.Find("chance"), out.chance, error))
        {
            error = out.stacker + ": " + error;
            return false;
        }
        return true;
    }

    // One "triggers" entry: "<id>" or {"ability": id, "chance": p}.
    inline bool ReadTrigger(const soulash::conditions::Json& entry, Apply& out, std::string& error)
    {
        using soulash::conditions::Json;
        out = Apply{};
        if (entry.type == Json::Type::String && !entry.text.empty())
        {
            out.ability = entry.text;
            return true;
        }
        const Json* ability = entry.type == Json::Type::Object ? entry.Find("ability") : nullptr;
        if (ability == nullptr || ability->type != Json::Type::String || ability->text.empty())
        {
            error = "a trigger must be an ability id or {\"ability\": id, \"chance\": p}";
            return false;
        }
        out.ability = ability->text;
        if (!ReadChance(entry.Find("chance"), out.chance, error))
        {
            error = out.ability + ": " + error;
            return false;
        }
        return true;
    }

    // An ability's own stacker id: effects.stacker or effects_keys.stacker (string).
    inline std::string OwnStacker(const soulash::conditions::Json& root, const soulash::conditions::Json& effects)
    {
        using soulash::conditions::Json;
        const Json* own = effects.Find("stacker");
        if (own != nullptr && own->type == Json::Type::String && !own->text.empty()) return own->text;
        const Json* keys = root.Find("effects_keys");
        own = keys != nullptr && keys->type == Json::Type::Object ? keys->Find("stacker") : nullptr;
        if (own != nullptr && own->type == Json::Type::String && !own->text.empty()) return own->text;
        return {};
    }

    struct Parsed
    {
        std::string id;
        Chances chances;
        std::vector<std::string> notes;
    };

    // An ability file: `effects.repeat_chance` / `effects.apply_chance`. False
    // when the text is not an ability object with a string id.
    inline bool ParseAbility(const std::string& text, Parsed& out, std::string& error)
    {
        using soulash::conditions::Json;
        out = Parsed{};
        Json root;
        if (!soulash::conditions::ParseJson(text, root, error)) return false;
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
        if (effects == nullptr || effects->type != Json::Type::Object) return true;
        const Json* abilityTarget = root.Find("target");
        const bool self = abilityTarget && abilityTarget->type == Json::Type::String && abilityTarget->text == "self";
        const auto validIds = [](const Json* list)
        {
            if (!list || list->type != Json::Type::Array || list->items.empty()
                || list->items.size() > MaximumListEntries) return false;
            for (const Json& item : list->items)
                if (item.type != Json::Type::String || item.text.empty() || item.text.size() > 128) return false;
            return true;
        };
        if (const Json* clear = effects->Find("clear_self_stackers"))
        {
            if (!self || !validIds(clear))
                out.notes.push_back(out.id + ": clear_self_stackers requires a self ability and 1..16 stacker ids");
            else
                for (const Json& item : clear->items) out.chances.clearSelfStackers.push_back(item.text);
        }
        if (const Json* clear = effects->Find("clear_timed_on_stacker"))
        {
            const Json* keys = root.Find("effects_keys");
            const Json* stacker = keys ? keys->Find("stacker") : nullptr;
            const Json* count = effects->Find("stacker_count");
            if (!stacker || stacker->type != Json::Type::String || stacker->text.empty() || stacker->text.size() > 128
                || !count || count->type != Json::Type::Number || count->number < 1 || !validIds(clear))
                out.notes.push_back(out.id + ": clear_timed_on_stacker requires a native stacker and 1..16 timed ability ids");
            else
            {
                out.chances.timedCleanseStacker = stacker->text;
                for (const Json& item : clear->items) out.chances.clearTimedAbilities.push_back(item.text);
            }
        }
        if (const Json* end = effects->Find("end_self_transformation"))
        {
            if (!self || end->type != Json::Type::Bool || !end->boolean)
                out.notes.push_back(out.id + ": end_self_transformation requires true on a self ability");
            else
                out.chances.endSelfTransformation = true;
        }
        if (const Json* repeat = effects->Find("repeat_chance"))
        {
            if (repeat->type == Json::Type::Number && repeat->number > 0.0)
                out.chances.repeat = ClampChance(repeat->number);
            else
                out.notes.push_back(out.id + ": repeat_chance must be a number above 0");
        }
        if (const Json* apply = effects->Find("apply_chance"))
        {
            const auto readOne = [&](const Json& item)
            {
                Apply entry;
                std::string reason;
                const bool ok = item.type == Json::Type::Object
                    ? (item.Find("value") != nullptr
                          && ReadApply(*item.Find("value"), item.Find("secondary_value"), entry, reason))
                    : ReadApply(item, nullptr, entry, reason);
                if (ok)
                    out.chances.applies.push_back(entry);
                else
                    out.notes.push_back(out.id + ": " + (reason.empty() ? "apply_chance needs a \"value\"" : reason));
            };
            if (apply->type == Json::Type::Array)
            {
                for (std::size_t i = 0; i < apply->items.size() && i < MaximumListEntries; ++i) readOne(apply->items[i]);
            }
            else
            {
                readOne(*apply);
            }
        }

        // ---- several stackers and triggers ---------------------------------------
        if (const Json* target = effects->Find("stacker_target"))
        {
            StackTarget where = StackTarget::Target;
            if (target->type != Json::Type::String || !ReadStackTarget(target->text, where))
            {
                out.notes.push_back(out.id + ": stacker_target must be \"self\" or \"target\"");
            }
            else if (where == StackTarget::Self)
            {
                const std::string own = OwnStacker(root, *effects);
                if (own.empty())
                {
                    out.notes.push_back(out.id + ": stacker_target \"self\" but the ability has no string stacker");
                }
                else
                {
                    Stack stack;
                    stack.stacker = own;
                    stack.target = StackTarget::Self;
                    const Json* count = effects->Find("stacker_count");
                    if (count != nullptr && count->type == Json::Type::Number && count->number >= 1)
                    {
                        stack.count = count->number > MaximumStackCount ? MaximumStackCount : static_cast<int>(count->number);
                    }
                    out.chances.stacks.push_back(stack);
                    out.chances.suppress.push_back(own);
                }
            }
            // "target" is what the game does anyway.
        }
        if (const Json* stacks = effects->Find("stackers"))
        {
            if (stacks->type != Json::Type::Array)
            {
                out.notes.push_back(out.id + ": \"stackers\" must be a list");
            }
            else
            {
                for (std::size_t i = 0; i < stacks->items.size(); ++i)
                {
                    if (i >= MaximumListEntries)
                    {
                        out.notes.push_back(out.id + ": only the first 16 \"stackers\" entries are used");
                        break;
                    }
                    Stack stack;
                    std::string reason;
                    if (ReadStack(stacks->items[i], stack, reason))
                        out.chances.stacks.push_back(stack);
                    else
                        out.notes.push_back(out.id + ": " + reason);
                }
            }
        }
        for (const char* key : {"triggers", "trigger_ability"})
        {
            const Json* triggers = effects->Find(key);
            if (triggers == nullptr) continue;
            std::vector<const Json*> items;
            if (triggers->type == Json::Type::Array)
            {
                for (const Json& item : triggers->items) items.push_back(&item);
            }
            else
            {
                items.push_back(triggers);
            }
            for (std::size_t i = 0; i < items.size(); ++i)
            {
                if (i >= MaximumListEntries)
                {
                    out.notes.push_back(out.id + ": only the first 16 \"" + key + "\" entries are used");
                    break;
                }
                Apply trigger;
                std::string reason;
                if (ReadTrigger(*items[i], trigger, reason))
                    out.chances.applies.push_back(trigger);
                else
                    out.notes.push_back(out.id + ": " + key + ": " + reason);
            }
        }

        // ---- summons that scale with the summoner's Magic Power -------------------
        if (const Json* stacker = effects->Find("summon_magic_stacker"))
        {
            if (stacker->type != Json::Type::String || stacker->text.empty())
            {
                out.notes.push_back(out.id + ": summon_magic_stacker must be a stacker id");
            }
            else
            {
                out.chances.summonStacker = stacker->text;
                if (const Json* ratio = effects->Find("summon_magic_ratio"))
                {
                    if (ratio->type == Json::Type::Number && ratio->number > 0.0)
                        out.chances.summonRatio = ratio->number;
                    else
                        out.notes.push_back(out.id + ": summon_magic_ratio must be a number above 0 (1 used)");
                }
            }
        }
        return true;
    }

    // Stacks a summon gets: floor(magicPower * ratio), 0..MaximumStackCount.
    inline int SummonStacks(int magicPower, double ratio)
    {
        if (magicPower <= 0 || !(ratio > 0.0)) return 0;
        const double stacks = static_cast<double>(magicPower) * ratio;
        return stacks >= MaximumStackCount ? MaximumStackCount : static_cast<int>(stacks);
    }

    // ---- stacks that cast more than once ------------------------------------------
    // A trigger stacker (max_stacks 1 + on_max_stacks_cast) fed by
    // turn_damage_to_stacks casts its ability once per hit, however many stacks
    // the hit gives. With "casts_per_stacks": N it casts once per N stacks
    // (at least once), up to "max_casts" (default 10, at most MaximumStackCasts).
    constexpr int MaximumStackCasts = 16;
    constexpr int DefaultStackCasts = 10;

    struct StackCasts
    {
        std::string stacker;
        std::string ability;   // on_max_stacks_cast
        int perStacks = 1;
        int maxCasts = DefaultStackCasts;
    };

    // Total casts for `count` stacks (the engine's own cast included).
    inline int CastsForStacks(int count, const StackCasts& rule)
    {
        if (count <= 0 || rule.perStacks <= 0) return 0;
        int casts = count / rule.perStacks;
        if (casts < 1) casts = 1;
        return casts > rule.maxCasts ? rule.maxCasts : casts;
    }

    // An ability_stackers.json: stackers with casts_per_stacks. Only those are
    // returned; a malformed one gives a note instead.
    inline bool ParseStackCasts(const std::string& text, std::vector<StackCasts>& out, std::vector<std::string>& notes,
        std::string& error)
    {
        using soulash::conditions::Json;
        out.clear();
        if (text.find("\"casts_per_stacks\"") == std::string::npos) return true;
        Json root;
        if (!soulash::conditions::ParseJson(text, root, error)) return false;
        if (root.type != Json::Type::Array)
        {
            error = "not a JSON array";
            return false;
        }
        for (const Json& stacker : root.items)
        {
            if (stacker.type != Json::Type::Object) continue;
            const Json* per = stacker.Find("casts_per_stacks");
            const Json* id = stacker.Find("id");
            if (per == nullptr || id == nullptr || id->type != Json::Type::String || id->text.empty()) continue;
            StackCasts rule;
            rule.stacker = id->text;
            const Json* ability = stacker.Find("on_max_stacks_cast");
            const Json* max = stacker.Find("max_stacks");
            if (ability == nullptr || ability->type != Json::Type::String || ability->text.empty())
            {
                notes.push_back(rule.stacker + ": casts_per_stacks needs on_max_stacks_cast");
                continue;
            }
            if (max == nullptr || max->type != Json::Type::Number || max->number != 1.0)
            {
                notes.push_back(rule.stacker + ": casts_per_stacks needs max_stacks 1 (a trigger stacker)");
                continue;
            }
            if (per->type != Json::Type::Number || per->number < 1 || per->number > MaximumStackCount
                || per->number != static_cast<double>(static_cast<int>(per->number)))
            {
                notes.push_back(rule.stacker + ": casts_per_stacks must be a whole number from 1 to 1000");
                continue;
            }
            rule.ability = ability->text;
            rule.perStacks = static_cast<int>(per->number);
            if (const Json* casts = stacker.Find("max_casts"))
            {
                if (casts->type != Json::Type::Number || casts->number < 1
                    || casts->number != static_cast<double>(static_cast<int>(casts->number)))
                {
                    notes.push_back(rule.stacker + ": max_casts must be a whole number from 1 (10 used)");
                }
                else
                {
                    rule.maxCasts = casts->number > MaximumStackCasts ? MaximumStackCasts : static_cast<int>(casts->number);
                }
            }
            out.push_back(rule);
        }
        return true;
    }

    // Does the ability text mention any key ParseAbility reads? (cheap pre-filter)
    inline bool MentionsExtraKeys(const std::string& text)
    {
        for (const char* key : {"_chance\"", "\"stacker_target\"", "\"stackers\"", "\"triggers\"", "\"trigger_ability\"",
                 "\"summon_magic_stacker\"", "\"clear_self_stackers\"", "\"clear_timed_on_stacker\"",
                 "\"end_self_transformation\""})
        {
            if (text.find(key) != std::string::npos) return true;
        }
        return false;
    }

    // An ability_amplifiers.json: rows with effect repeat_chance / apply_chance.
    // Only amplifiers that have one of them are returned.
    inline bool ParseAmplifiers(const std::string& text, std::vector<Parsed>& out, std::string& error)
    {
        using soulash::conditions::Json;
        out.clear();
        Json root;
        if (!soulash::conditions::ParseJson(text, root, error)) return false;
        if (root.type != Json::Type::Array)
        {
            error = "not a JSON array";
            return false;
        }
        for (const Json& amplifier : root.items)
        {
            if (amplifier.type != Json::Type::Object) continue;
            const Json* id = amplifier.Find("id");
            const Json* bonuses = amplifier.Find("bonuses");
            if (id == nullptr || id->type != Json::Type::String || id->text.empty() || bonuses == nullptr
                || bonuses->type != Json::Type::Array)
            {
                continue;
            }
            Parsed parsed;
            parsed.id = id->text;
            for (const Json& bonus : bonuses->items)
            {
                if (bonus.type != Json::Type::Object) continue;
                const Json* effect = bonus.Find("effect");
                const Json* value = bonus.Find("value");
                if (effect == nullptr || effect->type != Json::Type::String || value == nullptr) continue;
                if (effect->text == "repeat_chance")
                {
                    if (value->type == Json::Type::Number && value->number > 0.0)
                        parsed.chances.repeat = ClampChance(parsed.chances.repeat + value->number);
                    else
                        parsed.notes.push_back(parsed.id + ": repeat_chance must be a number above 0");
                }
                else if (effect->text == "apply_chance")
                {
                    Apply entry;
                    std::string reason;
                    if (ReadApply(*value, bonus.Find("secondary_value"), entry, reason))
                        parsed.chances.applies.push_back(entry);
                    else
                        parsed.notes.push_back(parsed.id + ": " + reason);
                }
            }
            if (!parsed.chances.Empty() || !parsed.notes.empty()) out.push_back(std::move(parsed));
        }
        return true;
    }

    // Ability / amplifier id -> chances. A later Set replaces an earlier one
    // (base files first, extender variants second).
    class Index
    {
    public:
        void SetAbility(const std::string& id, const Chances& chances) { Set(m_abilities, id, chances); }
        void SetAmplifier(const std::string& id, const Chances& chances) { Set(m_amplifiers, id, chances); }
        void ClearAmplifiers() { m_amplifiers.clear(); }

        // An ability's chances plus those of its socketed amplifiers.
        Chances Collect(const char* ability, const std::vector<std::string>& amplifiers) const
        {
            Chances total;
            Add(m_abilities, ability, total);
            for (const std::string& amplifier : amplifiers) Add(m_amplifiers, amplifier.c_str(), total);
            total.repeat = ClampChance(total.repeat);
            return total;
        }

        bool Empty() const { return m_abilities.empty() && m_amplifiers.empty() && m_stackCasts.empty(); }
        // Some ability sends its own stacker to the caster (stacker_target "self").
        bool Suppresses() const
        {
            for (const auto& entry : m_abilities)
            {
                if (!entry.second.suppress.empty()) return true;
            }
            return false;
        }
        std::size_t Abilities() const { return m_abilities.size(); }
        std::size_t Amplifiers() const { return m_amplifiers.size(); }
        bool ClearsTimedOnStacks() const
        {
            for (const auto& entry : m_abilities)
                if (!entry.second.clearTimedAbilities.empty()) return true;
            return false;
        }
        bool EndsTransformations() const
        {
            for (const auto& entry : m_abilities)
                if (entry.second.endSelfTransformation) return true;
            return false;
        }

    private:
        using Map = std::unordered_map<std::string, Chances>;

        static void Set(Map& map, const std::string& id, const Chances& chances)
        {
            if (chances.Empty())
                map.erase(id);
            else
                map[id] = chances;
        }

        static void Add(const Map& map, const char* id, Chances& total)
        {
            if (id == nullptr || map.empty()) return;
            const auto found = map.find(id);
            if (found == map.end()) return;
            total.repeat += found->second.repeat;
            total.applies.insert(total.applies.end(), found->second.applies.begin(), found->second.applies.end());
            total.stacks.insert(total.stacks.end(), found->second.stacks.begin(), found->second.stacks.end());
            total.clearSelfStackers.insert(total.clearSelfStackers.end(),
                found->second.clearSelfStackers.begin(), found->second.clearSelfStackers.end());
            if (!found->second.clearTimedAbilities.empty())
            {
                total.timedCleanseStacker = found->second.timedCleanseStacker;
                total.clearTimedAbilities = found->second.clearTimedAbilities;
            }
            total.endSelfTransformation |= found->second.endSelfTransformation;
            total.suppress.insert(total.suppress.end(), found->second.suppress.begin(), found->second.suppress.end());
            if (!found->second.summonStacker.empty())
            {
                total.summonStacker = found->second.summonStacker;
                total.summonRatio = found->second.summonRatio;
            }
        }

        Map m_abilities;
        Map m_amplifiers;

    public:
        // Stackers with casts_per_stacks (a later Set replaces an earlier one).
        void SetStackCasts(const StackCasts& rule) { m_stackCasts[rule.stacker] = rule; }
        void ClearStackCasts() { m_stackCasts.clear(); }
        const StackCasts* FindStackCasts(const char* stacker) const
        {
            if (stacker == nullptr || m_stackCasts.empty()) return nullptr;
            const auto found = m_stackCasts.find(stacker);
            return found == m_stackCasts.end() ? nullptr : &found->second;
        }
        std::size_t StackCastRules() const { return m_stackCasts.size(); }
        bool Summons() const
        {
            for (const auto& entry : m_abilities)
            {
                if (!entry.second.summonStacker.empty()) return true;
            }
            return false;
        }

    private:
        std::unordered_map<std::string, StackCasts> m_stackCasts;
    };

    // Triggers fired by queued / triggered casts (an ability cast by a trigger
    // or by an ability stacker's on_max_stacks_cast) form chains. Each caster
    // may issue at most MaximumChainCasts of them before its next real cast,
    // so A -> B -> A loops stop.
    constexpr int MaximumChainCasts = 16;

    class ChainBudget
    {
    public:
        void RealCast(unsigned int caster) { m_used.erase(caster); }

        bool Take(unsigned int caster)
        {
            if (m_used.size() > 4096) m_used.clear();
            int& used = m_used[caster];
            if (used >= MaximumChainCasts) return false;
            ++used;
            return true;
        }

    private:
        std::unordered_map<unsigned int, int> m_used;
    };

    // Uniform [0,1) from a 64-bit state (xorshift64*).
    inline double NextUniform(std::uint64_t& state)
    {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        const std::uint64_t mixed = state * 2685821657736338717ull;
        return static_cast<double>(mixed >> 11) * (1.0 / 9007199254740992.0);
    }

    inline bool Rolls(double chance, double uniform)
    {
        return chance > 0.0 && uniform < chance;
    }
}

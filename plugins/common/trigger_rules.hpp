// Rule evaluation for the Triggers plugin (docs/triggers.md section 2): which
// extender abilities should be queued for a holder when an event happens.
// Pure (no game access, no Windows calls) so it is unit-tested; the plugin
// supplies the event, the state snapshot and the random source.
//
// Sources, per mod:
//   * <mod>\extender\conditions.json `triggers` (docs/skill-conditions.md):
//     {on: {cast: A} | {attack|kill|turn|damaged|dodge|block|crit: true},
//     cast: B, chance, when}. With the plugin installed the extender itself is
//     the executor: the rule fires only while `when` holds (IsTriggerAllowed,
//     fail closed) and the chance rolls.
//   * <mod>\extender\effects.json `triggers` (docs/effects.md 4.3): the
//     evaluator-owned parts of triggers, through ResolveEvent. Casts with a
//     delay are returned separately (Outcome::delayed); the plugin fires them
//     after that many turns of the holder, or drops them when it has no turn
//     source.
#pragma once

#include "conditions.hpp"
#include "effects.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace soulash_plugins::trigger_rules
{
    // Order matters: EventName indexes by it.
    enum class EventKind { Cast, Attack, Kill, Turn, Damaged, Dodge, Block, Crit };
    constexpr unsigned int EventKindCount = 8;

    inline const char* EventName(EventKind kind)
    {
        static const char* const names[EventKindCount] = {
            "cast", "attack", "kill", "turn", "damaged", "dodge", "block", "crit"};
        const auto index = static_cast<unsigned int>(kind);
        return index < EventKindCount ? names[index] : "?";
    }

    struct Event
    {
        EventKind kind = EventKind::Cast;
        std::string abilityId;   // Cast: the ability that was cast
    };

    struct ModRules
    {
        std::string mod;
        bool hasConditions = false;
        soulash::conditions::ConditionSet conditions;
        bool hasEffects = false;
        soulash::effects::EffectSet effects;
    };

    struct Cast
    {
        std::string abilityId;
        std::string rule;    // trigger id
        std::string mod;
        unsigned int delayTurns = 0;   // 0 = now; otherwise after that many turns of the holder
        unsigned int scatter = 0;      // > 0: aim at a random tile within this many tiles of the storm centre
    };

    // Where scattered casts land around: the area the triggering cast was aimed
    // at, else the event's other entity, else the holder (set by the plugin).
    struct StormCentre
    {
        bool has = false;
        std::int32_t x = 0, y = 0, z = 0;
    };

    // A random offset within `radius` (Chebyshev) of the centre, never the
    // centre itself: (2r+1)^2 - 1 tiles, picked uniformly from one roll in [0, 1).
    inline void ScatterOffset(unsigned int radius, double roll, std::int32_t& dx, std::int32_t& dy)
    {
        dx = dy = 0;
        if (radius == 0) return;
        const std::int32_t side = static_cast<std::int32_t>(2 * radius + 1);
        const std::int32_t cells = side * side - 1;
        std::int32_t index = static_cast<std::int32_t>(roll * cells);
        if (index < 0) index = 0;
        if (index >= cells) index = cells - 1;
        if (index >= cells / 2) ++index;   // skip the centre cell
        dx = index % side - static_cast<std::int32_t>(radius);
        dy = index / side - static_cast<std::int32_t>(radius);
    }

    struct Outcome
    {
        unsigned matched = 0;              // rules whose event matched
        unsigned allowed = 0;              // ... whose condition held
        unsigned blockedByCondition = 0;   // false or unknown (fail closed)
        unsigned blockedByChance = 0;
        std::vector<Cast> casts;           // queue now
        std::vector<Cast> delayed;         // queue after Cast::delayTurns turns of the holder
        std::vector<std::string> notes;    // dropped casts, unresolved parts
    };

    // Predicates the live game registry can answer (plugins/common/game_state.hpp).
    // A file that `requires` anything else is unavailable and fails closed.
    inline const std::set<std::string>& BackedPredicates()
    {
        static const std::set<std::string> backed = {
            "weapon_class", "shield", "holder_tag", "target_tag", "health_percent", "stamina_percent",
            "target_health_percent", "equipped", "skill_level", "stacker", "party", "companions", "time_of_day",
            "season", "inventory_count", "passive_enabled"};
        return backed;
    }

    inline bool Matches(const soulash::conditions::Trigger& trigger, const Event& event)
    {
        if (trigger.onKind != EventName(event.kind)) return false;
        return event.kind != EventKind::Cast || trigger.onAbility == event.abilityId;
    }

    inline bool Matches(const soulash::effects::Trigger& trigger, const Event& event)
    {
        if (trigger.eventKind != EventName(event.kind)) return false;
        return event.kind != EventKind::Cast || trigger.eventAbility == event.abilityId;
    }

    // A queued cast goes to the holder's current ability target (AbilityUser
    // +0x1A0). For attack / damaged / dodge / block / crit the event's other
    // entity (defender or attacker) is often NOT that target: a plain weapon
    // attack never sets it, and a defender may be targeting someone else. Then
    // the cast is aimed at the other entity's tile instead. Cast and turn events
    // already use the current target; kill's other entity is a corpse.
    inline bool AimAtEventTarget(EventKind kind, std::uint32_t holder, std::uint32_t eventTarget,
        std::int32_t holderCurrentTarget)
    {
        if (kind == EventKind::Cast || kind == EventKind::Turn || kind == EventKind::Kill) return false;
        if (eventTarget == 0 || eventTarget == holder) return false;
        return holderCurrentTarget != static_cast<std::int32_t>(eventTarget);
    }

    // Cheap pre-check so events without rules cost no snapshot.
    inline bool AnyRuleFor(const std::vector<ModRules>& mods, const Event& event)
    {
        for (const ModRules& mod : mods)
        {
            if (mod.hasConditions)
            {
                for (const auto& trigger : mod.conditions.Triggers())
                {
                    if (Matches(trigger, event)) return true;
                }
            }
            if (mod.hasEffects)
            {
                for (const auto& trigger : mod.effects.Triggers())
                {
                    if (Matches(trigger, event)) return true;
                }
            }
        }
        return false;
    }

    // What the resolver may rely on: its own cast realisations, the backed
    // predicates and every event kind (the host only delivers events it hooks).
    inline std::set<std::string> ResolverCapabilities()
    {
        std::set<std::string> capabilities = soulash::effects::SupportedCapabilities();
        for (const std::string& predicate : BackedPredicates()) capabilities.insert(predicate);
        for (unsigned int kind = 0; kind < EventKindCount; ++kind)
        {
            capabilities.insert(std::string("on_") + EventName(static_cast<EventKind>(kind)));
        }
        return capabilities;
    }

    // turnSource: the host can fire a cast after N turns of the holder; without
    // it delayed casts are dropped and noted.
    inline Outcome Evaluate(const std::vector<ModRules>& mods, const Event& event,
        const soulash::conditions::Snapshot& state, const std::function<double()>& rng, unsigned maxCasts,
        bool turnSource = false)
    {
        Outcome out;
        const std::set<std::string> capabilities = ResolverCapabilities();
        for (const ModRules& mod : mods)
        {
            if (mod.hasConditions)
            {
                for (const auto& trigger : mod.conditions.Triggers())
                {
                    if (!Matches(trigger, event)) continue;
                    ++out.matched;
                    if (!soulash::conditions::IsTriggerAllowed(mod.conditions, trigger, state, BackedPredicates()))
                    {
                        ++out.blockedByCondition;
                        continue;
                    }
                    ++out.allowed;
                    if (trigger.chance < 1.0 && !(rng() < trigger.chance))
                    {
                        ++out.blockedByChance;
                        continue;
                    }
                    if (out.casts.size() < maxCasts)
                    {
                        out.casts.push_back({trigger.castAbility, trigger.id, mod.mod, 0});
                    }
                    else
                    {
                        out.notes.push_back(mod.mod + "/" + trigger.id + ": over the per-event cast limit");
                    }
                }
            }
            if (mod.hasEffects)
            {
                for (const auto& trigger : mod.effects.Triggers())
                {
                    if (!Matches(trigger, event)) continue;
                    ++out.matched;
                    const soulash::effects::Resolution resolution =
                        soulash::effects::ResolveEvent(mod.effects, trigger, state, rng, capabilities);
                    if (resolution.chanceFailed)
                    {
                        ++out.blockedByChance;
                        continue;
                    }
                    bool conditionBlocked = resolution.conditionFailed;
                    for (const auto& unresolved : resolution.unresolved)
                    {
                        if (unresolved.path == "when") conditionBlocked = true;
                        out.notes.push_back(mod.mod + "/" + trigger.id + " " + unresolved.path + ": " + unresolved.reason);
                    }
                    if (conditionBlocked)
                    {
                        ++out.blockedByCondition;
                        continue;
                    }
                    ++out.allowed;
                    for (const auto& cast : resolution.casts)
                    {
                        if (cast.delayTurns > 0)
                        {
                            if (!turnSource)
                            {
                                out.notes.push_back(mod.mod + "/" + trigger.id + ": delayed cast of " + cast.abilityId
                                    + " dropped (no turn source)");
                            }
                            else if (out.delayed.size() < maxCasts)
                            {
                                out.delayed.push_back({cast.abilityId, trigger.id, mod.mod,
                                    static_cast<unsigned int>(cast.delayTurns), static_cast<unsigned int>(cast.scatter)});
                            }
                            else
                            {
                                out.notes.push_back(mod.mod + "/" + trigger.id + ": over the per-event delayed cast limit");
                            }
                            continue;
                        }
                        if (out.casts.size() < maxCasts)
                        {
                            out.casts.push_back({cast.abilityId, trigger.id, mod.mod, 0,
                                static_cast<unsigned int>(cast.scatter)});
                        }
                    }
                }
            }
        }
        return out;
    }

    // A delayed cast waiting for its holder's turns (the plugin owns the list).
    // holderDataId: the holder's data id when it was scheduled ("" = unknown),
    // so a cast is never fired by a different entity that reuses the id.
    // expiresAt: game-clock time after which the holder can no longer be
    // expected to take its turns (dead, despawned, left the map); < 0 = never.
    struct PendingCast
    {
        std::uint32_t holder = 0;
        std::string abilityId;
        std::string rule;
        std::string holderDataId;
        unsigned int turnsLeft = 0;
        double expiresAt = -1.0;
        unsigned int scatter = 0;
        StormCentre centre;   // fixed when the cast was scheduled
    };

    // Turns a delayed cast may run late before it is dropped. A holder ticks
    // once per game turn, so a live holder is never more than a turn behind;
    // the slack covers clock jumps (resting, waiting) without keeping casts of
    // dead temporary entities (Capacitors, Prisms) around for the session.
    constexpr double PendingSlackTurns = 10.0;

    inline double PendingExpiry(bool hasClock, double now, unsigned int delayTurns)
    {
        return hasClock ? now + static_cast<double>(delayTurns) + PendingSlackTurns : -1.0;
    }

    // Removes the entries whose expiry lies before `now` and returns them.
    inline std::vector<PendingCast> ExpirePending(std::vector<PendingCast>& pending, double now)
    {
        std::vector<PendingCast> expired;
        for (std::size_t i = 0; i < pending.size();)
        {
            if (pending[i].expiresAt >= 0.0 && pending[i].expiresAt < now)
            {
                expired.push_back(pending[i]);
                pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
        }
        return expired;
    }

    // The holder still is the entity the cast was scheduled for: same data id,
    // or the id was not known at either end (then the expiry is the guard).
    inline bool SameHolder(const PendingCast& pending, bool hasCurrent, const std::string& currentDataId)
    {
        if (pending.holderDataId.empty() || !hasCurrent) return true;
        return pending.holderDataId == currentDataId;
    }
}

# ExtraEffects: effect keys the game does not know, made to work

Status: **implemented as the `ExtraEffects` plugin (`plugins/extra_effects`),
unit-tested with synthetic code bytes, and its locator checked against the real
executable of build 526b6ab4 (mapped as an image, never run): value parser
`0x425FC0`, secondary value parser `0x428740`, effect dispatcher `0x33A3D0`
(UseAbility's call returns to `0x73F75D`). On 48b8f5cf (0.10.7) the dispatcher
is `0x346750` and UseAbility loads its 4th argument differently; both forms are
accepted (`plugins/common/dispatch_site.hpp`, docs/game-notes.md). Not yet run
in the game.**

## Why

The game parses every effect key through one parser; a key it does not know
becomes an empty row (effect 0) and does nothing. Five such keys are in use
(arendeth_cosmic_magic and arendeth_sanguimancy amplifiers) and they express
things worth having: chances and types. This plugin makes them work, in
abilities, amplifiers and stackers alike.

## The keys

| Key | Shape | With the extender |
| --- | --- | --- |
| `critical_hit` | `"critical_hit": 0.1` / bonus row value 0.1 | read as `critical_hit_chance` |
| `slow` | `"slow": 0.05` / bonus row value 0.05 | read as `movement_speed` +0.05: in Soulash 2 movement_speed is a time cost, so positive is slower (the basic melee slow is +0.5, Haste Potion -0.1). It lasts only as long as the ability's own `duration` and applies to whoever the ability targets, like any movement_speed |
| `target_resistance` | bonus row `"value": "physical", "secondary_value": -0.05` | read as `resistance_percent` -0.05 against physical (value and secondary swapped). Rows only: an ability's `effects` map has no secondary; write `resistance_percent` there and give it its type with EffectValues (docs/effect-values.md) |
| `repeat_chance` | `"repeat_chance": 0.05` / bonus row value 0.05 | on every real cast, a 5% chance to cast the ability once more |
| `apply_chance` | bonus row `"value": "cast_ability_on_hit:<ability id>", "secondary_value": 0.25`; in an ability `"apply_chance": {"value": "cast_ability_on_hit:<id>", "secondary_value": 0.25}` (or the bare string for 100%) | on every real cast, a 25% chance to cast `<id>` (aimed by its own `target` field) |

An ability's own `repeat_chance` and those of its socketed amplifiers add up
(capped at 100%); every `apply_chance` rolls on its own.

* "Real cast" = a cast through UseAbility that is not itself a queued /
  triggered cast (the caster's AbilityUser no-triggers flag `+0x258` is clear).
  `repeat_chance` rolls only on real casts; `apply_chance` and `triggers` also
  on queued casts, within the chain limit (see below).
* The extra casts use the engine's own primitive (an Ability copy from the
  registry pushed onto the caster's queued-ability list, as the Triggers plugin
  does); the game aims them by their own `target` field.
* `apply_chance` rolls once per cast, not per creature hit.
* Where an extra cast goes is decided by that ability's own `target` field,
  exactly as for the engine's trigger passives (the queued-ability consumer
  switches on it: a `self` ability lands on the caster, an `actor` ability on
  the caster's target).
* A timed effect from an amplifier on an ability without a `duration` (or on a
  self buff) is best written as an `apply_chance` that casts a small debuff
  ability: arendeth_cosmic_magic's Gravity Collapse, Event Tide
  and Gravity Tick cast `cosmic_magic_gravity_drag` (2 turns, movement_speed
  +0.05) this way.

## Several stackers and triggers in one ability

The game gives an ability one stacker (`stacker` or `effects_keys.stacker`,
with `stacker_count`). The stacker always lands on the ability's own targets,
or on the caster only when the stacker has `apply_caster` and the caster is
itself a target. ExtraEffects adds these keys to an ability's `effects`:

| Key | Shape | With the extender |
| --- | --- | --- |
| `stacker_target` | `"self"` (also `"caster"`); `"target"` / `"enemy"` / `"actor"` = the game's own behaviour | `"self"`: the ability's own stacker goes to the **caster**, `stacker_count` stacks, once per cast, whatever the ability hits (also on a tile / line ability that hits nobody). The game's own application of that stacker to the targets is skipped |
| `stackers` | `[{"stacker": "<id>", "count": 2, "target": "self", "chance": 0.5}, ...]` | each entry puts `count` (default 1) stacks on the caster (`"self"`) or on the caster's current target (`"target"`, the default) with its own `chance` (default 1). Up to 16 |
| `triggers` | `["<ability id>", {"ability": "<id>", "chance": 0.25}, ...]` | each one is cast like an `apply_chance` (aimed by its own `target` field). Up to 16 |
| `trigger_ability` | `"<ability id>"` or a list | shorthand for `triggers` at 100% |
| `apply_chance` | may also be a list of the shapes above | each rolls on its own |

Example: one cast that charges the caster, marks the target and calls a
follow-up:

```json
"effects": {
    "damage": [3, 7],
    "stacker": "cosmic_magic_cosmic_charge", "stacker_count": 1, "stacker_target": "self",
    "stackers": [ { "stacker": "cosmic_magic_gravity", "count": 2, "target": "target" } ],
    "triggers": [ { "ability": "cosmic_magic_gravity_drag", "chance": 0.25 } ]
}
```

* Stacks (`stacker_target` and `stackers`) apply after every **successful**
  cast, queued / triggered casts included, like the game's own stacker.
* `triggers` and `apply_chance` also fire when the ability itself was cast by a
  trigger or by an ability stacker's `on_max_stacks_cast` (a queued cast), so
  "Calls X" helper abilities and chains work. A caster may issue at most 16
  such chained casts before its next own cast, so A -> B -> A loops stop
  (logged once). `repeat_chance` rolls only on real casts.
* Stacks go through the engine's own apply-stacks primitive, so `max_stacks`,
  the stacker's `duration` and `apply_caster` work as usual. A stacker with
  `apply_caster: true` always lands on the caster, even as a `"target"` entry.
* `"target"` is the caster's current target (the one the game aims queued
  casts at). An area ability still puts a `"target"` entry on that one creature
  only; to mark everything it hits, use the ability's own `stacker`.
* **Ability stackers** (a stacker with `max_stacks: 1`, `on_max_stacks_cast:
  "<ability>"` and `apply_caster: true`: each stack casts that ability on the
  holder) work in `stackers` too. The engine's apply-stacks primitive does the
  max-stacks cast itself (`0x4121EC` looks the ability up). So one ability can
  put a debuff stacker on its target and an ability stacker on the caster that
  casts a self buff:
  `"stacker": "<debuff>", "stackers": [{"stacker": "<buff trigger stacker>", "target": "self"}]`.
* `stacker_target: "self"` uses the ability's own `stacker_count`. Amplifier
  bonuses to `stacker_count` are not added to it.
* Ability files only (not amplifiers or stackers).
* **Without the extender** these keys are unknown and ignored. The ability then
  behaves as the plain game makes it: its own stacker goes to its targets, and
  there are no extra stacks or triggers.

## Clearing a named stacker

A self-targeted ability can set `"clear_self_stackers": ["my_mod_corrosion"]`
in its `effects` object. The list accepts one to sixteen exact stacker IDs.
After a successful cast, ExtraEffects clears the caster's count and expiry
for each named stacker. `Mode=log` records the counts that would be cleared.
This capability checks the 0.10.7.1 Effects layout before running. It operates
on stackers from `ability_stackers.json`.

## Expiring timed effects and transformations

Set `"clear_timed_on_stacker": ["88", "89"]` in an ability's `effects` to
expire one to sixteen exact timed ability IDs on each target reached by that
ability's native stacker. The ability must declare `effects.stacker_count`
and `effects_keys.stacker`. Use a target stacker with `apply_caster: false`.
Hydromancy uses this to replace both vanilla Wet effects when it applies Soak.

A self-targeted ability can set `"end_self_transformation": true` to make the
game restore the caster's original body on its next transformation update.
This can be the ability's only effect. If combined with `clear_self_stackers`,
the named stacks clear when the reversion is scheduled for a transformed
caster. Arborborn uses this for Return to Wood.

Both actions are guarded by the verified 0.10.7.1 layout. In `Mode=log`,
ExtraEffects reports matching effects and transformations without changing
their expiry or the native cast result.

## Summons that scale with the summoner's Magic Power

In the game only damage scales with Magic Power (`magic_power_damage`); a
summoned creature is as strong at 10 Magic Power as at 60. Add to a summon
ability's `effects`:

| Key | Shape | With the extender |
| --- | --- | --- |
| `summon_magic_stacker` | stacker id | every creature this ability summons gets floor(caster's Magic Power x ratio) stacks of that stacker the moment it appears |
| `summon_magic_ratio` | number, default 1 | stacks per point of Magic Power (0.25 = one stack per 4) |

The stacker is an ordinary per-stack buff the mod defines (`apply_caster:
false`, a long `duration`, a `max_stacks` cap), e.g. +1% `damage_bonus_percent`
and +1 `endurance` per stack. Magic Power is the game's own value (the getter
behind `magic_power_damage`). Ability files only.

## Stacks that cast more than once (`casts_per_stacks`)

A trigger stacker (`max_stacks: 1` + `on_max_stacks_cast`) fed by
`turn_damage_to_stacks` casts its ability once per creature hit, however many
stacks the hit gives. In the stacker's own entry in `ability_stackers.json`:

| Key | Shape | With the extender |
| --- | --- | --- |
| `casts_per_stacks` | whole number N | the ability is cast once per N stacks of one hit (at least once) |
| `max_casts` | whole number, default 10, at most 16 | cap per hit |

So the number of casts follows the hit's damage, and through
`magic_power_damage` the caster's Magic Power. The extra casts are queued like
triggers (aimed by the ability's own `target` field) and count against the
16-cast chain limit. Needs `max_stacks: 1`.

## `turn_damage_to_stacks` in the plain game (static analysis)

* In an ability's **`effects`** map the key is unknown to the value parser: it
  becomes an empty row and **does nothing** (no stacks, damage unchanged). The
  stacker id must be in **`effects_keys`** (or an amplifier / stacker row).
* The multiplier is never read from the ability: the getter (`0x412A20`) asks
  only the socketed amplifiers' `secondary_value`. Without one it is 0 and
  nothing happens. EffectValues (`extender\ability_values.json`, docs/effect-values.md)
  can give the ability its own `secondary_value`.
* With a multiplier above 0: stacks = trunc((min + max damage) / 2 x
  multiplier), the same for every creature hit, and the ability's **damage is
  set to 0** (the damage is converted, not added).
* An ability's own `stacker` with `apply_caster: true` is put on the caster
  only when the caster is itself among the creatures the ability affects
  (`0x352015`); for an enemy-targeted ability it never applies. A trigger
  stacker on an enemy-targeted ability needs `apply_caster: false`: it lands on
  each creature hit, reaches max at once, is cleared, and the **caster** casts
  `on_max_stacks_cast` at that creature (`0x4121EC`, the caster argument of the
  apply-stacks primitive).

**Without the extender** all five stay unknown keys (empty rows), exactly as
before. A mod that wants the plain game to have part of it can write the native
key instead where one exists (`critical_hit_chance`, a positive
`movement_speed`, `resistance_percent` + its type).

## Configuration (`<game>\SoulashExtender\Plugins\ExtraEffects.ini`)

| Key | Default | Meaning |
| --- | --- | --- |
| `Enabled` | 1 | 0: nothing is hooked |
| `Mode` | `log` | `log`: hooks installed; each alias is logged once and not applied, each successful roll is logged and nothing is cast. `active`: both apply |
| `Aliases` | 1 | 0: no parser hooks (the three alias keys stay unknown) |
| `MaxLogLines` | 200 | log lines per game session |

The parser hooks serve every mod; the dispatcher is hooked only when some
ability or amplifier has `repeat_chance` / `apply_chance` (the plugin reads
`<mod>\abilities\**`, `<mod>\ability_amplifiers.json` and, while Variants is
active, their `extender\variants\` versions at start).

## Game facts (build 526b6ab4, static analysis; names are ours)

* `Row* ParseValue(Row* out, const std::string* key, const json* value)`
  (`0x425FC0`): a chain of key compares; an unknown key gives
  `{effect 0, value 0}` without reading the value. `movement_speed` is effect 7,
  a float. Called by the ability effects converter (`0x425A50`, with the key and
  json of a `std::map<std::string, json>` node: key `+0x20`, json `+0x40`), the
  amplifier loader (`0x515830`) and the stacker loader (`0x516CB0`).
* `Row* ParseSecondary(Row* out, const std::string* key, const json* value)`
  (`0x428740`): see docs/effect-values.md for its keys.
* In an amplifier / stacker row the `value` and `secondary_value` jsons are
  siblings in the row's JSON object, so the plugin finds one from the other by
  walking that `std::map` (read-only).
* `Dispatch(ctx, caster, Ability**, int, 3 stack args) -> bool` (`0x33A3D0`) has
  six callers; UseAbility::update calls it once per cast, right before the
  on-cast passive trigger check. The Ability's socketed amplifier ids are
  `std::vector<std::string>` at `Ability+0x140/+0x148`.

* The dispatcher's stacker routine (`0x351E70`, called with ctx, caster and
  `Ability**`) collects every string row with effect 100 (`stacker`) and the
  last `stacker_count` (105, at least 1). It then calls the apply-stacks
  primitive `ApplyStacks(ctx, const std::string* stacker, int caster, int
  target, float extraDuration, int count)` (`0x411C30`, call returns to
  `0x352042`) once per target and stacker. It calls it for the caster only when
  the stacker has `apply_caster`, and for the other targets only when it has
  not; the primitive itself picks the caster for an `apply_caster` stacker.
  Passive on-hit stack effects use the same primitive (count 1).

`plugins/common/extra_effects_layout.hpp` lists the patterns: the value parser
is the call target both the amplifier loader's and the ability converter's call
shapes agree on (each shape also matches unrelated calls), the secondary parser
starts with `increase_effect` (`C7 07 41 00 00 00`).

## First run (owner)

1. Start with `Mode=log`. `logs\proxy-crash.log`: `ExtraEffects: game code
   located (RVAs): value parser 0x425FC0, secondary value parser 0x428740,
   effect dispatcher 0x33A3D0 ...`, the chance effects per mod
   (`arendeth_cosmic_magic: amplifier cosmic_magic_unleash_charge: repeat 5%`, ...)
   and `active: ... aliases hooked; chance effects ... hooked`.
2. Once mods have loaded: `'slow' read as movement_speed (positive = slower) (Mode=log:
   not applied)` and the like for each alias key.
3. Cast an ability with a socketed Thunderstrike Meteors a few times:
   `entity N cast '<id>': apply_chance rolled (25%) -> cast 'core_2_overload'
   (Mode=log: not cast)`.
4. Cast Falling Star (`stacker_target: "self"`): `entity N cast
   'cosmic_magic_falling_star': 1 x cosmic_magic_cosmic_charge on self (entity N)
   (Mode=log: not applied)`.
5. Set `Mode=active` and check the Overload casts, the repeats and the Cosmic
   Charge stacks in game.

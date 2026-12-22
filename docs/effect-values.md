# EffectValues: secondary_value and third_value for abilities

Status: **implemented as the `EffectValues` plugin (`plugins/effect_values`),
unit-tested with synthetic code bytes, and its locator checked against the real
executable of build 526b6ab4 (mapped as an image, never run): secondary getter
`0x412A20`, third getter `0x412B10`. Not yet run in the game.**

## Why

Amplifier bonuses (and ability stackers) are rows
`{effect, value, secondary_value, third_value}`; an ability's `effects` map
holds only `value`. The game keeps the two extra values only on amplifiers, so
an ability can say "consume the target's bleed" but not "...and heal for 25%
of it", "resist" but not "resist frost", "per stack" but not "stun per stack".
This plugin lets the ability carry them itself, in the amplifier's own shape,
so the data reads the same if the game ever accepts the keys officially.

## For modders

The ability keeps the effect in its own `effects` as usual. Add the extra
values in `<mod>\extender\ability_values.json`:

```json
{
  "abilities": {
    "my_mod_blood_drain": {
      "consume_tick_damage": { "secondary_value": "heal", "third_value": 0.25 }
    },
    "my_mod_frozen_heart": {
      "effect_per_stack": { "secondary_value": "stun", "third_value": 0.04 }
    },
    "my_mod_rending_mark": {
      "damage_bonus_percent": { "secondary_value": "bleed" },
      "vulnerable": { "secondary_value": "self" }
    }
  }
}
```

Effects whose extra values the game parses (its own parsers `0x428740` /
`0x429350`), with the encoding the plugin applies:

| Effect | `secondary_value` | `third_value` |
| --- | --- | --- |
| `consume_tick_damage` | `"heal"` or `"damage"` | number (rate) |
| `effect_per_stack` | effect key (`stun`, `fear`, `frostbite`, ...) | number (per stack) |
| `damage_bonus_percent` | effect key (`bleed`, `burn`, `poison_effect`, `burning_light`) | |
| `stacker_to_dot` | effect key | |
| `increase_effect` | number | |
| `repeat_ability_second_weapon`, `turn_damage_to_stacks` | number | |
| `resistance`, `resistance_percent` | damage type (`physical` ... `true`) | |
| `vulnerable` | ability target (`self`, `any`, `tile`, ... or its number) | |
| `thorns`, `distance_damage`, `magic_deflection`, `pull_target`, `stacker`, `magic_power_per_entity`, `magic_power_per_tag` | whole number | |

Any other effect, or a value of the wrong kind, is skipped and logged at start.

A socketed amplifier that sets the same value wins: the game asks the
amplifiers first, and only when none answers (0, the game's "none") does the
ability's own value apply.

**Which values are known to be read.** The getters are called for
`distance_damage`, `damage_bonus_percent`, `increase_effect`, `vulnerable`,
`effect_per_stack` (secondary and third), `consume_tick_damage` (secondary and
third) and `stacker`, plus five call sites that pass the effect in a register
(among them the tooltip `0x75D0C0`). For the rest of the table the game parses
the value for amplifiers, but reading it was not traced; check the log in game.

**Without the extender** the file in `extender\` is ignored and the ability
behaves as before (the effect without its extra values).

## Configuration (`<game>\SoulashExtender\Plugins\EffectValues.ini`)

| Key | Default | Meaning |
| --- | --- | --- |
| `Enabled` | 1 | 0: nothing is hooked |
| `Mode` | `log` | `log`: hooks installed; the first time the game asks an ability for a value the plugin has, it is logged and the game keeps its own answer. `active`: the value is used |
| `MaxLogLines` | 200 | log lines per game session |

Nothing is hooked while no mod has values; only the getter that some value
needs is hooked.

## Game facts (build 526b6ab4, static analysis; names are ours)

* `std::uint32_t Secondary(int effect, Ability**)` (`0x412A20`, 10 call
  sites) and `Third(int effect, Ability**)` (`0x412B10`, 2) walk the ability's
  socketed amplifier ids (`std::vector<std::string>` at `Ability+0x140/+0x148`),
  look each one up (`0x2A6EE0`) and read `std::map<int, raw32>` at
  `amplifier+0x98` (secondary) / `+0xA8` (third). No amplifier: 0.
* The amplifier loader (`0x515830`) and the stacker loader (`0x516CB0`) fill
  those maps through `0x428740` (secondary) and `0x429350` (third). The ability
  loader (`0x42D960`) never calls them.
* Encodings: damage types `physical 0, fire 1, frost 2, electricity 3, death 4,
  nature 5, acid 6, holy 7, true 9` (`0x36B900`); ability targets are core_2
  `ability_target` indices (`self` = 5, `0x425250`); `consume_tick_damage`
  `heal` = 4, `damage` = 10; effect keys resolve to effect ids (bleed 0x2E, burn
  0x24, poison_effect 0x1B, burning_light 0x6F).
* `plugins/common/effect_values_layout.hpp` finds both getters from the
  `consume_tick_damage` routine and confirms them from the `effect_per_stack`
  routine and from their own code (amplifier maps at `+0x98` / `+0xA8`).

## First run (owner)

1. Give one ability a value (for example a `consume_tick_damage` ability
   `"secondary_value": "heal", "third_value": 0.25`).
2. Start with `Mode=log`: `EffectValues: game code located (RVAs): secondary
   value getter 0x412A20, third value getter 0x412B10`, the mod's value count,
   and `active: ... hooked`.
3. Cast it: one line per value, `'<id>' effect 0x3F: secondary value ...
   (Mode=log: not used)`.
4. Set `Mode=active` and compare.

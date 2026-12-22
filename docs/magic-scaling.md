# MagicScaling: bleed and knockback that scale with Magic Power

Status: **implemented as the `MagicScaling` plugin (`plugins/magic_scaling`),
unit-tested with synthetic code bytes, and its locator checked against the real
executable of build 526b6ab4 (mapped as an image, never run) and of 48b8f5cf
(0.10.7, after the dispatcher call-site fix in
`plugins/common/dispatch_site.hpp`). Not yet run in the game.**

In Soulash 2 an ability's bleed and its knockback collision damage scale with
the caster's **Strength**. That suits warriors, but a spell's bleed or a
force-of-magic shove should come from the caster's magic. With this plugin an
ability can opt in to use the caster's **Magic Power** in Strength's place;
everything else about the formula stays the game's own.

## For modders

Add the keys to the ability's `effects`, next to the plain value:

```json
"effects": {
    "bleed": 15,
    "bleed_magic": 1,
    "knockback": 2,
    "knockback_magic": 1
}
```

| Key | What changes (with the extender) |
| --- | --- |
| `bleed_magic` | bleed applied = `bleed` + bleed bonus + **Magic Power** − target Endurance / 2 (the game: + Strength) |
| `knockback_magic` | collision damage = max(floor, (**Magic Power** − target Endurance) × k) × knockback damage percent (the game: Strength) |

A key is on when its value is a non-zero number or `true`. Only abilities are
read (`<mod>\abilities\**\*.json`); melee weapon bleed is unchanged.

**Without the extender** the game parses an unknown effects key into an empty
"none" row (effect id 0, value 0), so the ability still works with plain
Strength scaling. Mods that ship an extender version of their files (the
Variants plugin, docs/variants.md) can keep a workaround in the plain file
(for example `bleed_per_damage` so a spell's bleed still grows with its
magic-scaled damage) and put the magic key only in
`<mod>\extender\variants\abilities\...`. The plugin reads each mod's base
abilities first and its variants second, and a variant replaces the base file
for the same ability id, also when it drops a key. Variant files are read only
while the Variants plugin is installed, enabled and `Mode=active` (the only
case in which the game loads them), so the keys always follow the version of
the ability the game actually loaded.

Magic Power is the game's own value: Intelligence / 2 plus the `magic_power`
statistic and equipment and race bonuses (the same getter the game uses for
`magic_power_damage`).

## Configuration (`<game>\SoulashExtender\Plugins\MagicScaling.ini`)

| Key | Default | Meaning |
| --- | --- | --- |
| `Enabled` | 1 | 0: nothing is hooked |
| `Mode` | `log` | `log`: hooks installed, each opted-in bleed / knockback logs Strength and the Magic Power that would be used, the game keeps Strength. `active`: Magic Power is used |
| `MaxLogLines` | 200 | log lines per game session |

Nothing is hooked while no ability opts in.

## Game facts (build 526b6ab4, static analysis; names are ours)

Ability effects are a vector of 12-byte rows `{int effect; value}` at
`Ability+0x160/+0x168`; the effect parser (`0x426274`) maps `bleed` to 0x2E,
`knockback` to 0x17, `knockback_damage_percent` to 0x43 and any unknown key to
row 0 (no key maps to 0). `UseAbility::update` (`0x73E690`) calls the effect
dispatcher (`0x33A3D0`) with `(ctx, caster, Ability**, ...)`, which calls one
routine per effect, among them:

| Routine | RVA | Formula |
| --- | --- | --- |
| ability bleed | `0x345720` | `value + BleedBonus(caster) + Strength(caster) - Endurance(target)/2`, added to the target's bleed; Strength called at `0x345AE4` |
| ability knockback | `0x3433E0` | `max(floor, (Strength(caster) - Endurance(target)) * k) * percent`; Strength called at `0x3439D1` |
| bleed per damage | in `0x33C0D0` (`0x33C140`) | `int(damage dealt * bleed_per_damage) + BleedBonus(caster)`; effect id 2, no Strength and no Endurance |

The value is bleed stacks per point of damage (1.0 = one stack per damage,
0.25 = one per four, rounded down). `bleed_per_damage` therefore already follows `magic_power_damage` through the
damage dealt and needs no `bleed_magic`; the key only changes the flat `bleed`
effect.

Both routines take six arguments `(ctx, caster, Ability**, r9d, [rsp+20h],
[rsp+28h])`. The stat getters `Stat(ctx, entity) -> int` read the Statistics
component (type 0x42): Strength `0x6F78F0` (`+0x08`), Endurance `0x6F8370`
(`+0x0C`), Intelligence `0x6F9870` (`+0x14`); Magic Power is `0x6FAD90`.
`plugins/common/magic_scaling_layout.hpp` lists the byte patterns and how each
find is confirmed (the dispatcher must call the routine; both routines must call
the same getters; the getters must read the expected statistics).

## How the plugin works

### Target stackers and collision damage

A mod can define one rule in `<mod>/extender/knockback_collision.json`:

```json
{
  "spec": 1,
  "stacker": "arendeth_baromancy_momentum",
  "bonus_per_stack": 0.05,
  "max_stacks": 6
}
```

The bonus is additive per stack and multiplies the final collision damage
dealt to the displaced creature by ability knockback. It uses that creature's
unexpired stacks, regardless of who applied them or which ability knocked the
creature back. The initial hit and knockback distance are independent.

The collision hook is currently verified for Soulash 2 0.10.7.1
(`a9829bf8`). It adjusts the damage immediately before the game writes the
target's Health. MagicScaling's `Mode=log` prints the original and proposed
damage. `Mode=active` applies the bonus. Missing layouts, components or clock
data leave the game's original damage in place.

### Magic Power from active summons

Place `summon_magic_power.json` in the mod's `extender` folder:

```json
{
  "spec": 1,
  "rules": [
    {
      "passive": "my_mod_swarm",
      "holder_tags": ["5"],
      "summons": {"my_mod_wisp": 10}
    }
  ]
}
```

This example adds 10 Magic Power per active wisp to a player who earned
`my_mod_swarm` and has it enabled. A holder needs any listed tag. The
rule reads earned passives, so item-granted passives are outside its scope.
Multiple matching rules add their bonuses, capped at 1000 Magic Power. A
summon counts while it has the game's Summon component in the current
registry. Dead creatures and expired Temporary entities are excluded. The
rule counts matching summons from any caster in that registry.

The hook is pinned to 0.10.7.1 (`a9829bf8`). The native passive collector
reads the earned-passive tree at Skills +0x38 and checks disabled IDs at
+0x78. CreateSummon registers type 67 and stores timed summons' expiry at
Temporary +0x08. The hook reads these components and adjusts the getter's
result in MagicScaling `Mode=active`. Log mode shows the proposed bonus.

### Magic Power scaling

* It detours the bleed and knockback routines. On entry it reads the ability id
  (`std::string` at `Ability+0`) and, when that ability carries the matching key,
  records on the current thread "Strength(caster) from this call site means
  Magic Power" for the length of the call.
* It detours the Strength getter. The getter returns Magic Power **only** when
  its return address is that routine's own Strength(caster) call site and the
  entity is the caster. Every other Strength read in the game is untouched.
* A fault while reading the ability id gives the game's value; a fault in the
  Magic Power getter turns the substitution off for the session.

## First run (owner)

1. Give one test ability `"bleed_magic": 1` (or `"knockback_magic": 1`).
2. Start the game with `Mode=log`. `logs\proxy-crash.log` should show
   `MagicScaling: game code located (RVAs): Strength 0x6F78F0, ...`, the
   ability under `<mod>: <id> bleed_magic`, and `active: ... hooked`.
3. Use the ability on a creature: a line
   `bleed of '<id>' by entity N: Strength S -> Magic Power M (Mode=log: not applied)`.
4. Set `Mode=active` and compare the bleed numbers (or the knockback collision
   damage) on a character with high Intelligence and low Strength.

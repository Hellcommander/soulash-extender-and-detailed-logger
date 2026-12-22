# AbilityPassives: abilities that grant passives while they last

Status: **implemented as the `AbilityPassives` plugin (`plugins/ability_passives`),
unit-tested with synthetic code bytes, and its locator checked against the real
executable of build 526b6ab4 (mapped as an image, never run): collector
`0x2A6400`, check `0x2A7CB0`, copy `0x2AB860`, append `0x2AA940`, rebuild
`0x2A3C00`. Build 48b8f5cf (0.10.7) recompiled the collector without a frame
pointer; a second code shape covers it (collector `0x2B0400`, check `0x2B1D60`,
copy `0x2B6F00`, append `0x2B5F50`, rebuild `0x2AD980`; docs/game-notes.md).
Not yet run in the game.**

## Why

Soulash 2 has three effect vocabularies:

| Where | Parser | Keys |
| --- | --- | --- |
| ability `effects` | `0x426274` via `0x169F30` | about 115 (bleed, knockback, stun, stacker, ...) |
| amplifier `bonuses[].effect` | **the same parser** (`0x169F30`) | the same keys as abilities |
| passive `effects[].effect` | `0x5238A6` (ids = core_2 `messages.json` `passive_effects`) | 153, about 140 of them not ability keys |

So amplifiers add nothing an ability cannot already say. The amplifier-only
keys seen in mods (`apply_chance`, `repeat_chance`, `slow`,
`target_resistance`, `critical_hit` as a bonus) are not keys of that parser at
all and do nothing. The real gap is the passive effects: `on_attack_cast`,
`on_hit_apply_stack`, `trigger_ability_on_cast`, `critical_damage`,
`damage_negation`, `heal_on_kill`, `dodge`, `block`, `thorns_crit`,
`regeneration_low_health`, `extra_duration`, ... exist only on passives, which
a character gets for good from milestones.

This plugin lets a buff, debuff or stacker carry passives for as long as it is
on the entity.

## For modders

1. Define the passive as usual in your mod's `passives.json` (it needs no
   milestone; a passive no milestone grants is inert in the plain game):

   ```json
   { "id": "my_mod_battle_trance_passive", "name": "Battle Trance", "image": 0,
     "effects": [ { "effect": "critical_damage", "value": 25 },
                  { "effect": "on_attack_cast", "value": "my_mod_spark", "secondary_value": 0.2 } ],
     "description": "..." }
   ```

2. Name the ability that grants it in `<mod>\extender\ability_passives.json`:

   ```json
   {
     "grants": [
       { "ability": "my_mod_battle_trance", "passives": ["my_mod_battle_trance_passive"] },
       { "ability": "my_mod_rage", "passives": ["my_mod_rage_passive"], "min_stacks": 3 }
     ]
   }
   ```

| Field | Meaning |
| --- | --- |
| `ability` | any ability id (any mod) |
| `passives` | 1 to 32 passive ids (any mod's `passives.json`) |
| `min_stacks` | optional, default 1: for a stacker, the live stacks needed |

A grant holds while the ability is one of the entity's **active effects** (an
ability with a `duration` applied to it: self buffs, debuffs on enemies, aura
buffs on allies) or while the entity carries at least `min_stacks` **live
stacks** of it (a stack whose expiry has passed counts as 0, as in the game).
It works on any creature, not only the player. Grants from several mods add up.

The passive behaves exactly like a learned one: its own `restrict_*` / tag
conditions are checked by the game's own code, and every passive effect works.
It does **not** appear in the character's passive list.

Do not grant a passive the character can also learn: the game would then count
it twice while the buff lasts. Use a separate passive id for the buff version.

**Without the extender** the file in `extender\` is ignored and the passive is
never granted, so the buff keeps only its normal ability effects. Write the
ability's description so it reads correctly both ways, or ship the "with
extender" description through the Variants plugin (`docs/variants.md`).

## Configuration (`<game>\SoulashExtender\Plugins\AbilityPassives.ini`)

| Key | Default | Meaning |
| --- | --- | --- |
| `Enabled` | 1 | 0: nothing is hooked |
| `Mode` | `log` | `log`: the hook is installed; each grant that would apply is logged once per (ability, passive, passive effect), nothing is added. `active`: the passives are granted |
| `MaxLogLines` | 200 | log lines per game session |

Nothing is hooked while no mod has grants.

## Game facts (build 526b6ab4, static analysis; names are ours)

* **The collector.** Every passive-effect question goes through
  `Collect(PassiveSystem*, std::vector<Passive>* out, ctx, entity, int effectId, int)`
  (`0x2A6400`, about 140 call sites; the second int is 9 at every site seen).
  It returns copies of the entity's passives that have a row with `effectId`;
  each caller then reads the rows it needs (for example the on-cast trigger
  routine `0x413E80` asks for 117 and reads `value` / `secondary_value` /
  `third_value`).
* **Where learned passives come from.** `PassiveSystem+0x70` is an index
  `std::map<int effectId, std::vector<{std::string milestone; std::string passive}>>`
  rebuilt by `0x2A3C00` (dirty flag `+0x68`) from the milestones (`+0x18`). The
  collector keeps the entries whose milestone is in the entity's learned set
  (component 63, `+0x38`), looks the passive up in the passive table, runs the
  condition check and appends a copy. A second loop does the same for item
  passives (component 30).
* **The passive table.** `PassiveSystem+0x48` is `std::map<std::string, Passive>`
  (key = passive id, `Passive` at node `+0x40`, `sizeof(Passive)` = 0xB8). A
  passive's effect rows are `Passive+0xA0/+0xA8`, 0x70 bytes each, the first int
  being the passive effect id. `+0x68/+0x70` and `+0x7C`, `+0x80/+0x88`, `+0x98`
  hold its conditions.
* **Condition check** `bool Check(_, ctx, entity, const Passive*, effectId, int)`
  (`0x2A7CB0`; the first argument is not used). **Copy** `Passive::Passive(dst, src)`
  (`0x2AB860`). **Append** `vector<Passive>::_Emplace_reallocate(vec, where, src)`
  (`0x2AA940`).
* **Effects component** (type 20): active effects `+0x08/+0x10`, 0x1A0 each,
  starting with the `Ability` (id `std::string` at `+0`; the game's own
  has-effect test `0x74280` compares exactly that string); stacks
  `std::map<std::string,int>` `+0x38`, stack expiry `std::map<std::string,float>`
  `+0x48`, last tick `+0x6C` (docs/triggers.md).

`plugins/common/ability_passive_layout.hpp` lists the byte patterns and how each
find is confirmed (the effect-117 call site, the collector's prologue and
component-63 check, the rebuild's 0x70 row stride, both calls to the same check).

## How the plugin works

* It detours the collector. After the game's own answer, it reads the entity's
  Effects component: the ids of its active effects and, for the abilities some
  rule names, their live stacks.
* For each granted passive it finds the passive in the game's passive table,
  skips it unless it has a row with the asked effect id, runs the game's
  condition check, and appends a copy with the game's own copy / append code,
  exactly as the collector does for a learned passive. The vector is the
  caller's and is destroyed by the caller as usual.
* Nothing is written to the entity, so nothing reaches a save; removing the
  plugin removes the grants.
* Any fault while reading the entity or the table turns the grants off for the
  session; the game keeps its own answer. A granted passive that is not in the
  table is logged once.

## First run (owner)

1. Add one grant (a self buff with a duration and a passive with an easy-to-see
   effect, for example `critical_hit_chance` or `on_attack_cast`).
2. Start with `Mode=log`. `logs\proxy-crash.log` should show
   `AbilityPassives: game code located (RVAs): passive collector 0x2A6400, ...`,
   the grant under `<mod>: 1 passive grant(s)`, and `active: ... collector hooked`.
3. Cast the buff and attack: a line
   `entity N: '<ability>' grants passive '<passive>' for passive effect E (Mode=log: not added ...)`.
4. Set `Mode=active` and check that the passive's effect happens only while the
   buff lasts.

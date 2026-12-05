# Balance check of the arendeth mods (2026-11-14)

A read-only scan of all 18 `arendeth_*` mods in
`<game>\data\mods` against `core_2`. Nothing in the mods was changed.

## How the numbers were made

- **Level curve.** Every vanilla milestone ability that deals damage gives a
  point: unlock level → damage, stamina+health cost, cooldown. A log-linear fit
  per class (spell/weapon × single/area) is the "vanilla curve". At level 1 a
  vanilla spell does about 8 damage, at 30 about 28, at 50 about 65-70.
- **Damage model.** `avg(damage) + magic_power_damage × MP(L) + damage_weapon × W(L)`
  with MP(L) = 5 + 0.6·L and W(L) = 4 + 0.3·L. Magic Power is treated as flat
  bonus damage, as the game's docs describe it.
- **Ratios.** `dmg` = damage ÷ curve, `cost` and `cd` likewise; **power** =
  dmg ÷ the average of the cost and cooldown ratios. 1.0 = vanilla-like.
- **Effect values.** Every numeric key in abilities, amplifiers, passives and
  stacker caps (value × max_stacks) is compared with the range vanilla uses for
  the same key in the same place.

**Not valued by this scan:** stack payoffs and `on_max_stacks_cast` triggers,
summons and pools, damage over time, amplifiers socketed onto abilities, and
the extender's EffectValues/Triggers data. A low score on a stack-builder or
pool spell is a prompt to check in game, not a verdict.

**Hybrids.** 71 mod abilities (33 of them milestone unlocks) carry both
`magic_power_damage` and `damage_weapon`. No vanilla ability does, so whether the game adds the two is
unverified. The scan assumes it does. If it does not, every hybrid score below
drops (Arcane Ballistics, Chain Magic and Cindertusk are all hybrids).

## Fixes applied 2026-11-15 (owner-approved)

All six "likely mistakes" below were fixed in the live mod files. Each file
still parses, only the listed lines changed, and line endings were kept. Each
mod's CHANGELOG has an entry under Unreleased / Fixed. **Not yet tested in
game.**

| Fix | Files |
| --- | --- |
| `magic_power_per_entity` 200 → **10** (16 rows) | Chaos Weaving `passives.json` (6), `extender/variants/passives.json` (6) and `tools/build_wild_entities.py` line 262; Cindertusk, Astral and Void `passives.json` |
| Bloodward `damage_reduce_percent` 5.0 → **0.05** | Sanguimancy `abilities/Bloodward.json`. It was 12.0 at creation, then 5.0; read as percent. |
| Capillary Rupture `damage_bonus_percent` 20.0 → **0.2** | Sanguimancy `abilities/Capillary_Rupture.json`. It had been 20.0 since creation. |
| Pressure Spike stamina 0 → **4** | Sanguimancy `abilities/Pressure_Spike.json`. Commit ddf8427 (2026-09-29) set the cost to 0 in the same edit that raised its cooldown from 0 to 7. The 7-turn cooldown is kept. |
| Soak `duration` 50 → **6** | Hydromancy `ability_stackers.json`. It was 6 at first release and became 50 in 218ce07. |
| `max_potential` 275 → **260** | 60 More Potential `character.json` (core_2 200 + 60, matching the mod's name and description) |

Backups of every touched file from before the fixes:
`C:\Users\Arend\AppData\Local\Temp\claude\85098af4cd3c38b9\8d2c67cf-6b7b-4226-97a2-723b7ec93a84\scratchpad\backup-2026-11-15`.
Astral, Sanguimancy and Hydromancy are git repositories; nothing was
committed. All three already had other uncommitted edits.

## Tuning applied 2026-11-16 (owner-approved)

`bleed_per_damage` is bleed stacks per point of damage dealt (see
`docs/magic-scaling.md`); vanilla uses it only on the Open Wound amplifier, at
0.2. Amplifier values add to the ability's own. Sanguimancy, the bleed mod,
keeps 2.5× vanilla on its main abilities; incidental bleed and amplifiers sit
near vanilla. Tooltips that stated a number were updated, and every mod's
CHANGELOG has an entry under Unreleased / Changed. **Not yet tested in game.**
The per-turn damage of a bleed stack is unverified, so the values keep ratios
to vanilla rather than target exact damage.

| Mod | Entry | Was | Now |
| --- | --- | --- | --- |
| Sanguimancy | Pressure Spike, Hypertensive Field | 2.0 | 0.5 |
| Sanguimancy | Laceration Bleed | 1.0 | 0.5 |
| Sanguimancy amp | Rupture Mastery | 4 | 0.5 |
| Sanguimancy amp | Vein Tap, Cascade Hemorrhage | 2 | 0.3 |
| Sanguimancy amp | Crimson Jump | 1 | 0.2 |
| Hydromancy | Water Jet | 3.0 | 0.3 |
| Hydromancy | Geyser Burst (+ extender variant) | 1.0 | 0.2 |
| Hydromancy amp | Pinprick Bleed | 1 | 0.2 |
| Arborborn | Heartwood Seed Grenade | 2.0 | 0.3 |
| Arborborn | Piercing Charge | 1.0 | 0.25 |
| Baromancy | Gale Claw (+ variant) | 2.0 | 0.3 |
| Baromancy | Wind Lance, Shear Nova (+ variant), Air Slice | 1.0 | 0.2 |
| Acid | Thermotoxic Spray (+ variant) | 1.0 | 0.2 |
| Void | Void Corrosion Beam | 1.0 | 0.2 |

Stacker caps: Acid Corrosion `max_stacks` 999 → **10** (tooltip rewritten to
list the real reductions); Astral Frostburn 9999 → **20**, like Void Corrosion,
in `ability_stackers.json` and `extender/variants/ability_stackers.json`. The
pass-through trigger stackers (Frosty Trigger Stacker, Void Corrosion Trigger;
duration 0) keep 9999.

Backups from before the tuning:
`C:\Users\Arend\AppData\Local\Temp\claude\85098af4cd3c38b9\8d2c67cf-6b7b-4226-97a2-723b7ec93a84\scratchpad\backup-2026-11-16`.

## 1. Likely mistakes (fixed 2026-11-15, see above)

| Mod | Where | Value | Vanilla | Why it looks wrong |
| --- | --- | --- | --- | --- |
| Chaos Weaving, Cindertusk, Astral, Void | passives `magic_power_per_entity` | **200** per entity (10 rows: Capacitor Loop, Daemon Program, Debt Collector, Mote Swarm, Refraction, Rift Flux; Herd Instinct ×2; Empowered Shatterfrost; Empowered Death Caps) | 10 (Hell) | Same bug as Runic audit B3, fixed there to 10 on 2026-11-07. Every amplifier in these mods already uses 10. The passive form is itself unconfirmed, so this is either inert or +200 MP per summon. |
| Sanguimancy | Bloodward (L34, self, 10 turns, cd 20) | `damage_reduce_percent` **5.0** | 0.33 (Painless) | 500 % reduction for half the uptime. Probably meant 0.5 or 0.05. |
| Sanguimancy | Capillary Rupture (L11, cd 3) | `damage_bonus_percent` **20.0** | 0.1-0.5 | +2000 %. Probably meant 0.20. |
| Sanguimancy | Pressure Spike (L1) | cost **0** stamina, 0 health | every vanilla damage ability costs | Free true damage + `bleed_per_damage` 2.0 at level 1. |
| Hydromancy | Soak stacker | `duration` **50** | 3-8 | Its own tooltip says "Lasts 6 turns". |
| 60 More Potential | `character.json` | `max_potential` **275** | 200 | Description says +60 (200 → 260); the file adds 75. |

## 2. Overtuned

**`bleed_per_damage` is used at 5-20× vanilla.** Vanilla uses it once, on the
Open Wound amplifier at 0.2. It adds `damage dealt × value` bleed with no
Endurance reduction (docs/magic-scaling.md).

- Abilities: Water Jet **3.0** (Hydromancy), Pressure Spike 2.0 and
  Hypertensive Field 2.0 (Sanguimancy), Geyser Burst 1.0 (Hydromancy), Void
  Corrosion Beam 1.0 (Void).
- Amplifiers: Rupture Mastery **4.0**, Vein Tap 2.0, Cascade Hemorrhage 2.0,
  Crimson Jump 1.0 (Sanguimancy); Pinprick Bleed 1.0 (Hydromancy).
- Sanguimancy's passives also sum `increase_effect_value: bleed` to 0.40
  (vanilla's best skill: 0.15).

**Uncapped stackers.** Vanilla caps at 5-10 (Freeze 50).
- Acid **Corrosion**: max 999, each stack −2 physical, −2 none, −1 acid/frost/nature
  resistance for 8 turns; Acid Dart (L1, cd 3) and Etch add one per cast. Its
  tooltip says "lowers resistance by 1". No vanilla stacker touches resistance.
- Astral **Frostburn** and its trigger stacker: max 9999.
- Void Corrosion reaches 20 poison + 200 % poison effect at full stacks
  (capped, but steep).

**Single abilities well above the curve**

| Mod | Ability | Lvl | Damage vs curve | Cost / cd vs curve | Note |
| --- | --- | --- | --- | --- | --- |
| Hydromancy | Water Bolt | 11 | 1.64× | 0.75× / 0.57× | power 2.5, the hottest in the set; also 10 Soak stacks per cast (vanilla max 5) |
| Hydromancy | Deluge | 50 | 99 vs 70 | 0.91× / 1.25× | |
| Hydromancy | Water Jet, Splash Step, Waterfall Blast | 14-36 | 1.24-1.39× | ≤1.1× | power 1.4-1.6 |
| Void | Void Collapse | 6 | 2.45× (23 vs 9), radius 3, range 8 | 1.76× / 2.29× | strongest early-game spike |
| Void | Void Corrosion Beam, Void Relay | 12-18 | 1.47-1.75× | ~1× | |
| Arcane Ballistics | Arc Beam, Static Shot, Shatterfrost Lance, Astral Volley | 5-23 | 1.7-2.15× | 1.2-1.8× | all hybrids, all 10 % crit |
| Astral | Astral Frostline | 1 | 1.9× | 0.78× / 1.11× | hybrid |
| Arborborn | Bark Slam | 17 | 1.97× | 1.07× / 1.5× | |
| Arborborn | Pounce and Rend | 22 | 1.58× | **cost 0** | free hybrid with lunge 3 + bleed |
| Cosmic | Meteorite Slam, Asteroid Drop | 12, 22 | 1.92×, 1.96× | ~1.3× / 1.6× | |
| Chaos Weaving | Chaos Bolt | 1 | 1.5× | 0.97× / 0.71× | |
| Cindertusk | Tusk Gore | 3 | 1.63× | 0.94× / 0.9× | hybrid |
| Sanguimancy | Pressure Dump | 22 | 1.61× | 0.9× / 1.23× | |

**Amplifiers far outside vanilla**
- Baromancy Wall Collision `knockback_damage_percent` **20**, Light Collision 10
  (vanilla 3).
- Astral Clarity Surge: `damage_as_life` **0.4** (vanilla amp 0.02) on top of
  −5 cooldown, −0.6 cast time and a random cooldown reset.
- Astral Overdrawn: `repeat_ability_second_weapon` **1.0** (vanilla 0.2) and
  `increase_target_cooldown` 10 (vanilla 3). It does put 10 Fatigue stacks on
  the caster, so this may be the intended trade.
- Runic Leeching Etch `damage_as_life` 0.25 (vanilla 0.02).
- `damage_per_stacks` 2-3 on seven amplifiers (vanilla Unleash: 1).

**Check the unit**
- Astral Mantle `parry_chance` **30** (vanilla Bushido: 2).
- Arcane Ballistics `stacker_count` 8 and 10 (Electric Rail Shot, Electric
  Singularity Collapse); vanilla max 5.

**Runic Magic throws.** 65 crafted throw abilities, all with a **1-turn
cooldown**. At their recipe level they do 1-3.5× vanilla bombs (vanilla bombs: 8-24
average damage, radius 2-3, 5-10 turn cooldown, no Magic Power scaling). From
level 38 they reach 66-83 damage in radius 3-4 with stun/fear/vulnerable 2. The
only limit is supply: each Powered Rune costs one rune + one Rune Charge (one
resource of type 6), and the Conjure spells on the Rune Rollers make any tier
of rune for 0 stamina on a 2-turn cooldown. How fast a player can feed this in
practice needs an in-game look.

## 3. Under the curve

- **Cinderstorm** (median power 0.49): cost 1.5× and cooldown 1.7× vanilla for
  0.88× damage. Heatwave (L12, 6 damage, cd 18), Fire Rain (L7, cd 16),
  Cinderstorm (L22, cd 24). Part of its damage is converted to Cinder stacks
  and the Meteor Storm trigger, which this scan cannot value, so test it
  before buffing.
- **Acid Magic** (median 0.55): Acid Gag (L28), Hemolysis (L39) and Total
  Dissolution (L50, cost 16, cd 20) trail the curve. Its real power is the
  uncapped Corrosion shred; if Corrosion gets a cap, Acid needs damage back.
- **Astral Crystal Cage** (L33): 23 stamina, 45-turn cooldown, the steepest
  price in the set (the longest vanilla cooldown is 30, Honorable Execution
  aside).

## 4. Mods ranked (median over milestone damage abilities)

| Mod | n | hybrids | power | damage | cost | cooldown |
| --- | --- | --- | --- | --- | --- | --- |
| Hydromancy | 9 | 0 | 1.39 | 1.39 | 0.91 | 1.08 |
| Arcane Ballistics | 11 | 11 | 1.33 | 1.66 | 1.32 | 1.29 |
| Astral Magic | 6 | 4 | 1.30 | 1.38 | 1.06 | 1.39 |
| Void Magic | 7 | 1 | 1.23 | 1.47 | 0.98 | 1.15 |
| Arborborn | 11 | 2 | 1.15 | 1.13 | 0.93 | 1.29 |
| Cosmic Magic | 9 | 0 | 1.08 | 1.21 | 1.11 | 1.45 |
| Sanguimancy | 9 | 0 | 1.03 | 1.35 | 1.06 | 1.66 |
| Chain Magic | 9 | 9 | 0.98 | 1.24 | 1.22 | 1.16 |
| Baromancy | 8 | 0 | 0.93 | 1.07 | 1.04 | 1.33 |
| Cindertusk | 6 | 6 | 0.91 | 1.48 | 1.43 | 1.85 |
| Chaos Weaving | 7 | 0 | 0.86 | 1.41 | 1.38 | 2.15 |
| Improvised Weapons | 9 | 0 | 0.83 | 1.31 | 1.62 | 1.88 |
| Acid Magic | 10 | 0 | 0.55 | 0.82 | 1.29 | 1.49 |
| Cinderstorm Magic | 8 | 0 | 0.49 | 0.88 | 1.49 | 1.74 |

Not ranked (no milestone damage abilities): Runic Magic (item throws, above),
Reactive Crafting (four throws at or under vanilla bombs), Golem Race, Canopy,
60 More Potential.

## 5. Structure, noted only

- Every combat skill gives **40** +1 statistic points (levels 11-50) against
  vanilla's 29. This is the toolkit's Skill Stat Rebalance default, so it is
  deliberate, but it stacks with the level-30 +10 % mastery.
- Passive counts: Runic 32, Astral 24, Chaos Weaving 20, Void 20 (vanilla 4-8,
  one skill 14). More always-on rows means more total power even when each row
  is modest.
- Golem Dense Frame `carry_capacity` 40, Runic passives 65 total (vanilla
  10-20 per row, 20 per skill).

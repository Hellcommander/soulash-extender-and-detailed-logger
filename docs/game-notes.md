# Soulash 2 game notes (static analysis)

Findings about `Soulash 2.exe` that the extender depends on. Everything here
came from reading files only: the executable was never run, patched, or
loaded for this analysis. Addresses are RVAs (add the runtime image base; the
image uses ASLR). **Every RVA is valid only for the exact executable hash it
is listed under.** Reproduce them with `tools/pe_xrefs.py`.

| Build | `version.txt` | SHA-256 (first 8) | Seen in |
| --- | --- | --- | --- |
| newest | 0.10.7 | `48b8f5cf` | Steam update 2026-12-05; offline layout check (`--layouts`), three plugins re-verified (see below) |
| previous | 0.10.6.1 | `526b6ab4` | Steam update 2026-11-06; plugins verified the ability-bar layout at load (see below) |
| older | 0.10.5.1 | `60b72c10` | Steam update 2026-10-31; ability-bar layout re-verified (see below) |
| older | 0.10.4.0.1 | `924e1ef3` | game moved to `D:\games\Steam\...`; re-verified below; ability-bar probe runs |
| older | 0.10.3.4 | `d10cec5f` | analysed in the sections below |
| older | unknown | `7cec802f` | `proxy-crash.log` (2026-09-28), 23 crashes |
| older | unknown | `09565e8d` | `proxy-crash.log`, 1 crash |

Only the current build is available for disassembly, so crash addresses from
older builds cannot be mapped onto it.

## Load point (the first BugSplat call)

Verified statically for build `d10cec5f`:

- `BugSplat64.dll` is a **static import** of the game, so the loader maps it
  (and the proxy's `DllMain` runs) before the executable's entry point
  (`0x80B7A0`). The proxy does no work in `DllMain`, by design.
- The CRT start-up path reaches a wide-to-narrow `argv` wrapper at `0x80BBE0`,
  which calls the game's `main` at **`0x6E0D70`** (call site `0x80BD0B`).
- `main`'s first action is `IsDebuggerPresent()` (`0x6E0D93`). Only when it
  returns 0 does `main` build a path string and construct the crash sender:
  `MiniDmpSender::MiniDmpSender` at **`0x6E0FB5`**. That is the first proxy API
  call and therefore the point at which the extender starts.
- After the constructor `main` installs CRT handlers (`set_terminate`,
  `_set_purecall_handler`, `_set_invalid_parameter_handler`,
  `_set_new_handler`, `signal`, `set_unexpected`), then calls
  `sendAdditionalFile` (`0x6E10F0`) and `setGuardByteBufferSize` with `0x1400000`
  (`0x6E110C`). The destructor is reached through the game's own vtable
  (`0x6E1250` is its scalar deleting destructor); the game overwrites the
  object's vtable pointer after construction and allocates only 0x10 bytes.
- Before the constructor, `main` calls one import (`IsDebuggerPresent`) and
  local helpers that look like string/path handling; two of those helpers
  (`0x7E4130`, `0x7BBAC0`) were not inspected. No SDL or thread-creating import
  is called directly on that path, so the extender should run before SDL
  initialisation, before data mods are read, and before game threads exist.
  That is an inference from the call list, **not verified at runtime**.

Consequences:

1. **Under a debugger the BugSplat trigger never fires**: `IsDebuggerPresent()`
   makes `main` skip the crash sender entirely, so the proxy is never called.
   The proxy therefore also starts from a thread created in `DllMain` when a
   debugger is already attached (see the README's debugger fallback).
2. The extender's loader runs on its own worker thread, concurrently with the
   game's `main`. It is racing the game from the very first instruction after
   the constructor returns; plugins must not assume the game is paused.
3. The two-step ordering the plugin API promises (load, then POSTLOAD) says
   nothing about game state. There is currently no "data loaded" message.

## Re-verification on build `924e1ef3` (0.10.4.0.1)

Same method, static only. The structure is unchanged; addresses moved:

| What | `d10cec5f` | `924e1ef3` |
| --- | --- | --- |
| `main` (calls `IsDebuggerPresent` first) | `0x6E0D70` | `0x6E5080` |
| `MiniDmpSender` constructor call (first proxy call) | `0x6E0FB5` | `0x6E52C5` |
| `sendAdditionalFile` / `setGuardByteBufferSize` calls | `0x6E10F0` / `0x6E110C` | `0x6E5400` / `0x6E541C` |
| destructor wrapper | `0x6E1250` | `0x6E5560` |
| start of mod loading (`"Loading mods:"`) | `0x4D9760` | `0x4DDB70` |
| `mod.json` readers (`data/mods/{}/mod.json`) | `0x4DC9C0` ... | `0x4E0DD0`, `0x4E1250`, `0x4E1340`, `0x5985B0` |
| passive loader (`restrict_shield`) | `0x509430` | `0x50D840` (same 16 keys) |
| ability loader (`one_of`) | `0x420E50` | `0x424CF0` (same 24 keys) |

The BugSplat call is still the first thing `main` does after `IsDebuggerPresent`,
so the load-point conclusions above hold. Anchors found by string or RTTI name
survived; every fixed RVA shifted by roughly 0x4000-0x4300, which is exactly
why plugins should use the anchor API rather than addresses.

## Build `48b8f5cf` (0.10.7, 2026-12-05): three plugins needed new patterns

Static, from `native-tests.exe --layouts` (run by `scripts\CheckGameUpdate.cmd`)
before the game was started on this build. The Steam update kept the proxy
(`BugSplat64.dll` still the extender, vendor file unchanged `4016763c`).

On the unchanged plugins, every string and RTTI anchor was still found, and
the ability-bar, trigger, throw and effect-value layouts verified as before.
Three checks failed:

| Plugin | What changed in 0.10.7 | Fix |
| --- | --- | --- |
| ExtraEffects, MagicScaling | `UseAbility::update` (`0x759E90`) calls the effect dispatcher (now `0x346750`) with the 4th argument loaded as `mov r9d,[rdi+1A0h]` instead of `mov r9d,[r9]`. It now also passes 3 stack arguments and uses the result as a bool. The stable part `mov r8,r13; mov edx,r14d; mov r12,[rsp+x]; mov rcx,[r12+8]; call` is unique in the function. | `plugins/common/dispatch_site.hpp` accepts both loads. The dispatcher detour already forwarded 8 arguments and the full return value. |
| AbilityPassives | The passive collector (`0x2B0400`) was recompiled without a frame pointer: system in `r12`, locals on `rsp`. Same callees and offsets: check `0x2B1D60`, copy `0x2B6F00`, grow `0x2B5F50`, rebuild `0x2AD980`, table at `system+0x48`, index at `+0x70`, dirty flag at `+0x68`, `Passive` `0xB8` bytes, rows at `+0xA0`/`0x70`. New: a section for component 30 (the changelog's "Usable component can now grant one passive") with its own filter `0x2B2630`. | A second code shape in `ability_passive_layout.hpp` (`Shape0107`). The 0.10.6.1 shape is kept. |

Other RVAs on this build, from the same run: `DrawActionBar` vtable
`0x8FECD8`, player entity id global `0xB36AB8`, save-name singleton
`0xB37790+0xC60`, on-cast trigger `0x4208C0`, on-attack `0x41E0B0`, kill
`0x6F1660`, turn `0x5C85C0`, damage `0x4C7590`, parry `0x4C77C0`, attack end
`0x6E9F70`, deflect `0x6670B0`, game clock `0x20990`, ability registry
`0x8BAD0`, secondary/third value readers `0x41F460`/`0x41F550`.

Changelog 0.10.7 items that may matter to mods using the extender, not yet
checked in game:

- Passives can now be switched off on the Skills screen; a disabled passive's
  effects do not apply. Passives granted by AbilityPassives are added after
  the game's own collection, so the toggle is not expected to affect them.
- New Ring Square ability shape, `artifacts.json`, crafting animations,
  `summon` and `ruin_settlement` commands: none of them touch hooked code.

## Build `526b6ab4` (0.10.6.1, 2026-11-06): extender survived the update

Unlike the other sections, this is from runtime logs, not static analysis.
The Steam update again kept the proxy (`BugSplat64.dll` still the proxy,
`BugSplat64_original.dll` the vendor file), and `check-install.ps1` reported
no plugin pin mismatch. In both game sessions after the update
(`logs\proxy-crash.log`, pids 114296 and 30384) AbilityBarProbe and
AbilityBarWheel accepted the build through their load-time layout check and
hooked as before; one session loaded the mods twice, ten minutes apart, with
no crash entry. RVAs derived from the logged runtime addresses (image base
`0x7FF7CD770000` in pid 30384):

| What | `60b72c10` | `526b6ab4` |
| --- | --- | --- |
| `DrawActionBar` vtable / `update` | `0x8D70C0` / `0x401120` | `0x8DF328` / `0x405060` |
| player entity id global | `0xB07668` | `0xB11D6C` |
| AbilityUser vtable | `0x8C14C8` | `0x8C9528` |
| `SDL2.dll!SDL_PollEvent` IAT slot | not recorded | `0x8A43A8` |

The struct offsets were not re-read by hand; the plugins' pattern check
(`plugins/common/ability_bar_layout.hpp`) passing is the evidence. TestBot was
disabled in both sessions, so its Steam-stats blocking and screen detection
have not run on this build yet. Game changelog 0.10.6 lists no engine change
that touches the extender; the only modding change is `required_items` on
producers.

### Trigger and component anchors (static, 2026-11-06; used by the Triggers plugin)

Full write-up: [triggers.md](triggers.md). All RVAs for `526b6ab4`; the plugin
re-derives them from code patterns at load instead of trusting these numbers.

| What | RVA |
| --- | --- |
| `UseAbility::update` (RTTI `UseAbility` slot 1; logs `"UseAbility: Entity {} is casting {}. Applying effects."`) | `0x73E690` |
| engine on-cast passive trigger routine (effect 117), called from `0x73F80E` | `0x413E80` |
| `EntityAttack` attack resolution (logs `"EntityAttack: Attacked entity {}"`), from `EntityAttack::update 0x6C9D10` | `0x6CAD00` |
| engine on-attack passive trigger routine (effect 100), called from `0x6CBEAD` | `0x411670` |
| queued-ability consumer (`"Queued Ability"`), `"Repeat Ability"` consumer | `0x744050`, `0x743D20` |
| passive-effect name → id resolver (ids = `messages.json` `passive_effects`) | `0x5238A6` |
| passive collector `(singleton, out, ctx, entity, effectId, 9)` | `0x2A6400` |
| ability registry singleton (`std::map<std::string, Ability>` at `0xB0F490`), `map::at` | `0x8B4A0`, `0x4249F0` |
| `Ability` size / copy / destructor | `0x198` / `0x77520` / `0x6DA60` |
| game `operator new` / `operator delete(p, size)` / `std::deque<Ability*>::_Growmap` | `0x81E020` / `0x81E2E0` / `0x2BD350` |
| `hasComponent(ctx, entity, componentTypeId)` | `0x678950` |
| component registry: `std::vector<ECStorageBase*>` at `ctx+0x100`, index = component-type id; constructor | `0x436EC0` |
| component getters: Ability user `0x92360` (0x260), Equipment `0x284B0` (0x150), Health `0x282E0` (0x40), Item `0x3B030` (0x18), Skills `0x12DF40` (0x88), Stamina `0x85450` (0x28), Tags `0x42E80` (0x20), Weapon `0x1838A0` (0x68), Actor `0x28690` (0x20), Effects `0x92160` (0x70), Player `0x28100` (0x130), Position `0x27AE0` (0x30) | |
| systems registered by `0x4378D0`: `OnDeath::update` (kill passives 101/102) `0x6D0D00`, `ProgressEffects::update` `0x5AE060`, `ProgressEvents::update` `0x5B10A0`, `EntityAttack::update` `0x6C9D10`, `RangedAttack::update` `0x6EEE90` | |
| kill passive routine `(system, killer, victim, pos*, effectId)`, called from `OnDeath::update` at `0x6D130D` (101) / `0x6D133D` (102); the killer is Health `+0x30` of the victim | `0x6D5E70` |
| per-entity turn tick `(system, entity)` (collects passive 63), called from `ProgressEffects::update` at `0x5AE1A0` once per turn per entity with Effects; neighbours `0x5AF4F0` / `0x5B0220` | `0x5AFAD0` |
| game clock getter → static struct `0xB01DE8` (`+0x00` year, `+0x04` day of year, `+0x10` days per year = 100, `+0x14` 1440 turns/day, `+0x18` time, `+0x20` day part index as shown by the UI; `+0x28..+0x2B` are byte flags, there is no year-part field and no year-part translator: seasons are derived from the day); day-part translator (`"Unable to find translation for day part {}."`) | `0x205F0`; `0x4CFEF0` |
| engine bug: the heal message builder (strings `"ability "`, `" (reverse heal)"`) formats ability effect message 4 (`'{} regains {:.0f} health.'`, translator `0x4D0600(…, 4, success)`) with an **int** amount via the 2-arg format helper `0xE84A0` → `fmt::vformat` throws `fmt::format_error` "invalid format specifier" (int with `.0f`). Unhandled, the game's terminate handler runs the deliberate null write `xor eax,eax; mov [rax],0Dh` (the `0xC0000005 … target=0` crash record); the Triggers plugin's exception logger names the throw | `0x33B670` (call at `0x33BF92`); `0x6F3A10` |
| attack resolution internals: hit roll `rand/2^53` vs success rate at `0x6CB193`; miss path grants Parry XP `(ctx, attacker, defender, float)` `0x4BA1E0` (`"core_2_Parry"`); damage `[rbp+60h]` from `0x4BC2F0`, applied inline at `0x6CB928`; post-damage call `(ctx, attacker, target, damage)` at `0x6CBBD0`; final call `(system, attack*, weaponType, critical)` at `0x6CC0E2`; attack struct: attacker `+0`, target `+0x90` | `0x4BA1E0`, `0x4BC2F0`, `0x4B9FB0`, `0x6CED40` |
| deflection check `(system, attacker, attackQueue*, r9) → bool` from `EntityAttack::update` at `0x6CA6EE`; queue data `+0x18`, capacity `+0x20`, index `+0x28`, entry target `+0x4C`; message builder (`"EntityAttack: Attack deflected."`) | `0x64B110`; `0x6CEB00` |
| Effects component (type 20, 0x70): active effects `+0x08/+0x10` (0x1A0 each), stacks `map<string,int>` `+0x38`, stack expiry `map<string,float>` `+0x48`, last tick time `+0x6C`; Party component (type 50, 0x10, getter `0x27CC0`): companions only, `+0x0C` hold position; `ECStorage` entity-id vector `+0x20/+0x28` | |
| Equipment `+0x70/+0x78`: `vector<int>` of backpack item entities (serialiser `0x77900` writes count + ids after the slots; `AStashItems 0x40B10` walks it); Name component (type 44, 0xF0, getter `0x27EB0`): `+0x08` data id string (`803` = core_2 Wheat Bread), `+0x28` display name; Stackable (type 64, 0x10, getter `0x27CC0`): `+0x08` count | |

## Build `60b72c10` (0.10.5.1, 2026-10-31): ability bar unchanged

The Steam update kept the installed proxy (the vendor DLL was not replaced:
`BugSplat64.dll` is still the proxy, `BugSplat64_original.dll` the vendor
file). Static re-check of everything the ability-bar plugins use:

| What | `924e1ef3` | `60b72c10` |
| --- | --- | --- |
| `DrawActionBar` vtable / `update` / `handleInput` | `0x8CEFE0` / `0x3FC3F0` / `0x3FC720` | `0x8D70C0` / `0x401120` / `0x401450` |
| player entity id global | `0xAFE668` | `0xB07668` |
| AbilityUser / UI-state getters | `0x91DA0` / `0x27D30` | `0x91FA0` / `0x27F20` (same page table, strides 0x260 / 0x130) |
| AbilityUser vtable (dtor, serialise, deserialise) | `0x8B9430` | `0x8C14C8` (`0x6C650`, `0x6C910`, `0x6D090`) |
| ability save formatter (`id*int*count`) | `0x3627E0` | `0x3672E0` |
| player save writer (`"Saving player"`) | `0x6D09C0` area | `0x6D79D0` |

Every struct offset (`context+0x100`, registry `+0x08`/`+0x1A0`, UI mode
`+0x60`, blocked-mode mask `0x13200060400`, `AbilityUser+0x68` toggle, `+0xB0`
timer, bar rectangle `+0x14/+0x20/+0x24/+0x28`) is byte-identical. Only the
player-id global moved, so both plugins now derive it from `DrawActionBar::update`
at load and verify every pattern instead of trusting an exe hash
(`plugins/common/ability_bar_layout.hpp`; `native-tests.exe --ability-bar-layout
<exe> 401120 401450 6d79d0` runs the same check on a file and prints
`verified=1, player id rva 0xb07668`).

The installed copy at this location has the vendor `BugSplat64.dll` and no
`BugSplat64_original.dll`, i.e. the extender is not installed there. It also
now ships `data.7z` (about 420 MB) next to an extracted `data\` folder.

### Ability bar (located statically; probe plugin written, not yet run)

Full write-up: [ability-bar.md](ability-bar.md). Summary for build `924e1ef3`:

- The bar is the UI system `DrawActionBar` (RTTI, vtable `0x8CEFE0`, 5 virtuals;
  `update` `0x3FC3F0`, `draw` `0x3FC4A0`, `handleInput` `0x3FC720`). Keymap
  actions are not dispatched through a switch table: each UI system asks
  `0x5FA7D0` for the key bound to a gameplay-key id and polls the InputManager
  (`0x7D4170`), which is why no id table was found earlier.
- "Ability Bar Switch" (65) is handled at `0x3FC933`-`0x3FC9B9`: it toggles the
  `int` at **`AbilityUser+0x68`** (0 <-> 1). Slots are `int slots[24]` at
  `AbilityUser+0x08` (2 sets x 12, `-1` empty, else an index into the ability
  vector at `+0x70`). `AbilityUser` is a 0x260-byte component fetched with
  `0x91DA0(storage, g_playerEntityId @ 0xAFE668)`.
- Saves are text (`player.sav`, `Ability user;24|...`): the serialiser writes
  exactly 24 slots and never the current set; the deserialiser has no bound
  check, so extra sets must be stored by the extender, not in the save.
- The mouse wheel already becomes synthetic key codes `0x400000A4` (up) and
  `0x40000119` (down) in `InputManager::handleEvent` (`0x7EFC80`).
- `plugins/ability_bar_probe` is a log-only plugin (vtable pass-through on
  `update`, hash-gated) that verifies the above at runtime; the owner's steps
  are in ability-bar.md section 2.1. Tools: `tools/pe_rtti.py`, `tools/asm_fn.py`.

## Anchors for the previous build (`d10cec5f`)

Found through string cross-references; roles are inferred from the strings and
from the game's own `errors.log` and are **not** runtime-verified.

| RVA | What | Evidence |
| --- | --- | --- |
| `0x6E0D70` | `main` | called from the argv wrapper; first call is `IsDebuggerPresent` |
| `0x4D9760` | start of mod loading | only user of `"Loading mods:"`; log shows `~~ Initializing mods loading. ~~` then `Loading mods:` |
| `0x4DC9C0` | reads one mod's `mod.json` | uses `data/mods/{}/mod.json` and the "Missing necessary mod info" error |
| `0x4DD4B0`, `0x4DB0C0` | mod info validation | same error string |
| `0x4DE420`, `0x4DE800`, `0x4DEC20` | `assets.json` loading | `{}/assets.json`, "Missing assets.json file" |
| `0x4DBEC0` | entity file loading | `data/mods/{}/entities/{}.json` patterns |
| `0x659B80` | main menu setup | only user of `"main_menu"` |
| `0x7F1870` | Steam workshop publishing | `Steam workshop: ...` messages |

The executable contains MSVC RTTI (for example `.?AVMainMenuScreen@@`).
Resolving classes and vtables by RTTI name is a better long-term anchor than
fixed RVAs, because names survive rebuilds that shift addresses.

## Crashes already recorded on this machine

`logs/proxy-crash.log` holds output in this project's diagnostics format from
earlier runs of a proxy build in the real game. It contains 24 access
violations, **all null-pointer writes**, none with a plugin or file-issue
breadcrumb (no plugin was loaded then):

| Build | Count | Fault RVA | Stack (exe RVAs, innermost first) |
| --- | --- | --- | --- |
| `7cec802f` | 8 | `0x6E7E52` | `0x8134EA` (CRT/thread start) |
| `7cec802f` | 7 | `0x6E7E52` | `0xE3681`, `0x42687D`, `0x4E55BE` |
| `7cec802f` | 7 | `0x6E7E52` | `0xE3681`, `0x50D247`, `0x4E20F5` |
| `7cec802f` | 1 | `0x6E7E52` | `0xE3681`, `0x426897`, `0x4E55BE` |
| `09565e8d` | 1 | `0x6DF222` | `0x8096FA` (CRT/thread start) |

Reading: one defect (a write through a null pointer in a single function)
accounts for 23 of 24 records on the older build, reached from at least three
call paths that sit in the same address neighbourhood as the data-mod loading
code. That is a lead, not a diagnosis: the function cannot be inspected
because that executable is no longer installed, and the current build has
different addresses. Next time it crashes with the current build the log will
show whether the signature persists.

### Resolved (2026-11-09): the "null write" is the game's crash funnel

It persisted, and it is not a defect of its own. On `526b6ab4` the two
crashes of 2026-11-07 fault at `0x6F3A12` (write to address 0) with this
stack: `0x6F3A12` < ucrtbase < `0x81EBCA` < BugSplat64_original < ntdll <
... < VCRUNTIME140 (the C++ throw). Static reading:

- `0x6F3A10` is `xor eax,eax; mov dword ptr [rax],0Dh; ret`: a deliberate
  null write. Function `0x6F3A60` registers it six times (terminate, purecall,
  invalid-parameter and similar CRT handlers) so that BugSplat sees every
  such failure as an access violation.
- `0x81EB70` is the CRT's unhandled-exception filter: for an MSVC C++
  exception (`0xE06D7363`) it calls `terminate()` (`0x8268A0`), which runs
  the handler above.

So **every uncaught C++ exception in the game ends as the same null write**,
and the crash record alone cannot tell them apart. `0x6E7E52` on `7cec802f`
(23 of the 24 old records) is very likely the same funnel; that exe is gone,
so this cannot be checked.

The second 2026-11-07 crash was named by the Triggers plugin's first-chance
exception log 5 s before it: `std::out_of_range` "invalid map<K, T> key",
thrown by `std::map::at` (`0x822540`) from `0x4B7A0B`, in `0x4B6AB0`, called
from `0x4B3F1A` < `0x4B4132` < `0x33E92C` (the `AbilityDamage` function
`0x33D140`). `0x4B6AB0` walks the entity's active stacks (`+0x40` = stack
count), fetches each stack's ability from the registry (`0x8B4A0`), and for
every effect of type `13` (integer, `0x4B770C`) or `73` (float, `0x4B77B4`)
calls `.at(type)` on a map inside the ability (`+0xC8` of the copied
ability) and compares the mapped value with the damage kind being computed.
When a stack's ability carries effect 13 or 73 but has no entry for that type
in the map, `.at` throws, nothing catches it, and the game dies. Most likely
a mod-defined stack whose damage-bound effect lacks its damage type. Effect
13 is `resistance` and 73 is `resistance_percent` (parser `0x427372` /
`0x4273B7`); the mapped value is an int compared with the damage kind, i.e. the
resisted damage type. Every vanilla ability with `resistance` also sets
`effects.damage_type` (Wet, Cold, the resist potions); the code that fills the
`+0xC8` map from it was not located. On 2026-11-10 seven arendeth abilities
had a lasting `resistance` without `damage_type` and were given one (Vitriol
Step, Astral Overdrawn, Mana Shroud, Order from Chaos, Cinderstorm Ward,
Stellar Ward, Bloodward). Rule for mods: never use `resistance` /
`resistance_percent` without `effects.damage_type`. The first crash
(06:38Z, pid 36436) predates the Triggers exception log, so its cause is
unknown.

Since 2026-11-09 the core crash record names this directly (proxy builds
after that date; the installed proxy must be updated first):
`last_cpp_exception_same_thread={age_ms=... type=.?AVout_of_range@std@@
what="invalid map<K, T> key" throw_stack=Soulash 2.exe+0x822562 < Soulash
2.exe+0x4B7A10 < ...}`. That field is the thread's most recent C++ throw. In
the terminate path it is the uncaught one, because nothing else can be thrown
between the throw and the funnel. The stack walk also goes to 32 frames
instead of 12, so the throw site appears in `frame[...]` too.

## Not yet done

- No runtime verification of any of the above (nothing was launched).
- No game function has a stable, documented hook point yet. The mod-loading
  entry (`0x4D9760`) is the best candidate for a "data about to load" message.
- An exe-hash-keyed anchor table that plugins can query.

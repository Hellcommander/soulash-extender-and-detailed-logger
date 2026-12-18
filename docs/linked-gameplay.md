# Linked gameplay

Set Enabled=1 and Mode=linked in Triggers.ini, Variants.ini, EffectValues.ini
and ExtraEffects.ini, then restart. Keep the original DLL names. This profile
is for the Arendeth mods that ship replacement files and trigger programs.
Standalone Mode=active still runs independently. Avoid mixing active and linked.
To use the editor on plain files, set all four to Mode=log before startup.

Each linked plugin starts in log mode. Plugins that passed their startup
checks announce readiness at POSTLOAD. Only after all four have checked in
does POSTPOSTLOAD enable replacement files, trigger execution, extra effects
and ability values. Check SoulashExtender/compat-report.txt for four
"linked gameplay active" entries. Earlier log lines describe startup before
the readiness check. A missing member keeps linked plugins in log mode.
Check logs/proxy-crash.log for rejected data, missing hooks or an outdated pin.
This checks startup only. A runtime failure still needs a restart because the
engine may already have loaded variant data. Editor writes in linked gameplay
follow the Variants policy and go to extender/editor_saves.

Run native-tests.exe --layouts against the installed game executable after
updates. For an offline startup check, compile tests/linked_startup.cpp with
cl /std:c++17 /EHsc and pass the game folder and an isolated folder containing
the four DLLs and their linked INIs as arguments. It reads actual mod files,
maps the game without starting it and stubs detours and import writes.
Expect 4/4 (exit 0), or 0/4 (exit 1) with a member disabled.

In-game checks on a disposable save

* Toggle Turbulence Field off and on. Check the attack event and passive count.
* Cast Ionic Thunderstorm at level 50. Expect three bolts immediately and
  two on each of the next four holder turns around the original area.
* Apply ten Shatterfrost stacks in one hit. Expect one native surge plus one extra.
* Throw a powered rune. Check landing aim and one item consumed. A completely
  failed queue leaves the item in place. Successful queuing does not prove impact.

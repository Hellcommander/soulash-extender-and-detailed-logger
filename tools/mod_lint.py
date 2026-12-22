"""Find mod data that Soulash 2 silently ignores (read-only; standard library only).

  python -I tools/mod_lint.py <mods folder> [mod ...] [--exe <Soulash 2.exe>] [--all]
  python -I tools/mod_lint.py --self-test

The game never reports an unknown effect name, damage type or misspelled id:
the row just does nothing. This scan compares every mod (default: every folder
with a mod.json except core_2; or the mods named) against two references:

  * core_2's own data (the vanilla vocabulary: ability effect keys, passive
    effect names, damage type names, every id), and
  * the game executable (a key can be known to the exe without vanilla using
    it; short keys are compiled into code as immediates, which is checked too).

Findings:
  DEAD      not in vanilla data, not in the exe and not an extender key: the
            game ignores it. Exit code 1 when there is at least one.
  EXTENDER  only one of the extender plugins reads it (docs/extra-effects.md,
            docs/magic-scaling.md); without the plugin it does nothing.
  BADTYPE   a damage type name vanilla never uses (`electric`, `water`, ...).
  BADREF    a passive / stacker value that names no id; "case of X" when only
            the capitalisation differs (ids are case-sensitive).
  UNUSED    (with --all) known to the exe but used by no vanilla file:
            plausible, unverified.

<mod>\\extender\\ and tools\\ folders are skipped (the plugins validate those).
Without --exe the exe is looked up two folders above the mods folder; without
an exe every non-vanilla key is reported as DEAD.
"""
import glob
import json
import os
import re
import sys
import tempfile

# Keys an extender plugin gives meaning to (ability `effects` / amplifier rows).
EXTENDER_KEYS = {
    "critical_hit": "ExtraEffects", "slow": "ExtraEffects", "target_resistance": "ExtraEffects",
    "repeat_chance": "ExtraEffects", "apply_chance": "ExtraEffects", "stacker_target": "ExtraEffects",
    "stackers": "ExtraEffects", "triggers": "ExtraEffects", "trigger_ability": "ExtraEffects",
    "knockback_magic": "MagicScaling", "bleed_magic": "MagicScaling",
    "clear_self_stackers": "ExtraEffects",
    "clear_timed_on_stacker": "ExtraEffects",
    "end_self_transformation": "ExtraEffects",
}
# Plain bookkeeping keys a mod may carry at the top of an ability file.
IGNORED_TOP = {"_file", "_comment", "note", "notes"}
DAMAGE_TYPE_EFFECTS = {"damage_type_reduction", "damage_type_percent", "damage_negation", "heal_on_damage_type",
                       "target_resistance"}
REF_EFFECTS = {"on_attack_cast", "on_attack_stack", "trigger_ability_on_cast", "stamina_on_stack_consume",
               "on_damage_type_stack", "on_max_stacks"}


def load(path):
    try:
        with open(path, encoding="utf-8-sig") as handle:
            return json.load(handle)
    except (OSError, ValueError):
        return None


def rows(data):
    if isinstance(data, list):
        return [r for r in data if isinstance(r, dict)]
    if isinstance(data, dict):
        return [r for v in data.values() if isinstance(v, list) for r in v if isinstance(r, dict)]
    return []


def data_files(mod_dir, pattern):
    for path in glob.glob(os.path.join(mod_dir, pattern), recursive=True):
        parts = os.path.relpath(path, mod_dir).replace("\\", "/").split("/")
        if parts[0] in ("extender", "tools", ".git"):
            continue
        yield path


class Exe:
    def __init__(self, path):
        self.data = b""
        if path and os.path.isfile(path):
            with open(path, "rb") as handle:
                self.data = handle.read()

    def knows(self, key):
        if not self.data:
            return False
        raw = key.encode()
        if (b"\0" + raw + b"\0") in self.data:
            return True
        # Compiled as immediates: every 8/4-byte chunk of the key appears.
        parts, i = [], 0
        while i < len(raw):
            size = next(s for s in (8, 4, 2, 1) if len(raw) - i >= s)
            parts.append(raw[i:i + size])
            i += size
        return len(raw) >= 4 and all(self.data.find(p) != -1 for p in parts if len(p) >= 4)


class Vocabulary:
    def __init__(self, core):
        self.ability_keys, self.passive_effects, self.damage_types, self.ids = set(), set(), set(), set()
        for path in glob.glob(os.path.join(core, "abilities", "**", "*.json"), recursive=True):
            ability = load(path)
            if not isinstance(ability, dict):
                continue
            for section in ("effects", "effects_keys"):
                self.ability_keys.update((ability.get(section) or {}).keys())
            if isinstance((ability.get("effects") or {}).get("damage_type"), str):
                self.damage_types.add(ability["effects"]["damage_type"].lower())
        for name in ("passives.json", "ability_amplifiers.json", "ability_stackers.json"):
            for row in rows(load(os.path.join(core, name))):
                for effect in row.get("effects") or []:
                    if not isinstance(effect, dict):
                        continue
                    if name == "passives.json":
                        self.passive_effects.add(effect.get("effect"))
                    else:
                        self.ability_keys.add(effect.get("effect"))
                    if effect.get("effect") in DAMAGE_TYPE_EFFECTS and isinstance(effect.get("value"), str):
                        self.damage_types.add(effect["value"].lower())


def collect_ids(mods_dir, ids):
    def walk(node):
        if isinstance(node, dict):
            if isinstance(node.get("id"), str):
                ids.add(node["id"])
            for value in node.values():
                walk(value)
        elif isinstance(node, list):
            for value in node:
                walk(value)
    for path in glob.glob(os.path.join(mods_dir, "*", "**", "*.json"), recursive=True):
        if os.sep + "tools" + os.sep in path or "/tools/" in path:
            continue
        walk(load(path))


def lint_mod(mod_dir, vocab, exe, ids, report, show_unused):
    mod = os.path.basename(mod_dir.rstrip("\\/"))
    lower_ids = {i.lower(): i for i in ids}

    def key_finding(where, key, vanilla_set):
        if key in vanilla_set or key in IGNORED_TOP:
            return
        if key in EXTENDER_KEYS:
            report("EXTENDER", mod, where, "%s (needs %s)" % (key, EXTENDER_KEYS[key]))
        elif exe.knows(key):
            if show_unused:
                report("UNUSED", mod, where, key)
        else:
            report("DEAD", mod, where, key)

    def damage_type(where, name):
        if isinstance(name, str) and vocab.damage_types and name.lower() not in vocab.damage_types:
            report("BADTYPE", mod, where, name)

    def reference(where, value):
        if not isinstance(value, str) or value.count("_") < 2 or value in ids:
            return
        hint = lower_ids.get(value.lower())
        report("BADREF", mod, where, "%s (case of %s)" % (value, hint) if hint else value)

    for path in data_files(mod_dir, os.path.join("abilities", "**", "*.json")):
        ability = load(path)
        if not isinstance(ability, dict):
            continue
        where = "abilities/" + os.path.basename(path)
        for section in ("effects", "effects_keys"):
            for key in (ability.get(section) or {}):
                key_finding("%s %s" % (where, section), key, vocab.ability_keys)
        damage_type(where, (ability.get("effects") or {}).get("damage_type"))

    for name, vanilla in (("passives.json", vocab.passive_effects), ("ability_amplifiers.json", vocab.ability_keys),
                          ("ability_stackers.json", vocab.ability_keys)):
        path = os.path.join(mod_dir, name)
        for row in rows(load(path)) if os.path.isfile(path) else []:
            where = "%s %s" % (name, row.get("id"))
            for effect in row.get("effects") or []:
                if not isinstance(effect, dict) or not isinstance(effect.get("effect"), str):
                    continue
                effect_name = effect["effect"]
                if name == "passives.json":
                    if effect_name not in vanilla:
                        if exe.knows(effect_name):
                            if show_unused:
                                report("UNUSED", mod, where, effect_name)
                        else:
                            report("DEAD", mod, where, effect_name)
                else:
                    key_finding(where, effect_name, vanilla)
                if effect_name in DAMAGE_TYPE_EFFECTS:
                    damage_type("%s %s" % (where, effect_name), effect.get("value"))
                if effect_name == "on_damage_type_stack":
                    damage_type("%s %s" % (where, effect_name), effect.get("secondary_value"))
                if effect_name in REF_EFFECTS:
                    reference("%s %s" % (where, effect_name), effect.get("value"))
            if isinstance(row.get("on_max_stacks_cast"), str):
                reference("%s on_max_stacks_cast" % where, row["on_max_stacks_cast"])


def run(mods_dir, names, exe_path, show_unused, out=print):
    core = os.path.join(mods_dir, "core_2")
    if not os.path.isdir(core):
        out("ERROR: %s has no core_2 folder" % mods_dir)
        return 2
    if exe_path is None:
        exe_path = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(mods_dir))), "Soulash 2.exe")
    exe = Exe(exe_path)
    if not exe.data:
        out("NOTE: no game executable at %s; keys vanilla does not use are reported as DEAD" % exe_path)
    vocab = Vocabulary(core)
    ids = set()
    collect_ids(mods_dir, ids)
    if not names:
        names = sorted(n for n in os.listdir(mods_dir)
                       if n != "core_2" and os.path.isfile(os.path.join(mods_dir, n, "mod.json")))
    counts = {}

    def report(kind, mod, where, what):
        counts[kind] = counts.get(kind, 0) + 1
        out("%-8s %s: %s: %s" % (kind, mod, where, what))

    for name in names:
        lint_mod(os.path.join(mods_dir, name), vocab, exe, ids, report, show_unused)
    out("%d mod(s): %s" % (len(names), ", ".join("%d %s" % (v, k) for k, v in sorted(counts.items())) or "clean"))
    return 1 if counts.get("DEAD") or counts.get("BADTYPE") or counts.get("BADREF") else 0


def self_test():
    def write(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as handle:
            json.dump(data, handle)
    with tempfile.TemporaryDirectory() as root:
        mods = os.path.join(root, "mods")
        write(os.path.join(mods, "core_2", "abilities", "a.json"),
              {"id": "core_a", "effects": {"thorns": 1, "damage_type": "fire"}, "effects_keys": {"stacker": "x"}})
        write(os.path.join(mods, "core_2", "passives.json"),
              [{"id": "core_p", "effects": [{"effect": "on_attack_cast", "value": "core_a", "secondary_value": 1},
                                            {"effect": "damage_type_reduction", "value": "electricity"}]}])
        write(os.path.join(mods, "core_2", "ability_stackers.json"), [{"id": "core_stack", "effects": []}])
        write(os.path.join(mods, "m", "mod.json"), {"id": "m"})
        write(os.path.join(mods, "m", "abilities", "b.json"),
              {"id": "m_mod_b", "effects": {"damage_reflect": 2, "thorns": 1, "slow": 0.1, "damage_type": "water"}})
        write(os.path.join(mods, "m", "passives.json"),
              [{"id": "m_p", "effects": [{"effect": "movement_percent", "value": -0.1},
                                         {"effect": "on_attack_cast", "value": "M_Mod_B", "secondary_value": 0.3},
                                         {"effect": "damage_type_reduction", "value": "electric"}]}])
        write(os.path.join(mods, "m", "extender", "variants", "abilities", "c.json"),
              {"id": "m_c", "effects": {"nonsense_key": 1}})
        lines = []
        code = run(mods, [], os.path.join(root, "missing.exe"), False, lines.append)
        text = "\n".join(lines)
        checks = [
            (code == 1, "exit code 1 with findings"),
            ("DEAD     m: abilities/b.json effects: damage_reflect" in text, "dead ability key"),
            ("EXTENDER m: abilities/b.json effects: slow (needs ExtraEffects)" in text, "extender key"),
            ("BADTYPE  m: abilities/b.json: water" in text, "bad ability damage type"),
            ("DEAD     m: passives.json m_p: movement_percent" in text, "dead passive effect"),
            ("BADREF   m: passives.json m_p on_attack_cast: M_Mod_B (case of m_mod_b)" in text, "case-mismatched id"),
            ("BADTYPE  m: passives.json m_p damage_type_reduction: electric" in text, "bad passive damage type"),
            ("thorns" not in text, "vanilla key accepted"),
            ("nonsense_key" not in text, "extender folder skipped"),
        ]
        failed = [message for ok, message in checks if not ok]
        for message in failed:
            print("FAIL: " + message)
        if failed:
            print(text)
            return 1
        print("mod_lint self-test passed (%d checks)" % len(checks))
        return 0


def main(argv):
    args = argv[1:]
    if args == ["--self-test"]:
        return self_test()
    exe = None
    if "--exe" in args:
        index = args.index("--exe")
        exe = args[index + 1]
        del args[index:index + 2]
    show_unused = "--all" in args
    args = [a for a in args if a != "--all"]
    if not args or args[0].startswith("-"):
        print(__doc__)
        return 2
    return run(args[0], args[1:], exe, show_unused)


if __name__ == "__main__":
    sys.exit(main(sys.argv))

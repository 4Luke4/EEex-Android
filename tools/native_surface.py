#!/usr/bin/env python3
"""Inventory of the EEex compatibility surface that `api/eeex_api.json` does not (fully) describe.

The registry lists the Lua functions named `EEex_*` that upstream's Lua defines or calls. Mods can
also depend on things the registry cannot see, because they are not Lua source:

  1. NATIVE `EEex_*` FUNCTIONS: C++ published to Lua with the prefix `EEex_`
     (`exposeToLua(L, prefixed("Name"), fn)`, in the InfinityLoader repository: InfinityLoaderDLL/ and
     LuaBindingsCore/). The registry marks the ones Lua only *calls* as `called-only`.
  2. THE `EEex` MODULE: C++ functions bound with tolua as `EEex.Name(...)` (generated files
     `EEexLua_generated.cpp`, one per game build). Upstream Lua calls them, and mods may too;
     the registry has no `EEex.*` name at all.
  3. SCRIPT KEYWORDS: names that game scripts (BCS) use as actions, triggers and objects, patched in
     through `EEex/patch/*.IDS`. They are a different contract again.

This tool reads two LOCAL checkouts and prints NAMES AND COUNTS ONLY (nothing of upstream is copied
or stored). Run it from the repository root:

    git clone https://github.com/Bubb13/EEex            /path/to/EEex
    git clone https://github.com/Bubb13/InfinityLoader  /path/to/InfinityLoader
    python3 tools/native_surface.py --eeex /path/to/EEex --infinityloader /path/to/InfinityLoader [--json]

It is evidence for docs/adr/0009-native-surface-inventory.md; the method (which patterns count as a
definition) is in this file so a reader can judge it.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

REGISTRY = Path(__file__).resolve().parent.parent / "api" / "eeex_api.json"

# `exposeToLua(L, prefixed("Name"), fn)` publishes the global `EEex_Name`.
EXPOSE = re.compile(r'exposeToLua\(\s*\w+\s*,\s*prefixed\("([A-Za-z0-9_]+)"\)')
# tolua module functions: `tolua_function(L, "Name", &tolua_function_EEex_Name)` inside the EEex module.
TOLUA_EEEX_FUNCTION = re.compile(r'tolua_function\(\s*\w+\s*,\s*"([A-Za-z0-9_]+)"\s*,\s*&tolua_function_EEex_\1\s*\)')
TOLUA_USERTYPE = re.compile(r'tolua_usertype\(\s*\w+\s*,\s*"([A-Za-z0-9_:<>]+)"\s*\)')
# Calls of the module from Lua: `EEex.Name(`
MODULE_CALL = re.compile(r"\bEEex\.([A-Za-z_][A-Za-z0-9_]*)\s*\(")


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8", errors="replace")


def native_sources(infinityloader: Path) -> dict[str, set[str]]:
    """Names (without the `EEex_` prefix) published to Lua, per top-level directory of the checkout."""
    found: dict[str, set[str]] = {}
    for path in sorted(infinityloader.rglob("*.cpp")):
        names = set(EXPOSE.findall(read(path)))
        if names:
            found.setdefault(path.relative_to(infinityloader).parts[0], set()).update(names)
    return found


def tolua_trees(infinityloader: Path) -> dict[str, Path]:
    """Every generated `EEexLua_generated.cpp`, keyed by the directory of the game build it belongs to."""
    trees = {}
    for path in sorted(infinityloader.rglob("EEexLua_generated.cpp")):
        trees[path.relative_to(infinityloader).parts[0]] = path
    return trees


def lua_module_calls(eeex: Path) -> set[str]:
    calls: set[str] = set()
    for path in sorted((eeex / "EEex" / "copy" / "EEex_scripts").glob("*.lua")):
        calls.update(MODULE_CALL.findall(read(path)))
    return calls


def ids_keywords(eeex: Path) -> set[str]:
    """`EEex_*` words in the IDS patches (script actions, triggers and objects)."""
    words: set[str] = set()
    for path in sorted((eeex / "EEex" / "patch").glob("*.IDS")):
        words.update(re.findall(r"\bEEex_[A-Za-z0-9_]+", read(path)))
    return words


def only_in_comments(eeex: Path, name: str) -> bool:
    """True when `name` is mentioned in the Lua scripts, and every mention is inside a `--` comment line."""
    pattern = re.compile(r"\b" + re.escape(name) + r"\b")
    mentioned = False
    for path in sorted((eeex / "EEex" / "copy" / "EEex_scripts").glob("*.lua")):
        for line in read(path).splitlines():
            if pattern.search(line):
                mentioned = True
                if not line.lstrip().startswith("--"):
                    return False
    return mentioned


def classify_called_only(registry: dict, natives: set[str], ids: set[str], eeex: Path) -> dict[str, list[str]]:
    """Why each `called-only` registry name has no Lua definition."""
    classes: dict[str, list[str]] = {
        "native (exposeToLua)": [],
        "script keyword (IDS)": [],
        "comment only": [],
        "unresolved": [],
    }
    for function in registry["functions"]:
        name = function["name"]
        if function["source"] != "called-only":
            continue
        if name.startswith("EEex_") and name[5:] in natives:
            classes["native (exposeToLua)"].append(name)
        elif name in ids:
            classes["script keyword (IDS)"].append(name)
        elif only_in_comments(eeex, name):
            classes["comment only"].append(name)
        else:
            classes["unresolved"].append(name)
    return classes


def inventory(eeex: Path, infinityloader: Path, registry: dict) -> dict:
    by_directory = native_sources(infinityloader)
    natives = set().union(*by_directory.values()) if by_directory else set()
    names = {f["name"] for f in registry["functions"]}
    ids = ids_keywords(eeex)
    calls = lua_module_calls(eeex)
    trees = {}
    for tree, path in tolua_trees(infinityloader).items():
        text = read(path)
        bound = set(TOLUA_EEEX_FUNCTION.findall(text))
        trees[tree] = {"module_functions": len(bound), "usertypes": len(set(TOLUA_USERTYPE.findall(text))),
                       "called_by_lua_but_not_bound": sorted(calls - bound)}  # fmt: skip
    return {
        "registry_names": len(names),
        "registry_called_only": sum(1 for f in registry["functions"] if f["source"] == "called-only"),
        "native_eeex_functions": len(natives),
        "native_eeex_functions_by_directory": {k: len(v) for k, v in sorted(by_directory.items())},
        "native_eeex_functions_not_in_registry": sorted("EEex_" + n for n in natives if "EEex_" + n not in names),
        "called_only_classes": {k: len(v) for k, v in classify_called_only(registry, natives, ids, eeex).items()},
        "called_only_unresolved": classify_called_only(registry, natives, ids, eeex)["unresolved"],
        "module_functions_called_by_upstream_lua": len(calls),
        "registry_names_starting_with_EEex_dot": sum(1 for n in names if n.startswith("EEex.")),
        "tolua_trees": trees,
        "ids_keywords": len(ids),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--eeex", type=Path, required=True, help="local checkout of Bubb13/EEex")
    parser.add_argument("--infinityloader", type=Path, required=True, help="local checkout of Bubb13/InfinityLoader")
    parser.add_argument("--registry", type=Path, default=REGISTRY)
    parser.add_argument("--json", action="store_true", help="print JSON instead of text")
    args = parser.parse_args(argv)
    for label, path, marker in (
        ("--eeex", args.eeex, "EEex/copy/EEex_scripts"),
        ("--infinityloader", args.infinityloader, "InfinityLoaderDLL"),
    ):
        if not (path / marker).is_dir():
            print(f"error: {label} {path} has no {marker} (is it the right checkout?)", file=sys.stderr)
            return 2
    result = inventory(args.eeex, args.infinityloader, json.loads(read(args.registry)))
    if args.json:
        print(json.dumps(result, indent=2, sort_keys=True))
    else:
        for key, value in result.items():
            print(f"{key}: {value}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

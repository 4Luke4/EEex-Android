#!/usr/bin/env python3
"""Regenerate api/eeex_api.json: the registry of the public EEex Lua API names.

PURPOSE
    EEex-Android must keep the *interface* of upstream EEex so existing WeiDU mods keep
    working: function names and parameter lists. This script records exactly that, and
    nothing else, from a local checkout of the upstream repository.

WHAT IS (AND IS NOT) COPIED
    Only the function NAME, its PARAMETER NAMES, the defining file name and whether upstream
    documents it (`@bubb_doc`). No function bodies, no comments, no logic. Upstream has no
    license, so the project's clean-room rule (CONTRIBUTING.md section 1) limits us to the
    interface that mods call.

USAGE
    git clone https://github.com/Bubb13/EEex /path/to/upstream      # outside this repo
    tools/extract_api.py --upstream /path/to/upstream

STATUS FIELD
    Every function starts as "unimplemented". Contributors change it to "implemented"
    (code exists) and then "verified" (checked on a device against a real mod) in their PRs;
    tools/check_api.py enforces the vocabulary and reports coverage.

SOURCES OF AN ENTRY (`source` field)
    lua-nested   same, but indented (inside a wrapper function or `if`); local functions excluded.
    lua          defined by a global `function EEex_X(...)` / `EEex_X = function(...)` in upstream Lua.
    alias        `EEex_Old = EEex_New` style assignment; `alias_of` names the target. Old names
                 are what existing mods may call, so they are part of the contract.
    called-only  upstream Lua CALLS this name but defines it nowhere in the upstream Lua (for
                 example EEex_Malloc, EEex_Free, EEex_BAnd). It is presumably registered by
                 upstream's compiled component, whose source is not part of these repositories,
                 so this is NOT verified. Parameters are unknown (`params` is null). The list is
                 a LOWER BOUND: a native function that upstream Lua never calls but mods do is
                 not visible here.

WHAT THE REGISTRY DOES NOT COVER (yet)
    * Engine userdata types and fields exposed to Lua (for example CGameSprite members).
      That surface is generated from engine structure layouts, which must first be derived
      from the game libraries; see ROADMAP.md.
    * Functions that upstream defines dynamically (loops, metatables).
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

SOURCES = ("lua", "lua-nested", "alias", "called-only")
REGISTRY = Path(__file__).resolve().parent.parent / "api" / "eeex_api.json"

# Only definitions that start in column 0 are global API; indented ones are nested helpers.
#   function EEex_Area_GetVisible()                 -> name, params
#   EEex_Foo_Bar = function(a, b)                   -> same
DEFINITION_RE = re.compile(
    r"^(?:function\s+(?P<n1>(?:EEex_|B3)[\w.:]*)\s*\((?P<p1>[^)]*)\)"
    r"|(?P<n2>(?:EEex_|B3)[\w.]*)\s*=\s*function\s*\((?P<p2>[^)]*)\))",
    re.MULTILINE,
)
# Same definitions but INDENTED (inside `(function() ... end)()` wrappers or `if` blocks). They
# are still globals unless declared `local`, which is checked separately.
NESTED_RE = re.compile(
    r"^[ \t]+(?:function\s+(?P<n1>(?:EEex_|B3)[\w.:]*)\s*\((?P<p1>[^)]*)\)"
    r"|(?P<n2>(?:EEex_|B3)[\w.]*)\s*=\s*function\s*\((?P<p2>[^)]*)\))",
    re.MULTILINE,
)
LOCAL_RE = re.compile(r"^[ \t]*local\s+(?:function\s+)?((?:EEex_|B3)\w*)", re.MULTILINE)
# `EEex_Old = EEex_New` (a plain alias; the right-hand side is a name, not a call/function).
ALIAS_RE = re.compile(
    r"^(?P<new>(?:EEex_|B3)[\w.]*)[ \t]*=[ \t]*(?P<old>(?:EEex_|B3)[\w.]*)[ \t]*(?:--.*)?$", re.MULTILINE
)
# A call to a global EEex/B3 function. The lookbehind skips member calls (`obj.EEex_X(`).
CALL_RE = re.compile(r"(?<![\w.:])((?:EEex_|B3)\w*)\s*\(")
DOC_RE = re.compile(r"@bubb_doc\s*\{\s*([^}\n]+?)\s*\}")


def upstream_commit(path: Path) -> str:
    return subprocess.run(
        ["git", "-C", str(path), "rev-parse", "HEAD"], capture_output=True, text=True, check=True
    ).stdout.strip()


def is_private(name: str) -> bool:
    """Upstream marks internals with a `_Private` infix or a method/field starting with `_`."""
    return "_Private" in name or re.search(r"[.:]_", name) is not None


def extract(upstream: Path) -> list[dict]:
    functions: dict[str, dict] = {}
    scripts = upstream / "EEex" / "copy"
    if not scripts.is_dir():
        sys.exit(f"error: {scripts} not found; is --upstream an EEex checkout?")
    texts = {p: p.read_text(encoding="utf-8", errors="replace") for p in sorted(scripts.rglob("*.lua"))}

    def entry(name, params, file, documented, source, alias_of=None):
        return {
            "name": name, "params": params, "file": file, "documented": documented,
            "visibility": "private" if is_private(name) else "public",
            "source": source, "alias_of": alias_of, "status": "unimplemented",
        }  # fmt: skip

    # 1. Definitions in Lua.
    for path, text in texts.items():
        documented = {m.group(1).split(",")[0].strip() for m in DOC_RE.finditer(text)}
        for match in DEFINITION_RE.finditer(text):
            name = match["n1"] or match["n2"]
            params = [p.strip() for p in (match["p1"] if match["n1"] else match["p2"]).split(",") if p.strip()]
            if name not in functions:  # first definition wins; later ones are overrides/patches
                functions[name] = entry(name, params, path.name, name in documented, "lua")
    # 1b. Indented definitions of names that are not `local` anywhere (locals are not API).
    local_names = {m.group(1) for text in texts.values() for m in LOCAL_RE.finditer(text)}
    for path, text in texts.items():
        for match in NESTED_RE.finditer(text):
            name = match["n1"] or match["n2"]
            params = [p.strip() for p in (match["p1"] if match["n1"] else match["p2"]).split(",") if p.strip()]
            if name not in functions and name not in local_names:
                functions[name] = entry(name, params, path.name, False, "lua-nested")
    # 2. Aliases (only when the target is a known function or another alias).
    for path, text in texts.items():
        for match in ALIAS_RE.finditer(text):
            new, old = match["new"], match["old"]
            if new != old and new not in functions and old in functions:
                target = functions[old]
                functions[new] = entry(new, target["params"], path.name, False, "alias", old)
    # 3. Called but never defined anywhere in the upstream Lua.
    for path, text in texts.items():
        for match in CALL_RE.finditer(text):
            name = match.group(1)
            if name not in functions and name not in local_names:
                functions[name] = entry(name, None, path.name, False, "called-only")
    return sorted(functions.values(), key=lambda f: f["name"])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--upstream", required=True, type=Path, help="local checkout of Bubb13/EEex")
    args = parser.parse_args()

    previous = {}
    if REGISTRY.exists():  # keep the work already recorded (status values)
        previous = {f["name"]: f for f in json.loads(REGISTRY.read_text())["functions"]}
    functions = extract(args.upstream)
    for function in functions:
        if function["name"] in previous:
            function["status"] = previous[function["name"]]["status"]

    registry = {
        "schema": 1,
        "upstream": {"repository": "https://github.com/Bubb13/EEex", "commit": upstream_commit(args.upstream)},
        "statuses": ["unimplemented", "implemented", "verified"],
        "sources": list(SOURCES),
        "functions": functions,
    }
    REGISTRY.parent.mkdir(parents=True, exist_ok=True)
    REGISTRY.write_text(json.dumps(registry, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    public = sum(1 for f in functions if f["visibility"] == "public")
    by_source = {src: sum(1 for f in functions if f["source"] == src) for src in SOURCES}
    print(f"wrote {REGISTRY}: {len(functions)} functions ({public} public); by source: {by_source}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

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

REGISTRY = Path(__file__).resolve().parent.parent / "api" / "eeex_api.json"

# Only definitions that start in column 0 are global API; indented ones are nested helpers.
#   function EEex_Area_GetVisible()                 -> name, params
#   EEex_Foo_Bar = function(a, b)                   -> same
DEFINITION_RE = re.compile(
    r"^(?:function\s+(?P<n1>(?:EEex_|B3)[\w.:]*)\s*\((?P<p1>[^)]*)\)"
    r"|(?P<n2>(?:EEex_|B3)[\w.]*)\s*=\s*function\s*\((?P<p2>[^)]*)\))",
    re.MULTILINE,
)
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
    for path in sorted(scripts.rglob("*.lua")):
        text = path.read_text(encoding="utf-8", errors="replace")
        documented = {m.group(1).split(",")[0].strip() for m in DOC_RE.finditer(text)}
        for match in DEFINITION_RE.finditer(text):
            name = match["n1"] or match["n2"]
            params = [p.strip() for p in (match["p1"] if match["n1"] else match["p2"]).split(",") if p.strip()]
            if name in functions:
                continue  # first definition wins; later ones are overrides/patches
            functions[name] = {
                "name": name,
                "params": params,
                "file": path.name,
                "documented": name in documented,
                "visibility": "private" if is_private(name) else "public",
                "status": "unimplemented",
            }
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
        "functions": functions,
    }
    REGISTRY.parent.mkdir(parents=True, exist_ok=True)
    REGISTRY.write_text(json.dumps(registry, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    public = sum(1 for f in functions if f["visibility"] == "public")
    print(f"wrote {REGISTRY}: {len(functions)} functions ({public} public)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

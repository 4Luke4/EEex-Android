#!/usr/bin/env python3
"""Validate api/eeex_api.json and print implementation coverage.

Fails (exit 1) when the registry is malformed: duplicate names, unknown status, missing
fields, or a name that is not a valid Lua identifier path. Used by CI and by contributors:

    python3 tools/check_api.py            # validate + coverage summary
    python3 tools/check_api.py --list unimplemented --public --documented | head
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

REGISTRY = Path(__file__).resolve().parent.parent / "api" / "eeex_api.json"
NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*(?:[.:][A-Za-z_][A-Za-z0-9_]*)*$")
FIELDS = {"name", "params", "file", "documented", "visibility", "source", "alias_of", "status"}


def validate(registry: dict) -> list[str]:
    problems = []
    statuses = registry.get("statuses", [])
    seen: set[str] = set()
    for index, function in enumerate(registry.get("functions", [])):
        label = function.get("name", f"#{index}")
        if set(function) != FIELDS:
            problems.append(f"{label}: fields {sorted(function)} differ from {sorted(FIELDS)}")
            continue
        if not NAME_RE.match(function["name"]):
            problems.append(f"{label}: not a valid Lua name")
        if function["name"] in seen:
            problems.append(f"{label}: duplicate entry")
        seen.add(function["name"])
        if function["status"] not in statuses:
            problems.append(f"{label}: unknown status '{function['status']}'")
        if function["visibility"] not in ("public", "private"):
            problems.append(f"{label}: unknown visibility '{function['visibility']}'")
        source = function["source"]
        if source not in registry.get("sources", []):
            problems.append(f"{label}: unknown source '{source}'")
        if source == "called-only":
            if function["params"] is not None:
                problems.append(f"{label}: called-only entries must have params null (unknown)")
        elif not isinstance(function["params"], list) or not all(isinstance(p, str) and p for p in function["params"]):
            problems.append(f"{label}: malformed params")
        if (source == "alias") != (function["alias_of"] is not None):
            problems.append(f"{label}: alias_of must be set exactly for alias entries")
    if not registry.get("functions"):
        problems.append("registry contains no functions")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--list", choices=("unimplemented", "implemented", "verified"))
    parser.add_argument("--public", action="store_true", help="with --list: only public functions")
    parser.add_argument("--documented", action="store_true", help="with --list: only upstream-documented functions")
    args = parser.parse_args()

    registry = json.loads(REGISTRY.read_text(encoding="utf-8"))
    problems = validate(registry)
    if problems:
        for problem in problems:
            print(f"::error file=api/eeex_api.json,title=Invalid API registry::{problem}")
            print(f"error: {problem}", file=sys.stderr)
        return 1

    functions = registry["functions"]
    if args.list:
        for f in functions:
            if f["status"] != args.list:
                continue
            if args.public and f["visibility"] != "public":
                continue
            if args.documented and not f["documented"]:
                continue
            params = "?" if f["params"] is None else ", ".join(f["params"])
            print(f"{f['name']}({params})")
        return 0

    public = [f for f in functions if f["visibility"] == "public"]
    print(
        f"registry OK: {len(functions)} functions, {len(public)} public, upstream {registry['upstream']['commit'][:10]}"
    )
    for status in registry["statuses"]:
        count = sum(1 for f in public if f["status"] == status)
        print(f"  public {status:<14} {count:>4}  ({100 * count / max(1, len(public)):.1f}%)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

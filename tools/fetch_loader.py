#!/usr/bin/env python3
"""Pin, verify and download the InfinityLoader-Android libraries that an EEex-Android release bundles.

Why this exists
---------------
Users should need ONE download (the EEex-Android release) to patch their game, not one from each
repository. The EEex-Android release workflow therefore copies the loader libraries
(``libInfinityLoader-<abi>.so``) next to ``libEEex-<abi>.so``. Pulling binaries from another repository
into a release is a supply-chain risk, so the exact loader release is *pinned* in
``tools/loader.lock.json`` (tag + SHA-256 of every library), reviewed like source code, and every
download is verified against it. A mismatch aborts the release; nothing is ever fetched "latest".

Sub-commands (stdlib only, no third-party packages)
---------------------------------------------------
check
    Validate ``loader.lock.json`` offline (schema, tag is SemVer, hashes look like SHA-256).
    A lock in the ``pending`` state is valid for CI but not for a release.
pin --tag vX.Y.Z[-pre.N]
    Download the loader release's libraries, cross-check each against the release's own ``SHA256SUMS``
    asset, and write the lock file. Review the diff before committing it.
fetch --dest DIR
    Require a ``pinned`` lock, download every library into DIR and verify it against the lock.
    This is what the release workflow runs.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOCK_FILE = ROOT / "tools" / "loader.lock.json"

# The ABIs a release ships; they are the ones the game APKs contain (see docs/PATCHING.md).
ABIS = ("arm64-v8a", "armeabi-v7a", "x86", "x86_64")
ASSET_FORMAT = "libInfinityLoader-{abi}.so"
SUMS_ASSET = "SHA256SUMS"
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
# SemVer 2.0.0 with the mandatory leading "v" of our git tags.
TAG_RE = re.compile(
    r"^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)"
    r"(?:-(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*)(?:\.(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*))*)?$"
)
REPOSITORY_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")
DOWNLOAD_TIMEOUT_SECONDS = 60
MAX_ASSET_BYTES = 64 * 1024 * 1024  # a loader library is < 1 MB; refuse absurd downloads


class LoaderError(Exception):
    """A violated pinning rule; the message is shown to the user verbatim."""


def asset_names() -> list[str]:
    return [ASSET_FORMAT.format(abi=abi) for abi in ABIS]


# --------------------------------------------------------------------------- #
# Lock file
# --------------------------------------------------------------------------- #
def load_lock(path: Path | None = None) -> dict:
    """Read and validate the lock file. Raises LoaderError describing every problem found."""
    path = path or LOCK_FILE  # looked up at call time so tests can point it elsewhere
    try:
        lock = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise LoaderError(f"{path} does not exist") from None
    except json.JSONDecodeError as err:
        raise LoaderError(f"{path} is not valid JSON: {err}") from None

    problems: list[str] = []
    if lock.get("schema") != 1:
        problems.append(f"unsupported schema {lock.get('schema')!r} (expected 1)")
    repository = lock.get("repository")
    if not isinstance(repository, str) or not REPOSITORY_RE.match(repository):
        problems.append(f"'repository' must look like owner/name, got {repository!r}")
    status = lock.get("status")
    if status == "pinned":
        if not isinstance(lock.get("tag"), str) or not TAG_RE.match(lock["tag"]):
            problems.append(f"'tag' must be a SemVer git tag like v0.1.0, got {lock.get('tag')!r}")
        assets = lock.get("assets")
        if not isinstance(assets, dict) or set(assets) != set(asset_names()):
            problems.append(f"'assets' must list exactly: {', '.join(asset_names())}")
        else:
            for name, digest in assets.items():
                if not isinstance(digest, str) or not SHA256_RE.match(digest):
                    problems.append(f"'assets.{name}' is not a lowercase hex SHA-256: {digest!r}")
    elif status != "pending":
        problems.append(f"'status' must be 'pinned' or 'pending', got {status!r}")
    if problems:
        raise LoaderError(f"{path.name} is invalid:\n  - " + "\n  - ".join(problems))
    return lock


def require_pinned(lock: dict) -> None:
    if lock["status"] != "pinned":
        raise LoaderError(
            "the loader is not pinned yet, so there is nothing safe to bundle. Publish an InfinityLoader-Android "
            "release that contains the fixes the game needs, then run "
            "`python3 tools/fetch_loader.py pin --tag <tag>`, review the diff and merge it."
        )


# --------------------------------------------------------------------------- #
# Download helpers
# --------------------------------------------------------------------------- #
def download(repository: str, tag: str, name: str) -> bytes:
    """Download one release asset over HTTPS (public repository, no credentials are sent)."""
    url = f"https://github.com/{repository}/releases/download/{tag}/{name}"
    request = urllib.request.Request(url, headers={"User-Agent": "eeex-android-fetch-loader"})
    try:
        with urllib.request.urlopen(request, timeout=DOWNLOAD_TIMEOUT_SECONDS) as response:  # noqa: S310 (fixed https URL)
            data = response.read(MAX_ASSET_BYTES + 1)
    except urllib.error.HTTPError as err:
        raise LoaderError(
            f"downloading {url} failed with HTTP {err.code}. Check that release {tag} exists in {repository} "
            f"and has an asset named {name}."
        ) from None
    except (urllib.error.URLError, TimeoutError) as err:
        raise LoaderError(f"downloading {url} failed: {err}") from None
    if len(data) > MAX_ASSET_BYTES:
        raise LoaderError(f"{url} is larger than {MAX_ASSET_BYTES} bytes; refusing it")
    return data


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def parse_sums(text: str) -> dict[str, str]:
    """Parse ``sha256sum`` output (``<hex>  <name>`` or ``<hex> *<name>``) into {basename: hex}."""
    sums = {}
    for line in text.splitlines():
        match = re.match(r"^([0-9a-f]{64}) [ *](?:\./)?(.+)$", line.strip())
        if match:
            sums[match.group(2)] = match.group(1)
    return sums


# --------------------------------------------------------------------------- #
# Commands
# --------------------------------------------------------------------------- #
def cmd_check(_args: argparse.Namespace) -> int:
    lock = load_lock()
    if lock["status"] == "pinned":
        print(f"ok: loader pinned to {lock['repository']} {lock['tag']} ({len(lock['assets'])} libraries)")
    else:
        print("ok: loader lock is valid but PENDING (a release cannot be published until it is pinned)")
    return 0


def cmd_pin(args: argparse.Namespace) -> int:
    if not TAG_RE.match(args.tag):
        raise LoaderError(f"--tag must be a SemVer git tag like v0.1.0-alpha.2, got {args.tag!r}")
    repository = load_lock()["repository"]
    sums = parse_sums(download(repository, args.tag, SUMS_ASSET).decode("utf-8", "replace"))
    assets = {}
    for name in asset_names():
        digest = sha256(download(repository, args.tag, name))
        published = sums.get(name)
        if published is None:
            raise LoaderError(f"the release's {SUMS_ASSET} does not list {name}")
        if published != digest:
            raise LoaderError(
                f"{name}: downloaded SHA-256 {digest} differs from the release's {SUMS_ASSET} ({published}). "
                "Do not pin this release."
            )
        assets[name] = digest
        print(f"  {digest}  {name}")
    lock = {"schema": 1, "repository": repository, "status": "pinned", "tag": args.tag, "assets": assets}
    LOCK_FILE.write_text(json.dumps(lock, indent=2) + "\n", encoding="utf-8")
    load_lock()  # re-validate what was written
    print(f"pinned {repository} {args.tag}; review `git diff tools/loader.lock.json` before committing")
    return 0


def cmd_fetch(args: argparse.Namespace) -> int:
    lock = load_lock()
    require_pinned(lock)
    dest = Path(args.dest)
    dest.mkdir(parents=True, exist_ok=True)
    for name, expected in lock["assets"].items():
        data = download(lock["repository"], lock["tag"], name)
        actual = sha256(data)
        if actual != expected:
            raise LoaderError(
                f"{name} from {lock['repository']} {lock['tag']} has SHA-256 {actual}, but loader.lock.json pins "
                f"{expected}. The release asset changed after it was pinned: do NOT publish; investigate."
            )
        (dest / name).write_bytes(data)
        print(f"verified {name} ({len(data)} bytes) {actual}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("check", help="validate the lock file offline").set_defaults(func=cmd_check)
    pin = sub.add_parser("pin", help="pin a loader release into the lock file")
    pin.add_argument("--tag", required=True)
    pin.set_defaults(func=cmd_pin)
    fetch = sub.add_parser("fetch", help="download and verify the pinned libraries")
    fetch.add_argument("--dest", required=True)
    fetch.set_defaults(func=cmd_fetch)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return args.func(args)
    except LoaderError as err:
        # GitHub Actions turns this into a red annotation carrying the full message.
        print(f"::error title=fetch_loader.py {args.command}::{str(err).replace(chr(10), '%0A')}")
        print(f"error: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

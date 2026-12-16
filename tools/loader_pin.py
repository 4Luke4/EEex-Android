#!/usr/bin/env python3
"""Pin and verify the InfinityLoader-Android source that every EEex-Android release builds and bundles.

Why this exists
---------------
Users should need ONE download (the EEex-Android release) to patch their game, not one from each
repository. The EEex-Android release workflow therefore *builds* the loader library
(``libInfinityLoader-<abi>.so``) from the InfinityLoader-Android source and ships it next to
``libEEex-<abi>.so``. Pulling another repository into a release is a supply-chain risk, so the exact
source is *pinned* in ``tools/loader.lock.json`` by **git commit SHA** (a content hash: it cannot be
repointed), reviewed like any other change. Nothing is ever built from "latest" or from a branch.

Why a commit and not the hash of the built library: the native build embeds absolute build paths,
so the same commit does not produce bit-identical files on different machines. The commit SHA is
the strongest pin that is actually stable.

Sub-commands (stdlib + the ``git`` executable; no third-party packages)
-----------------------------------------------------------------------
check
    Validate ``loader.lock.json`` offline (schema, tag is SemVer, commit looks like a SHA-1).
    A lock in the ``pending`` state is valid for CI but not for a release.
pin --tag vX.Y.Z[-pre.N]
    Resolve the tag to its commit on the loader repository and write the lock file. Review the
    diff before committing it.
abi --loader-src DIR
    Fail unless ``include/infinityloader/loader.h`` here equals the loader's header in DIR (ignoring the
    "vendored copy" banner): the bundled loader must speak the ABI this module was built against.
    ``pin`` and ``verify`` perform the same comparison on the header downloaded at the pinned commit.
latest [--github-output FILE]
    Report whether the loader repository has a newer release than the pinned one (read-only; never
    changes the lock). Used by the scheduled ``loader-watch`` workflow, because Dependabot cannot see
    this pin. See ``cmd_latest`` for the exact comparison rule.
verify [--github-output FILE]
    Release gate: the lock must be ``pinned`` and the tag must still point at the pinned commit
    (detects a moved or deleted tag). Prints, and optionally appends to FILE, ``KEY=VALUE`` lines.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import urllib.error
import urllib.request
from pathlib import Path

# ``release.py`` is a sibling script (stdlib only, no side effects on import) that already implements
# SemVer 2.0.0 precedence; reusing it avoids a second, possibly diverging comparison. It lives next to
# this file, so this import works when the script is run directly or by the unit tests, but NOT with
# ``python3 -I`` (isolated mode drops the script directory from ``sys.path``); no caller uses ``-I``.
import release

ROOT = Path(__file__).resolve().parent.parent
LOCK_FILE = ROOT / "tools" / "loader.lock.json"

SCHEMA = 2
COMMIT_RE = re.compile(r"^[0-9a-f]{40}$")
# SemVer 2.0.0 with the mandatory leading "v" of our git tags.
TAG_RE = re.compile(
    r"^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)"
    r"(?:-(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*)(?:\.(?:0|[1-9]\d*|\d*[a-zA-Z-][0-9a-zA-Z-]*))*)?$"
)
REPOSITORY_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")
GIT_TIMEOUT_SECONDS = 60
HEADER_PATH = "include/infinityloader/loader.h"
VENDORED_HEADER = ROOT / HEADER_PATH


class LoaderError(Exception):
    """A violated pinning rule; the message is shown to the user verbatim."""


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
    if lock.get("schema") != SCHEMA:
        problems.append(f"unsupported schema {lock.get('schema')!r} (expected {SCHEMA})")
    repository = lock.get("repository")
    if not isinstance(repository, str) or not REPOSITORY_RE.match(repository):
        problems.append(f"'repository' must look like owner/name, got {repository!r}")
    status = lock.get("status")
    if status == "pinned":
        if not isinstance(lock.get("tag"), str) or not TAG_RE.match(lock["tag"]):
            problems.append(f"'tag' must be a SemVer git tag like v0.1.0, got {lock.get('tag')!r}")
        if not isinstance(lock.get("commit"), str) or not COMMIT_RE.match(lock["commit"]):
            problems.append(f"'commit' must be a full lowercase 40-hex commit SHA, got {lock.get('commit')!r}")
    elif status != "pending":
        problems.append(f"'status' must be 'pinned' or 'pending', got {status!r}")
    if problems:
        raise LoaderError(f"{path.name} is invalid:\n  - " + "\n  - ".join(problems))
    return lock


def require_pinned(lock: dict) -> None:
    if lock["status"] != "pinned":
        raise LoaderError(
            "the loader source is not pinned, so there is nothing safe to build and bundle. Run "
            "`python3 tools/loader_pin.py pin --tag <InfinityLoader-Android release tag>`, "
            "review the diff and merge it."
        )


# --------------------------------------------------------------------------- #
# git helpers
# --------------------------------------------------------------------------- #
def resolve_tag(repository: str, tag: str) -> str:
    """Commit SHA a tag of ``repository`` points to (annotated tags are peeled to their commit)."""
    url = f"https://github.com/{repository}.git"
    try:
        result = subprocess.run(
            ["git", "ls-remote", url, f"refs/tags/{tag}", f"refs/tags/{tag}^{{}}"],
            capture_output=True,
            text=True,
            check=False,
            timeout=GIT_TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.TimeoutExpired) as err:
        raise LoaderError(f"could not run `git ls-remote {url}`: {err}") from None
    if result.returncode != 0:
        raise LoaderError(f"`git ls-remote {url}` failed: {result.stderr.strip()}")
    refs = dict(line.split("\t")[::-1] for line in result.stdout.splitlines() if "\t" in line)
    commit = refs.get(f"refs/tags/{tag}^{{}}") or refs.get(f"refs/tags/{tag}")
    if commit is None or not COMMIT_RE.match(commit):
        raise LoaderError(f"{repository} has no tag {tag!r}")
    return commit


def list_tags(repository: str) -> dict[str, str]:
    """Every SemVer ``v*`` tag of ``repository`` mapped to the commit it points at (annotated tags peeled).

    Tags that do not match ``TAG_RE`` (foreign names such as ``v2-experimental``) are ignored. One network
    round trip, no clone. For the loader a tag implies a published release: its release workflow creates
    the tag and the (non-draft) GitHub release in a single ``gh release create`` call.
    """
    url = f"https://github.com/{repository}.git"
    try:
        result = subprocess.run(
            ["git", "ls-remote", "--tags", url, "refs/tags/v*"],
            capture_output=True,
            text=True,
            check=False,
            timeout=GIT_TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.TimeoutExpired) as err:
        raise LoaderError(f"could not run `git ls-remote --tags {url}`: {err}") from None
    if result.returncode != 0:
        raise LoaderError(f"`git ls-remote --tags {url}` failed: {result.stderr.strip()}")
    plain: dict[str, str] = {}
    peeled: dict[str, str] = {}
    for line in result.stdout.splitlines():
        commit, _, ref = line.partition("\t")
        if not ref.startswith("refs/tags/") or not COMMIT_RE.match(commit):
            continue
        name = ref[len("refs/tags/") :]
        # An annotated tag is listed twice: the tag object, then ``name^{}`` = the commit we want.
        if name.endswith("^{}"):
            peeled[name[:-3]] = commit
        else:
            plain[name] = commit
    tags = {name: peeled.get(name, commit) for name, commit in plain.items() if TAG_RE.match(name)}
    return tags


def newest_tag(tags: dict[str, str], pinned_tag: str) -> str | None:
    """Highest tag by SemVer precedence, or None when no tag is eligible.

    Stable releases only, unless the pinned tag is itself a pre-release: a project pinned to a stable
    loader should not be nagged about pre-releases, while one already on a pre-release series (every
    loader release so far) must see its next pre-release.
    """
    try:
        pinned_is_pre = release.SemVer.parse(pinned_tag[1:]).is_prerelease
        parsed = {name: release.SemVer.parse(name[1:]) for name in tags}
    except release.ReleaseError as err:
        # TAG_RE is a subset of release.SEMVER_RE, so this is unreachable today; if the two ever drift
        # apart, fail with an annotated message instead of a bare traceback in the scheduled run.
        raise LoaderError(f"a tag that looks like SemVer was rejected by release.py: {err}") from None
    eligible = {name: version for name, version in parsed.items() if pinned_is_pre or not version.is_prerelease}
    if not eligible:
        return None
    return max(eligible, key=eligible.__getitem__)


# --------------------------------------------------------------------------- #
# ABI contract
# --------------------------------------------------------------------------- #
def normalize_header(text: str) -> str:
    """Drop the banner that marks EEex-Android's header as a vendored copy (up to its closing ``//`` line)."""
    kept, skipping = [], False
    for line in text.splitlines():
        if line.startswith("// VENDORED COPY"):
            skipping = True
        if skipping:
            skipping = line != "//"
            continue
        kept.append(line)
    return "\n".join(kept)


def check_header(loader_header: str, repository: str, commit: str) -> None:
    """The vendored C ABI header must equal the loader's at the pinned commit (the contract between the two)."""
    vendored = VENDORED_HEADER.read_text(encoding="utf-8")
    if normalize_header(vendored) != normalize_header(loader_header):
        raise LoaderError(
            f"{HEADER_PATH} differs between this repository (vendored copy) and {repository} at {commit}. The "
            "bundled loader would not speak the ABI this module was built against: update the vendored header in a "
            "`feat!` commit (and bump what the module requires) before pinning this loader."
        )


def fetch_header(repository: str, commit: str) -> str:
    """Download the loader's header at ``commit`` (text only; nothing executable is fetched)."""
    url = f"https://raw.githubusercontent.com/{repository}/{commit}/{HEADER_PATH}"
    try:
        with urllib.request.urlopen(url, timeout=GIT_TIMEOUT_SECONDS) as response:  # noqa: S310 (fixed https URL)
            return response.read(1_000_000).decode("utf-8")
    except (urllib.error.URLError, TimeoutError, UnicodeDecodeError) as err:
        raise LoaderError(f"could not download {url}: {err}") from None


# --------------------------------------------------------------------------- #
# Commands
# --------------------------------------------------------------------------- #
def cmd_check(_args: argparse.Namespace) -> int:
    lock = load_lock()
    if lock["status"] == "pinned":
        print(f"ok: loader source pinned to {lock['repository']} {lock['tag']} ({lock['commit'][:12]})")
    else:
        print("ok: loader lock is valid but PENDING (a release cannot be published until it is pinned)")
    return 0


def cmd_pin(args: argparse.Namespace) -> int:
    if not TAG_RE.match(args.tag):
        raise LoaderError(f"--tag must be a SemVer git tag like v0.1.0-alpha.2, got {args.tag!r}")
    repository = load_lock()["repository"]
    commit = resolve_tag(repository, args.tag)
    check_header(fetch_header(repository, commit), repository, commit)
    lock = {"schema": SCHEMA, "repository": repository, "status": "pinned", "tag": args.tag, "commit": commit}
    LOCK_FILE.write_text(json.dumps(lock, indent=2) + "\n", encoding="utf-8")
    load_lock()  # re-validate what was written
    print(f"pinned {repository} {args.tag} = {commit}; review `git diff tools/loader.lock.json` before committing")
    return 0


def cmd_latest(args: argparse.Namespace) -> int:
    """Compare the pinned tag with the newest eligible tag of the loader repository (read-only).

    ``newer=true`` only when the newest tag is strictly greater (SemVer precedence) than the pinned one.
    A pin that is *ahead* of every published tag (for example a tag that was deleted) is reported as
    ``newer=false`` with a warning, never silently accepted. A lock that is still ``pending`` has
    nothing to compare against and is an error.
    """
    lock = load_lock()
    require_pinned(lock)
    tags = list_tags(lock["repository"])
    newest = newest_tag(tags, lock["tag"])
    if newest is None:
        raise LoaderError(f"{lock['repository']} has no eligible release tag, so there is nothing to compare with")
    pinned_version = release.SemVer.parse(lock["tag"][1:])
    newer = release.SemVer.parse(newest[1:]) > pinned_version
    if lock["tag"] not in tags:
        print(
            f"::warning title=loader_pin.py latest::pinned tag {lock['tag']} no longer exists in {lock['repository']}"
        )
    lines = [
        f"repository={lock['repository']}",
        f"pinned_tag={lock['tag']}",
        f"latest_tag={newest}",
        f"latest_commit={tags[newest]}",
        f"newer={'true' if newer else 'false'}",
    ]
    print("\n".join(lines))
    if args.github_output:
        with open(args.github_output, "a", encoding="utf-8") as out:
            out.write("\n".join(lines) + "\n")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    lock = load_lock()
    require_pinned(lock)
    current = resolve_tag(lock["repository"], lock["tag"])
    if current != lock["commit"]:
        raise LoaderError(
            f"tag {lock['tag']} of {lock['repository']} now points at {current}, but loader.lock.json pins "
            f"{lock['commit']}. The tag was moved after it was pinned: do NOT publish; investigate."
        )
    check_header(fetch_header(lock["repository"], lock["commit"]), lock["repository"], lock["commit"])
    lines = [f"repository={lock['repository']}", f"tag={lock['tag']}", f"commit={lock['commit']}"]
    print("\n".join(lines))
    if args.github_output:
        # Written to a file (not stdout) so a failure's ::error annotation can never end up in it.
        with open(args.github_output, "a", encoding="utf-8") as out:
            out.write("\n".join(lines) + "\n")
    return 0


def cmd_abi(args: argparse.Namespace) -> int:
    """Compare the vendored header with the checked-out loader source (release workflow, after checkout)."""
    lock = load_lock()
    require_pinned(lock)
    header = Path(args.loader_src) / HEADER_PATH
    try:
        text = header.read_text(encoding="utf-8")
    except OSError as err:
        raise LoaderError(f"cannot read {header}: {err}") from None
    check_header(text, lock["repository"], lock["commit"])
    print(f"ok: {HEADER_PATH} matches the loader source at {lock['commit'][:12]}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("check", help="validate the lock file offline").set_defaults(func=cmd_check)
    pin = sub.add_parser("pin", help="pin a loader release tag (resolved to its commit) into the lock file")
    pin.add_argument("--tag", required=True)
    pin.set_defaults(func=cmd_pin)
    latest = sub.add_parser("latest", help="report whether the loader repository has a newer release than the pin")
    latest.add_argument("--github-output", help="also append KEY=VALUE lines to this file ($GITHUB_OUTPUT)")
    latest.set_defaults(func=cmd_latest)
    verify = sub.add_parser("verify", help="release gate: pinned, and the tag still points at the pinned commit")
    verify.add_argument("--github-output", help="also append KEY=VALUE lines to this file ($GITHUB_OUTPUT)")
    verify.set_defaults(func=cmd_verify)
    abi = sub.add_parser("abi", help="check the vendored C ABI header against a checked-out loader source tree")
    abi.add_argument("--loader-src", required=True)
    abi.set_defaults(func=cmd_abi)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return args.func(args)
    except LoaderError as err:
        # GitHub Actions turns this into a red annotation carrying the full message. It goes to
        # stdout.
        print(f"::error title=loader_pin.py {args.command}::{str(err).replace(chr(10), '%0A')}")
        print(f"error: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

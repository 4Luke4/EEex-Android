#!/usr/bin/env python3
"""Install EEex-Android on the phone it runs on: pair, back up, patch, install, restore.

This is the automated version of docs/PATCHING.md. It runs inside Termux on the SAME
device that holds the game (no computer): Android's *Wireless debugging* lets the
``adb`` client of Termux (``pkg install android-tools``) talk to the phone's own adbd
over the loopback/Wi-Fi interface. A shell started through adb may read the game's
hidden folders (``Android/obb``, ``Android/data``) and the installed APK, which neither
Termux nor an ordinary file manager can on Android 11+.

Steps per game (each one verifies the previous one; nothing destructive happens before
every backup has been checksum-verified):

 1. connect  - ``adb pair`` (once) + ``adb connect`` with the codes shown on the phone
 2. detect   - ``pm path`` for every package listed in games.json
 3. classify - vanilla (SHA-256 listed in games.json) or already patched by us
               (``libEEex.so`` in the DT_NEEDED list of the engine library)
 4. fetch    - release libraries from GitHub, checked against the release SHA256SUMS
 5. back up  - vanilla APK, ``Android/obb/<pkg>`` and ``Android/data/<pkg>/files`` are
               copied *on the device* to --backup-dir and compared file by file (SHA-256)
 6. patch    - tools/patch_apk.py (unchanged), signed with your key
 7. install  - fresh install: uninstall -> install -> restore. This is the only
               destructive step and it needs you to type the package name.
               Already patched with the SAME key: ``adb install -r`` keeps data and OBB.
 8. restore  - the backed-up OBB and files are copied back and verified again

Only the Python standard library is used, like patch_apk.py.
"""

from __future__ import annotations

import argparse
import json
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zipfile
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

import patch_apk as pa

HERE = Path(__file__).resolve().parent
REPO = "4Luke4/EEex-Android"
RELEASES_API = "https://api.github.com/repos/" + REPO + "/releases"
RELEASE_URL = "https://github.com/" + REPO + "/releases/download/{tag}/{asset}"
DEFAULT_BACKUP_DIR = "/sdcard/EEex-Backup"  # a path ON THE DEVICE
DEFAULT_WORK_DIR = "~/.eeex/work"
OBB_ROOT = "/sdcard/Android/obb"
DATA_ROOT = "/sdcard/Android/data"
ENGINE_SO = "libBaldursGate.so"
HOST_PORT_RE = re.compile(r"^[A-Za-z0-9._:\-\[\]]+:\d{2,5}$")
PAIR_CODE_RE = re.compile(r"^\d{6}$")
CERT_RE = re.compile(r"certificate SHA-256 digest:\s*([0-9a-fA-F]{64})")


class InstallError(pa.PatchError):
    """A user-facing failure with an explanation of how to fix it."""


# --------------------------------------------------------------------------- #
# adb wrapper
# --------------------------------------------------------------------------- #
@dataclass
class Result:
    code: int
    out: str
    err: str


class Adb:
    """Thin wrapper over the ``adb`` executable; tests replace it with a scripted fake."""

    def __init__(self, serial: str | None = None, exe: str = "adb") -> None:
        self.serial = serial
        self.exe = exe

    def run(self, *args: str, timeout: float | None = None) -> Result:
        cmd = [self.exe, *(["-s", self.serial] if self.serial else []), *args]
        try:
            done = subprocess.run(cmd, capture_output=True, text=True, check=False, timeout=timeout)
        except FileNotFoundError:
            raise InstallError("`adb` was not found. In Termux: `pkg install android-tools`.") from None
        except subprocess.TimeoutExpired:
            raise InstallError(f"`adb {' '.join(args[:2])}` timed out after {timeout}s") from None
        return Result(done.returncode, done.stdout, done.stderr)

    def shell(self, script: str, timeout: float | None = None) -> Result:
        """Run ``script`` with the device's ``sh``; the exit status is the script's."""
        return self.run("shell", script, timeout=timeout)

    def checked(self, what: str, *args: str, timeout: float | None = None) -> str:
        res = self.run(*args, timeout=timeout)
        if res.code != 0:
            raise InstallError(f"{what} failed (exit {res.code}):\n{res.out}{res.err}".rstrip())
        return res.out


def parse_devices(output: str) -> list[tuple[str, str]]:
    """Parse ``adb devices`` into (serial, state) pairs, ignoring the header and daemon chatter."""
    devices = []
    for line in output.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[1] in {"device", "unauthorized", "offline", "authorizing"}:
            devices.append((parts[0], parts[1]))
    return devices


def connect(adb: Adb, args: argparse.Namespace, ask: Callable[[str], str]) -> None:
    """Make sure exactly one usable device is selected (pairing it first when needed)."""
    adb.checked("starting the adb server", "start-server", timeout=30)

    def usable() -> list[str]:
        return [s for s, st in parse_devices(adb.checked("listing devices", "devices")) if st == "device"]

    if args.serial:
        adb.serial = args.serial
    elif not usable():
        print(
            "No device is connected. On the phone: Settings > Developer options > Wireless debugging.\n"
            "Tip: put Termux and Settings in split-screen so you can read the numbers while typing."
        )
        pair = args.pair or ask("Pairing address shown under 'Pair device with pairing code' (IP:PORT): ").strip()
        if not HOST_PORT_RE.match(pair):
            raise InstallError(f"'{pair}' is not an IP:PORT address, for example 192.168.1.20:37099")
        code = ask("Six-digit pairing code: ").strip()
        if not PAIR_CODE_RE.match(code):
            raise InstallError("the pairing code is exactly six digits")
        out = adb.checked("pairing", "pair", pair, code, timeout=60)
        if "Successfully paired" not in out:
            raise InstallError(f"adb pair did not report success:\n{out}")
        addr = args.connect or ask("Connection address on the main Wireless debugging screen (IP:PORT): ").strip()
        if not HOST_PORT_RE.match(addr):
            raise InstallError(f"'{addr}' is not an IP:PORT address")
        out = adb.checked("connecting", "connect", addr, timeout=30)
        if "connected to" not in out:
            raise InstallError(f"adb connect did not report success:\n{out}")
        adb.serial = addr

    devices = parse_devices(adb.checked("listing devices", "devices"))
    ready = [s for s, st in devices if st == "device"]
    if adb.serial:
        state = dict(devices).get(adb.serial)
        if state != "device":
            raise InstallError(f"device {adb.serial} is '{state or 'not listed'}', expected 'device'")
    elif len(ready) == 1:
        adb.serial = ready[0]
    elif not ready:
        stuck = ", ".join(f"{s}={st}" for s, st in devices) or "none listed"
        raise InstallError(f"no usable device ({stuck}). Accept the debugging prompt on the phone and retry.")
    else:
        raise InstallError(f"several devices are connected ({', '.join(ready)}); choose one with --serial")
    print(f"device: {adb.serial}")


# --------------------------------------------------------------------------- #
# Device-side helpers
# --------------------------------------------------------------------------- #
def q(path: str) -> str:
    return shlex.quote(path)


def installed_apk_paths(adb: Adb, package: str) -> list[str]:
    """Paths printed by ``pm path`` (more than one means a split install). Empty: not installed."""
    res = adb.shell(f"pm path {q(package)}")
    return [ln.removeprefix("package:").strip() for ln in res.out.splitlines() if ln.startswith("package:")]


def device_dir_exists(adb: Adb, path: str) -> bool:
    return adb.shell(f"[ -d {q(path)} ]").code == 0


def device_manifest(adb: Adb, directory: str) -> dict[str, str]:
    """Relative path -> SHA-256 of every regular file below ``directory`` (computed on the device)."""
    res = adb.shell(f"cd {q(directory)} && find . -type f -exec sha256sum {{}} +", timeout=3600)
    if res.code != 0:
        raise InstallError(f"could not checksum {directory} on the device:\n{res.out}{res.err}".rstrip())
    manifest = {}
    for line in res.out.splitlines():
        digest, _, rel = line.partition("  ")
        if len(digest) == 64 and rel:
            manifest[rel.removeprefix("./")] = digest
    return manifest


def device_size_kib(adb: Adb, path: str) -> int:
    res = adb.shell(f"du -sk {q(path)}")
    try:
        return int(res.out.split()[0])
    except (IndexError, ValueError):
        raise InstallError(f"could not measure the size of {path}:\n{res.out}{res.err}".rstrip()) from None


def device_free_kib(adb: Adb, path: str) -> int:
    res = adb.shell(f"df -k {q(path)}")
    try:
        return int(res.out.strip().splitlines()[-1].split()[3])
    except (IndexError, ValueError):
        raise InstallError(f"could not read free space of {path}:\n{res.out}{res.err}".rstrip()) from None


def copy_verified(adb: Adb, src: str, dst: str, what: str, replace: bool = False) -> None:
    """Copy a directory on the device and prove the copy equals the source, file by file.

    Backups use the default (never overwrite). A RESTORE passes ``replace=True``: the destination is the game's own
    folder, where a half-finished earlier restore must be replaced by the verified backup copy.
    """
    expected = device_manifest(adb, src)
    existing = device_manifest(adb, dst) if device_dir_exists(adb, dst) else {}
    if existing:  # an EMPTY destination (e.g. a folder the installer just created) is fine
        if existing == expected:
            print(f"  {what}: {len(expected)} file(s) already copied and identical; reusing")
            return
        if replace:
            print(f"  {what}: replacing a partial copy in {dst}")
            res = adb.shell(f"rm -rf {q(dst)}")
            if res.code != 0:
                raise InstallError(f"could not clear {dst}:\n{res.out}{res.err}".rstrip())
            existing = {}
    if existing:
        raise InstallError(
            f"{dst} already exists and differs from {src}. Remove it by hand or choose another --backup-dir; "
            "backups are never overwritten."
        )
    print(f"  {what}: copying {len(expected)} file(s) ...")
    res = adb.shell(f"mkdir -p {q(dst)} && cp -r {q(src)}/. {q(dst)}/", timeout=3600)
    if res.code != 0:
        raise InstallError(f"copying {src} to {dst} failed:\n{res.out}{res.err}".rstrip())
    got = device_manifest(adb, dst)
    if got != expected:
        missing = sorted(set(expected) - set(got))[:5]
        differing = sorted(k for k in expected if k in got and got[k] != expected[k])[:5]
        raise InstallError(f"verification of {dst} failed (missing: {missing}, differing: {differing})")
    print(f"  {what}: verified")


# --------------------------------------------------------------------------- #
# Classification and signing
# --------------------------------------------------------------------------- #
def is_patched_apk(apk: Path) -> bool:
    """True if any engine library of ``apk`` already needs libEEex.so."""
    with zipfile.ZipFile(apk) as z:
        return any(
            pa.ENGINE_LIB in pa.elf_needed(z.read(n))
            for n in z.namelist()
            if n.startswith("lib/") and n.endswith("/" + ENGINE_SO)
        )


def signer_digest(apk: Path) -> str:
    """SHA-256 of the signing certificate (``apksigner verify --print-certs``)."""
    out = pa.run([pa.require_tool("apksigner"), "verify", "--print-certs", str(apk)], "reading the signer")
    match = CERT_RE.search(out)
    if not match:
        raise InstallError(f"no certificate digest in the apksigner output for {apk}")
    return match.group(1).lower()


# --------------------------------------------------------------------------- #
# Release download
# --------------------------------------------------------------------------- #
def default_tag() -> str:
    """Tag of the release this script shipped with: ``v<VERSION>`` (VERSION sits next to the script)."""
    for candidate in (HERE / "VERSION", HERE.parent / "VERSION"):
        if candidate.is_file():
            return "v" + candidate.read_text(encoding="utf-8").strip()
    raise InstallError("no VERSION file next to the script; pass --tag <release tag> or --libs <dir>")


def pick_release_tag(releases: list[dict]) -> str:
    """Newest stable release; if there is none, the newest release of any kind (drafts never count).

    The GitHub API lists releases newest first, so the first match is the latest one.
    """
    published = [r for r in releases if not r.get("draft")]
    stable = [r for r in published if not r.get("prerelease")]
    chosen = (stable or published)[:1]
    if not chosen:
        raise InstallError(f"https://github.com/{REPO}/releases has no published release; pass --tag or --libs")
    return chosen[0]["tag_name"]


def resolve_latest_tag() -> str:
    """Ask the public GitHub API (no login; 60 requests/hour per IP) which release is the latest."""
    tmp = Path(tempfile.mkdtemp(prefix="eeex-tag-"))
    try:
        fetch(RELEASES_API, tmp / "releases.json")
        return pick_release_tag(json.loads((tmp / "releases.json").read_text(encoding="utf-8")))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def parse_sums(text: str) -> dict[str, str]:
    sums = {}
    for line in text.splitlines():
        digest, _, name = line.strip().partition("  ")
        if len(digest) == 64 and name:
            sums[name.removeprefix("./")] = digest.lower()
    return sums


def fetch(url: str, dest: Path) -> None:
    try:
        with urllib.request.urlopen(url, timeout=60) as resp, dest.open("wb") as out:
            shutil.copyfileobj(resp, out)
    except urllib.error.HTTPError as err:
        raise InstallError(
            f"downloading {url} failed: HTTP {err.code}. Check the tag (--tag) at https://github.com/{REPO}/releases"
        ) from None
    except (urllib.error.URLError, TimeoutError) as err:
        raise InstallError(f"downloading {url} failed: {err}. Is the phone online?") from None


def download_libs(tag: str, abis: list[str], dest: Path) -> Path:
    """Fetch SHA256SUMS and the libraries of ``abis`` for ``tag`` and verify every hash."""
    dest.mkdir(parents=True, exist_ok=True)
    sums_file = dest / "SHA256SUMS"
    fetch(RELEASE_URL.format(tag=tag, asset="SHA256SUMS"), sums_file)
    sums = parse_sums(sums_file.read_text(encoding="utf-8"))
    for abi in abis:
        for name in (f"libEEex-{abi}.so", f"libInfinityLoader-{abi}.so"):
            if name not in sums:
                raise InstallError(f"release {tag} has no {name} in its SHA256SUMS (ABI not shipped?)")
            target = dest / name
            if not target.is_file() or pa.sha256_file(target) != sums[name]:
                print(f"  downloading {name}")
                fetch(RELEASE_URL.format(tag=tag, asset=name), target)
            if pa.sha256_file(target) != sums[name]:
                target.unlink()
                raise InstallError(f"{name} does not match SHA256SUMS of release {tag}; refusing to use it")
    return dest


# --------------------------------------------------------------------------- #
# Per-game workflow
# --------------------------------------------------------------------------- #
def device_abis(adb: Adb) -> list[str]:
    res = adb.shell("getprop ro.product.cpu.abilist")
    abis = [a for a in res.out.strip().split(",") if a in pa.ELF_MACHINE]
    if not abis:
        raise InstallError(f"unknown CPU ABI list {res.out.strip()!r}; pass --abis explicitly")
    return abis


def confirm(ask: Callable[[str], str], package: str, assume_yes: bool) -> None:
    if assume_yes:
        return
    print(
        f"\nThe next step UNINSTALLS {package}: its app data is deleted (backed up above) and the patched\n"
        "game is installed in its place. After that, open the game's Options > Data Folder and select your\n"
        "folder again, because the grant belongs to the old installation."
    )
    if ask(f"Type '{package}' to continue, anything else aborts: ").strip() != package:
        raise InstallError("aborted by the user; nothing was uninstalled. Backups were kept.")


def save_vanilla(adb: Adb, apk: Path, digest: str, vanilla_dev: str) -> None:
    """Store the vanilla APK in the device backup (kept forever: later releases re-patch from it)."""
    adb.checked("creating the backup folder", "shell", f"mkdir -p {q(vanilla_dev)}")
    adb.checked("copying the vanilla APK", "push", str(apk), f"{vanilla_dev}/vanilla.apk", timeout=1800)
    if device_manifest(adb, vanilla_dev).get("vanilla.apk") != digest:
        raise InstallError("the vanilla APK copy on the device does not match the original; aborting")
    print("  vanilla APK: saved and verified")


def existing_dir(adb: Adb, path: str) -> str:
    """The deepest existing ancestor of ``path`` (df needs a path that exists)."""
    while path not in ("", "/") and not device_dir_exists(adb, path):
        path = path.rsplit("/", 1)[0]
    return path or "/"


def restore_folders(adb: Adb, backup: str, obb: str, files: str) -> None:
    """Copy the backed-up OBB and game files back, verifying every file."""
    for name, dest in (("obb", obb), ("files", files)):
        if device_dir_exists(adb, f"{backup}/{name}"):
            print(f"  restoring {name} ...")
            copy_verified(adb, f"{backup}/{name}", dest, f"restore {name}", replace=True)


def install_and_restore(adb: Adb, patched: Path, backup: str, obb: str, files: str) -> None:
    """Install the patched game and put the backed-up folders back. Used by fresh installs and by resuming."""
    adb.checked("installing the patched game", "install", str(patched), timeout=1800)
    restore_folders(adb, backup, obb, files)


def recovery_hint(backup: str, uninstalled: bool = True) -> str:
    state = (
        "The original game is already uninstalled but"
        if uninstalled
        else "The patched game is installed, but its OBB/files restore did not finish; however"
    )
    return (
        f"\n{state} your backup is complete and safe in {backup}.\n"
        "Fix the cause above and run the SAME command again: the installer finds the backup and resumes "
        "(install + restore). Nothing in the backup is ever deleted."
    )


def process_game(adb: Adb, game: dict, args: argparse.Namespace, ask: Callable[[str], str], libs: Path) -> None:
    package = game["package"]
    print(f"\n== {game['title']} ({package})")
    paths = installed_apk_paths(adb, package)
    work = Path(args.work_dir).expanduser() / package
    work.mkdir(parents=True, exist_ok=True)
    known = pa.load_known_apks()
    backup = f"{args.backup_dir.rstrip('/')}/{package}"
    vanilla_dev = f"{backup}/vanilla"  # a directory holding vanilla.apk (copy_verified/manifest work on directories)
    marker = f"{backup}/COMPLETE"  # written only after every backup was verified: the resume gate
    obb = f"{OBB_ROOT}/{package}"
    files = f"{DATA_ROOT}/{package}/files"

    installed = work / "installed.apk"
    if not paths:
        if adb.shell(f"[ -f {q(marker)} ]").code != 0:
            print("  not installed; skipped")
            return
        state, digest = "resume", ""
        print(f"  not installed, but a complete backup exists in {backup}: resuming the interrupted installation")
    elif len(paths) != 1:
        raise InstallError(
            f"{package} is installed as {len(paths)} split APKs; this patcher needs the single APK you purchased"
        )
    else:
        adb.checked("pulling the installed APK", "pull", paths[0], str(installed), timeout=1800)
        digest = pa.sha256_file(installed)
        if digest in known:
            state = "vanilla"
            print(f"  installed build: vanilla {known[digest].version}")
        elif is_patched_apk(installed):
            state = "patched"
            print("  installed build: already patched (libEEex.so is required by the engine library)")
        else:
            raise InstallError(
                f"the installed {package} (sha256 {digest}) is neither a supported vanilla build nor patched by "
                "EEex-Android. Supported builds are listed in tools/games.json."
            )

    # Which vanilla APK do we patch from?
    vanilla = installed
    if state != "vanilla":
        vanilla = work / "vanilla.apk"
        if args.vanilla_apk:  # games patched by hand before this installer existed have no saved copy
            vanilla = Path(args.vanilla_apk).expanduser()
            if pa.sha256_file(vanilla) not in known:
                raise InstallError(f"--vanilla-apk {vanilla} is not a build listed in tools/games.json")
        elif device_dir_exists(adb, vanilla_dev):
            adb.checked("pulling the saved vanilla APK", "pull", f"{vanilla_dev}/vanilla.apk", str(vanilla))
        else:
            raise InstallError(
                f"no saved vanilla APK at {vanilla_dev}. Pass the --backup-dir of the first installation, or give "
                "your original APK with --vanilla-apk PATH."
            )
        if pa.sha256_file(vanilla) not in known:
            raise InstallError("the saved vanilla APK is not a build listed in games.json; refusing to use it")

    sources = [(d, n) for d, n in ((obb, "OBB"), (files, "game files")) if device_dir_exists(adb, d)]
    if state == "vanilla":
        need_kib = sum(device_size_kib(adb, d) for d, _ in sources) + installed.stat().st_size // 1024 + 1
        free_kib = device_free_kib(adb, existing_dir(adb, args.backup_dir))
        print(f"  backup needs about {need_kib // 1024} MiB, {free_kib // 1024} MiB are free in {args.backup_dir}")
        if need_kib > free_kib:
            raise InstallError("not enough free space for the backup; free some space or use --backup-dir elsewhere")

    patched = work / "patched.apk"
    patch_args = pa.build_parser().parse_args(
        [
            "--apk", str(vanilla), "--libs", str(libs), "--out", str(patched),
            "--abis", args.abis, "--keystore", args.keystore,
            *(["--skip-java-fixes"] if args.skip_java_fixes else []),
        ]
    )  # fmt: skip
    patch_args.print_next_steps = False  # this installer performs those steps itself
    if args.dry_run:
        patch_args.dry_run = True
        pa.patch(patch_args)
        plan = {"patched": "upgrade in place", "resume": "install and restore from the backup"}
        print(f"  dry run: would {plan.get(state, f'back up to {backup}, then reinstall')}")
        return

    # --- Back up everything BEFORE any destructive step -------------------------------
    if state == "vanilla":
        save_vanilla(adb, installed, digest, vanilla_dev)
        for src, name in sources:
            copy_verified(adb, src, f"{backup}/{'obb' if name == 'OBB' else 'files'}", name)
        adb.checked("writing the completion marker", "shell", f"echo {q(digest)} > {q(marker)}")
    elif state == "patched" and args.vanilla_apk and not device_dir_exists(adb, vanilla_dev):
        save_vanilla(adb, vanilla, pa.sha256_file(vanilla), vanilla_dev)

    # --- Patch and sign ---------------------------------------------------------------
    if pa.patch(patch_args) != 0:
        raise InstallError("patching failed")
    new_signer = signer_digest(patched)

    if state == "patched":
        if signer_digest(installed) != new_signer:
            raise InstallError(
                "the installed game was signed with a DIFFERENT key than --keystore, so it cannot be updated in "
                "place. Use the keystore of the first installation (nothing was changed on the device)."
            )
        adb.checked("installing the update", "install", "-r", str(patched), timeout=1800)
        if adb.shell(f"[ -f {q(marker)} ]").code == 0:
            # An earlier run installed the game but died while restoring: finish that job now.
            print("  an interrupted restore was found; completing it from the backup")
            try:
                restore_folders(adb, backup, obb, files)
            except InstallError as err:
                raise InstallError(f"{err}{recovery_hint(backup, uninstalled=False)}") from None
            adb.checked("clearing the resume marker", "shell", f"rm -f {q(marker)}")
        else:
            print("  updated in place; data and OBB were not touched")
    else:
        if state == "vanilla":
            confirm(ask, package, args.yes)
            adb.checked("uninstalling the original", "uninstall", package, timeout=300)
        try:
            install_and_restore(adb, patched, backup, obb, files)
        except InstallError as err:
            raise InstallError(f"{err}{recovery_hint(backup)}") from None
        # Success: the marker's job (resume gate) is over. Without this, a game the user uninstalls on purpose
        # later would be reinstalled by the next run. The backup itself is never deleted.
        adb.checked("clearing the resume marker", "shell", f"rm -f {q(marker)}")
    print(
        f"  done: {package}. Keep {Path(args.keystore).expanduser()} (and its .pass file): updates need the same key."
    )
    if args.verify_log:
        verify_log(adb, package)


def verify_log(adb: Adb, package: str) -> None:
    """Start the game and print the EEex/loader log lines it produces (best-effort evidence)."""
    adb.run("logcat", "-c")
    adb.shell(f"monkey -p {q(package)} -c android.intent.category.LAUNCHER 1")
    time.sleep(20)
    lines = adb.run("logcat", "-d", "-s", "EEex", "InfinityLoader").out.strip()
    print(lines or "  no EEex/InfinityLoader log lines: the libraries did not load; see docs/PATCHING.md section 8")


# --------------------------------------------------------------------------- #
def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="Pair with this phone's adb, back up, patch, install and restore your EEex-Android game(s).",
        epilog="See docs/PATCHING.md.",
    )
    p.add_argument("--game", default="all", help="game id (bg1, bg2, iwd, sod, pst), package name, or 'all' (default)")
    p.add_argument(
        "--backup-dir", default=DEFAULT_BACKUP_DIR, help="folder ON THE DEVICE for backups (default %(default)s)"
    )
    p.add_argument("--work-dir", default=DEFAULT_WORK_DIR, help="scratch folder in Termux (default %(default)s)")
    p.add_argument("--libs", help="directory with already downloaded libraries (skips the download)")
    p.add_argument(
        "--tag",
        help="release tag to download the libraries from, or 'latest' (newest stable release, or the newest release "
        "if there is no stable one). Default: the release this script came from (v<VERSION>), so the libraries "
        "match the patcher and games.json next to it",
    )
    p.add_argument("--abis", help="ABIs to patch (default: those of this device)")
    p.add_argument("--vanilla-apk", help="your original APK, for games patched by hand before (no saved copy exists)")
    p.add_argument("--keystore", default="~/.eeex/eeex.keystore", help="signing key (created on first use)")
    p.add_argument("--serial", help="adb serial (IP:PORT) when several devices are connected")
    p.add_argument("--pair", help="pairing IP:PORT (otherwise asked)")
    p.add_argument("--connect", help="connection IP:PORT after pairing (otherwise asked)")
    p.add_argument("--skip-java-fixes", action="store_true", help="see patch_apk.py --help")
    p.add_argument("--verify-log", action="store_true", help="start the game and show the EEex log lines")
    p.add_argument("--yes", action="store_true", help="do not ask before uninstalling (backups are still made)")
    p.add_argument("--dry-run", action="store_true", help="connect, inspect and validate; change nothing")
    return p


def main(argv: list[str] | None = None, adb: Adb | None = None, ask: Callable[[str], str] = input) -> int:
    args = build_parser().parse_args(argv)
    try:
        if not args.backup_dir.startswith("/"):
            raise InstallError(
                "--backup-dir is a path on the device and must start with '/' (e.g. /sdcard/EEex-Backup)"
            )
        for tool in ("patchelf", "apksigner"):
            pa.require_tool(tool)
        adb = adb or Adb()
        connect(adb, args, ask)
        games = json.loads(pa.GAMES_JSON.read_text(encoding="utf-8"))["games"]
        if args.game != "all":
            games = [g for g in games if args.game in (g["id"], g["package"])]
            if not games:
                raise InstallError(f"unknown --game {args.game!r}")
        args.abis = args.abis or ",".join(device_abis(adb))
        work = Path(args.work_dir).expanduser()
        libs = (
            Path(args.libs)
            if args.libs
            else download_libs(
                resolve_latest_tag() if args.tag == "latest" else (args.tag or default_tag()),
                args.abis.split(","),
                work / "libs",
            )
        )
        failures = []
        for game in games:  # one game's failure must not hide the others; each game is independent
            try:
                process_game(adb, game, args, ask, libs)
            except pa.PatchError as err:
                print(f"error: {game['package']}: {err}", file=sys.stderr)
                failures.append(game["package"])
        if failures:
            print(f"\nfailed: {', '.join(failures)}", file=sys.stderr)
            return 1
    except pa.PatchError as err:
        print(f"error: {err}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print(
            "\ninterrupted; nothing destructive runs without the typed confirmation, backups are kept", file=sys.stderr
        )
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())

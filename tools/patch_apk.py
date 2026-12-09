#!/usr/bin/env python3
"""Patch a legally purchased Enhanced Edition APK to load EEex-Android, then re-sign it.

Runs on Android inside Termux (and on any Linux host, which is how CI tests it). Only
the Python standard library is needed; three external tools do the specialised work:

* ``patchelf``  - adds a ``DT_NEEDED`` entry to the game's ``libBaldursGate.so``
* ``keytool``   - creates the signing key once (from the JDK)
* ``apksigner`` - signs the final APK (v1 + v2 + v3 schemes) and verifies it

What "patching" means, step by step
-----------------------------------
1. Identify the APK by SHA-256 against ``tools/games.json`` (refuse unknown files).
2. For every CPU architecture (ABI) that we ship a library for:
   a. take ``lib/<abi>/libBaldursGate.so`` from the APK,
   b. add ``libEEex.so`` to its list of required libraries (``DT_NEEDED``). The dynamic
      linker then loads libEEex.so - and, because libEEex.so itself needs
      libInfinityLoader.so, the loader first - *before* the engine starts,
   c. add ``libEEex.so`` and ``libInfinityLoader.so`` to ``lib/<abi>/`` in the APK.
3. Drop the libraries of ABIs we have no build for. Otherwise a device that prefers such
   an ABI would run an unpatched engine and EEex would silently not load.
4. Remove the old signature (``META-INF/*.SF|RSA|DSA|EC``, ``MANIFEST.MF``) and write a
   fresh ZIP whose stored entries are 4-byte aligned (required by Android for
   ``resources.arsc``).
5. Sign with *your own* key. The signer therefore differs from Beamdog's, so Android
   refuses to install it over the original: uninstall the original first (back up your
   saves, see docs/PATCHING.md).

Nothing is downloaded and no game data leaves the device.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
from dataclasses import dataclass
from pathlib import Path

HERE = Path(__file__).resolve().parent
GAMES_JSON = HERE / "games.json"

# ELF e_machine values (ELF gABI / processor supplements) for the ABIs we know.
ELF_MACHINE = {"arm64-v8a": 183, "armeabi-v7a": 40, "x86": 3, "x86_64": 62}

# Files that make up a v1 (JAR) signature. They must be removed before re-signing, or the
# new signature would cover stale digests and the APK would fail verification.
OLD_SIGNATURE_RE = re.compile(r"^META-INF/(MANIFEST\.MF|[^/]+\.(SF|RSA|DSA|EC))$", re.IGNORECASE)

ENGINE_LIB = "libEEex.so"
LOADER_LIB = "libInfinityLoader.so"

# Termux package names for the external tools, shown when one is missing. Verified in
# termux/termux-packages: `patchelf` exists; `apksigner` exists and depends on `openjdk-21`,
# the JDK that provides `keytool`.
TOOL_HINTS = {
    "patchelf": "pkg install patchelf",
    "keytool": "pkg install openjdk-21",
    "apksigner": "pkg install apksigner",
}


class PatchError(Exception):
    """A user-facing failure with an explanation of how to fix it."""


# --------------------------------------------------------------------------- #
# Game manifest
# --------------------------------------------------------------------------- #
@dataclass(frozen=True)
class KnownApk:
    game_id: str
    title: str
    package: str
    version: str


def load_known_apks(path: Path = GAMES_JSON) -> dict[str, KnownApk]:
    """Map APK SHA-256 -> game description."""
    data = json.loads(path.read_text(encoding="utf-8"))
    known = {}
    for game in data["games"]:
        for version in game["versions"]:
            known[version["apk_sha256"]] = KnownApk(game["id"], game["title"], game["package"], version["version"])
    return known


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


# --------------------------------------------------------------------------- #
# Minimal ELF reader (so we can VERIFY patchelf's work without readelf)
# --------------------------------------------------------------------------- #
def _elf_header(data: bytes) -> tuple[bool, int]:
    """Return (is64, e_machine) for a little-endian ELF image."""
    if data[:4] != b"\x7fELF":
        raise PatchError("not an ELF file")
    if data[5] != 1:  # EI_DATA: 1 = little endian
        raise PatchError("big-endian ELF is not supported")
    is64 = data[4] == 2  # EI_CLASS: 1 = 32 bit, 2 = 64 bit
    return is64, struct.unpack_from("<H", data, 18)[0]


def elf_machine(data: bytes) -> int:
    return _elf_header(data)[1]


def elf_needed(data: bytes) -> list[str]:
    """List the DT_NEEDED library names of an ELF image (file layout, not a mapped image).

    ELF recap: the program headers describe loadable segments (virtual address -> file
    offset) and the PT_DYNAMIC segment, an array of {tag, value}. DT_NEEDED values are
    offsets into the string table that DT_STRTAB points to. DT_STRTAB is a *virtual
    address*, so it is translated to a file offset through the PT_LOAD segment that
    contains it.
    """
    is64, _ = _elf_header(data)
    if is64:
        (e_phoff,) = struct.unpack_from("<Q", data, 32)
        e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
        phdr_fmt, dyn_fmt = "<IIQQQQQQ", "<qQ"
    else:
        (e_phoff,) = struct.unpack_from("<I", data, 28)
        e_phentsize, e_phnum = struct.unpack_from("<HH", data, 42)
        phdr_fmt, dyn_fmt = "<IIIIIIII", "<iI"

    loads, dynamic = [], None
    for i in range(e_phnum):
        fields = struct.unpack_from(phdr_fmt, data, e_phoff + i * e_phentsize)
        if is64:  # p_type, p_flags, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align
            p_type, _flags, p_offset, p_vaddr, _paddr, p_filesz, _memsz, _align = fields
        else:  # p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align
            p_type, p_offset, p_vaddr, _paddr, p_filesz, _memsz, _flags, _align = fields
        if p_type == 1:  # PT_LOAD
            loads.append((p_vaddr, p_offset, p_filesz))
        elif p_type == 2:  # PT_DYNAMIC
            dynamic = (p_offset, p_filesz)
    if dynamic is None:
        return []

    def to_offset(vaddr: int) -> int:
        for seg_vaddr, seg_offset, seg_size in loads:
            if seg_vaddr <= vaddr < seg_vaddr + seg_size:
                return vaddr - seg_vaddr + seg_offset
        raise PatchError("DT_STRTAB is not inside any loadable segment (corrupt ELF)")

    entry_size = struct.calcsize(dyn_fmt)
    needed_offsets, strtab = [], None
    offset, end = dynamic[0], dynamic[0] + dynamic[1]
    while offset + entry_size <= end:
        tag, value = struct.unpack_from(dyn_fmt, data, offset)
        offset += entry_size
        if tag == 0:  # DT_NULL
            break
        if tag == 1:  # DT_NEEDED
            needed_offsets.append(value)
        elif tag == 5:  # DT_STRTAB
            strtab = to_offset(value)
    if strtab is None:
        raise PatchError("ELF has DT_NEEDED entries but no DT_STRTAB (corrupt ELF)")
    names = []
    for name_offset in needed_offsets:
        start = strtab + name_offset
        names.append(data[start : data.index(b"\0", start)].decode("utf-8"))
    return names


# --------------------------------------------------------------------------- #
# ZIP rewriting
# --------------------------------------------------------------------------- #
def _alignment_extra(header_start: int, name_len: int, alignment: int) -> bytes:
    """Padding (as a valid ZIP "extra field") so entry data starts on `alignment` bytes.

    A ZIP local header is 30 bytes + file name + extra field, followed by the data. The
    padding is expressed as an extra-field record (2-byte id, 2-byte length, payload) so
    that strict parsers still see well-formed metadata.
    """
    data_start = header_start + 30 + name_len
    if data_start % alignment == 0:
        return b""
    pad_payload = (-(data_start + 4)) % alignment
    return struct.pack("<HH", 0xD935, pad_payload) + b"\0" * pad_payload  # 0xD935: zipalign's padding id


def write_entry(out: zipfile.ZipFile, template: zipfile.ZipInfo, data: bytes) -> None:
    """Append one entry, preserving name/date/attributes and aligning stored data to 4 bytes."""
    info = zipfile.ZipInfo(template.filename, date_time=template.date_time)
    info.compress_type = template.compress_type
    info.external_attr = template.external_attr
    info.create_system = template.create_system
    if info.compress_type == zipfile.ZIP_STORED:
        info.extra = _alignment_extra(out.fp.tell(), len(info.filename.encode("utf-8")), 4)
    out.writestr(info, data)


# --------------------------------------------------------------------------- #
# Tools
# --------------------------------------------------------------------------- #
def require_tool(name: str) -> str:
    path = shutil.which(name)
    if not path:
        hint = TOOL_HINTS.get(name, "")
        raise PatchError(f"required tool '{name}' was not found on PATH." + (f" In Termux: `{hint}`" if hint else ""))
    return path


def run(argv: list[str], what: str) -> str:
    result = subprocess.run(argv, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise PatchError(f"{what} failed (exit {result.returncode}):\n{result.stdout}{result.stderr}".rstrip())
    return result.stdout


# --------------------------------------------------------------------------- #
# Main workflow
# --------------------------------------------------------------------------- #
def find_libs(libs_dir: Path, abis: list[str]) -> dict[str, dict[str, Path]]:
    """Locate release-style files ``libEEex-<abi>.so`` / ``libInfinityLoader-<abi>.so``."""
    found: dict[str, dict[str, Path]] = {}
    for abi in abis:
        engine = libs_dir / f"libEEex-{abi}.so"
        loader = libs_dir / f"libInfinityLoader-{abi}.so"
        if engine.is_file() and loader.is_file():
            found[abi] = {ENGINE_LIB: engine, LOADER_LIB: loader}
        elif engine.is_file() != loader.is_file():
            missing = loader if engine.is_file() else engine
            raise PatchError(f"ABI {abi} is incomplete: {missing.name} is missing in {libs_dir}")
    return found


def ensure_keystore(keystore: Path, password_file: Path) -> None:
    """Create a signing key on first use. Keep it: updating later requires the SAME key."""
    if keystore.exists():
        if not password_file.exists():
            raise PatchError(f"keystore {keystore} exists but its password file {password_file} does not")
        return
    keytool = require_tool("keytool")
    password = secrets.token_urlsafe(24)
    password_file.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(password_file, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)  # owner-only
    with os.fdopen(fd, "w") as handle:
        handle.write(password)
    run(
        [
            keytool, "-genkeypair", "-keystore", str(keystore), "-storepass:file", str(password_file),
            "-alias", "eeex", "-keyalg", "RSA", "-keysize", "3072", "-validity", "10000",
            "-dname", "CN=EEex-Android local signing key",
        ],
        "creating the signing key",
    )  # fmt: skip
    print(f"created signing key {keystore} (keep it; a different key cannot update an installed app)")


def patch(args: argparse.Namespace) -> int:
    apk = Path(args.apk)
    if not apk.is_file():
        raise PatchError(f"APK not found: {apk}")

    # 1. Identify the APK.
    digest = sha256_file(apk)
    known = load_known_apks().get(digest)
    if known:
        print(f"recognised: {known.title} {known.version} ({known.package})")
    elif args.allow_unverified:
        print(f"WARNING: unverified APK (sha256 {digest}); continuing because --allow-unverified was given")
    else:
        raise PatchError(
            f"this APK is not a known supported build (sha256 {digest}).\n"
            "Supported builds are listed in tools/games.json. Use --allow-unverified only if you "
            "understand it may crash or fail to patch."
        )

    # 2. Choose the ABIs.
    wanted = [a for a in args.abis.split(",") if a]
    unknown = [a for a in wanted if a not in ELF_MACHINE]
    if unknown:
        raise PatchError(f"unknown ABI(s): {', '.join(unknown)} (known: {', '.join(ELF_MACHINE)})")
    libs = find_libs(Path(args.libs), wanted)
    if not libs:
        raise PatchError(f"no library pairs libEEex-<abi>.so + libInfinityLoader-<abi>.so found in {args.libs}")

    for tool in ("patchelf", "apksigner") if not args.dry_run and not args.skip_sign else ("patchelf",):
        require_tool(tool)

    with zipfile.ZipFile(apk) as src:
        present = {n.split("/")[1] for n in src.namelist() if n.startswith("lib/") and n.count("/") == 2}
        targets = [a for a in libs if a in present]
        if not targets:
            raise PatchError(f"the APK contains ABIs {sorted(present)} but we have libraries for {sorted(libs)}")
        dropped = sorted(present - set(targets))
        print(f"patching ABIs: {', '.join(targets)}" + (f"; dropping ABIs: {', '.join(dropped)}" if dropped else ""))

        # Validate our libraries BEFORE doing expensive work: wrong-architecture libs are
        # the classic cause of "app installs but crashes at startup".
        for abi in targets:
            for lib in libs[abi].values():
                machine = elf_machine(lib.read_bytes())
                if machine != ELF_MACHINE[abi]:
                    raise PatchError(
                        f"{lib.name} is not a {abi} library (ELF machine {machine}, need {ELF_MACHINE[abi]})"
                    )

        if args.dry_run:
            print("dry run: no files were written")
            return 0

        out_apk = Path(args.out) if args.out else Path("out") / f"{apk.stem}-eeex.apk"
        out_apk.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="eeex-patch-") as tmp:
            unsigned = Path(tmp) / "unsigned.apk"
            patched_libs: dict[str, bytes] = {}
            for abi in targets:
                member = f"lib/{abi}/libBaldursGate.so"
                if member not in src.namelist():
                    raise PatchError(f"{member} not found in the APK")
                work = Path(tmp) / f"{abi}-libBaldursGate.so"
                work.write_bytes(src.read(member))
                run(["patchelf", "--add-needed", ENGINE_LIB, str(work)], f"patchelf on {member}")
                result = work.read_bytes()
                if ENGINE_LIB not in elf_needed(result):
                    raise PatchError(f"verification failed: {member} does not list {ENGINE_LIB} after patching")
                patched_libs[member] = result
                print(f"  {member}: DT_NEEDED now {elf_needed(result)}")

            with zipfile.ZipFile(unsigned, "w") as dst:
                for info in src.infolist():
                    name = info.filename
                    if OLD_SIGNATURE_RE.match(name):
                        continue  # old signature
                    if name.startswith("lib/") and name.count("/") == 2 and name.split("/")[1] in dropped:
                        continue  # unsupported ABI
                    write_entry(dst, info, patched_libs.get(name) or src.read(name))
                    # The standard ZipInfo for new entries mirrors the game library's.
                    if name in patched_libs:
                        abi = name.split("/")[1]
                        for lib_name, lib_path in libs[abi].items():
                            template = zipfile.ZipInfo(f"lib/{abi}/{lib_name}", date_time=info.date_time)
                            template.compress_type = zipfile.ZIP_DEFLATED
                            template.external_attr = info.external_attr
                            template.create_system = info.create_system
                            write_entry(dst, template, lib_path.read_bytes())

            if args.skip_sign:
                shutil.copyfile(unsigned, out_apk)
                print(f"wrote UNSIGNED {out_apk} (not installable until signed)")
                return 0

            keystore = Path(args.keystore).expanduser()
            password_file = Path(str(keystore) + ".pass")
            ensure_keystore(keystore, password_file)
            sign = [
                "apksigner",
                "sign",
                "--ks",
                str(keystore),
                "--ks-pass",
                f"file:{password_file}",
                "--ks-key-alias",
                "eeex",
            ]
            if args.min_sdk_version:
                sign += ["--min-sdk-version", str(args.min_sdk_version)]
            run([*sign, "--out", str(out_apk), str(unsigned)], "signing")
            verify = ["apksigner", "verify", "--verbose"]
            if args.min_sdk_version:
                verify += ["--min-sdk-version", str(args.min_sdk_version)]
            report = run([*verify, str(out_apk)], "verifying the signature").splitlines()
            # apksigner emits one warning per unsigned META-INF resource (present in the
            # original APK too); summarise them instead of printing hundreds of lines.
            warnings = [line for line in report if line.startswith("WARNING:")]
            print("\n".join(line for line in report if not line.startswith("WARNING:")).strip())
            if warnings:
                print(f"({len(warnings)} apksigner META-INF warnings omitted; the original APK has the same)")

    print(f"\nDONE: {out_apk}\nsha256 {sha256_file(out_apk)}")
    print("Next: uninstall the ORIGINAL app (back up your saves first), then install this APK. See docs/PATCHING.md.")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Patch an Enhanced Edition APK to load EEex-Android and re-sign it.",
        epilog="See docs/PATCHING.md for the complete Termux walkthrough.",
    )
    parser.add_argument("--apk", required=True, help="your legally purchased game APK")
    parser.add_argument("--libs", required=True, help="directory with libEEex-<abi>.so and libInfinityLoader-<abi>.so")
    parser.add_argument("--out", help="output APK (default: out/<name>-eeex.apk)")
    parser.add_argument("--abis", default="arm64-v8a,armeabi-v7a,x86,x86_64", help="comma-separated ABIs to patch")
    parser.add_argument("--keystore", default="~/.eeex/eeex.keystore", help="signing key (created on first use)")
    parser.add_argument("--min-sdk-version", type=int, help="pass through to apksigner (normally read from the APK)")
    parser.add_argument("--allow-unverified", action="store_true", help="patch an APK whose SHA-256 is not listed")
    parser.add_argument("--skip-sign", action="store_true", help="stop before signing (for testing)")
    parser.add_argument("--dry-run", action="store_true", help="validate inputs and print the plan only")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        return patch(args)
    except PatchError as err:
        print(f"error: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())

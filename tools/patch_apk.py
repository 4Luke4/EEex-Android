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
5. (Optional, default on) Apply the Java-level mouse fix to the game's ``classes*.dex`` (see
   ``fix_right_button_drag``): two 16-bit instruction words, found by structure and verified
   before writing, with the DEX checksum and SHA-1 signature recomputed.
6. Sign with *your own* key. The signer therefore differs from Beamdog's, so Android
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
import zlib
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

# The commented configuration file users copy into the game's Data Folder (docs/eeex.conf is the same text, a unit test
# keeps both identical). It is written next to the patched APK so a Termux user does not have to type it.
CONFIG_FILE_NAME = "eeex.conf"
CONFIG_TEMPLATE = """# eeex.conf - settings for EEex-Android (the patched Enhanced Edition games)
#
# WHERE TO PUT IT
#   Copy this file, named exactly "eeex.conf", into the Data Folder you chose in the game under
#   Options -> Data Folder (the folder that holds your "save" folder). The game reads it each time
#   it STARTS, so restart the game after changing it. You do not need to press Reload.
#   If NO Data Folder is chosen (or it cannot be read), the same file is read from the game's own
#   files folder, Android/data/<package>/files (that needs a computer with adb on Android 11 and
#   later). If a Data Folder IS chosen but contains no eeex.conf, the default (auto) applies and
#   the files folder is not looked at, so a copy left there by the game's Reload cannot keep an
#   old setting alive.
#
# FORMAT
#   * One "key = value" pair per line. Spaces and tabs around the key, the "=" and the value
#     are ignored.
#   * A line that starts with "#" or ";" is a comment. Blank lines are ignored too.
#     A comment must be on its OWN line: text after a value on the same line is part of the
#     value ("input_mode = auto # note" is an unknown value and is ignored).
#   * Keys and values are lowercase and must match exactly: "Auto" or "AUTO" is NOT "auto".
#   * If a key appears more than once, the FIRST one counts.
#   * A value that is not recognised is ignored: the default is used instead, and the mistake
#     is reported in the Android log (adb logcat -s EEex). The game is never stopped by it.
#
# KEY: input_mode
#   Chooses the user interface the game starts with. Allowed values:
#
#     touch    The normal Android touch interface. The game behaves exactly like the
#              unpatched game, even if a mouse is connected.
#     desktop  Always the desktop interface: hover highlights and tooltips, edge scrolling,
#              the game's own mouse cursor, left button = selection box, right button as on
#              the desktop game. Use this if "auto" does not detect your mouse.
#     auto     (default) The desktop interface if an external mouse is connected when the
#              game STARTS, the touch interface otherwise. Bluetooth and USB mice count, and
#              so does the touchpad of a keyboard cover. A mouse connected after the game has
#              started is only noticed the next time the game starts.
#
#   The choice is made once per start of the game and does not change while it runs.
#   Touch-screen input keeps working in every mode.
#
#   For developers: "adb shell setprop debug.eeex.input_mode touch|desktop|auto" overrides this
#   file until the next reboot.
input_mode = auto
"""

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
# --------------------------------------------------------------------------------------
# Java-level fix: mouse buttons in SDLSurface.onTouch
# --------------------------------------------------------------------------------------
#
# WHY (evidence: InfinityLoader-Android ADR-0006 facts 13 and 17, EEex-Android ADR-0004 facts 2 and 3)
#   Android reports mouse buttons through onTouch with getButtonState() = 1 (left), 2 (right), 4 (middle).
#   SDLSurface.onTouch of the 2.7.3.2 builds forwards a mouse event to onNativeMouse ONLY for the exact
#   button state 2 and ONLY for ACTION_DOWN/UP; for every other combination it jumps ("goto") to code that
#   (a) sends a right-button RELEASE if the right button was last pressed, then (b) feeds the event to the
#   finger/touch gesture code. Two visible bugs follow:
#     * a right-button drag ends at the first movement (the MOVE events reach (a));
#     * a LEFT-button drag is handled as a finger swipe: it pans the map instead of drawing a selection box.
#
#   In Dalvik bytecode the relevant stretch looks like this (code-unit offsets differ between builds, the
#   shape does not):
#
#       if-ne  vS, vTwo, :after_checks   ; buttonState != 2 -> skip     <- change 1
#       if-eqz vA, :send                 ; action == ACTION_DOWN
#       if-eq  vA, vB, :send             ; action == ACTION_UP
#       goto   :after_checks             ; any other action (MOVE)      <- change 2
#     :send
#       ... onNativeMouse(buttonState, action, x, y); mouseRightClick = true; return true
#     :after_checks
#       sget-boolean vZ, SDLSurface.mouseRightClick
#
#   Change 1 turns `if-ne vS, vTwo` into `if-eqz vS` (the same two code units): now ANY pressed button
#   (state != 0) is forwarded, not only the right one. Change 2 replaces the `goto` (one code unit) by
#   `nop`, so MOVE events with a button held are forwarded too. Native code does the rest
#   (src/desktop_input.cpp: a MOVE with a button held becomes a pointer-motion event; the native SDL layer
#   remembers which button went down and releases that one). The real release still arrives as an UP event
#   with button state 0, which reaches :after_checks and releases the button.
#
#   Only events whose source is a mouse reach this code (the method jumps over it for every other source),
#   so touch-screen input is untouched.

SDL_SURFACE_DESCRIPTOR = "Lorg/libsdl/app/SDLSurface;"
ON_TOUCH_NAME = "onTouch"
ON_TOUCH_PARAMS = ("Landroid/view/View;", "Landroid/view/MotionEvent;")
RIGHT_CLICK_FIELD = "mouseRightClick"
# Newer SDL Java code (PST 3.2.2.0) reads a static flag in onTouch that routes mouse events through a
# separate, button-aware path, but nothing sets it on Android (EEex-Android ADR-0004 fact 8; shape B in
# analyse_on_touch). (2.7.3.2 declares the flag but its onTouch never reads it.)
SDL_ACTIVITY_DESCRIPTOR = "Lorg/libsdl/app/SDLActivity;"
SEPARATE_MOUSE_FIELD = "mSeparateMouseAndTouch"

# Dalvik opcodes used by the pattern (Dalvik bytecode reference, "Dalvik Executable instruction formats").
OP_NOP = 0x00
OP_GOTO = 0x28
OP_IF_EQ = 0x32
OP_IF_NE = 0x33
OP_IF_EQZ = 0x38
OP_SGET_BOOLEAN = 0x63


def read_uleb128(data: bytes, pos: int) -> tuple[int, int]:
    """Decode one unsigned LEB128 value; return (value, position after it)."""
    result = shift = 0
    while True:
        byte = data[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return result, pos
        shift += 7


def _signed(value: int, bits: int) -> int:
    return value - (1 << bits) if value >= 1 << (bits - 1) else value


class Dex:
    """Just enough of the DEX file format (https://source.android.com/docs/core/runtime/dex-format)
    to find one method and the names it refers to. Raises PatchError on anything malformed."""

    def __init__(self, data: bytes) -> None:
        if len(data) < 0x70 or not data.startswith(b"dex\n"):
            raise PatchError("not a DEX file")
        self.data = data
        (self.string_ids_size, self.string_ids_off, self.type_ids_size, self.type_ids_off) = struct.unpack_from(
            "<4I", data, 56
        )
        (self.proto_ids_off,) = struct.unpack_from("<I", data, 76)
        (self.field_ids_size, self.field_ids_off, self.method_ids_size, self.method_ids_off) = struct.unpack_from(
            "<4I", data, 80
        )
        (self.class_defs_size, self.class_defs_off) = struct.unpack_from("<2I", data, 96)

    def string(self, index: int) -> str:
        (offset,) = struct.unpack_from("<I", self.data, self.string_ids_off + 4 * index)
        _, start = read_uleb128(self.data, offset)  # utf16 length, not needed
        end = self.data.index(b"\0", start)
        return self.data[start:end].decode("utf-8", "replace")

    def type_name(self, index: int) -> str:
        (descriptor_idx,) = struct.unpack_from("<I", self.data, self.type_ids_off + 4 * index)
        return self.string(descriptor_idx)

    def field(self, index: int) -> tuple[str, str]:
        """(class descriptor, field name) of field_ids[index]."""
        class_idx, _type_idx, name_idx = struct.unpack_from("<HHI", self.data, self.field_ids_off + 8 * index)
        return self.type_name(class_idx), self.string(name_idx)

    def field_index(self, class_descriptor: str, name: str) -> int | None:
        """Index into field_ids of `class_descriptor.name`, or None (a field that is only declared but never
        referenced by code may be absent from field_ids)."""
        for i in range(self.field_ids_size):
            if self.field(i) == (class_descriptor, name):
                return i
        return None

    def method(self, index: int) -> tuple[str, str, tuple[str, ...], str]:
        """(class descriptor, name, parameter descriptors, return descriptor) of method_ids[index]."""
        class_idx, proto_idx, name_idx = struct.unpack_from("<HHI", self.data, self.method_ids_off + 8 * index)
        _shorty, return_idx, params_off = struct.unpack_from("<3I", self.data, self.proto_ids_off + 12 * proto_idx)
        params: tuple[str, ...] = ()
        if params_off:
            (count,) = struct.unpack_from("<I", self.data, params_off)
            params = tuple(
                self.type_name(struct.unpack_from("<H", self.data, params_off + 4 + 2 * i)[0]) for i in range(count)
            )
        return self.type_name(class_idx), self.string(name_idx), params, self.type_name(return_idx)

    def find_method_code(self, class_descriptor: str, name: str, params: tuple[str, ...]) -> int | None:
        """File offset of the code_item of `class_descriptor.name(params)`, or None if the class is absent.

        Raises PatchError if the class exists but has no such method."""
        for i in range(self.class_defs_size):
            class_idx, _acc, _sup, _ifc, _src, _ann, class_data_off, _vals = struct.unpack_from(
                "<8I", self.data, self.class_defs_off + 32 * i
            )
            if self.type_name(class_idx) != class_descriptor:
                continue
            if not class_data_off:
                break
            pos = class_data_off
            counts = []
            for _ in range(4):
                value, pos = read_uleb128(self.data, pos)
                counts.append(value)
            static_fields, instance_fields, direct_methods, virtual_methods = counts
            for _ in range(static_fields + instance_fields):  # encoded_field: idx_diff, access_flags
                _, pos = read_uleb128(self.data, pos)
                _, pos = read_uleb128(self.data, pos)
            for group in (direct_methods, virtual_methods):
                method_idx = 0  # the index is delta-coded within each group
                for _ in range(group):
                    diff, pos = read_uleb128(self.data, pos)
                    _flags, pos = read_uleb128(self.data, pos)
                    code_off, pos = read_uleb128(self.data, pos)
                    method_idx += diff
                    _cls, mname, mparams, _ret = self.method(method_idx)
                    if mname == name and mparams == params and code_off:
                        return code_off
            raise PatchError(f"{class_descriptor} has no method {name}{params}")
        return None


FIX_ABSENT = "absent"  # this DEX does not contain SDLSurface
FIX_APPLIED = "applied"

# One 16-bit code-unit change: (file offset, expected old word, new word). The old word is re-checked when applying.
Edit = tuple[int, int, int]


def analyse_on_touch(dex: Dex) -> tuple[str, list[Edit]]:
    """Classify SDLSurface.onTouch of `dex`: (FIX_ABSENT, []) or (FIX_APPLIED, edits).

    Two shapes of the method exist; exactly one match of exactly one shape is required, otherwise PatchError.
    Both are anchored on names and branch targets, not on numbers.

    Shape A (the 2.7.3.2 builds; the block comment above): the `goto` must jump to an `sget-boolean` of
    SDLSurface.mouseRightClick, be preceded by an `if-ne` that jumps to the same place, and be preceded by two
    conditional branches that both land right after the `goto`. Edits: `if-ne vS, vB` -> `if-eqz vS` and
    `goto` -> `nop`.

    Shape B (PST 3.2.2.0): newer SDL Java code already forwards every mouse action itself, but only when the static flag
    SDLActivity.mSeparateMouseAndTouch is true, which nothing sets on Android:

        if-ne  vS, vM, :touch         ; source != mouse
        sget-boolean vF, SDLActivity.mSeparateMouseAndTouch
        if-eqz vF, :touch             ; flag not set -> finger path       <- replaced by two `nop`
        ... getButtonState via reflection; onNativeMouse(buttonState, action, x, y)

    With the branch removed every mouse event takes the mouse path (touch-screen events are unaffected, they never
    pass the `if-ne`). The `if-ne` and the `if-eqz` must jump to the same target."""
    code_off = dex.find_method_code(SDL_SURFACE_DESCRIPTOR, ON_TOUCH_NAME, ON_TOUCH_PARAMS)
    if code_off is None:
        return FIX_ABSENT, []
    # code_item: registers u16, ins u16, outs u16, tries u16, debug_info_off u32, insns_size u32, insns u16[]
    (insns_size,) = struct.unpack_from("<I", dex.data, code_off + 12)
    base = code_off + 16
    words = struct.unpack_from(f"<{insns_size}H", dex.data, base)

    def at(unit: int) -> int:
        return base + 2 * unit

    hits: list[list[Edit]] = []
    for p in range(2, insns_size - 5):
        # Shape A
        if (
            words[p] & 0xFF == OP_IF_EQZ
            and words[p + 1] == 5
            and words[p + 2] & 0xFF == OP_IF_EQ
            and words[p + 3] == 3
            and words[p + 4] & 0xFF == OP_GOTO
            and words[p - 2] & 0xFF == OP_IF_NE
        ):
            target = p + 4 + _signed(words[p + 4] >> 8, 8)
            if (
                0 <= target < insns_size - 1
                and words[target] & 0xFF == OP_SGET_BOOLEAN
                and p - 2 + _signed(words[p - 1], 16) == target
                and dex.field(words[target + 1]) == (SDL_SURFACE_DESCRIPTOR, RIGHT_CLICK_FIELD)
            ):
                register_a = (words[p - 2] >> 8) & 0x0F
                hits.append(
                    [
                        (at(p - 2), words[p - 2], OP_IF_EQZ | (register_a << 8)),
                        (at(p + 4), words[p + 4], OP_NOP),
                    ]
                )
        # Shape B
        if (
            words[p - 2] & 0xFF == OP_IF_NE
            and words[p] & 0xFF == OP_SGET_BOOLEAN
            and words[p + 2] & 0xFF == OP_IF_EQZ
            and dex.field(words[p + 1]) == (SDL_ACTIVITY_DESCRIPTOR, SEPARATE_MOUSE_FIELD)
            and words[p + 2] >> 8 == words[p] >> 8  # the branch tests the register just loaded (both are 8-bit vAA)
            and p - 2 + _signed(words[p - 1], 16) == p + 2 + _signed(words[p + 3], 16)
        ):
            hits.append([(at(p + 2), words[p + 2], OP_NOP), (at(p + 3), words[p + 3], OP_NOP)])
    if len(hits) != 1:
        raise PatchError(
            f"expected exactly one known mouse-handling pattern in SDLSurface.onTouch, found {len(hits)}; "
            "this build is not what the fix was written for (use --skip-java-fixes to patch without it)"
        )
    return FIX_APPLIED, hits[0]


def fix_dex_checksums(data: bytearray) -> None:
    """Recompute the SHA-1 signature (bytes 12..32) and the Adler-32 checksum (bytes 8..12) of a DEX.

    The signature covers everything after itself (offset 32 on); the checksum covers everything after
    the checksum field (offset 12 on), so the signature must be written first. ART refuses to load
    a DEX whose checksum is wrong."""
    data[12:32] = hashlib.sha1(bytes(data[32:])).digest()
    struct.pack_into("<I", data, 8, zlib.adler32(bytes(data[12:])) & 0xFFFFFFFF)


def fix_right_button_drag(dex_data: bytes) -> tuple[str, bytes]:
    """Apply the mouse-button fix to one DEX. Returns (status, data); `data` is changed only for FIX_APPLIED.

    An already patched file matches no pattern, so it raises instead of silently doing nothing."""
    status, edits = analyse_on_touch(Dex(dex_data))
    if status != FIX_APPLIED:
        return status, dex_data
    patched = bytearray(dex_data)
    for offset, old, new in edits:
        (current,) = struct.unpack_from("<H", patched, offset)
        if current != old:  # defensive: the analysis already read exactly this word
            raise PatchError(f"unexpected word 0x{current:04x} (expected 0x{old:04x}) at DEX offset 0x{offset:x}")
        struct.pack_into("<H", patched, offset, new)
    fix_dex_checksums(patched)
    return FIX_APPLIED, bytes(patched)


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
            if not args.skip_java_fixes:  # prove the fix applies, without writing anything
                outcomes = {
                    n: fix_right_button_drag(src.read(n))[0]
                    for n in sorted(src.namelist())
                    if re.fullmatch(r"classes\d*\.dex", n)
                }
                for n, status in outcomes.items():
                    if status != FIX_ABSENT:
                        print(f"  {n}: right-button drag fix: {status}")
                if all(status == FIX_ABSENT for status in outcomes.values()):
                    raise PatchError("no classes*.dex contains org.libsdl.app.SDLSurface")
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

            patched_dex: dict[str, bytes] = {}
            seen_class = False
            if not args.skip_java_fixes:
                for member in sorted(n for n in src.namelist() if re.fullmatch(r"classes\d*\.dex", n)):
                    status, fixed = fix_right_button_drag(src.read(member))
                    seen_class = seen_class or status != FIX_ABSENT
                    if status == FIX_APPLIED:
                        patched_dex[member] = fixed
                        print(f"  {member}: mouse-button fix applied (checksums updated)")
                if not patched_dex and not seen_class:
                    raise PatchError(
                        "no classes*.dex contains org.libsdl.app.SDLSurface; "
                        "use --skip-java-fixes to patch without the Java mouse fix"
                    )
                if len(patched_dex) > 1:
                    raise PatchError(f"SDLSurface found in several dex files: {sorted(patched_dex)}")

            with zipfile.ZipFile(unsigned, "w") as dst:
                for info in src.infolist():
                    name = info.filename
                    if OLD_SIGNATURE_RE.match(name):
                        continue  # old signature
                    if name.startswith("lib/") and name.count("/") == 2 and name.split("/")[1] in dropped:
                        continue  # unsupported ABI
                    write_entry(dst, info, patched_libs.get(name) or patched_dex.get(name) or src.read(name))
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

    config_path = out_apk.parent / CONFIG_FILE_NAME
    if not config_path.exists():  # never overwrite a file the player may have edited
        config_path.write_text(CONFIG_TEMPLATE, encoding="utf-8")
        config_note = f"wrote {config_path} (a commented settings file; copy it into the game's Data Folder)"
    else:
        config_note = f"left the existing {config_path} untouched"
    print(f"\nDONE: {out_apk}\nsha256 {sha256_file(out_apk)}\n{config_note}")
    # eeex_install.py does the uninstall/install itself and sets this to False; run standalone, the player
    # still needs to be told what comes next.
    if getattr(args, "print_next_steps", True):
        print(
            "Next: uninstall the ORIGINAL app (back up your saves first), then install this APK. See docs/PATCHING.md."
        )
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
    parser.add_argument(
        "--skip-java-fixes",
        action="store_true",
        help="do not apply the Java-level right-button fix to classes*.dex (see docs/PATCHING.md)",
    )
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

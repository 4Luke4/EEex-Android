"""Tests for tools/patch_apk.py. Real tools are used where installed (the nix dev shell has them)."""

import hashlib
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import patch_apk as pa

CC = shutil.which("cc") or shutil.which("gcc")
HAVE_PATCHELF = shutil.which("patchelf") is not None
HAVE_APKSIGNER = shutil.which("apksigner") is not None and shutil.which("keytool") is not None


def build_host_lib(directory: Path, name: str, needed: list[str] | None = None) -> bytes:
    """Compile a tiny host shared library (x86-64 on CI) to use as an ELF fixture."""
    source = directory / f"{name}.c"
    source.write_text("int answer(void) { return 42; }\n")
    out = directory / name
    cmd = [CC, "-shared", "-fPIC", "-o", str(out), str(source)]
    cmd += [f"-l:{n}" for n in needed or []]
    subprocess.run(cmd, check=True)
    return out.read_bytes()


class ConfigTemplateTests(unittest.TestCase):
    def test_embedded_template_equals_the_documented_file(self):
        documented = (Path(__file__).resolve().parents[2] / "docs" / "eeex.conf").read_text(encoding="utf-8")
        self.assertEqual(pa.CONFIG_TEMPLATE, documented)

    def test_template_has_one_active_line_and_explains_every_value(self):
        active = [
            line.strip()
            for line in pa.CONFIG_TEMPLATE.splitlines()
            if line.strip() and not line.strip().startswith(("#", ";"))
        ]
        self.assertEqual(active, ["input_mode = auto"])
        for word in ("touch", "desktop", "auto", "Data Folder", "adb logcat -s EEex"):
            self.assertIn(word, pa.CONFIG_TEMPLATE)


class GamesManifestTests(unittest.TestCase):
    def test_manifest_is_well_formed(self):
        known = pa.load_known_apks()
        self.assertEqual(len(known), 5)
        for digest, apk in known.items():
            self.assertRegex(digest, r"^[0-9a-f]{64}$")
            self.assertTrue(apk.package.startswith("com.beamdog."))
        # Every game id is unique.
        data = json.loads(pa.GAMES_JSON.read_text())
        ids = [g["id"] for g in data["games"]]
        self.assertEqual(len(ids), len(set(ids)))
        self.assertEqual(set(data["abis"]), set(pa.ELF_MACHINE))


class ZipAlignmentTests(unittest.TestCase):
    def test_stored_entries_are_4_byte_aligned_whatever_the_name_length(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp, "a.zip")
            with zipfile.ZipFile(path, "w") as out:
                for length in range(1, 12):  # names of different lengths shift the data offset
                    template = zipfile.ZipInfo("x" * length)
                    template.compress_type = zipfile.ZIP_STORED
                    pa.write_entry(out, template, b"payload-" + bytes(length))
            with zipfile.ZipFile(path) as z:
                self.assertIsNone(z.testzip())
                for info in z.infolist():
                    start = info.header_offset + 30 + len(info.filename.encode()) + len(info.extra)
                    self.assertEqual(start % 4, 0, info.filename)
                    self.assertTrue(z.read(info.filename).startswith(b"payload-"))


@unittest.skipUnless(CC, "needs a C compiler")
class ElfTests(unittest.TestCase):
    def test_needed_matches_readelf(self):
        with tempfile.TemporaryDirectory() as tmp:
            data = build_host_lib(Path(tmp), "libdemo.so", needed=["libm.so.6"])
            ours = pa.elf_needed(data)
            self.assertIn("libm.so.6", ours)
            readelf = shutil.which("readelf")
            if readelf:
                out = subprocess.run(
                    [readelf, "-d", str(Path(tmp, "libdemo.so"))], capture_output=True, text=True
                ).stdout
                self.assertEqual(ours, re.findall(r"\(NEEDED\)\s+Shared library: \[(.*?)\]", out))

    def test_rejects_non_elf(self):
        with self.assertRaises(pa.PatchError):
            pa.elf_needed(b"PK\x03\x04 not an elf")


@unittest.skipUnless(CC and HAVE_PATCHELF, "needs a C compiler and patchelf")
class EndToEndTests(unittest.TestCase):
    """Builds a synthetic APK with a host-architecture 'game library' and patches it."""

    def make_inputs(self, tmp: Path) -> tuple[Path, Path]:
        game_lib = build_host_lib(tmp, "libBaldursGate.so")
        apk = tmp / "game.apk"
        with zipfile.ZipFile(apk, "w") as z:
            z.writestr("AndroidManifest.xml", b"not-a-real-manifest")
            z.writestr(zipfile.ZipInfo("resources.arsc"), b"R" * 100)  # stored, deliberately unaligned name
            z.writestr("classes.dex", build_dex(on_touch_words()))  # carries the buggy onTouch shape
            z.writestr("META-INF/MANIFEST.MF", "Manifest-Version: 1.0\n")
            z.writestr("META-INF/CERT.SF", "old")
            z.writestr("META-INF/CERT.RSA", "old")
            z.writestr("lib/x86_64/libBaldursGate.so", game_lib, compress_type=zipfile.ZIP_DEFLATED)
            z.writestr("lib/arm64-v8a/libBaldursGate.so", game_lib, compress_type=zipfile.ZIP_DEFLATED)
        libs = tmp / "libs"
        libs.mkdir()
        # Host x86-64 fixtures standing in for our two libraries.
        (libs / "libEEex-x86_64.so").write_bytes(build_host_lib(tmp, "libEEex.so"))
        (libs / "libInfinityLoader-x86_64.so").write_bytes(build_host_lib(tmp, "libInfinityLoader.so"))
        return apk, libs

    def run_patch(self, *extra: str, tmp: Path) -> int:
        apk, libs = self.make_inputs(tmp)
        return pa.main(["--apk", str(apk), "--libs", str(libs), "--out", str(tmp / "out.apk"),
                        "--abis", "x86_64,arm64-v8a", "--allow-unverified", *extra])  # fmt: skip

    def test_unknown_apk_is_refused_without_override(self):
        with tempfile.TemporaryDirectory() as tmp:
            apk, libs = self.make_inputs(Path(tmp))
            self.assertEqual(pa.main(["--apk", str(apk), "--libs", str(libs)]), 1)

    def test_wrong_architecture_library_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            apk, libs = self.make_inputs(Path(tmp))
            # Our fixture is x86-64; claiming it is arm64 must be caught before patching.
            for kind in ("libEEex", "libInfinityLoader"):
                shutil.copy(libs / f"{kind}-x86_64.so", libs / f"{kind}-arm64-v8a.so")
            code = pa.main(
                ["--apk", str(apk), "--libs", str(libs), "--abis", "arm64-v8a", "--allow-unverified", "--skip-sign"]
            )
            self.assertEqual(code, 1)

    def test_skip_sign_writes_no_config_file(self):
        with tempfile.TemporaryDirectory() as tmp_name:
            tmp = Path(tmp_name)
            self.assertEqual(self.run_patch("--skip-sign", tmp=tmp), 0)
            # --skip-sign stops before the final step, so the file only appears after a full (signed) run.
            self.assertFalse((tmp / "eeex.conf").exists())

    @unittest.skipUnless(HAVE_APKSIGNER, "needs apksigner and keytool (nix dev shell)")
    def test_signed_run_writes_the_config_template_and_keeps_an_edited_one(self):
        with tempfile.TemporaryDirectory() as tmp_name:
            tmp = Path(tmp_name)
            key = ["--keystore", str(tmp / "ks" / "test.keystore"), "--min-sdk-version", "21"]
            self.assertEqual(self.run_patch(*key, tmp=tmp), 0)
            self.assertEqual((tmp / "eeex.conf").read_text(encoding="utf-8"), pa.CONFIG_TEMPLATE)
            (tmp / "eeex.conf").write_text("input_mode = touch\n", encoding="utf-8")  # the player's edit
            with (
                tempfile.TemporaryDirectory() as other
            ):  # a second run into the same folder: make_inputs needs a fresh dir
                apk, libs = self.make_inputs(Path(other))
                code = pa.main(["--apk", str(apk), "--libs", str(libs), "--out", str(tmp / "out2.apk"),
                                "--abis", "x86_64,arm64-v8a", "--allow-unverified", *key])  # fmt: skip
            self.assertEqual(code, 0)
            self.assertEqual((tmp / "eeex.conf").read_text(encoding="utf-8"), "input_mode = touch\n")

    @unittest.skipUnless(HAVE_APKSIGNER, "needs apksigner and keytool (nix dev shell)")
    def test_manual_next_steps_hint_is_printed_only_when_asked(self):
        import contextlib
        import io

        for silenced, expected in ((False, True), (True, False)):
            with tempfile.TemporaryDirectory() as tmp_name:
                tmp = Path(tmp_name)
                apk, libs = self.make_inputs(tmp)
                ns = pa.build_parser().parse_args(
                    ["--apk", str(apk), "--libs", str(libs), "--out", str(tmp / "o.apk"), "--abis", "x86_64",
                     "--allow-unverified", "--keystore", str(tmp / "ks" / "k.keystore"), "--min-sdk-version", "21"]
                )  # fmt: skip
                if silenced:
                    ns.print_next_steps = False  # what eeex_install.py does: it performs those steps itself
                out = io.StringIO()
                with contextlib.redirect_stdout(out):
                    self.assertEqual(pa.patch(ns), 0)
                self.assertEqual("Next: uninstall the ORIGINAL app" in out.getvalue(), expected)

    def test_patch_without_signing(self):
        with tempfile.TemporaryDirectory() as tmp_name:
            tmp = Path(tmp_name)
            self.assertEqual(self.run_patch("--skip-sign", tmp=tmp), 0)
            with zipfile.ZipFile(tmp / "out.apk") as z:
                names = z.namelist()
                # Patched ABI keeps game lib + both of ours; the ABI without our libs is dropped.
                self.assertIn("lib/x86_64/libEEex.so", names)
                self.assertIn("lib/x86_64/libInfinityLoader.so", names)
                self.assertFalse([n for n in names if n.startswith("lib/arm64-v8a/")])
                self.assertFalse(
                    [n for n in names if n.startswith("META-INF/") and re.search(r"\.(SF|RSA)$|/MANIFEST\.MF$", n)]
                )
                self.assertEqual(pa.elf_needed(z.read("lib/x86_64/libBaldursGate.so"))[0], "libEEex.so")
                for info in z.infolist():
                    if info.compress_type == zipfile.ZIP_STORED:
                        start = info.header_offset + 30 + len(info.filename.encode()) + len(info.extra)
                        self.assertEqual(start % 4, 0, info.filename)

    def test_java_fix_is_applied_and_can_be_skipped(self):
        with tempfile.TemporaryDirectory() as tmp_name:
            tmp = Path(tmp_name)
            original = build_dex(on_touch_words())
            self.assertEqual(self.run_patch("--skip-sign", tmp=tmp), 0)
            with zipfile.ZipFile(tmp / "out.apk") as z:
                patched = z.read("classes.dex")
            self.assertNotEqual(patched, original)
            self.assertEqual(pa.fix_right_button_drag(original)[1], patched)
            # The patched file no longer matches the buggy shape (so the fix cannot be applied twice).
            with self.assertRaises(pa.PatchError):
                pa.fix_right_button_drag(patched)
            with tempfile.TemporaryDirectory() as other_name:  # make_inputs needs a fresh directory
                self.assertEqual(self.run_patch("--skip-sign", "--skip-java-fixes", tmp=Path(other_name)), 0)
                with zipfile.ZipFile(Path(other_name) / "out.apk") as z:
                    self.assertEqual(z.read("classes.dex"), original)

    def test_an_apk_without_sdlsurface_is_refused_unless_java_fixes_are_skipped(self):
        # `--dry-run` and a real run must agree (they once did not).
        with tempfile.TemporaryDirectory() as tmp_name:
            tmp = Path(tmp_name)
            apk, libs = self.make_inputs(tmp)
            stripped = tmp / "stripped.apk"
            with zipfile.ZipFile(apk) as src, zipfile.ZipFile(stripped, "w") as dst:
                for info in src.infolist():
                    if info.filename != "classes.dex":
                        dst.writestr(info, src.read(info.filename))
            base = ["--apk", str(stripped), "--libs", str(libs), "--abis", "x86_64", "--allow-unverified"]
            self.assertEqual(pa.main([*base, "--dry-run"]), 1)
            self.assertEqual(pa.main([*base, "--skip-sign", "--out", str(tmp / "a.apk")]), 1)
            self.assertEqual(pa.main([*base, "--skip-sign", "--skip-java-fixes", "--out", str(tmp / "b.apk")]), 0)

    def test_dry_run_writes_nothing(self):
        with tempfile.TemporaryDirectory() as tmp_name:
            tmp = Path(tmp_name)
            self.assertEqual(self.run_patch("--dry-run", tmp=tmp), 0)
            self.assertFalse((tmp / "out.apk").exists())

    @unittest.skipUnless(HAVE_APKSIGNER, "needs apksigner and keytool (nix dev shell)")
    def test_signed_apk_verifies(self):
        with tempfile.TemporaryDirectory() as tmp_name:
            tmp = Path(tmp_name)
            code = self.run_patch("--keystore", str(tmp / "ks" / "test.keystore"), "--min-sdk-version", "21", tmp=tmp)
            self.assertEqual(code, 0)
            result = subprocess.run(
                ["apksigner", "verify", "--min-sdk-version", "21", str(tmp / "out.apk")], capture_output=True, text=True
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual((tmp / "ks" / "test.keystore.pass").stat().st_mode & 0o777, 0o600)


# ---------------------------------------------------------------------------------------
# Java-level fix (DEX patching). The synthetic DEX below has only what the patcher reads: strings,
# types, one prototype, two fields, one method, one class and one code item.
# ---------------------------------------------------------------------------------------

SURFACE = "Lorg/libsdl/app/SDLSurface;"
ACTIVITY = "Lorg/libsdl/app/SDLActivity;"


def uleb(value: int) -> bytes:
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def build_dex(insns: list[int], class_name: str = SURFACE, method_name: str = "onTouch") -> bytes:
    """A minimal but structurally valid DEX with one class containing one virtual method."""
    strings = [
        class_name,  # 0
        method_name,  # 1
        "mouseRightClick",  # 2
        "Landroid/view/View;",  # 3
        "Landroid/view/MotionEvent;",  # 4
        "Z",  # 5
        ACTIVITY,  # 6
        "mSeparateMouseAndTouch",  # 7
        "ZLL",  # 8
    ]
    types = [0, 3, 4, 5, 6]  # class, View, MotionEvent, Z, SDLActivity (as string indices)
    header_size = 0x70
    string_ids_off = header_size
    type_ids_off = string_ids_off + 4 * len(strings)
    proto_ids_off = type_ids_off + 4 * len(types)
    field_ids_off = proto_ids_off + 12
    method_ids_off = field_ids_off + 16
    class_defs_off = method_ids_off + 8
    data_off = class_defs_off + 32

    blobs = bytearray()
    string_offsets = []
    for text in strings:
        string_offsets.append(data_off + len(blobs))
        blobs += uleb(len(text)) + text.encode() + b"\0"
    while (data_off + len(blobs)) % 4:
        blobs.append(0)
    type_list_off = data_off + len(blobs)
    blobs += struct.pack("<I2H", 2, 1, 2)  # (View, MotionEvent)
    while (data_off + len(blobs)) % 4:
        blobs.append(0)
    code_off = data_off + len(blobs)
    blobs += struct.pack("<4HII", 8, 3, 0, 0, 0, len(insns)) + struct.pack(f"<{len(insns)}H", *insns)
    while (data_off + len(blobs)) % 4:
        blobs.append(0)
    class_data_off = data_off + len(blobs)
    blobs += uleb(0) + uleb(0) + uleb(0) + uleb(1)  # one virtual method
    blobs += uleb(0) + uleb(1) + uleb(code_off)  # method_idx_diff, access_flags, code_off

    header = bytearray(header_size)
    header[0:8] = b"dex\n035\0"
    struct.pack_into("<I", header, 36, header_size)
    struct.pack_into("<I", header, 40, 0x12345678)
    struct.pack_into("<2I", header, 56, len(strings), string_ids_off)
    struct.pack_into("<2I", header, 64, len(types), type_ids_off)
    struct.pack_into("<2I", header, 72, 1, proto_ids_off)
    struct.pack_into("<2I", header, 80, 2, field_ids_off)
    struct.pack_into("<2I", header, 88, 1, method_ids_off)
    struct.pack_into("<2I", header, 96, 1, class_defs_off)
    body = b"".join(struct.pack("<I", o) for o in string_offsets)
    body += b"".join(struct.pack("<I", t) for t in types)
    body += struct.pack("<3I", 8, 3, type_list_off)  # shorty "ZLL", returns Z, params (View, MotionEvent)
    body += struct.pack("<HHI", 0, 3, 2)  # field 0: <class>.mouseRightClick : Z
    body += struct.pack("<HHI", 4, 3, 7)  # field 1: SDLActivity.mSeparateMouseAndTouch : Z
    body += struct.pack("<HHI", 0, 0, 1)  # method 0: <class>.<method_name>(View, MotionEvent) : Z
    body += struct.pack("<8I", 0, 1, 0xFFFFFFFF, 0, 0xFFFFFFFF, 0, class_data_off, 0)
    data = bytearray(header + body + blobs)
    struct.pack_into("<I", data, 32, len(data))
    pa.fix_dex_checksums(data)
    return bytes(data)


def on_touch_words_shape_b() -> list[int]:
    """PST-like onTouch: `if-ne` source check, then `sget-boolean` of the separate-mouse flag and `if-eqz` on it."""
    target = 12
    words = [0x0000, 0x0000]  # padding so that `p - 2` exists
    words += [0x3133, target - 2]  # 2: if-ne v1, v3, :touch
    words += [0x0163, 1]  # 4: sget-boolean v1, SDLActivity.mSeparateMouseAndTouch (field 1 of the synthetic DEX)
    words += [0x0138, target - 6]  # 6: if-eqz v1, :touch        <- the branch the patcher removes
    words += [0x0000, 0x0000, 0x0000, 0x0000]  # 8-11: the mouse path
    words += [0x000E]  # 12: :touch  return-void
    return words


def on_touch_words(flag_check: bool = False, break_pattern: bool = False) -> list[int]:
    """The bytecode shape of the buggy stretch (indices explained in patch_apk.py)."""
    target = 12
    words = [0x0000, 0x0000]  # padding so that `p - 2` exists
    words += [0x0233, target - 2]  # 2: if-ne v3, v2, :after_checks
    words += [0x0238, 5]  # 4: if-eqz v2, :send
    words += [0x6232, 2 if break_pattern else 3]  # 6: if-eq v2, v6, :send
    words += [0x0028 | ((target - 8) << 8)]  # 8: goto :after_checks   <- the instruction to neutralise
    words += [0x0000, 0x0000, 0x0000]  # 9-11: :send ...
    if flag_check:
        words[10:12] = [0x0163, 1]  # sget-boolean v1, SDLActivity.mSeparateMouseAndTouch
    words += [0x0163, 0]  # 12: :after_checks  sget-boolean v1, <class>.mouseRightClick
    words += [0x000E]  # return-void
    return words


class DexFixTests(unittest.TestCase):
    def test_synthetic_dex_is_readable(self):
        dex = pa.Dex(build_dex(on_touch_words()))
        self.assertEqual(
            dex.method(0), (SURFACE, "onTouch", ("Landroid/view/View;", "Landroid/view/MotionEvent;"), "Z")
        )
        self.assertEqual(dex.field(0), (SURFACE, "mouseRightClick"))

    def test_fix_changes_exactly_the_two_words_and_the_checksums(self):
        original = build_dex(on_touch_words())
        status, patched = pa.fix_right_button_drag(original)
        self.assertEqual(status, pa.FIX_APPLIED)
        self.assertEqual(len(patched), len(original))
        changed = [i for i in range(32, len(original)) if original[i] != patched[i]]  # 8-31: checksum + signature
        words = sorted({i - (i % 2) for i in changed})  # the 16-bit code units that differ
        self.assertEqual(len(words), 2, changed)
        if_ne_offset, goto_offset = words
        self.assertEqual(struct.unpack_from("<H", original, if_ne_offset)[0] & 0xFF, pa.OP_IF_NE)
        # if-ne v2, v0 (0x0233) became if-eqz v2 (0x0238): the same register, a different opcode.
        self.assertEqual(struct.unpack_from("<H", patched, if_ne_offset)[0], 0x0238)
        self.assertEqual(struct.unpack_from("<H", original, goto_offset)[0] & 0xFF, pa.OP_GOTO)
        self.assertEqual(struct.unpack_from("<H", patched, goto_offset)[0], pa.OP_NOP)
        # The offset word that follows the if-ne is untouched (it still names the same target).
        self.assertEqual(original[if_ne_offset + 2 : if_ne_offset + 4], patched[if_ne_offset + 2 : if_ne_offset + 4])

    def test_checksums_are_valid_after_the_fix(self):
        _, patched = pa.fix_right_button_drag(build_dex(on_touch_words()))
        self.assertEqual(patched[12:32], hashlib.sha1(patched[32:]).digest())
        self.assertEqual(struct.unpack_from("<I", patched, 8)[0], zlib.adler32(patched[12:]) & 0xFFFFFFFF)

    def test_second_application_is_refused_not_silently_ignored(self):
        _, patched = pa.fix_right_button_drag(build_dex(on_touch_words()))
        with self.assertRaises(pa.PatchError):
            pa.fix_right_button_drag(patched)

    def test_a_dex_without_the_class_is_left_alone(self):
        original = build_dex(on_touch_words(), class_name="Lcom/example/Other;")
        self.assertEqual(pa.fix_right_button_drag(original), (pa.FIX_ABSENT, original))

    def test_a_build_with_a_separate_mouse_path_behind_a_flag_is_fixed(self):  # shape B (PST)
        original = build_dex(on_touch_words_shape_b())
        status, patched = pa.fix_right_button_drag(original)
        self.assertEqual(status, pa.FIX_APPLIED)
        # Shape B: the two code units of `if-eqz vF, :touch` became nops; nothing else (besides checksums) changed.
        changed = [i for i in range(32, len(original)) if original[i] != patched[i]]
        words = sorted({i - (i % 2) for i in changed})
        self.assertEqual(len(words), 2)
        for offset in words:
            self.assertEqual(struct.unpack_from("<H", patched, offset)[0], pa.OP_NOP)
        self.assertEqual(struct.unpack_from("<H", original, words[0])[0] & 0xFF, pa.OP_IF_EQZ)

    def test_unknown_shape_is_refused_loudly(self):
        with self.assertRaises(pa.PatchError):
            pa.fix_right_button_drag(build_dex(on_touch_words(break_pattern=True)))

    def test_missing_method_is_refused(self):
        with self.assertRaises(pa.PatchError):
            pa.fix_right_button_drag(build_dex(on_touch_words(), method_name="onClick"))

    def test_uleb128(self):
        for value in (0, 1, 127, 128, 300, 16384, 2**28):
            self.assertEqual(pa.read_uleb128(uleb(value), 0), (value, len(uleb(value))))


APK_DIR = Path(__file__).resolve().parents[3] / "apk"


@unittest.skipUnless(APK_DIR.is_dir(), "game APKs are not available (they are never part of the repository)")
class DexFixRealApkTests(unittest.TestCase):
    """Local-only: run the fix on the real, analysed APKs (CI has none)."""

    def check(self, apk: Path, expected: str):
        if not apk.is_file():
            self.skipTest(f"{apk.name} not present")
        with zipfile.ZipFile(apk) as z:
            results = {
                n: pa.fix_right_button_drag(z.read(n))[0] for n in z.namelist() if re.fullmatch(r"classes\d*\.dex", n)
            }
        self.assertEqual([s for s in results.values() if s != pa.FIX_ABSENT], [expected])

    def test_2_7_3_2_builds_get_the_fix(self):
        for apk in sorted((APK_DIR / "2.7.3.2").glob("*.apk")):
            with self.subTest(apk=apk.name):
                self.check(apk, pa.FIX_APPLIED)

    def test_pst_gets_the_flag_fix(self):
        for apk in sorted((APK_DIR / "3.2.2.0").glob("*.apk")):
            with self.subTest(apk=apk.name):
                self.check(apk, pa.FIX_APPLIED)


if __name__ == "__main__":
    unittest.main()

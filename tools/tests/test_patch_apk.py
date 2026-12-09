"""Tests for tools/patch_apk.py. Real tools are used where installed (the nix dev shell has them)."""

import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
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


if __name__ == "__main__":
    unittest.main()

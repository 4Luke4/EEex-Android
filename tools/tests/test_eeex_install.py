"""Tests for tools/eeex_install.py. No device is needed: adb is replaced by a scripted fake."""

import argparse
import hashlib
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import eeex_install as ei
import patch_apk as pa


class FakeAdb(ei.Adb):
    """Records calls; `handler(args)` returns a Result for one adb invocation."""

    def __init__(self, handler):
        super().__init__()
        self.handler = handler
        self.calls: list[tuple[str, ...]] = []

    def run(self, *args, timeout=None):
        self.calls.append(args)
        return self.handler(args)


def ok(out=""):
    return ei.Result(0, out, "")


def ns(**kw):
    base = {"serial": None, "pair": None, "connect": None}
    base.update(kw)
    return argparse.Namespace(**base)


class ParseTests(unittest.TestCase):
    def test_parse_devices_ignores_daemon_chatter(self):
        text = (
            "* daemon not running; starting now\nList of devices attached\n10.0.0.2:4000\tdevice\nR58\tunauthorized\n\n"
        )
        self.assertEqual(ei.parse_devices(text), [("10.0.0.2:4000", "device"), ("R58", "unauthorized")])

    def test_parse_sums(self):
        digest = "a" * 64
        self.assertEqual(ei.parse_sums(f"{digest}  ./libX.so\nnoise\n"), {"libX.so": digest})

    def test_cert_regex(self):
        digest = "AB" * 32
        self.assertEqual(ei.CERT_RE.search(f"Signer #1 certificate SHA-256 digest: {digest}").group(1), digest)

    def test_backup_dir_must_be_an_absolute_device_path(self):
        with unittest.mock.patch.object(pa, "require_tool"), unittest.mock.patch("sys.stderr"):
            self.assertEqual(ei.main(["--backup-dir", "relative"], adb=FakeAdb(lambda a: ok())), 1)


class ConnectTests(unittest.TestCase):
    def test_single_ready_device_is_selected_without_pairing(self):
        adb = FakeAdb(lambda a: ok("List of devices attached\nS1\tdevice\n"))
        ei.connect(adb, ns(), ask=lambda p: self.fail("must not ask"))
        self.assertEqual(adb.serial, "S1")

    def test_several_devices_need_a_serial(self):
        adb = FakeAdb(lambda a: ok("List of devices attached\nA\tdevice\nB\tdevice\n"))
        with self.assertRaisesRegex(ei.InstallError, "--serial"):
            ei.connect(adb, ns(), ask=lambda p: "")

    def test_unauthorized_device_is_explained(self):
        adb = FakeAdb(lambda a: ok("List of devices attached\nA\tunauthorized\n"))
        # not usable -> would start pairing; a bad address is rejected before any adb pair call
        with self.assertRaisesRegex(ei.InstallError, "IP:PORT"):
            ei.connect(adb, ns(), ask=lambda p: "nonsense")
        self.assertFalse([c for c in adb.calls if c[0] == "pair"])

    def test_pair_then_connect(self):
        state = {"connected": False}

        def handler(args):
            if args[0] == "pair":
                self.assertEqual(args[1:], ("192.168.1.5:37099", "123456"))
                return ok("Successfully paired to 192.168.1.5:37099")
            if args[0] == "connect":
                state["connected"] = True
                return ok("connected to 192.168.1.5:40000")
            if args[0] == "devices":
                return ok("List of devices attached\n" + ("192.168.1.5:40000\tdevice\n" if state["connected"] else ""))
            return ok()

        answers = iter(["192.168.1.5:37099", "123456", "192.168.1.5:40000"])
        adb = FakeAdb(handler)
        ei.connect(adb, ns(), ask=lambda p: next(answers))
        self.assertEqual(adb.serial, "192.168.1.5:40000")

    def test_pair_code_must_be_six_digits(self):
        adb = FakeAdb(lambda a: ok("List of devices attached\n"))
        answers = iter(["10.0.0.1:1234", "12ab"])
        with self.assertRaisesRegex(ei.InstallError, "six digits"):
            ei.connect(adb, ns(), ask=lambda p: next(answers))


class DeviceHelperTests(unittest.TestCase):
    def test_split_apk_detection(self):
        adb = FakeAdb(lambda a: ok("package:/data/app/x/base.apk\npackage:/data/app/x/split_a.apk\n"))
        self.assertEqual(len(ei.installed_apk_paths(adb, "p")), 2)

    def test_not_installed(self):
        adb = FakeAdb(lambda a: ei.Result(1, "", ""))
        self.assertEqual(ei.installed_apk_paths(adb, "p"), [])

    def test_manifest_parsing(self):
        h = "b" * 64
        adb = FakeAdb(lambda a: ok(f"{h}  ./main.1.obb\n{h}  ./sub/x\n"))
        self.assertEqual(ei.device_manifest(adb, "/d"), {"main.1.obb": h, "sub/x": h})

    def test_free_space_parsing(self):
        out = "Filesystem 1K-blocks Used Available Use% Mounted on\n/dev/fuse 100 40 60 40% /storage/emulated\n"
        self.assertEqual(ei.device_free_kib(FakeAdb(lambda a: ok(out)), "/sdcard"), 60)


class CopyVerifiedTests(unittest.TestCase):
    """The copy helper is what guards the destructive step: a bad copy must raise."""

    def make(self, copy_is_faithful):
        src = {"a": "1" * 64, "b": "2" * 64}
        dst: dict[str, str] = {}

        def handler(args):
            script = args[1]
            if script.startswith("[ -d"):
                return ei.Result(0 if "/dst" in script and dst_exists[0] else (0 if "/src" in script else 1), "", "")
            if script.startswith("cd '/src'") or script.startswith("cd /src"):
                return ok("".join(f"{h}  ./{n}\n" for n, h in src.items()))
            if script.startswith("cd /dst") or script.startswith("cd '/dst'"):
                return ok("".join(f"{h}  ./{n}\n" for n, h in dst.items()))
            if script.startswith("mkdir"):
                dst_exists[0] = True
                dst.update(src if copy_is_faithful else {"a": "1" * 64})
                return ok()
            raise AssertionError(script)

        dst_exists = [False]
        return FakeAdb(handler)

    def test_faithful_copy_passes(self):
        ei.copy_verified(self.make(True), "/src", "/dst", "x")

    def test_incomplete_copy_is_detected(self):
        with self.assertRaisesRegex(ei.InstallError, "verification"):
            ei.copy_verified(self.make(False), "/src", "/dst", "x")


class ConfirmTests(unittest.TestCase):
    def test_wrong_answer_aborts(self):
        with self.assertRaisesRegex(ei.InstallError, "nothing was uninstalled"):
            ei.confirm(lambda p: "yes", "com.example", assume_yes=False)

    def test_exact_package_name_continues(self):
        ei.confirm(lambda p: "com.example", "com.example", assume_yes=False)

    def test_yes_flag_skips_prompt(self):
        ei.confirm(lambda p: self.fail("must not ask"), "com.example", assume_yes=True)


class DownloadTests(unittest.TestCase):
    def test_hash_mismatch_is_refused(self):
        good = b"engine"
        sums = f"{hashlib.sha256(good).hexdigest()}  libEEex-arm64-v8a.so\n{'0' * 64}  libInfinityLoader-arm64-v8a.so\n"

        def fake_fetch(url, dest):
            dest.write_bytes(sums.encode() if url.endswith("SHA256SUMS") else good)

        with tempfile.TemporaryDirectory() as tmp:
            with (
                unittest.mock.patch.object(ei, "fetch", fake_fetch),
                self.assertRaisesRegex(ei.InstallError, "SHA256SUMS"),
            ):
                ei.download_libs("v0", ["arm64-v8a"], Path(tmp))
            self.assertFalse((Path(tmp) / "libInfinityLoader-arm64-v8a.so").exists())

    def test_missing_abi_in_release(self):
        def fake_fetch(url, dest):
            dest.write_text("")

        with (
            tempfile.TemporaryDirectory() as tmp,
            unittest.mock.patch.object(ei, "fetch", fake_fetch),
            self.assertRaisesRegex(ei.InstallError, "ABI not shipped"),
        ):
            ei.download_libs("v0", ["x86"], Path(tmp))

    def test_default_tag_follows_version_file(self):
        version = (Path(__file__).resolve().parents[2] / "VERSION").read_text().strip()
        self.assertEqual(ei.default_tag(), "v" + version)


class LatestTagTests(unittest.TestCase):
    def test_newest_stable_wins_over_a_newer_prerelease(self):
        releases = [
            {"tag_name": "v1.1.0-rc.1", "prerelease": True, "draft": False},
            {"tag_name": "v1.0.0", "prerelease": False, "draft": False},
            {"tag_name": "v0.9.0", "prerelease": False, "draft": False},
        ]
        self.assertEqual(ei.pick_release_tag(releases), "v1.0.0")

    def test_without_a_stable_release_the_newest_release_is_used(self):
        releases = [
            {"tag_name": "v0.2.0-alpha.1", "prerelease": True, "draft": False},
            {"tag_name": "v0.1.0-alpha.4", "prerelease": True, "draft": False},
        ]
        self.assertEqual(ei.pick_release_tag(releases), "v0.2.0-alpha.1")

    def test_drafts_are_ignored_and_empty_is_an_error(self):
        self.assertEqual(
            ei.pick_release_tag([{"tag_name": "v9", "draft": True}, {"tag_name": "v1", "prerelease": True}]), "v1"
        )
        with self.assertRaisesRegex(ei.InstallError, "no published release"):
            ei.pick_release_tag([{"tag_name": "v9", "draft": True}])

    def test_resolve_reads_the_api_document(self):
        def fake_fetch(url, dest):
            self.assertEqual(url, ei.RELEASES_API)
            dest.write_text('[{"tag_name": "v0.1.0-alpha.4", "prerelease": true, "draft": false}]', encoding="utf-8")

        with unittest.mock.patch.object(ei, "fetch", fake_fetch):
            self.assertEqual(ei.resolve_latest_tag(), "v0.1.0-alpha.4")


class BackupBeforeUninstallTests(unittest.TestCase):
    """Invariant: if a backup cannot be verified, nothing is uninstalled."""

    def test_failed_backup_never_reaches_uninstall(self):
        game = {"package": "com.example", "title": "Example"}
        with tempfile.TemporaryDirectory() as tmp:
            apk = Path(tmp) / "apk"
            apk.write_bytes(b"vanilla")
            digest = hashlib.sha256(b"vanilla").hexdigest()

            def handler(args):
                if args[0] == "pull":
                    Path(args[2]).write_bytes(b"vanilla")
                    return ok()
                if args[0] == "push":
                    return ok()
                if args[0] == "uninstall":
                    raise AssertionError("uninstall must not be reached")
                script = args[1] if len(args) > 1 else ""
                if script.startswith("pm path"):
                    return ok("package:/data/app/x/base.apk\n")
                if script.startswith("[ -d"):
                    return ei.Result(1, "", "")  # no obb / files / backup dirs
                if script.startswith("df"):
                    return ok("h\n/dev/fuse 1 1 99999999 1% /\n")
                if script.startswith("cd"):  # manifest of the pushed APK: wrong hash
                    return ok(f"{'0' * 64}  ./vanilla.apk\n")
                return ok()

            known = {digest: pa.KnownApk("x", "Example", "com.example", "1")}
            args = ei.build_parser().parse_args(["--work-dir", tmp, "--libs", tmp, "--abis", "arm64-v8a", "--yes"])
            with (
                unittest.mock.patch.object(pa, "load_known_apks", return_value=known),
                self.assertRaisesRegex(ei.InstallError, "does not match"),
            ):
                ei.process_game(FakeAdb(handler), game, args, ask=lambda p: "", libs=Path(tmp))


class ResumeAndUpgradeTests(unittest.TestCase):
    """A failure after the uninstall must be recoverable by simply running the command again."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.game = {"package": "com.example", "title": "Example"}
        self.vanilla = self.dir / "van.apk"
        self.vanilla.write_bytes(b"vanilla")
        self.digest = hashlib.sha256(b"vanilla").hexdigest()
        self.known = {self.digest: pa.KnownApk("x", "Example", "com.example", "1")}
        self.args = ei.build_parser().parse_args(
            ["--work-dir", str(self.dir / "w"), "--libs", str(self.dir), "--abis", "arm64-v8a", "--yes"]
        )

    def handler(self, installed, marker, fail_install, log):
        def handler(args):
            log.append(args)
            if args[0] == "install":
                return ei.Result(1, "", "INSTALL_FAILED_USER_RESTRICTED") if fail_install else ok("Success")
            if args[0] == "pull":
                Path(args[2]).write_bytes(b"vanilla")
                return ok()
            script = args[1] if len(args) > 1 else ""
            if script.startswith("pm path"):
                return ok("package:/data/app/x/base.apk\n") if installed else ei.Result(1, "", "")
            if script.startswith("[ -f"):
                return ei.Result(0 if marker else 1, "", "")
            if script.startswith("[ -d"):
                return ei.Result(0 if "/vanilla" in script or "/obb'" in script else 1, "", "")
            if script.startswith("cd") and "/vanilla" in script:
                return ok(f"{self.digest}  ./vanilla.apk\n")
            return ok()

        return handler

    def run_game(self, adb):
        fake_patch = unittest.mock.patch.object(pa, "patch", return_value=0)
        with (
            unittest.mock.patch.object(pa, "load_known_apks", return_value=self.known),
            fake_patch,
            unittest.mock.patch.object(ei, "signer_digest", return_value="s"),
        ):
            ei.process_game(adb, self.game, self.args, ask=lambda p: "", libs=self.dir)

    def test_install_failure_after_uninstall_keeps_the_backup_and_says_how_to_resume(self):
        log = []
        adb = FakeAdb(self.handler(installed=False, marker=True, fail_install=True, log=log))
        with self.assertRaisesRegex(ei.InstallError, "SAME command again"):
            self.run_game(adb)

    def test_rerun_with_a_complete_backup_resumes_without_uninstalling(self):
        log = []
        self.run_game(FakeAdb(self.handler(installed=False, marker=True, fail_install=False, log=log)))
        self.assertTrue([c for c in log if c[0] == "install"])
        self.assertFalse([c for c in log if c[0] == "uninstall"])
        # a successful install clears the resume gate so a later deliberate uninstall is not undone
        self.assertTrue([c for c in log if c[0] == "shell" and c[1].startswith("rm -f") and c[1].endswith("COMPLETE")])

    def test_failed_install_keeps_the_marker(self):
        log = []
        adb = FakeAdb(self.handler(installed=False, marker=True, fail_install=True, log=log))
        with self.assertRaises(ei.InstallError):
            self.run_game(adb)
        self.assertFalse([c for c in log if c[0] == "shell" and c[1].startswith("rm -f")])

    def test_not_installed_and_no_backup_is_skipped(self):
        log = []
        self.run_game(FakeAdb(self.handler(installed=False, marker=False, fail_install=False, log=log)))
        self.assertFalse([c for c in log if c[0] in ("install", "uninstall")])

    def test_vanilla_apk_option_must_be_a_listed_build(self):
        other = self.dir / "other.apk"
        other.write_bytes(b"something else")
        self.args.vanilla_apk = str(other)
        self.args.dry_run = False
        log = []
        adb = FakeAdb(self.handler(installed=False, marker=True, fail_install=False, log=log))
        with self.assertRaisesRegex(ei.InstallError, "not a build listed"):
            self.run_game(adb)


class InterruptedRestoreTests(unittest.TestCase):
    """Install succeeded, the restore died halfway: the next run must finish it and clear the marker."""

    def test_rerun_completes_the_restore_and_clears_the_marker(self):
        pkg = "com.example"
        backup = f"/sdcard/EEex-Backup/{pkg}"
        h1, h2 = "1" * 64, "2" * 64
        fs = {  # directory -> {relative file: sha256}
            f"{backup}/vanilla": {"vanilla.apk": "v" * 64},
            f"{backup}/obb": {"main.obb": h1, "patch.obb": h2},
            f"/sdcard/Android/obb/{pkg}": {"main.obb": h1},  # partial restore
        }
        markers = {f"{backup}/COMPLETE"}
        log = []

        def handler(args):
            log.append(args)
            if args[0] == "pull":
                Path(args[2]).write_bytes(b"patched" if args[1].endswith("base.apk") else b"vanilla")
                return ok()
            if args[0] == "install":
                return ok("Success")
            script = args[1] if len(args) > 1 else ""
            if script.startswith("pm path"):
                return ok(f"package:/data/app/{pkg}/base.apk\n")
            if script.startswith("[ -f"):
                return ei.Result(0 if script.split()[-2].strip("'") in markers else 1, "", "")
            if script.startswith("[ -d"):
                return ei.Result(0 if script.split()[-2].strip("'") in fs else 1, "", "")
            if script.startswith("rm -f"):
                markers.discard(script.split()[-1].strip("'"))
                return ok()
            if script.startswith("rm -rf"):
                fs.pop(script.split()[-1].strip("'"), None)
                return ok()
            if script.startswith("cd "):
                directory = script.split()[1].strip("'")
                return ok("".join(f"{h}  ./{n}\n" for n, h in fs[directory].items()))
            if script.startswith("mkdir -p"):
                parts = script.split()
                src = parts[6].removesuffix("/.").strip("'")
                fs[parts[2].strip("'")] = dict(fs[src])
                return ok()
            return ok()

        with tempfile.TemporaryDirectory() as tmp:
            args = ei.build_parser().parse_args(["--work-dir", tmp, "--libs", tmp, "--abis", "arm64-v8a", "--yes"])
            with (
                unittest.mock.patch.object(
                    pa, "load_known_apks", return_value={"v" * 64: pa.KnownApk("x", "E", pkg, "1")}
                ),
                unittest.mock.patch.object(
                    pa, "sha256_file", side_effect=lambda f: "v" * 64 if f.name == "vanilla.apk" else "p"
                ),
                unittest.mock.patch.object(pa, "patch", return_value=0),
                unittest.mock.patch.object(ei, "signer_digest", return_value="same"),
                unittest.mock.patch.object(ei, "is_patched_apk", return_value=True),
            ):
                ei.process_game(
                    FakeAdb(handler), {"package": pkg, "title": "E"}, args, ask=lambda p: "", libs=Path(tmp)
                )
        self.assertEqual(fs[f"/sdcard/Android/obb/{pkg}"], fs[f"{backup}/obb"])
        self.assertNotIn(f"{backup}/COMPLETE", markers)


class RecoveryHintTests(unittest.TestCase):
    def test_wording_matches_whether_the_game_was_uninstalled(self):
        self.assertIn("already uninstalled", ei.recovery_hint("/b"))
        patched = ei.recovery_hint("/b", uninstalled=False)
        self.assertIn("is installed", patched)
        self.assertNotIn("already uninstalled", patched)


if __name__ == "__main__":
    unittest.main()

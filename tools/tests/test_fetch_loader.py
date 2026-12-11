"""Unit tests for tools/fetch_loader.py (no network: downloads are replaced by fakes)."""

import hashlib
import json
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import fetch_loader as fl

DIGEST = "a" * 64


def pinned_lock(**overrides) -> dict:
    lock = {
        "schema": 1,
        "repository": "owner/repo",
        "status": "pinned",
        "tag": "v0.2.0-alpha.1",
        "assets": dict.fromkeys(fl.asset_names(), DIGEST),
    }
    lock.update(overrides)
    return lock


class LockTests(unittest.TestCase):
    def load(self, lock: dict):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "loader.lock.json"
            path.write_text(json.dumps(lock))
            return fl.load_lock(path)

    def test_repository_lock_file_is_valid(self):
        # The committed file must always pass: CI relies on this.
        fl.load_lock()

    def test_pending_and_pinned_are_valid(self):
        self.assertEqual(self.load({"schema": 1, "repository": "o/r", "status": "pending"})["status"], "pending")
        self.assertEqual(self.load(pinned_lock())["tag"], "v0.2.0-alpha.1")

    def test_every_problem_is_reported(self):
        bad = pinned_lock(tag="latest", assets={"libInfinityLoader-arm64-v8a.so": "XYZ"})
        with self.assertRaises(fl.LoaderError) as ctx:
            self.load(bad)
        message = str(ctx.exception)
        self.assertIn("'tag' must be a SemVer git tag", message)
        self.assertIn("'assets' must list exactly", message)

    def test_bad_digest_and_status(self):
        assets = dict.fromkeys(fl.asset_names(), DIGEST)
        assets["libInfinityLoader-x86.so"] = "A" * 64  # uppercase is not accepted
        with self.assertRaisesRegex(fl.LoaderError, "not a lowercase hex SHA-256"):
            self.load(pinned_lock(assets=assets))
        with self.assertRaisesRegex(fl.LoaderError, "'status' must be"):
            self.load({"schema": 1, "repository": "o/r", "status": "floating"})

    def test_pending_cannot_be_released(self):
        with self.assertRaisesRegex(fl.LoaderError, "not pinned yet"):
            fl.require_pinned({"status": "pending"})


class SumsTests(unittest.TestCase):
    def test_parse_sums_accepts_both_sha256sum_formats(self):
        text = f"{DIGEST}  ./libA.so\n{'b' * 64} *libB.so\nnot a checksum line\n"
        self.assertEqual(fl.parse_sums(text), {"libA.so": DIGEST, "libB.so": "b" * 64})


class FetchTests(unittest.TestCase):
    def run_fetch(self, payloads: dict[str, bytes], lock: dict):
        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "loader.lock.json"
            lock_path.write_text(json.dumps(lock))
            dest = Path(tmp) / "dist"
            with (
                unittest.mock.patch.object(fl, "LOCK_FILE", lock_path),
                unittest.mock.patch.object(fl, "download", side_effect=lambda _r, _t, name: payloads[name]),
            ):
                code = fl.cmd_fetch(unittest.mock.Mock(dest=str(dest)))
                return code, sorted(p.name for p in dest.iterdir())

    def test_fetch_verifies_and_writes_every_library(self):
        payloads = {name: name.encode() for name in fl.asset_names()}
        assets = {name: hashlib.sha256(data).hexdigest() for name, data in payloads.items()}
        code, written = self.run_fetch(payloads, pinned_lock(assets=assets))
        self.assertEqual((code, written), (0, sorted(fl.asset_names())))

    def test_fetch_rejects_a_changed_asset(self):
        payloads = dict.fromkeys(fl.asset_names(), b"tampered")
        with self.assertRaisesRegex(fl.LoaderError, "pins"):
            self.run_fetch(payloads, pinned_lock())


class PinTests(unittest.TestCase):
    def test_pin_refuses_a_library_that_disagrees_with_the_release_sums(self):
        payloads = {name: name.encode() for name in fl.asset_names()}
        sums = "".join(f"{'0' * 64}  {name}\n" for name in payloads).encode()
        payloads[fl.SUMS_ASSET] = sums
        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "loader.lock.json"
            lock_path.write_text(json.dumps({"schema": 1, "repository": "o/r", "status": "pending"}))
            with (
                unittest.mock.patch.object(fl, "LOCK_FILE", lock_path),
                unittest.mock.patch.object(fl, "download", side_effect=lambda _r, _t, name: payloads[name]),
                self.assertRaisesRegex(fl.LoaderError, "Do not pin"),
            ):
                fl.cmd_pin(unittest.mock.Mock(tag="v0.2.0"))
            self.assertIn("pending", lock_path.read_text())

    def test_pin_writes_a_valid_lock(self):
        payloads = {name: name.encode() for name in fl.asset_names()}
        payloads[fl.SUMS_ASSET] = "".join(
            f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in payloads.items()
        ).encode()
        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "loader.lock.json"
            lock_path.write_text(json.dumps({"schema": 1, "repository": "o/r", "status": "pending"}))
            with (
                unittest.mock.patch.object(fl, "LOCK_FILE", lock_path),
                unittest.mock.patch.object(fl, "download", side_effect=lambda _r, _t, name: payloads[name]),
            ):
                fl.cmd_pin(unittest.mock.Mock(tag="v0.2.0"))
                lock = fl.load_lock(lock_path)
            self.assertEqual((lock["status"], lock["tag"]), ("pinned", "v0.2.0"))

    def test_bad_tag_is_rejected_before_any_download(self):
        with self.assertRaisesRegex(fl.LoaderError, "SemVer git tag"):
            fl.cmd_pin(unittest.mock.Mock(tag="main"))


if __name__ == "__main__":
    unittest.main()

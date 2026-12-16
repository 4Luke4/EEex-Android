"""Unit tests for tools/loader_pin.py (no network: git calls are replaced by fakes)."""

import contextlib
import io
import json
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import loader_pin as lp

COMMIT = "a" * 40
OTHER = "b" * 40


def pinned_lock(**overrides) -> dict:
    lock = {
        "schema": lp.SCHEMA,
        "repository": "owner/repo",
        "status": "pinned",
        "tag": "v0.2.0-alpha.1",
        "commit": COMMIT,
    }
    lock.update(overrides)
    return lock


class LockFileCase(unittest.TestCase):
    """Runs each test against a temporary lock file that replaces tools/loader.lock.json."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "loader.lock.json"
        patcher = unittest.mock.patch.object(lp, "LOCK_FILE", self.path)
        patcher.start()
        self.addCleanup(patcher.stop)

    def write(self, lock: dict) -> None:
        self.path.write_text(json.dumps(lock))


class LockTests(LockFileCase):
    def test_repository_lock_file_is_valid(self):
        # The committed file must always pass: CI relies on this.
        lp.load_lock(Path(lp.__file__).resolve().parent / "loader.lock.json")

    def test_pending_and_pinned_are_valid(self):
        self.write({"schema": lp.SCHEMA, "repository": "o/r", "status": "pending"})
        self.assertEqual(lp.load_lock()["status"], "pending")
        self.write(pinned_lock())
        self.assertEqual(lp.load_lock()["commit"], COMMIT)

    def test_every_problem_is_reported(self):
        self.write(pinned_lock(tag="latest", commit="main"))
        with self.assertRaises(lp.LoaderError) as ctx:
            lp.load_lock()
        message = str(ctx.exception)
        self.assertIn("'tag' must be a SemVer git tag", message)
        self.assertIn("40-hex commit SHA", message)

    def test_abbreviated_or_uppercase_commits_are_rejected(self):
        for bad in (COMMIT[:12], "A" * 40):
            self.write(pinned_lock(commit=bad))
            with self.assertRaisesRegex(lp.LoaderError, "40-hex"):
                lp.load_lock()

    def test_old_schema_and_bad_status_are_rejected(self):
        self.write({"schema": 1, "repository": "o/r", "status": "floating"})
        with self.assertRaises(lp.LoaderError) as ctx:
            lp.load_lock()
        self.assertIn("unsupported schema", str(ctx.exception))
        self.assertIn("'status' must be", str(ctx.exception))

    def test_pending_cannot_be_released(self):
        with self.assertRaisesRegex(lp.LoaderError, "not pinned"):
            lp.require_pinned({"status": "pending"})


class ResolveTagTests(unittest.TestCase):
    def run_resolve(self, stdout: str, returncode: int = 0):
        done = unittest.mock.Mock(stdout=stdout, stderr="boom", returncode=returncode)
        with unittest.mock.patch.object(lp.subprocess, "run", return_value=done):
            return lp.resolve_tag("o/r", "v1.0.0")

    def test_lightweight_tag(self):
        self.assertEqual(self.run_resolve(f"{COMMIT}\trefs/tags/v1.0.0\n"), COMMIT)

    def test_annotated_tag_is_peeled_to_its_commit(self):
        out = f"{OTHER}\trefs/tags/v1.0.0\n{COMMIT}\trefs/tags/v1.0.0^{{}}\n"
        self.assertEqual(self.run_resolve(out), COMMIT)

    def test_missing_tag_and_git_failure(self):
        with self.assertRaisesRegex(lp.LoaderError, "no tag"):
            self.run_resolve("")
        with self.assertRaisesRegex(lp.LoaderError, "failed: boom"):
            self.run_resolve("", returncode=128)


def ls_remote(*names: str) -> str:
    """Fake `git ls-remote --tags` output: one distinct commit per tag name."""
    return "".join(f"{i:040x}\trefs/tags/{name}\n" for i, name in enumerate(names, start=1))


class LatestTests(LockFileCase):
    def run_latest(self, pinned: str, stdout: str, returncode: int = 0, extra: list[str] | None = None):
        self.write(pinned_lock(tag=pinned))
        done = unittest.mock.Mock(stdout=stdout, stderr="boom", returncode=returncode)
        out = self.path.parent / "github_output"
        argv = ["latest", "--github-output", str(out)] + (extra or [])
        buf = io.StringIO()
        with unittest.mock.patch.object(lp.subprocess, "run", return_value=done), contextlib.redirect_stdout(buf):
            code = lp.main(argv)
        return code, buf.getvalue(), out.read_text() if out.exists() else ""

    def test_newer_prerelease_is_reported(self):
        code, _, out = self.run_latest(
            "v0.1.0-alpha.4", ls_remote("v0.1.0-alpha.4", "v0.1.0-alpha.10", "v0.1.0-alpha.9")
        )
        self.assertEqual(code, 0)
        # Numeric identifiers compare numerically: alpha.10 > alpha.9 > alpha.4.
        self.assertIn("latest_tag=v0.1.0-alpha.10\n", out)
        self.assertIn("newer=true\n", out)
        self.assertIn("pinned_tag=v0.1.0-alpha.4\n", out)
        self.assertIn("repository=owner/repo\n", out)

    def test_up_to_date(self):
        _, _, out = self.run_latest("v0.1.0-alpha.4", ls_remote("v0.1.0-alpha.3", "v0.1.0-alpha.4"))
        self.assertIn("newer=false\n", out)

    def test_stable_release_beats_the_pinned_prerelease(self):
        _, _, out = self.run_latest("v0.1.0-alpha.4", ls_remote("v0.1.0-alpha.4", "v0.1.0", "v0.1.0-rc.1"))
        self.assertIn("latest_tag=v0.1.0\n", out)
        self.assertIn("newer=true\n", out)

    def test_stable_pin_ignores_prereleases(self):
        _, _, out = self.run_latest("v0.1.0", ls_remote("v0.1.0", "v0.2.0-alpha.1"))
        self.assertIn("latest_tag=v0.1.0\n", out)
        self.assertIn("newer=false\n", out)

    def test_pin_ahead_of_every_tag_warns(self):
        _, stdout, out = self.run_latest("v0.1.0-alpha.4", ls_remote("v0.1.0-alpha.3"))
        self.assertIn("::warning", stdout)
        self.assertIn("no longer exists", stdout)
        self.assertIn("newer=false\n", out)

    def test_unusual_but_valid_prerelease_identifiers_are_ordered(self):
        # Hyphens inside identifiers and a leading-digit alphanumeric identifier are valid SemVer.
        _, _, out = self.run_latest("v1.0.0-x-y.0a", ls_remote("v1.0.0-x-y.0a", "v1.0.0-x-y.0b"))
        self.assertIn("latest_tag=v1.0.0-x-y.0b\n", out)
        self.assertIn("newer=true\n", out)

    def test_tag_regex_is_never_wider_than_release_semver(self):
        for tag in ("v0.0.0", "v1.0.0-x-y.0a", "v1.2.3-alpha.1", "v10.20.30-0.3.7", "v1.0.0-rc.1"):
            self.assertTrue(lp.TAG_RE.match(tag), tag)
            lp.release.SemVer.parse(tag[1:])

    def test_foreign_tags_are_ignored(self):
        _, _, out = self.run_latest("v0.1.0-alpha.4", ls_remote("v2-experimental", "v9", "v0.1.0-alpha.4"))
        self.assertIn("latest_tag=v0.1.0-alpha.4\n", out)

    def test_annotated_tag_reports_the_peeled_commit(self):
        stdout = f"{OTHER}\trefs/tags/v0.2.0\n{COMMIT}\trefs/tags/v0.2.0^{{}}\n"
        _, _, out = self.run_latest("v0.1.0", stdout)
        self.assertIn(f"latest_commit={COMMIT}\n", out)

    def test_no_tags_is_an_error_with_an_annotation(self):
        code, stdout, _ = self.run_latest("v0.1.0-alpha.4", "")
        self.assertEqual(code, 1)
        self.assertIn("::error title=loader_pin.py latest::", stdout)

    def test_git_failure_is_an_error(self):
        code, stdout, _ = self.run_latest("v0.1.0-alpha.4", "", returncode=128)
        self.assertEqual(code, 1)
        self.assertIn("failed: boom", stdout)

    def test_pending_lock_is_an_error(self):
        self.write({"schema": lp.SCHEMA, "repository": "o/r", "status": "pending"})
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(lp.main(["latest"]), 1)


HEADER = "// SPDX\n//\n// loader.h - the C ABI\n#define IL_ABI_VERSION 2\n"
VENDORED = (
    "// SPDX\n//\n// VENDORED COPY of the loader header.\n// more banner\n//\n"
    "// loader.h - the C ABI\n#define IL_ABI_VERSION 2\n"
)


class HeaderTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        path = Path(tmp.name) / "loader.h"
        path.write_text(VENDORED)
        patcher = unittest.mock.patch.object(lp, "VENDORED_HEADER", path)
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_banner_is_ignored(self):
        lp.check_header(HEADER, "o/r", COMMIT)

    def test_abi_change_is_refused(self):
        with self.assertRaisesRegex(lp.LoaderError, "feat!"):
            lp.check_header(HEADER.replace("ABI_VERSION 2", "ABI_VERSION 3"), "o/r", COMMIT)

    def test_any_other_difference_is_refused_too(self):
        with self.assertRaises(lp.LoaderError):
            lp.check_header(HEADER + "int extra;\n", "o/r", COMMIT)

    def test_repository_vendored_header_has_a_banner_that_normalizes_away(self):
        real = Path(lp.__file__).resolve().parent.parent / lp.HEADER_PATH
        self.assertNotIn("VENDORED", lp.normalize_header(real.read_text()))


class CommandTests(LockFileCase):
    def test_pin_writes_a_valid_lock(self):
        self.write({"schema": lp.SCHEMA, "repository": "o/r", "status": "pending"})
        with (
            unittest.mock.patch.object(lp, "resolve_tag", return_value=COMMIT),
            unittest.mock.patch.object(lp, "fetch_header"),
            unittest.mock.patch.object(lp, "check_header"),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            lp.cmd_pin(unittest.mock.Mock(tag="v0.2.0"))
        lock = lp.load_lock()
        self.assertEqual((lock["status"], lock["tag"], lock["commit"]), ("pinned", "v0.2.0", COMMIT))

    def test_bad_tag_is_rejected_before_any_network_access(self):
        with self.assertRaisesRegex(lp.LoaderError, "SemVer git tag"):
            lp.cmd_pin(unittest.mock.Mock(tag="main"))

    def test_verify_prints_outputs_when_the_tag_is_unchanged(self):
        self.write(pinned_lock())
        out = io.StringIO()
        with (
            unittest.mock.patch.object(lp, "resolve_tag", return_value=COMMIT),
            unittest.mock.patch.object(lp, "fetch_header"),
            unittest.mock.patch.object(lp, "check_header"),
            contextlib.redirect_stdout(out),
        ):
            lp.cmd_verify(unittest.mock.Mock(github_output=None))
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "out"
            with (
                unittest.mock.patch.object(lp, "resolve_tag", return_value=COMMIT),
                unittest.mock.patch.object(lp, "fetch_header"),
                unittest.mock.patch.object(lp, "check_header"),
                contextlib.redirect_stdout(io.StringIO()),
            ):
                lp.cmd_verify(unittest.mock.Mock(github_output=str(target)))
            self.assertEqual(target.read_text().split(), out.getvalue().split())
        self.assertEqual(out.getvalue().split(), ["repository=owner/repo", "tag=v0.2.0-alpha.1", f"commit={COMMIT}"])

    def test_verify_refuses_a_moved_tag(self):
        self.write(pinned_lock())
        with (
            unittest.mock.patch.object(lp, "resolve_tag", return_value=OTHER),
            self.assertRaisesRegex(lp.LoaderError, "moved"),
        ):
            lp.cmd_verify(unittest.mock.Mock(github_output=None))

    def test_verify_refuses_a_pending_lock(self):
        self.write({"schema": lp.SCHEMA, "repository": "o/r", "status": "pending"})
        with self.assertRaisesRegex(lp.LoaderError, "not pinned"):
            lp.cmd_verify(unittest.mock.Mock(github_output=None))


if __name__ == "__main__":
    unittest.main()

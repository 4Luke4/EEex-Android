# Security Policy

EEex-Android adds a native library to a game you own and, through its patcher, **re-signs that game's APK
with a key on your device**. Integrity bugs in the patcher or memory-safety bugs in the library therefore
matter more than the project's size suggests. Thank you for reporting them responsibly.

## Supported versions

The project is pre-1.0 (`0.y.z`, see [CHANGELOG.md](CHANGELOG.md)). Only the **latest release** (including
pre-releases) and the current `main` branch receive security fixes. Older releases are not patched; upgrade.

| Version | Supported |
| --- | --- |
| Latest release / `main` | Yes |
| Anything older | No |

## Reporting a vulnerability

**Do not open a public issue or pull request for a security problem.**

Use GitHub's private vulnerability reporting: open the repository's **Security** tab, choose
**Report a vulnerability**, and fill in the form
(<https://github.com/4Luke4/EEex-Android/security/advisories/new>). Only you and the maintainer
can see the report. If that form is not available, open a public issue that says only "I need a private
channel to report a security problem" (no details) and the maintainer will respond there.

Please include, as far as you can:

- the affected version (`VERSION`, or the commit) and CPU architecture (ABI);
- what an attacker needs (local app? crafted game file? crafted mod?) and what they gain;
- steps or a minimal input that reproduces it, and `adb logcat` output if it crashes;
- whether you plan to disclose it publicly, and when.

### What to expect

This is maintained by one person in their spare time, so these are targets, not guarantees:

| Step | Target |
| --- | --- |
| Acknowledge your report | within 7 days |
| Initial assessment (accepted / declined, with reasons) | within 14 days |
| Fix or mitigation for an accepted, serious issue | within 90 days |

Fixes ship as a normal release; the advisory credits you unless you ask not to be named. We follow
coordinated disclosure: please keep the details private until a fixed release exists or 90 days have
passed, whichever comes first.

## Scope

In scope:

- `tools/patch_apk.py`: APK/ELF parsing of untrusted input, path traversal or zip-slip when reading or
  writing archives, accepting a tampered APK as a "supported build", handling of the signing key and its
  password file (`~/.eeex/`), or any step that sends data off the device;
- memory-safety or logic errors in the native module (`src/`, `include/`): path handling of the
  `dialog.tlk` override, the Lua bindings as they are added, and the loader C ABI client code;
- a way for untrusted input (a crafted `dialog.tlk`, Lua script or mod file) to run unintended code or
  corrupt memory;
- weaknesses in the release pipeline: a workflow that could leak secrets, publish unreviewed code, or
  attach game files (APK/AAB/OBB) to a release; a release asset whose `SHA256SUMS` does not match; unpinned or compromised build inputs.

Out of scope:

- bugs in Beamdog's games or in Android itself;
- using this project to cheat, to bypass licence checks, or to pirate games (it is not designed for that
  and will not be extended for it);
- crashes of a modified game caused by third-party mods or WeiDU packages;
- vulnerabilities in [InfinityLoader-Android](https://github.com/4Luke4/InfinityLoader-Android) itself: report those there;
- findings that require a rooted or already-compromised device, or physical access;
- missing hardening that has no demonstrable impact.

## Verifying a download

Every release ships a `SHA256SUMS` file. Check it (`sha256sum -c SHA256SUMS`) before patching a game; the
patcher additionally refuses APKs whose SHA-256 is not listed in `tools/games.json` (unless you pass
`--allow-unverified`).

## Safe harbour

Good-faith research that follows this policy (no data destruction, no testing against other people's
devices or accounts, no public disclosure before a fix) will not be met with legal action by the maintainer.

## For contributors

Never commit secrets, signing keys or game files (the patched APK is signed with *your* key: do not share it, or the key) (the `detect-private-key` hook and `check_no_binaries.sh`
enforce part of this). Workflows run with least-privilege tokens; keep it that way
([.github/CLAUDE.md](.github/CLAUDE.md)). Dependabot keeps GitHub Actions and the Nix flake current, and
CodeQL scans pull requests that change code (documentation-only changes are skipped) and runs weekly.

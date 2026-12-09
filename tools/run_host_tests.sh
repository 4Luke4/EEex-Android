#!/usr/bin/env bash
# run_host_tests.sh - build and run the engine-independent unit tests on the build machine.
#
# WHY: the dialog.tlk override's decision logic (path candidates, language validation, the
# "does the engine already have this feature" gate) has no engine dependency, so it is verified
# here without a phone or emulator. What it cannot prove (the hook inside the real game) is listed
# in ROADMAP.md and docs/adr/0002-dialog-tlk-override.md.
#
# Usage (inside the dev shell):  nix develop -c tools/run_host_tests.sh
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
out="$root/build/host"

echo "::group::Configure (host)"
if ! cmake -S "$root" -B "$out" -G Ninja -DEEEX_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Debug -Wno-dev; then
  echo "::error title=CMake configure failed (host tests)::see the CMake error above"
  exit 1
fi
echo "::endgroup::"

echo "::group::Build"
if ! cmake --build "$out"; then
  echo "::error title=Host test build failed::compiler errors are in the log group above"
  exit 1
fi
echo "::endgroup::"

echo "::group::Run"
if ! ctest --test-dir "$out" --output-on-failure; then
  echo "::error title=Host unit tests failed::the failing CHECK (file:line) is printed above"
  exit 1
fi
echo "::endgroup::"

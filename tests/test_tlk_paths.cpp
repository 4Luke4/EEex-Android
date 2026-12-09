// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the pure dialog.tlk override logic (src/tlk_paths.*).
#include <cstring>
#include <string>

#include "check.h"
#include "tlk_paths.h"

using namespace eeex::tlk;

namespace {

void test_prefix() {
    CHECK(has_install_prefix("install:/dialog.tlk"));
    CHECK(has_install_prefix("INSTALL:/dialog.tlk"));  // engine compares case-insensitively
    CHECK(has_install_prefix("Install:/x"));
    CHECK(has_install_prefix("install:/"));
    CHECK(!has_install_prefix("home:/dialog.tlk"));
    CHECK(!has_install_prefix("install:"));  // too short, must stop at the NUL
    CHECK(!has_install_prefix("install/dialog.tlk"));
    CHECK(!has_install_prefix(""));
    CHECK(!has_install_prefix(nullptr));
}

void test_language() {
    CHECK(is_valid_language("en_US"));
    CHECK(is_valid_language("pt_BR"));
    CHECK(!is_valid_language(nullptr));
    CHECK(!is_valid_language(""));
    CHECK(!is_valid_language("../x"));
    CHECK(!is_valid_language("a..b"));
    CHECK(!is_valid_language("a/b"));
    CHECK(!is_valid_language("a\\b"));
    CHECK(is_valid_language("a.b"));  // a single dot is fine
}

void test_candidates() {
    Path out[kMaxCandidates];
    // Both candidates, language first (same order as PST 3.2.2.0, ADR-0002 fact 8).
    CHECK(build_override_candidates("install:/dialog.tlk", "en_US", out) == 2);
    CHECK(std::strcmp(out[0].text, "home:/override/en_US/dialog.tlk") == 0);
    CHECK(std::strcmp(out[1].text, "home:/override/dialog.tlk") == 0);

    CHECK(build_override_candidates("install:/dialogf.tlk", "it_IT", out) == 2);
    CHECK(std::strcmp(out[0].text, "home:/override/it_IT/dialogf.tlk") == 0);
    CHECK(std::strcmp(out[1].text, "home:/override/dialogf.tlk") == 0);

    // Prefix match is case-insensitive; the rest keeps its case.
    CHECK(build_override_candidates("INSTALL:/Dialog.TLK", "en_US", out) == 2);
    CHECK(std::strcmp(out[1].text, "home:/override/Dialog.TLK") == 0);

    // No / invalid language: only the language-less candidate.
    CHECK(build_override_candidates("install:/dialog.tlk", nullptr, out) == 1);
    CHECK(std::strcmp(out[0].text, "home:/override/dialog.tlk") == 0);
    CHECK(build_override_candidates("install:/dialog.tlk", "", out) == 1);
    CHECK(build_override_candidates("install:/dialog.tlk", "../..", out) == 1);

    // Requests that are not install:/<file> produce nothing.
    CHECK(build_override_candidates("home:/override/dialog.tlk", "en_US", out) == 0);
    CHECK(build_override_candidates("install:/", "en_US", out) == 0);
    CHECK(build_override_candidates("", "en_US", out) == 0);
    CHECK(build_override_candidates(nullptr, "en_US", out) == 0);
}

void test_length_limits() {
    Path out[kMaxCandidates];
    // A path that fits only without the language directory yields exactly the language-less one.
    const std::string fits_one =
        "install:/" + std::string(kMaxPath - sizeof("home:/override/"), 'a');
    CHECK(build_override_candidates(fits_one.c_str(), "en_US", out) == 1);
    CHECK(std::strlen(out[0].text) == kMaxPath - 1);
    CHECK(std::strncmp(out[0].text, "home:/override/aaa", 18) == 0);

    // One character more and nothing fits: rejected, never truncated.
    const std::string too_long = fits_one + "a";
    CHECK(build_override_candidates(too_long.c_str(), "en_US", out) == 0);
    CHECK(build_override_candidates(too_long.c_str(), nullptr, out) == 0);
}

void test_gate() {
    // Numbers are il::Status values of InfinityLoader-Android (status.h): Ok=0, NotFound=3.
    CHECK(decide_gate(3) == GateDecision::Install);        // 2.7.3.2: no luaSavedLocale
    CHECK(decide_gate(0) == GateDecision::AlreadyNative);  // PST 3.2.x exports it
    CHECK(decide_gate(2) == GateDecision::Undecidable);    // InvalidArgument
    CHECK(decide_gate(6) == GateDecision::Undecidable);    // SystemError
    CHECK(decide_gate(1) == GateDecision::Undecidable);    // NotImplemented
}

}  // namespace

int main() {
    test_prefix();
    test_language();
    test_candidates();
    test_length_limits();
    test_gate();
    return TEST_MAIN_RETURN();
}

// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// desktop_input.h - external mouse/keyboard support: switch the engine from its touch UI to its
// desktop UI, hide the Android pointer and make the right mouse button usable (EEex-Android
// ADR-0003, ADR-0004).
#pragma once

#include <cstdint>

#include "infinityloader/loader.h"

namespace eeex::input {

/// Result of installing the hooks. Values are stable: they are logged.
enum class InstallResult : std::int32_t {
    Installed = 0,    ///< the mode switch is hooked (the other hooks are best effort and logged)
    Unsupported = 2,  ///< this CPU architecture has no verified support yet; nothing was changed
    Failed = 3,       ///< a lookup or the hook installation failed; nothing was changed
    IncompatibleLoader = 4,  ///< the loader's ABI/table does not offer what we need
};

/// Install the hooks. The mode (touch/desktop/auto, see input_mode.h) is NOT decided here: the data
/// folder and JNI are not ready while the loader initialises, so the decision is made the first
/// time the engine asks CChitin::IsTouchUI() and then never changes during that launch. In `touch`
/// mode every hook behaves exactly like the original function. Never throws, never leaves a
/// half-installed state, logs every outcome. Call once from the module init function.
InstallResult install_desktop_input(const il_host_info* host) noexcept;

}  // namespace eeex::input

// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// touch_ui_override.h - the touch-UI experiment: hook CChitin::IsTouchUI() so that it can report
// "no touch UI" (see touch_ui_mode.h for why and how it is switched on).
#pragma once

#include <cstdint>

#include "infinityloader/loader.h"

namespace eeex::touchui {

/// Result of trying to install the experiment. Values are stable: they are logged.
enum class InstallResult : std::int32_t {
    Installed = 0,     ///< the hook is active (the person asked for it)
    NotRequested = 1,  ///< the property is unset/auto/invalid: nothing was changed
    Unsupported = 2,   ///< this CPU architecture has no verified support yet; nothing was changed
    Failed = 3,        ///< a lookup or the hook installation failed; nothing was changed
    IncompatibleLoader = 4,  ///< the loader's ABI/table does not offer what we need
};

/// Read the property, and if the person asked for it, hook CChitin::IsTouchUI(). Never throws,
/// never leaves a half-installed state, logs the reason for every outcome. Call once from the
/// module init function (loader init phase).
InstallResult install_touch_ui_override(const il_host_info* host) noexcept;

}  // namespace eeex::touchui

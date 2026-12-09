// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// tlk_override.h - installs the dialog.tlk override tweak into the running game.
#pragma once

#include <cstdint>

#include "infinityloader/loader.h"

namespace eeex::tlk {

/// Result of trying to install the tweak. Values are stable: they are logged.
enum class InstallResult : std::int32_t {
    Installed = 0,    ///< the hook is active
    NotNeeded = 1,    ///< the engine already implements the override; nothing was changed
    Unsupported = 2,  ///< this CPU architecture has no verified support yet; nothing was changed
    Failed = 3,       ///< a lookup or the hook installation failed; nothing was changed
    IncompatibleLoader = 4,  ///< the loader's ABI/table does not offer what we need
};

/// Probe the engine, decide (see tlk_paths.h: decide_gate) and, if appropriate, hook
/// CTlkTable::AddTlkFile. Never throws, never leaves a half-installed state, logs the reason for
/// every outcome. Call once from the module init function (loader init phase).
InstallResult install_tlk_override(const il_host_info* host) noexcept;

}  // namespace eeex::tlk

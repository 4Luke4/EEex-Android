// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_probe.h - opt-in diagnostic that observes the engine's Lua state being created.
#pragma once

#include <cstdint>

#include "infinityloader/loader.h"

namespace eeex::luaprobe {

/// Result of trying to install the probe. Values are stable: they are logged.
enum class InstallResult : std::int32_t {
    Disabled = 0,     ///< the debug property is not set to 1; nothing was changed (the default)
    Installed = 1,    ///< subscribed to the shared bootstrapLua() hook (lua_hooks.h) and hooked the
                      ///< later points
    Unsupported = 2,  ///< this CPU architecture has no verified support yet; nothing changed
    Failed = 3,       ///< a lookup or the hook installation failed; nothing was changed
    IncompatibleLoader = 4,  ///< the loader's ABI/table does not offer what we need
};

/// If the system property `debug.eeex.lua_probe` is "1" (read once, here), hook the engine's
/// `bootstrapLua()` (through the shared hook of lua_hooks.h, which the caller must still install
/// afterwards) so that the creation of the Lua state is logged and the state is inspected
/// (InfinityLoader-Android ADR-0008, "Pending"). With the property unset this does nothing at all.
/// Never throws, never leaves a half-installed state, logs the reason for every outcome. Call once
/// from the module init function (loader init phase).
InstallResult install_lua_probe(const il_host_info* host) noexcept;

}  // namespace eeex::luaprobe

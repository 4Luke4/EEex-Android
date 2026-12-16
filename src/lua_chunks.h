// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_chunks.h - the Lua sources that are compiled into libEEex.so (the files of lua/), and the
// routine that runs them in the engine's Lua state.
//
// WHY EMBED THEM?
//   The patched game must need nothing but libEEex.so and libInfinityLoader.so: no extra files to
//   install, and nothing a user could forget or mix up between versions. CMake turns every
//   lua/*.lua file into a byte array (cmake/embed_lua.cmake) and lists them in kEmbeddedChunks.
//
// SAFETY
//   Each chunk is compiled as text only (no precompiled binary chunks) and run in a protected
//   call, so a mistake in one of our own files becomes a logged status, never a crash.
#pragma once

#include <cstddef>

#include "lua_api.h"

namespace eeex::lua {

/// One embedded Lua source file.
struct EmbeddedChunk {
    const char* name;           ///< the file name, e.g. "EEex_Utility.lua" (used in error messages)
    const unsigned char* data;  ///< the file's bytes (not NUL terminated)
    std::size_t size;
};

/// All embedded chunks in file-name order; generated at configure time by CMake.
extern const EmbeddedChunk kEmbeddedChunks[];
extern const std::size_t kEmbeddedChunkCount;

/// Outcome of run_chunks().
struct RunResult {
    bool ok = false;           ///< every chunk compiled and ran
    std::size_t executed = 0;  ///< how many chunks ran to completion before the first failure
    const char* failed =
        nullptr;                 ///< name of the chunk that failed (a kEmbeddedChunks name), if any
    int status = 0;              ///< the Lua status code of the failure (0 = LUA_OK)
    char message[200] = {};      ///< Lua's error message for the failure (truncated)
    bool stack_restored = true;  ///< the stack height after the run equals the height before
};

/// Compiles and runs `chunks[0..count)` in `L`, in order, stopping at the first failure (later
/// chunks may rely on earlier ones). `api` must be complete(). Leaves the Lua stack as it found it.
RunResult run_chunks(const Api& api, lua_State* L, const EmbeddedChunk* chunks,
                     std::size_t count) noexcept;

/// run_chunks() over kEmbeddedChunks.
RunResult run_embedded_chunks(const Api& api, lua_State* L) noexcept;

}  // namespace eeex::lua

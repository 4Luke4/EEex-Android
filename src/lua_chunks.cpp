// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_chunks.cpp - runs the embedded Lua sources. See lua_chunks.h.
//
// HOW A CHUNK RUNS (Lua 5.2 reference manual, sections 4.6 and 4.8)
//   luaL_loadbufferx compiles the text and leaves a function on the stack (or an error message);
//   lua_pcallk then calls that function in protected mode. The chunk's top-level statements are the
//   function body, so `function EEex_Foo() ... end` at the top level defines a global.
#include "lua_chunks.h"

#include <cstdio>
#include <cstring>

namespace eeex::lua {

RunResult run_chunks(const Api& api, lua_State* L, const EmbeddedChunk* chunks,
                     std::size_t count) noexcept {
    RunResult result;
    if (!api.complete() || L == nullptr || (count != 0 && chunks == nullptr)) {
        result.status = -1;  // not a Lua status: the caller handed us nothing usable
        std::strncpy(result.message, "incomplete Lua API table, null state or null chunk list",
                     sizeof result.message - 1);
        return result;
    }
    const int top_before = api.gettop(L);
    result.ok = true;
    for (std::size_t i = 0; i < count; ++i) {
        const EmbeddedChunk& chunk = chunks[i];
        // "=name" makes Lua use the name verbatim in messages (a leading '@' or '=' is a convention
        // of the reference manual, section 4.6: '=' means "not a file path, show as is").
        char chunk_name[96];  // fixed buffer: no allocation (this code is noexcept, built without
                              // exceptions)
        std::snprintf(chunk_name, sizeof chunk_name, "=%s", chunk.name);
        int status = api.loadbufferx(L, reinterpret_cast<const char*>(chunk.data), chunk.size,
                                     chunk_name, "t");
        if (status == 0) {
            // 0 arguments, 0 results, no message handler, no continuation: a plain pcall.
            status = api.pcallk(L, 0, 0, 0, 0, nullptr);
        }
        if (status != 0) {
            result.ok = false;
            result.failed = chunk.name;
            result.status = status;
            // On error (from either step) Lua leaves the message on top of the stack.
            const char* text = api.tolstring(L, -1, nullptr);
            if (text != nullptr) std::strncpy(result.message, text, sizeof result.message - 1);
            break;
        }
        ++result.executed;
    }
    api.settop(L, top_before);  // drops an error message; a successful run left nothing
    result.stack_restored = api.gettop(L) == top_before;
    return result;
}

RunResult run_embedded_chunks(const Api& api, lua_State* L) noexcept {
    return run_chunks(api, L, kEmbeddedChunks, kEmbeddedChunkCount);
}

}  // namespace eeex::lua

// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_gamestate.cpp - see lua_gamestate.h. Behaviour, evidence and the named differences from
// upstream are in docs/adr/0020-game-state.md.
//
// LUA ERRORS AND C++ OBJECTS
//   `luaL_error` (g_api->error) leaves the C function with a `longjmp`, which skips destructors.
//   So every function below validates ALL its arguments before it touches an engine object that
//   must be cleaned up (the temporary CString), and no engine call sits between "construct" and
//   "destruct" except the one call that needs the object.
#include "lua_gamestate.h"

#include <cstddef>
#include <cstring>

#include "lua_arith.h"
#include "lua_userdata.h"

namespace eeex::gamestate {

namespace {

constexpr int kTypeBoolean = 1;
constexpr int kTypeNumber = 3;
constexpr int kTypeString = 4;
constexpr int kTypeTable = 5;

const lua::Api* g_api = nullptr;
const Engine* g_engine = nullptr;

// ---- Argument reading ---------------------------------------------------------------------------

/// The text of argument `index` for function `function`: a string, or a number (Lua converts it,
/// like `lua_tolstring`); anything else raises. Returns nullptr after raising.
const char* text_argument(lua_State* L, int index, const char* function) {
    const int tag = g_api->type(L, index);
    if (tag != kTypeString && tag != kTypeNumber) {
        g_api->error(L, "bad argument #%d to '%s' (string expected, got %s)", index, function,
                     g_api->typename_of(L, tag));
        return nullptr;
    }
    return g_api->tolstring(L, index, nullptr);
}

/// Reads argument `index` as an integer in [`min`, `max`] with the rules and messages of upstream's
/// `tolua_function_tointeger<T>` (read in InfinityLoader's `lua_bindings_core_api.h`): a missing
/// argument raises; a boolean is 0/1; a number is converted like `lua_tointeger`, a NEGATIVE one
/// is first wrapped to the type's width when the type is UNSIGNED (a script may pass -1 for 255),
/// and the result must fit; anything else raises. The argument number in a message is the Lua
/// stack index (so the first argument after `self` is #2). Returns false after raising.
bool integer_argument(lua_State* L, int index, const char* function, std::int64_t min,
                      std::int64_t max, bool is_unsigned, std::int64_t& out) {
    if (g_api->gettop(L) < index) {
        g_api->error(L,
                     "integer argument #%d missing in function '%s'; 'number' or 'boolean' "
                     "expected.",
                     index, function);
        return false;
    }
    const int tag = g_api->type(L, index);
    if (tag == kTypeBoolean) {
        out = g_api->toboolean(L, index) != 0 ? 1 : 0;
        return true;
    }
    if (tag != kTypeNumber) {
        g_api->error(L,
                     "invalid type '%s' for integer argument #%d in function '%s'; 'number' or "
                     "'boolean' expected.",
                     g_api->typename_of(L, tag), index, function);
        return false;
    }
    std::int64_t value = arith::to_int64(g_api->tonumberx(L, index, nullptr));
    if (is_unsigned && value < 0) {
        value = static_cast<std::int64_t>(static_cast<std::uint64_t>(value) &
                                          static_cast<std::uint64_t>(max));
    }
    if (value < min || value > max) {
        char text[24];
        char low[24];
        char high[24];
        arith::to_decimal(value, text);
        arith::to_decimal(min, low);
        arith::to_decimal(max, high);
        g_api->error(L,
                     "invalid integer '%s' for integer argument #%d in function '%s'; "
                     "'[%s-%s]' expected.",
                     text, index, function, low, high);
        return false;
    }
    out = value;
    return true;
}

/// The object address of the userdata at argument 1, or a Lua error in upstream's words.
void* self_argument(lua_State* L, const char* function) {
    void* self = userdata::box_address(L, 1);
    if (self == nullptr) {
        g_api->error(L, "invalid 'self' in calling function '%s'", function);
    }
    return self;
}

// ---- Fixed 32-byte character arrays (LCharString<32>)
// --------------------------------------------
//
// Upstream's `get` reads bytes until a NUL or until 32 bytes were read, and pushes that text; `set`
// copies min(strlen(text), 32) bytes and zero-fills the rest of the array. There is NO terminator
// when the text has 32 or more characters: the array is then full and `get` still stops at 32.

/// Lua: `charString:get()`.
int char_string_get(lua_State* L) {
    auto* self = static_cast<const unsigned char*>(self_argument(L, "get"));
    if (self == nullptr) return 0;
    char text[kCharStringLength + 1];
    std::size_t length = 0;
    while (length < kCharStringLength && self[length] != 0) {
        text[length] = static_cast<char>(self[length]);
        ++length;
    }
    text[length] = '\0';
    g_api->pushstring(L, text);
    return 1;
}

/// Copies `text` into the 32-byte array at `array` the way `LCharString<32>::set` does.
void store_char_string(unsigned char* array, const char* text) {
    std::size_t length = std::strlen(text);
    if (length > kCharStringLength) length = kCharStringLength;
    std::memcpy(array, text, length);
    std::memset(array + length, 0, kCharStringLength - length);
}

/// Lua: `charString:set(text)`.
int char_string_set(lua_State* L) {
    auto* self = static_cast<unsigned char*>(self_argument(L, "set"));
    if (self == nullptr) return 0;
    const char* text = text_argument(L, 2, "set");
    if (text == nullptr) return 0;
    store_char_string(self, text);
    return 0;
}

// ---- CVariableHash lookups ---------------------------------------------------------------------

/// Finds the record named `name` in `hash` (the engine normalises the name itself: it removes
/// spaces and upper-cases, ADR-0020 fact A2). The temporary CString is constructed, handed to the
/// engine and destroyed here: on this ABI the caller owns it (fact A7).
void* find_variable(void* hash, const char* name) {
    alignas(8) unsigned char cstring[8];
    g_engine->cstring_construct(cstring, name);
    void* found = g_engine->find_key(hash, cstring);
    g_engine->cstring_destruct(cstring);
    return found;
}

/// Pushes the record as a `CVariable` userdata, or nil.
void push_variable(lua_State* L, void* record) {
    if (record == nullptr) {
        g_api->pushnil(L);
        return;
    }
    userdata::push_typed(L, "CVariable", record);
}

/// Validates `(hash, name)` of the two variable natives. Returns false after raising.
bool variable_arguments(lua_State* L, const char* function, void*& hash, const char*& name) {
    hash = self_argument(L, function);
    if (hash == nullptr) return false;
    name = text_argument(L, 2, function);
    return name != nullptr;
}

/// Lua: `EEex_Variable_Find(variableHash, variableName)`.
int variable_find(lua_State* L) {
    void* hash = nullptr;
    const char* name = nullptr;
    if (!variable_arguments(L, "FindKey", hash, name)) return 0;
    push_variable(L, find_variable(hash, name));
    return 1;
}

/// Lua: `EEex_Variable_GetOrCreate(variableHash, variableName)`.
///
/// A missing record is added from a ZEROED `CVariable`: that is exactly what the engine's own
/// constructor of the hash table writes into an unused slot (empty name, no value, empty string,
/// ADR-0020 fact A1), so the new record starts in the engine's own "blank" state. (Upstream gives
/// the engine an UNINITIALISED stack record whose name it then sets; the stale bytes in the other
/// fields end up in the table. Zeroing them is a named, deliberate difference.) The engine's
/// `AddKey` normalises the name; the record is then looked up again because adding may move the
/// table. An empty name adds nothing, so the result is nil, as upstream's.
int variable_get_or_create(lua_State* L) {
    void* hash = nullptr;
    const char* name = nullptr;
    if (!variable_arguments(L, "FindKey", hash, name)) return 0;
    void* record = find_variable(hash, name);
    if (record == nullptr) {
        alignas(8) unsigned char blank[kVariableSize] = {};
        store_char_string(blank, name);  // m_name is the first member
        (void)g_engine->add_key(hash, blank);
        record = find_variable(hash, name);
    }
    push_variable(L, record);
    return 1;
}

// ---- The engine calls that take Lua numbers
// ----------------------------------------------------------

/// Lua: `gameSave:SetInputMode(mode)`. The mode is an unsigned 32-bit number (VALUE_NORMAL is
/// 4294967295); a negative one wraps to 32 bits and a larger one is refused (upstream's rule).
int game_save_set_input_mode(lua_State* L) {
    void* self = self_argument(L, "SetInputMode");
    if (self == nullptr) return 0;
    std::int64_t mode = 0;
    if (!integer_argument(L, 2, "SetInputMode", 0, 4294967295LL, true, mode)) return 0;
    g_engine->set_input_mode(self, static_cast<std::uint32_t>(mode));
    return 0;
}

/// Lua: `world:TogglePauseGame(visualPause, sendMessage, idPlayerPause, logPause,
/// requireHostUnpause)`. Returns nothing (upstream returns the engine's `int`, but the engine's
/// return type is not established by its symbol, ADR-0020 fact A8; the one EEex caller ignores it).
int screen_world_toggle_pause(lua_State* L) {
    void* self = self_argument(L, "TogglePauseGame");
    if (self == nullptr) return 0;
    std::int64_t visual = 0;
    std::int64_t send_message = 0;
    std::int64_t player_id = 0;
    std::int64_t log_pause = 0;
    std::int64_t require_host = 0;
    if (!integer_argument(L, 2, "TogglePauseGame", 0, 255, true, visual) ||
        !integer_argument(L, 3, "TogglePauseGame", 0, 255, true, send_message) ||
        !integer_argument(L, 4, "TogglePauseGame", -2147483648LL, 2147483647LL, false, player_id) ||
        !integer_argument(L, 5, "TogglePauseGame", 0, 255, true, log_pause) ||
        !integer_argument(L, 6, "TogglePauseGame", 0, 255, true, require_host)) {
        return 0;
    }
    g_engine->toggle_pause(
        self, static_cast<std::uint8_t>(visual), static_cast<std::uint8_t>(send_message),
        static_cast<std::int32_t>(player_id), static_cast<std::uint8_t>(log_pause),
        static_cast<std::uint8_t>(require_host));
    return 0;
}

/// Lua: `EngineGlobals.popupActive()`: a real boolean.
int popup_active(lua_State* L) {
    g_api->pushboolean(L, g_engine->popup_active() != 0 ? 1 : 0);
    return 1;
}

// ---- Registration -------------------------------------------------------------------------------

/// Stores the C function `function` as `<global table named table>.<name>`; the table must exist.
/// Raises a Lua error (caught by the protected call) when it does not: that means the type was not
/// registered, i.e. the build's layouts are unknown.
void add_method(lua_State* L, const char* table, const char* name, lua::CFunction function) {
    g_api->getglobal(L, table);
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->error(L, "type '%s' is not registered (unknown game build?)", table);
        return;
    }
    g_api->pushcclosure(L, function, 0);
    g_api->setfield(L, -2, name);
    g_api->settop(L, -2);  // pop the table
}

/// Runs INSIDE lua_pcallk (see register_gamestate).
int register_body(lua_State* L) {
    add_method(L, "LCharString<32>", "get", &char_string_get);
    add_method(L, "LCharString<32>", "set", &char_string_set);
    add_method(L, "CGameSave", "SetInputMode", &game_save_set_input_mode);
    add_method(L, "EEex_CScreenWorld", "TogglePauseGame", &screen_world_toggle_pause);
    // The two variable lookups live in a private table; lua/EEex_Variable.lua defines the public
    // `EEex_Variable_Find` / `EEex_Variable_GetOrCreate` over them (so the registry check, which
    // looks for `function NAME(...)` in lua/, covers them like every other Lua-level name).
    g_api->createtable(L, 0, 2);
    g_api->pushcclosure(L, &variable_find, 0);
    g_api->setfield(L, -2, "Find");
    g_api->pushcclosure(L, &variable_get_or_create, 0);
    g_api->setfield(L, -2, "GetOrCreate");
    g_api->setglobal(L, "EEex_Private_Variable");
    // `EngineGlobals` exists when the engine's chitin pointer was resolved; otherwise make a plain
    // table so that `popupActive` is still reachable under upstream's name.
    g_api->getglobal(L, "EngineGlobals");
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, -2);
        g_api->createtable(L, 0, 1);
        g_api->pushvalue(L, -1);
        g_api->setglobal(L, "EngineGlobals");
    }
    g_api->pushcclosure(L, &popup_active, 0);
    g_api->setfield(L, -2, "popupActive");
    g_api->settop(L, -2);
    return 0;
}

constexpr std::size_t kRegisteredCount =
    7;  // 2 variable lookups + get/set + 2 methods + popupActive

}  // namespace

lua::RegisterResult register_gamestate(const lua::Api& api, lua_State* L,
                                       const Engine& engine) noexcept {
    lua::RegisterResult result;
    if (!api.complete() || L == nullptr || !engine.complete()) {
        result.status = -1;
        std::strncpy(result.message, "incomplete Lua API or engine function table, or null state",
                     sizeof result.message - 1);
        return result;
    }
    g_api = &api;
    g_engine = &engine;
    const int top_before = api.gettop(L);
    api.pushcclosure(L, &register_body, 0);
    result.status = api.pcallk(L, 0, 0, 0, 0, nullptr);
    result.ok = result.status == 0;
    result.count = result.ok ? kRegisteredCount : 0;
    if (!result.ok) {
        const char* text = api.tolstring(L, -1, nullptr);
        if (text != nullptr) std::strncpy(result.message, text, sizeof result.message - 1);
    }
    api.settop(L, top_before);
    result.stack_restored = api.gettop(L) == top_before;
    return result;
}

}  // namespace eeex::gamestate

// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for the EEex_Key functions (ADR-0022): lua/EEex_Key.lua, the decision made after
// every `SDL_PollEvent()` (src/lua_key.cpp `after_poll`) and the two SDL helpers behind
// `EngineGlobals.SDL_GetKeyFromName` / `SDL_GetKeyName`.
//
// HOW THE ENGINE IS FAKED
//   * An SDL event is a byte buffer. The tests write its fields at the byte offsets of ADR-0022 A3
//     (type +0x0, repeat +0xd, mouse button +0x10, key code +0x14), written here as LITERALS and
//     deliberately NOT read from engine_layout.h: editing a number in the table must fail a test.
//   * The two SDL functions are fakes. `fake_key_name` returns a pointer into ONE static buffer
//   that
//     the next call overwrites, like SDL's (ADR-0022 A4), so a native that kept the pointer instead
//     of copying the text would fail.
//   The real sources run in a real Lua 5.2 through the same Api table the device uses. What the
//   tests cannot show is that the real engine behaves like the fake: that is the device run in
//   ADR-0022.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include "check.h"
#include "engine_layout.h"
#include "lua_key.h"
#include "lua_natives.h"
#include "lua_userdata.h"
#include "real_api.h"

using eeex::key::PollStatus;

namespace {

// ---- A fake SDL event ---------------------------------------------------------------------------

constexpr std::uint32_t kKeyDown = 0x300;
constexpr std::uint32_t kKeyUp = 0x301;
constexpr std::uint32_t kMouseDown = 0x401;
constexpr std::uint32_t kMouseUp = 0x402;
constexpr std::uint32_t kOtherEvent = 0x200;  // a window event: neither key nor mouse button

struct Event {
    alignas(8) unsigned char bytes[56] = {};
    void set_type(std::uint32_t t) { std::memcpy(bytes + 0x0, &t, sizeof t); }
    void set_repeat(std::uint8_t r) { bytes[0xd] = r; }
    void set_button(std::uint8_t b) { bytes[0x10] = b; }
    void set_sym(std::int32_t s) { std::memcpy(bytes + 0x14, &s, sizeof s); }
};

Event key_event(std::uint32_t type, std::int32_t sym, bool repeat = false) {
    Event e;
    e.set_type(type);
    e.set_sym(sym);
    e.set_repeat(repeat ? 1 : 0);
    return e;
}

// ---- The fake SDL key functions
// -------------------------------------------------------------------

int g_name_calls = 0;
int fake_key_from_name(const char* name) {
    if (std::strcmp(name, "a") == 0) return 97;
    if (std::strcmp(name, "Return") == 0) return 13;
    return 0;
}
const char* fake_key_name(int key) {
    static char buffer[16];
    ++g_name_calls;
    const char* text = key == 97 ? "A" : key == 13 ? "Return" : "";
    std::strncpy(buffer, text, sizeof buffer - 1);
    return buffer;  // overwritten by the next call, as SDL's is
}

// ---- The fixture
// --------------------------------------------------------------------------------------

std::string read_file(const char* path) {
    std::ifstream file(path);
    CHECK(file.good());
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

void load_file(lua_State* L, const char* path, const char* name) {
    const std::string source = read_file(path);
    CHECK(luaL_loadbuffer(L, source.data(), source.size(), name) == 0);
    CHECK(lua_pcall(L, 0, 0, 0) == 0);
}

/// Runs a chunk and returns its first result as text ("" when it raised or returned nothing).
std::string run(lua_State* L, const char* chunk) {
    const int top = lua_gettop(L);
    std::string result;
    if (luaL_loadstring(L, chunk) == 0 && lua_pcall(L, 0, 1, 0) == 0) {
        const char* text = lua_tostring(L, -1);
        if (text != nullptr) result = text;
    }
    lua_settop(L, top);
    return result;
}

/// The text of the error a chunk raises ("" when it does not raise).
std::string error_of(lua_State* L, const char* chunk) {
    const int top = lua_gettop(L);
    std::string result;
    if (luaL_loadstring(L, chunk) == 0 && lua_pcall(L, 0, 0, 0) != 0) {
        const char* text = lua_tostring(L, -1);
        if (text != nullptr) result = text;
    }
    lua_settop(L, top);
    return result;
}

lua_State* new_state() {
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "table", luaopen_table, 1);
    luaL_requiref(L, "bit32", luaopen_bit32, 1);
    luaL_requiref(L, "math", luaopen_math, 1);
    luaL_requiref(L, "debug", luaopen_debug, 1);
    lua_settop(L, 0);
    return L;
}

eeex::key::Engine fake_engine() {
    eeex::key::Engine engine;
    engine.get_key_from_name = &fake_key_from_name;
    engine.get_key_name = &fake_key_name;
    return engine;
}

struct Fixture {
    lua_State* L = nullptr;
    eeex::lua::Api api = eeex_test::real_lua_api();
    eeex::key::Engine engine = fake_engine();
    /// `with_types` false leaves the SDL types unregistered, as when the layout registration
    /// failed.
    explicit Fixture(bool with_types = true) {
        g_name_calls = 0;
        L = new_state();
        CHECK(eeex::lua::register_natives(api, L).ok);
        // The type registry is process-wide, so "the layout registration failed" is simulated by
        // registering an EMPTY set: no type, `SDL_Event` included, is then known.
        const eeex::userdata::TypeSet empty = {nullptr, 0};
        const auto types =
            eeex::userdata::register_types(api, L, with_types ? eeex::layout::kArm64 : empty);
        CHECK(types.ok && types.stack_restored);
        const auto keys = eeex::key::register_key_natives(api, L, engine);
        CHECK(keys.ok && keys.stack_restored && keys.count == 2);
        load_file(L, EEEX_UTILITY_LUA, "EEex_Utility.lua");
        load_file(L, EEEX_SUPPORT_LUA, "EEex_Support.lua");
        load_file(L, EEEX_KEY_LUA, "EEex_Key.lua");
    }
    ~Fixture() { lua_close(L); }

    /// What `SDL_PollEvent`'s replacement does for one event that SDL returned.
    eeex::key::PollOutcome poll(Event& e, int sdl_result = 1) {
        return eeex::key::after_poll(api, L, e.bytes, sdl_result);
    }
};

// ---- Tests: the natives
// -----------------------------------------------------------------------------

void test_names_go_through_sdl_and_copy_the_text() {
    Fixture f;
    CHECK(run(f.L, "return EEex_Key_GetFromName('a')") == "97");
    CHECK(run(f.L, "return EEex_Key_GetFromName('Return')") == "13");
    CHECK(run(f.L, "return EEex_Key_GetFromName('nonsense')") == "0");
    CHECK(run(f.L, "return EEex_Key_GetName(13)") == "Return");
    // Two names in one expression: the SDL buffer was overwritten by the second call, so the first
    // result is only right when the native copied the text into Lua immediately.
    CHECK(
        run(f.L, "local a, b = EEex_Key_GetName(97), EEex_Key_GetName(13) return a .. '|' .. b") ==
        "A|Return");
    CHECK(run(f.L, "return EEex_Key_GetName(99999)").empty());
    CHECK(run(f.L, "return type(EEex_Key_GetName(99999))") == "string");
    // Numbers are accepted where a name is expected (Lua converts them); other types raise.
    CHECK(run(f.L, "return EngineGlobals.SDL_GetKeyFromName(7)") == "0");
    CHECK(!error_of(f.L, "EngineGlobals.SDL_GetKeyFromName({})").empty());
    CHECK(!error_of(f.L, "EngineGlobals.SDL_GetKeyName('x')").empty());
    CHECK(!error_of(f.L, "EngineGlobals.SDL_GetKeyName(2^40)").empty());   // not a 32-bit key code
    CHECK(run(f.L, "return EngineGlobals.SDL_GetKeyName(true)").empty());  // a boolean counts as 1
}

void test_registration_refuses_incomplete_input() {
    eeex::lua::Api api = eeex_test::real_lua_api();
    lua_State* L = new_state();
    eeex::key::Engine incomplete;  // no function at all
    const auto refused = eeex::key::register_key_natives(api, L, incomplete);
    CHECK(!refused.ok);
    CHECK(run(L, "return type(EngineGlobals)") == "nil");  // nothing was registered
    const auto no_state = eeex::key::register_key_natives(api, nullptr, fake_engine());
    CHECK(!no_state.ok);
    lua_close(L);
}

void test_existing_engine_globals_table_is_kept() {
    // The real build already has `EngineGlobals` (with g_pBaldurChitin): the natives must be ADDED.
    eeex::lua::Api api = eeex_test::real_lua_api();
    lua_State* L = new_state();
    CHECK(run(L, "EngineGlobals = { marker = 5 } return 1") == "1");
    const eeex::key::Engine engine = fake_engine();
    CHECK(eeex::key::register_key_natives(api, L, engine).ok);
    CHECK(run(L, "return EngineGlobals.marker") == "5");
    CHECK(run(L, "return type(EngineGlobals.SDL_GetKeyName)") == "function");
    lua_close(L);
}

// ---- Tests: after_poll
// ---------------------------------------------------------------------------------

void test_no_event_never_calls_lua() {
    Fixture f;
    CHECK(run(f.L,
              "calls = 0 function EEex_Key_Hook_AfterEventsPoll() calls = calls + 1 end "
              "return 1") == "1");
    Event e = key_event(kKeyDown, 97);
    const int top = lua_gettop(f.L);
    const auto outcome = f.poll(e, 0);
    CHECK(outcome.status == PollStatus::Skipped);
    CHECK(outcome.result == 0);
    CHECK(run(f.L, "return calls") == "0");
    CHECK(lua_gettop(f.L) == top);
}

void test_no_state_and_missing_hook_pass_the_event() {
    Fixture f;
    Event e = key_event(kKeyDown, 97);
    const auto none = eeex::key::after_poll(f.api, nullptr, e.bytes, 1);
    CHECK(none.status == PollStatus::NoState);
    CHECK(none.result == 1);
    CHECK(eeex::key::after_poll(f.api, f.L, nullptr, 1).status == PollStatus::NoState);
    // The SDL return value is passed through unchanged, whatever its value.
    CHECK(eeex::key::after_poll(f.api, nullptr, e.bytes, 7).result == 7);

    CHECK(run(f.L, "EEex_Key_Hook_AfterEventsPoll = nil return 1") == "1");
    const int top = lua_gettop(f.L);
    const auto missing = f.poll(e);
    CHECK(missing.status == PollStatus::Missing);
    CHECK(missing.result == 1);
    CHECK(lua_gettop(f.L) == top);
    CHECK(run(f.L, "EEex_Key_Hook_AfterEventsPoll = 5 return 1") == "1");  // not a function
    CHECK(f.poll(e).status == PollStatus::Missing);
}

void test_answer_decides_the_events_fate() {
    Fixture f;
    Event e = key_event(kKeyDown, 97);
    const int top = lua_gettop(f.L);
    struct Case {
        const char* returns;
        PollStatus status;
        int result;
    };
    const Case cases[] = {
        {"true", PollStatus::Consumed, 0},  // swallow: SDL's "no event"
        {"1", PollStatus::Consumed, 0},     // any true value swallows
        {"'x'", PollStatus::Consumed, 0},  {"false", PollStatus::Passed, 1},
        {"nil", PollStatus::Passed, 1},    {"", PollStatus::Passed, 1},  // no value at all
    };
    for (const Case& c : cases) {
        const std::string chunk = std::string("function EEex_Key_Hook_AfterEventsPoll() return ") +
                                  c.returns + " end return 1";
        CHECK(run(f.L, chunk.c_str()) == "1");
        const auto outcome = f.poll(e);
        CHECK(outcome.status == c.status);
        CHECK(outcome.result == c.result);
        CHECK(lua_gettop(f.L) == top);
    }
}

void test_hook_error_lets_the_event_through_and_is_reported() {
    Fixture f;
    Event e = key_event(kKeyDown, 97);
    const int top = lua_gettop(f.L);
    CHECK(
        run(f.L,
            "function EEex_Key_Hook_AfterEventsPoll() error('boom from the hook') end return 1") ==
        "1");
    const auto outcome = f.poll(e);
    CHECK(outcome.status == PollStatus::Failed);
    CHECK(outcome.result == 1);  // never swallowed by a failure
    CHECK(std::strstr(outcome.message, "boom from the hook") != nullptr);
    CHECK(lua_gettop(f.L) == top);
    // The next event works again.
    CHECK(run(f.L, "function EEex_Key_Hook_AfterEventsPoll() return true end return 1") == "1");
    CHECK(f.poll(e).status == PollStatus::Consumed);
}

void test_long_error_message_is_cut() {
    Fixture f;
    Event e = key_event(kKeyDown, 97);
    CHECK(
        run(f.L,
            "function EEex_Key_Hook_AfterEventsPoll() error(string.rep('x', 5000)) end return 1") ==
        "1");
    const auto outcome = f.poll(e);
    CHECK(outcome.status == PollStatus::Failed);
    CHECK(std::strlen(outcome.message) < sizeof outcome.message);
}

void test_missing_hook_under_strict_globals_is_contained() {
    // A mod's "strict globals" idiom raises when an undefined global is READ. With the hook missing
    // that read happens on the game's thread with no Lua frame below it: it must happen inside the
    // protected call, so the error is reported and the event passes (a raise outside would abort
    // the process; this test would crash instead of failing).
    Fixture f;
    Event e = key_event(kKeyDown, 97);
    CHECK(
        run(f.L,
            "EEex_Key_Hook_AfterEventsPoll = nil "
            "setmetatable(_G, { __index = function(_, name) error('undeclared ' .. name, 2) end }) "
            "return 1") == "1");
    const int top = lua_gettop(f.L);
    const auto outcome = f.poll(e);
    CHECK(outcome.status == PollStatus::Failed);
    CHECK(outcome.result == 1);
    CHECK(std::strstr(outcome.message, "undeclared EEex_Key_Hook_AfterEventsPoll") != nullptr);
    CHECK(lua_gettop(f.L) == top);
}

void test_errors_that_are_not_text_are_reported() {
    Fixture f;
    Event e = key_event(kKeyDown, 97);
    const int top = lua_gettop(f.L);
    const char* hooks[] = {
        "function EEex_Key_Hook_AfterEventsPoll() error({}) end return 1",  // a table
        "function EEex_Key_Hook_AfterEventsPoll() error() end return 1",    // nil
        "function EEex_Key_Hook_AfterEventsPoll() error(42) end return 1",  // a number
    };
    for (const char* hook : hooks) {
        CHECK(run(f.L, hook) == "1");
        const auto outcome = f.poll(e);
        CHECK(outcome.status == PollStatus::Failed);
        CHECK(outcome.result == 1);
        CHECK(outcome.message[0] != '\0');  // some text, never a crash or an empty report
        CHECK(lua_gettop(f.L) == top);
    }
}

void test_unregistered_event_type_is_a_contained_failure() {
    // The layout registration failed: `SDL_Event` does not exist. The hook must NOT be called with
    // garbage and the error must stay in Lua (a longjmp out of the engine's thread would crash it).
    Fixture f(false);
    Event e = key_event(kKeyDown, 97);
    CHECK(run(f.L,
              "called = false function EEex_Key_Hook_AfterEventsPoll() called = true end "
              "return 1") == "1");
    const int top = lua_gettop(f.L);
    const auto outcome = f.poll(e);
    CHECK(outcome.status == PollStatus::Failed);
    CHECK(outcome.result == 1);
    CHECK(lua_gettop(f.L) == top);
    CHECK(run(f.L, "return tostring(called)") == "false");
}

void test_the_event_is_read_at_the_documented_offsets() {
    Fixture f;
    CHECK(
        run(f.L,
            "seen = {} function EEex_Key_Hook_AfterEventsPoll(event) "
            "seen.type = event.type seen.sym = event.key.keysym.sym seen.rep = event.key['repeat'] "
            "seen.button = event.button.button seen.ktype = event.key.type "
            "seen.btype = event.button.type end return 1") == "1");
    Event e;
    e.set_type(0x300);
    e.set_sym(-5);  // SDL_Keycode is signed
    e.set_repeat(1);
    e.set_button(3);
    CHECK(f.poll(e).status == PollStatus::Passed);
    CHECK(run(f.L, "return seen.type") == "768");
    CHECK(run(f.L, "return seen.ktype") == "768");
    CHECK(run(f.L, "return seen.btype") == "768");
    CHECK(run(f.L, "return seen.sym") == "-5");
    CHECK(run(f.L, "return seen.rep") == "1");
    CHECK(run(f.L, "return seen.button") == "3");
    // A key code with bit 30 set (SDLK_SCANCODE_MASK), e.g. F1 = 0x4000003a, reads as a positive
    // number.
    e.set_sym(0x4000003a);
    CHECK(f.poll(e).status == PollStatus::Passed);
    CHECK(run(f.L, "return seen.sym") == "1073741882");
    // The numbers of SDL_EventType are the ones the engine's own event loop compares against.
    CHECK(run(f.L,
              "return SDL_EventType.SDL_KEYDOWN .. ',' .. SDL_EventType.SDL_KEYUP .. ',' .. "
              "SDL_EventType.SDL_MOUSEBUTTONDOWN .. ',' .. SDL_EventType.SDL_MOUSEBUTTONUP") ==
          "768,769,1025,1026");
    // The event is a box around the engine's buffer: a later change of the buffer is visible.
    CHECK(run(f.L,
              "saved = nil function EEex_Key_Hook_AfterEventsPoll(event) saved = event end "
              "return 1") == "1");
    e.set_sym(65);
    CHECK(f.poll(e).status == PollStatus::Passed);
    e.set_sym(66);
    CHECK(run(f.L, "return saved.key.keysym.sym") == "66");
}

// ---- Tests: EEex_Key.lua through the real hook
// -----------------------------------------------------

/// Sends one event through the hook; returns whether it was swallowed.
bool send(Fixture& f, std::uint32_t type, std::int32_t sym, bool repeat = false) {
    Event e = key_event(type, sym, repeat);
    const auto outcome = f.poll(e);
    CHECK(outcome.status == PollStatus::Passed || outcome.status == PollStatus::Consumed);
    return outcome.status == PollStatus::Consumed;
}

void test_press_and_release_bookkeeping() {
    Fixture f;
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(97))") == "nil");  // never seen
    CHECK(!send(f, kKeyDown, 97));
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(97))") == "true");
    CHECK(!send(f, kKeyDown, 98));
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "2");
    CHECK(run(f.L, "return table.concat(EEex_Key_GetPressedStack(), ',')") == "97,98");
    // The stack is a COPY: changing it does not change the real one.
    CHECK(
        run(f.L,
            "local s = EEex_Key_GetPressedStack() s[1] = 0 return EEex_Key_GetPressedStack()[1]") ==
        "97");
    // An auto-repeat neither grows the stack nor counts again.
    CHECK(!send(f, kKeyDown, 97, true));
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "2");
    CHECK(run(f.L, "return table.concat(EEex_Key_GetPressedStack(), ',')") == "97,98");
    // Release in the other order than the press: the right entry goes.
    CHECK(!send(f, kKeyUp, 97));
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(97))") == "false");
    CHECK(run(f.L, "return table.concat(EEex_Key_GetPressedStack(), ',')") == "98");
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "1");
    // Releasing a key that was never pressed changes nothing but its flag.
    CHECK(!send(f, kKeyUp, 120));
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "1");
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(120))") == "false");
    CHECK(!send(f, kKeyUp, 98));
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "0");
}

void test_events_that_are_not_keys_pass() {
    Fixture f;
    CHECK(run(f.L,
              "seen = 0 EEex_Key_AddPressedListener(function() seen = seen + 1 return true end) "
              "return 1") == "1");
    Event e;
    e.set_type(kOtherEvent);
    CHECK(f.poll(e).status == PollStatus::Passed);
    e.set_type(kMouseDown);
    e.set_button(1);
    CHECK(f.poll(e).status == PollStatus::Passed);
    e.set_type(kMouseUp);  // left button up, no ignore request: passes
    CHECK(f.poll(e).status == PollStatus::Passed);
    CHECK(run(f.L, "return seen") == "0");
}

void test_pressed_listeners_order_consumption_and_repeats() {
    Fixture f;
    CHECK(run(f.L,
              "log = {} "
              "EEex_Key_AddPressedListener(function(k, r) log[#log+1] = 'first:' .. k .. ':' .. "
              "tostring(r) end) "
              "EEex_Key_AddPressedListener(function(k, r) log[#log+1] = 'second:' .. k .. ':' .. "
              "tostring(r) "
              "return k == 99 end, true) "
              "EEex_Key_AddPressedListener(function(k, r) log[#log+1] = 'third:' .. k end, true) "
              "return 1") == "1");
    CHECK(!send(f, kKeyDown, 97));
    CHECK(run(f.L, "return table.concat(log, ' ')") == "first:97:false second:97:false third:97");
    // Key 99: the second listener returns true, so the third never sees it and the event is
    // swallowed.
    CHECK(run(f.L, "log = {} return 1") == "1");
    CHECK(send(f, kKeyDown, 99));
    CHECK(run(f.L, "return table.concat(log, ' ')") == "first:99:false second:99:false");
    // A swallowed press is still recorded as held (only capture mode skips the bookkeeping).
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(99))") == "true");
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "2");
    // A repeat reaches only the listeners that asked for repeats.
    CHECK(run(f.L, "log = {} return 1") == "1");
    CHECK(!send(f, kKeyDown, 97, true));
    CHECK(run(f.L, "return table.concat(log, ' ')") == "second:97:true third:97");
}

void test_listener_errors_are_ignored() {
    Fixture f;
    CHECK(run(f.L,
              "reached = false "
              "EEex_Key_AddPressedListener(function() error('listener failure') end) "
              "EEex_Key_AddPressedListener(function() reached = true end) "
              "EEex_Key_AddReleasedListener(function() error('listener failure') end) "
              "return 1") == "1");
    CHECK(!send(f, kKeyDown, 97));  // an error neither swallows the event nor stops the others
    CHECK(run(f.L, "return tostring(reached)") == "true");
    CHECK(!send(f, kKeyUp, 97));
}

void test_listener_added_during_dispatch_is_visited() {
    Fixture f;
    CHECK(run(f.L,
              "late = 0 "
              "EEex_Key_AddPressedListener(function() "
              "if late == 0 then EEex_Key_AddPressedListener(function() late = late + 1 end) end "
              "end) "
              "return 1") == "1");
    CHECK(!send(f, kKeyDown, 97));
    CHECK(run(f.L, "return late") ==
          "1");  // the listener registered by a listener ran in this very dispatch
}

void test_released_listeners() {
    Fixture f;
    CHECK(
        run(f.L,
            "log = {} "
            "EEex_Key_AddReleasedListener(function(k) log[#log+1] = 'a:' .. k end) "
            "EEex_Key_AddReleasedListener(function(k) log[#log+1] = 'b:' .. k return k == 98 end) "
            "EEex_Key_AddReleasedListener(function(k) log[#log+1] = 'c:' .. k end) "
            "return 1") == "1");
    CHECK(!send(f, kKeyDown, 97));
    CHECK(!send(f, kKeyUp, 97));
    CHECK(run(f.L, "return table.concat(log, ' ')") == "a:97 b:97 c:97");
    CHECK(run(f.L, "log = {} return 1") == "1");
    CHECK(send(f, kKeyUp, 98));  // swallowed by the second listener
    CHECK(run(f.L, "return table.concat(log, ' ')") == "a:98 b:98");
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(98))") ==
          "false");  // bookkeeping still happened
}

void test_capture_mode() {
    Fixture f;
    CHECK(run(f.L,
              "log = {} listener = 0 released = 0 "
              "EEex_Key_AddPressedListener(function() listener = listener + 1 end, true) "
              "EEex_Key_AddReleasedListener(function() released = released + 1 end) "
              "EEex_Key_EnterCaptureMode(function(k) log[#log+1] = k end) "
              "return 1") == "1");
    CHECK(send(f, kKeyDown, 97));        // swallowed
    CHECK(send(f, kKeyDown, 97, true));  // a repeat is swallowed but not reported
    CHECK(send(f, kKeyDown, 98));
    CHECK(run(f.L, "return table.concat(log, ',')") == "97,98");
    CHECK(run(f.L, "return listener") == "0");                         // hidden from the listeners
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(97))") == "nil");  // never recorded as held
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "0");
    // A release: bookkeeping happens, the event is swallowed, released listeners do not run.
    CHECK(send(f, kKeyUp, 97));
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(97))") == "false");
    CHECK(run(f.L, "return released") == "0");
    // A capture function that raises is ignored but the key is still swallowed.
    CHECK(run(f.L, "EEex_Key_EnterCaptureMode(function() error('capture failure') end) return 1") ==
          "1");
    CHECK(send(f, kKeyDown, 100));
    // Leaving capture mode restores normal handling.
    CHECK(run(f.L, "EEex_Key_ExitCaptureMode() return 1") == "1");
    CHECK(!send(f, kKeyDown, 101));
    CHECK(run(f.L, "return listener") == "1");
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "1");
    // A key that went down BEFORE capture started is cleaned up by its release during capture.
    CHECK(run(f.L, "EEex_Key_EnterCaptureMode(function() end) return 1") == "1");
    CHECK(send(f, kKeyUp, 101));
    CHECK(run(f.L, "return EEex_Key_GetPressedCount()") == "0");
}

void test_left_button_up_can_be_ignored_once() {
    Fixture f;
    Event e;
    e.set_type(kMouseUp);
    e.set_button(1);
    CHECK(f.poll(e).status == PollStatus::Passed);  // the flag is nil: nothing happens
    CHECK(run(f.L, "EEex_Fix_Private_IgnoreLButtonUp = true return 1") == "1");
    e.set_button(3);  // the right button is not the one asked for
    CHECK(f.poll(e).status == PollStatus::Passed);
    CHECK(run(f.L, "return tostring(EEex_Fix_Private_IgnoreLButtonUp)") == "true");
    e.set_button(1);
    CHECK(f.poll(e).status == PollStatus::Consumed);
    CHECK(run(f.L, "return tostring(EEex_Fix_Private_IgnoreLButtonUp)") == "false");
    CHECK(f.poll(e).status == PollStatus::Passed);  // only once
}

void test_replaced_globals_are_what_runs() {
    // Which global each function calls is observable (the header of EEex_Key.lua): a mod that
    // replaces EEex_Utility_TryIgnore sees every listener call.
    Fixture f;
    CHECK(run(f.L,
              "calls = 0 local real = EEex_Utility_TryIgnore "
              "function EEex_Utility_TryIgnore(func, ...) calls = calls + 1 return real(func, ...) "
              "end "
              "EEex_Key_AddPressedListener(function() end) EEex_Key_AddReleasedListener(function() "
              "end) "
              "return 1") == "1");
    CHECK(!send(f, kKeyDown, 97));
    CHECK(!send(f, kKeyUp, 97));
    CHECK(run(f.L, "return calls") == "2");
    // GetPressedStack goes through EEex_Utility_DeepCopy.
    CHECK(run(f.L,
              "copies = 0 local real = EEex_Utility_DeepCopy "
              "function EEex_Utility_DeepCopy(t) copies = copies + 1 return real(t) end "
              "EEex_Key_GetPressedStack() return copies") == "1");
    // A mod's replacement of the hook itself is what the native side calls.
    CHECK(run(f.L, "function EEex_Key_Hook_AfterEventsPoll(e) return true end return 1") == "1");
    CHECK(send(f, kKeyDown, 97));
}

void test_private_functions_are_called_by_global_name() {
    // The header of EEex_Key.lua lists which global each function calls: a mod that replaces the
    // private handlers must be obeyed (an implementation that inlined them would not be).
    Fixture f;
    CHECK(run(f.L,
              "trace = {} "
              "function EEex_Key_Private_OnPressed(key, rep) trace[#trace+1] = 'P' .. key .. "
              "tostring(rep) "
              "return true end "
              "function EEex_Key_Private_OnReleased(key) trace[#trace+1] = 'R' .. key return false "
              "end "
              "return 1") == "1");
    CHECK(send(f, kKeyDown, 7, true));  // the replacement's answer (true) is the hook's answer
    CHECK(!send(f, kKeyUp, 7));         // and so is false
    CHECK(run(f.L, "return table.concat(trace, ',')") == "P7true,R7");
    // OnReleased reaches the held-key list through the global RemoveFromPressedStack by name.
    Fixture g;
    CHECK(run(g.L,
              "removed = {} local real = EEex_Key_Private_RemoveFromPressedStack "
              "function EEex_Key_Private_RemoveFromPressedStack(key) removed[#removed+1] = key "
              "return real(key) end return 1") == "1");
    CHECK(!send(g, kKeyDown, 9));
    CHECK(!send(g, kKeyUp, 9));
    CHECK(run(g.L, "return table.concat(removed, ',')") == "9");
    CHECK(run(g.L, "return EEex_Key_GetPressedCount()") == "0");
}

void test_state_survives_a_reload_of_the_file() {
    Fixture f;
    CHECK(!send(f, kKeyDown, 97));
    load_file(f.L, EEEX_KEY_LUA, "EEex_Key.lua");  // scripts re-run: a held key stays held
    CHECK(run(f.L, "return tostring(EEex_Key_IsDown(97))") == "true");
}

}  // namespace

int main() {
    test_names_go_through_sdl_and_copy_the_text();
    test_registration_refuses_incomplete_input();
    test_existing_engine_globals_table_is_kept();
    test_no_event_never_calls_lua();
    test_no_state_and_missing_hook_pass_the_event();
    test_answer_decides_the_events_fate();
    test_hook_error_lets_the_event_through_and_is_reported();
    test_long_error_message_is_cut();
    test_missing_hook_under_strict_globals_is_contained();
    test_errors_that_are_not_text_are_reported();
    test_unregistered_event_type_is_a_contained_failure();
    test_the_event_is_read_at_the_documented_offsets();
    test_press_and_release_bookkeeping();
    test_events_that_are_not_keys_pass();
    test_pressed_listeners_order_consumption_and_repeats();
    test_listener_errors_are_ignored();
    test_listener_added_during_dispatch_is_visited();
    test_released_listeners();
    test_capture_mode();
    test_left_button_up_can_be_ignored_once();
    test_replaced_globals_are_what_runs();
    test_private_functions_are_called_by_global_name();
    test_state_survives_a_reload_of_the_file();
    return TEST_MAIN_RETURN();
}

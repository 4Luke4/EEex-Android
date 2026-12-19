// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for the EEex_GameState / EEex_Variable functions and the natives behind them
// (ADR-0020): lua/EEex_Variable.lua, lua/EEex_GameState.lua, EEex_Flags (lua/EEex_Support.lua) and
// src/lua_gamestate.cpp.
//
// HOW THE ENGINE IS FAKED
//   * The application object ("chitin"), the game object and the world screen are byte buffers.
//     The tests place pointers and values at the byte offsets of ADR-0020 facts A4-A6, written
//     here as LITERALS and deliberately NOT read from engine_layout.h: editing a number in the
//     table must fail a test.
//   * `FakeEngine` stands in for the engine functions. Its variable hash follows what ADR-0020
//     records of the real one (fact A2: names lose their spaces and are upper-cased, an unused slot
//     has an empty name, `AddKey` copies the 0x54-byte record into the first unused slot and
//     normalises the caller's name in place; fact A7: the caller owns the CString it passes).
//   The real sources run in a real Lua 5.2 through the same Api table the device uses. What the
//   tests cannot show is that the real engine matches the fake: that is the device run recorded
//   in ADR-0020.
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
#include "lua_gamestate.h"
#include "lua_natives.h"
#include "lua_userdata.h"
#include "real_api.h"

using eeex::lua::Api;

namespace {

/// The per-build offsets of ADR-0020, as literals.
struct Offsets {
    const char* name;
    std::size_t chitin_game;   // CBaldurChitin::m_pObjectGame   (ADR-0013 fact 6)
    std::size_t chitin_world;  // CBaldurChitin::m_pEngineWorld  (ADR-0020 A6)
    std::size_t variables;     // CInfGame::m_variables          (ADR-0020 A4)
    std::size_t game_save;     // CInfGame::m_gameSave           (ADR-0020 A5)
    const eeex::layout::Build* build;
};
const Offsets kIwd{"iwd", 0x10d8, 0x1158, 0x9248, 0x7978, &eeex::layout::kBuilds[0]};
const Offsets kPst{"pst", 0x10f8, 0x1178, 0xcb20, 0xb558, &eeex::layout::kBuilds[1]};

constexpr std::size_t kRecord = 0x54;  // sizeof(CVariable) (ADR-0020 A1)
constexpr std::size_t kSlots = 8;

// ---- The fake engine ---------------------------------------------------------------------------

/// A CString: one pointer to a heap copy of the text. `g_live_strings` must be 0 after every call.
int g_live_strings = 0;
void fake_cstring_construct(void* self, const char* text) {
    char* copy = static_cast<char*>(std::malloc(std::strlen(text) + 1));
    std::strcpy(copy, text);
    std::memcpy(self, &copy, sizeof copy);
    ++g_live_strings;
}
void fake_cstring_destruct(void* self) {
    char* copy = nullptr;
    std::memcpy(&copy, self, sizeof copy);
    std::free(copy);
    --g_live_strings;
}

/// The engine's name normalisation: spaces removed, upper case (ADR-0020 A2).
std::string normalise(const char* name) {
    std::string out;
    for (const char* p = name; *p != '\0'; ++p) {
        if (*p != ' ')
            out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(*p))));
    }
    if (out.size() > 32) out.resize(32);
    return out;
}

/// The fake hash: {unsigned char* table @0; int size @8}, the table being `size` records.
struct HashHeader {
    unsigned char* table;
    std::int32_t size;
};
int g_add_calls = 0;

void* fake_find_key(void* hash, void* cstring) {
    const char* text = nullptr;
    std::memcpy(&text, cstring, sizeof text);
    const std::string wanted = normalise(text);
    auto* header = static_cast<HashHeader*>(hash);
    for (std::int32_t i = 0; i < header->size; ++i) {
        unsigned char* record = header->table + static_cast<std::size_t>(i) * kRecord;
        if (record[0] != 0 && wanted == std::string(reinterpret_cast<char*>(record),
                                                    strnlen(reinterpret_cast<char*>(record), 32))) {
            return record;
        }
    }
    return nullptr;
}

std::int32_t fake_add_key(void* hash, void* variable) {
    ++g_add_calls;
    auto* header = static_cast<HashHeader*>(hash);
    auto* var = static_cast<unsigned char*>(variable);
    const std::string name = normalise(reinterpret_cast<const char*>(var));  // C-string read
    std::memset(var, 0, 32);
    std::memcpy(var, name.data(), name.size());  // normalised in place, zero padded
    if (name.empty()) return 0;
    for (std::int32_t i = 0; i < header->size; ++i) {
        unsigned char* record = header->table + static_cast<std::size_t>(i) * kRecord;
        if (record[0] == 0) {
            std::memcpy(record, var, kRecord);
            return 1;
        }
    }
    return 0;
}

struct InputModeCall {
    int calls = 0;
    void* save = nullptr;
    std::uint32_t mode = 0;
} g_input_call;
void fake_set_input_mode(void* save, std::uint32_t mode) {
    ++g_input_call.calls;
    g_input_call.save = save;
    g_input_call.mode = mode;
    std::memcpy(save, &mode, sizeof mode);  // the engine stores the mode (at +0 of CGameSave)
}

struct PauseCall {
    int calls = 0;
    void* world = nullptr;
    int args[5] = {};
} g_pause;
void fake_toggle_pause(void* world, std::uint8_t visual, std::uint8_t send, std::int32_t player,
                       std::uint8_t log, std::uint8_t host) {
    ++g_pause.calls;
    g_pause.world = world;
    g_pause.args[0] = visual;
    g_pause.args[1] = send;
    g_pause.args[2] = player;
    g_pause.args[3] = log;
    g_pause.args[4] = host;
}

std::uint8_t g_popup = 0;
std::uint8_t fake_popup_active() {
    return g_popup;
}

eeex::gamestate::Engine fake_engine() {
    eeex::gamestate::Engine e;
    e.cstring_construct = &fake_cstring_construct;
    e.cstring_destruct = &fake_cstring_destruct;
    e.find_key = &fake_find_key;
    e.add_key = &fake_add_key;
    e.set_input_mode = &fake_set_input_mode;
    e.toggle_pause = &fake_toggle_pause;
    e.popup_active = &fake_popup_active;
    return e;
}

/// A fake application object -> game object (+ variable table, + save) and world screen.
struct World {
    const Offsets& at;
    alignas(16) unsigned char chitin[0x2000] = {};
    alignas(16) unsigned char game[0xd000] = {};
    alignas(16) unsigned char screen[0x100] = {};
    alignas(16) unsigned char table[kSlots * kRecord] = {};
    void* g_pBaldurChitin = nullptr;

    explicit World(const Offsets& offsets) : at(offsets) {}
    static void put(unsigned char* base, std::size_t offset, const void* pointer) {
        std::memcpy(base + offset, &pointer, sizeof pointer);
    }
    void connect() {
        g_pBaldurChitin = chitin;
        put(chitin, at.chitin_game, game);
        put(chitin, at.chitin_world, screen);
        HashHeader header{table, static_cast<std::int32_t>(kSlots)};
        std::memcpy(game + at.variables, &header, sizeof header);
    }
    unsigned char* save() { return game + at.game_save; }
    void set_mode(std::uint32_t mode) { std::memcpy(save(), &mode, sizeof mode); }
    /// The raw record number `i` of the table.
    unsigned char* record(std::size_t i) { return table + i * kRecord; }
};

// ---- Lua helpers --------------------------------------------------------------------------------

std::string run(lua_State* L, const std::string& source) {
    const int top = lua_gettop(L);
    if (luaL_loadstring(L, source.c_str()) != 0 || lua_pcall(L, 0, 1, 0) != 0) {
        std::string message = std::string("ERR: ") + lua_tostring(L, -1);
        lua_settop(L, top);
        return message;
    }
    const char* text = lua_tostring(L, -1);
    std::string out = text != nullptr ? text : "<non-string>";
    if (lua_isboolean(L, -1)) out = lua_toboolean(L, -1) != 0 ? "true" : "false";
    lua_settop(L, top);
    return out;
}

bool contains(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

void load_file(lua_State* L, const char* path, const char* name) {
    std::ifstream file(path);
    CHECK(file.good());
    std::stringstream text;
    text << file.rdbuf();
    CHECK(luaL_loadbuffer(L, text.str().data(), text.str().size(), name) == 0);
    CHECK(lua_pcall(L, 0, 0, 0) == 0);
}

struct Fixture {
    lua_State* L = nullptr;
    Api api = eeex_test::real_lua_api();
    eeex::gamestate::Engine engine = fake_engine();
    eeex::userdata::Global globals[1];
    explicit Fixture(World& world) {
        g_live_strings = 0;
        g_add_calls = 0;
        g_input_call = {};
        g_pause = {};
        g_popup = 0;
        L = luaL_newstate();
        luaL_requiref(L, "_G", luaopen_base, 1);
        luaL_requiref(L, "string", luaopen_string, 1);
        luaL_requiref(L, "table", luaopen_table, 1);
        luaL_requiref(L, "debug", luaopen_debug, 1);
        lua_settop(L, 0);
        globals[0] = {"EngineGlobals", "g_pBaldurChitin", &world.g_pBaldurChitin,
                      "EEex_CBaldurChitin", "Pointer<EEex_CBaldurChitin>"};
        CHECK(eeex::lua::register_natives(api, L).ok);
        eeex::userdata::TypeSet set = world.at.build->types;
        set.globals = globals;
        set.global_count = 1;
        const auto types = eeex::userdata::register_types(api, L, set);
        CHECK(types.ok && types.stack_restored);
        const auto state = eeex::gamestate::register_gamestate(api, L, engine);
        CHECK(state.ok && state.stack_restored);
        load_file(L, EEEX_UTILITY_LUA, "EEex_Utility.lua");
        load_file(L, EEEX_SUPPORT_LUA, "EEex_Support.lua");
        load_file(L, EEEX_VARIABLE_LUA, "EEex_Variable.lua");
        load_file(L, EEEX_GAMESTATE_LUA, "EEex_GameState.lua");
    }
    ~Fixture() { lua_close(L); }
};

// ---- Tests: variables ------------------------------------------------------------------------

void test_global_variables(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    const int top = lua_gettop(f.L);

    // A variable that does not exist reads as 0 and "", and reading does not add it.
    CHECK(run(f.L, "return EEex_GameState_GetGlobalInt('NOPE')") == "0");
    CHECK(run(f.L, "return EEex_GameState_GetGlobalString('NOPE')").empty());
    CHECK(g_add_calls == 0);

    // Setting creates; reading returns it; the engine ignores case and spaces in names.
    CHECK(run(f.L,
              "EEex_GameState_SetGlobalInt('My Var', 42) return "
              "EEex_GameState_GetGlobalInt('MYVAR')") == "42");
    CHECK(run(f.L, "return EEex_GameState_GetGlobalInt('myvar')") == "42");
    CHECK(g_add_calls == 1);
    // Setting again changes the value in place and adds nothing.
    CHECK(run(f.L,
              "EEex_GameState_SetGlobalInt('MYVAR', -7) return EEex_GameState_GetGlobalInt('My "
              "Var')") == "-7");
    CHECK(g_add_calls == 1);
    // The record in the table: normalised name, the integer at +0x28 and an empty string at +0x34.
    CHECK(std::memcmp(w.record(0), "MYVAR", 6) == 0);
    std::int32_t stored = 0;
    std::memcpy(&stored, w.record(0) + 0x28, sizeof stored);
    CHECK(stored == -7);
    CHECK(w.record(0)[0x34] == 0);

    // Strings: set, get, cut at 32, and a shorter value after a longer one leaves no tail.
    CHECK(run(f.L,
              "EEex_GameState_SetGlobalString('S', 'hello') return "
              "EEex_GameState_GetGlobalString('S')") == "hello");
    CHECK(run(f.L, "return EEex_GameState_GetGlobalInt('S')") == "0");  // a new record starts at 0
    CHECK(run(f.L,
              "EEex_GameState_SetGlobalString('S', string.rep('a', 40)) return "
              "#EEex_GameState_GetGlobalString('S')") == "32");
    CHECK(run(f.L,
              "EEex_GameState_SetGlobalString('S', string.rep('b', 32)) return "
              "EEex_GameState_GetGlobalString('S')") == std::string(32, 'b'));
    CHECK(run(f.L,
              "EEex_GameState_SetGlobalString('S', 'xy') return "
              "EEex_GameState_GetGlobalString('S')") == "xy");
    CHECK(std::memcmp(w.record(1) + 0x34, "xy\0\0", 4) == 0);
    CHECK(w.record(1)[0x34 + 2] == 0 && w.record(1)[0x34 + 31] == 0);
    // A 32-character value fills the array with no terminator and still reads back 32 characters.
    // (Names are cut at 32 as well.)
    CHECK(run(f.L,
              "EEex_GameState_SetGlobalInt(string.rep('N', 40), 5) return "
              "EEex_GameState_GetGlobalInt(string.rep('N', 32))") == "5");

    // The methods of CVariableHash work on the userdata directly, as scripts write them.
    CHECK(run(f.L,
              "local h = EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables h:setInt('Q', 9) "
              "return h:getInt('q')") == "9");
    CHECK(run(f.L,
              "local h = EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables return "
              "tostring(h:find('absent'))") == "nil");
    CHECK(run(f.L,
              "local h = EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables return "
              "h:getOrCreate('Q').m_intValue") == "9");

    // An empty name adds nothing (the engine's AddKey refuses it): the record is nil, so the write
    // raises (as upstream's).
    const int adds = g_add_calls;
    CHECK(contains(run(f.L, "EEex_GameState_SetGlobalInt('', 1)"), "attempt to index"));
    CHECK(g_add_calls == adds + 1);  // AddKey was asked and refused
    CHECK(run(f.L,
              "return "
              "tostring(EEex_Variable_Find(EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables,"
              " ''))") == "nil");

    // Argument errors are raised BEFORE any engine string exists, so nothing leaks.
    CHECK(contains(run(f.L, "EEex_GameState_GetGlobalInt({})"), "string expected, got table"));
    CHECK(contains(run(f.L, "EEex_GameState_GetGlobalInt()"), "string expected, got nil"));
    CHECK(contains(run(f.L, "EEex_Variable_Find(nil, 'x')"),
                   "invalid 'self' in calling function 'FindKey'"));
    CHECK(g_live_strings == 0);
    // A number is accepted as a name (Lua converts it).
    CHECK(run(f.L, "EEex_GameState_SetGlobalInt(12, 3) return EEex_GameState_GetGlobalInt('12')") ==
          "3");
    CHECK(g_live_strings == 0);

    // The FAKE table is finite and its AddKey refuses when full. The real AddKey resizes (ADR-0020
    // A2), so this only exercises the wrapper's nil-record path, not an engine behaviour.
    for (std::size_t i = 0; i < kSlots; ++i) {
        run(f.L, "EEex_GameState_SetGlobalInt('FILL" + std::to_string(i) + "', 1)");
    }
    CHECK(contains(run(f.L, "EEex_GameState_SetGlobalInt('ONEMORE', 1)"), "attempt to index"));
    CHECK(lua_gettop(f.L) == top);
}

void test_variable_userdata_surface(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    CHECK(run(f.L, "return CVariable.sizeof") == "84");
    CHECK(run(f.L, "return CVariable['.offsetof'].m_name") == "0");
    CHECK(run(f.L, "return CVariable['.offsetof'].m_intValue") == "40");
    CHECK(run(f.L, "return CVariable['.offsetof'].m_stringValue") == "52");
    CHECK(run(f.L, "return CVariable.usertype_m_intValue") == "Primitive<int>");
    CHECK(run(f.L, "return _G['LCharString<32>'].sizeof") == "32");
    CHECK(run(f.L, "return tostring(CVariableHash.sizeof)") == "nil");  // not established
    // get/set of a character array, directly.
    run(f.L, "EEex_GameState_SetGlobalString('T', 'abc')");
    CHECK(
        run(f.L,
            "local v = EEex_Variable_Find(EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables, "
            "'T') return v.m_name:get() .. '|' .. v.m_stringValue:get()") == "T|abc");
    CHECK(contains(
        run(f.L,
            "local v = EEex_Variable_Find(EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables, "
            "'T') v.m_name:set({})"),
        "string expected, got table"));
    // The name field is an embedded array: assigning it raises nothing but also changes nothing.
    // The integer field writes through.
    CHECK(
        run(f.L,
            "local v = EEex_Variable_Find(EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables, "
            "'T') v.m_intValue = 77 return v.m_intValue") == "77");
    // A name array that is full (32 characters, no terminator) reads back 32 characters, not more.
    std::memset(w.record(0), 'Z', 32);
    CHECK(
        run(f.L,
            "local v = EEex_Variable_Find(EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_variables, "
            "string.rep('Z', 32)) return #v.m_name:get()") == "32");
}

// ---- Tests: input mode, world screen, pause --------------------------------------------------

void test_input_mode(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    // Reads the unsigned 32-bit value: VALUE_NORMAL is 4294967295, not -1.
    w.set_mode(0xFFFFFFFFu);
    CHECK(run(f.L, "return EEex_GameState_GetInputMode()") == "4294967295");
    w.set_mode(0x0001016Eu);
    CHECK(run(f.L,
              "return EEex_GameState_GetInputMode() == "
              "EEex_GameState_InputMode.VALUE_FULL_CUTSCENE") == "true");
    // The constants (the ones the engine's own code uses, ADR-0020 A5).
    CHECK(run(f.L, "return EEex_GameState_InputMode.VALUE_LIGHT_CUTSCENE") == "196974");
    CHECK(run(f.L, "return EEex_GameState_InputMode.VALUE_NORMAL") == "4294967295");

    // SetInputMode calls the engine function on the embedded CGameSave.
    run(f.L, "EEex_GameState_SetInputMode(EEex_GameState_InputMode.VALUE_FULL_CUTSCENE)");
    CHECK(g_input_call.calls == 1 && g_input_call.mode == 0x0001016Eu);
    CHECK(g_input_call.save == w.save());
    run(f.L, "EEex_GameState_SetInputMode(EEex_GameState_InputMode.VALUE_NORMAL)");
    CHECK(g_input_call.mode == 0xFFFFFFFFu);
    run(f.L, "EEex_GameState_SetInputMode(-1)");  // a negative number wraps to the 32-bit width
    CHECK(g_input_call.mode == 0xFFFFFFFFu);
    run(f.L, "EEex_GameState_SetInputMode(true)");
    CHECK(g_input_call.mode == 1u);
    CHECK(contains(run(f.L, "EEex_GameState_SetInputMode(4294967296)"),
                   "invalid integer '4294967296' for integer argument #2 in function "
                   "'SetInputMode'; '[0-4294967295]' expected."));
    CHECK(contains(run(f.L, "EEex_GameState_SetInputMode('x')"),
                   "invalid type 'string' for integer argument #2 in function 'SetInputMode'; "
                   "'number' or 'boolean' expected."));
    // An explicit nil is an argument of type nil; a call with NO argument at all (here through the
    // method) is "missing".
    CHECK(contains(run(f.L, "EEex_GameState_SetInputMode()"),
                   "invalid type 'nil' for integer argument #2 in function 'SetInputMode'"));
    CHECK(contains(run(f.L,
                       "EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_gameSave.SetInputMode("
                       "EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_gameSave)"),
                   "integer argument #2 missing in function 'SetInputMode'"));
    const int calls = g_input_call.calls;
    // The raw field is read-only here: a store would bypass the engine's own mode change.
    CHECK(
        contains(run(f.L, "EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_gameSave.m_inputMode = 1"),
                 "not implemented"));
    CHECK(g_input_call.calls == calls);
}

void test_would_world_screen_process_input(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    struct Case {
        std::uint32_t mode;
        bool expected;
    };
    const Case cases[] = {
        {0xFFFFFFFFu, true},   // normal play
        {0x00000802u, true},   // pick party: has the key-input flag
        {0x00000001u, true},   // all-input flag only
        {0x00000800u, true},   // key-input flag only
        {0x00000182u, false},  // dialog, no control
        {0x00000502u, false},  // dialog, in control
        {0x00001000u, false},  // death
        {0x0001016Eu, false},  // full cut scene
        {0x0003016Eu, false},  // light cut scene
        {0x00000000u, false},
    };
    for (const Case& c : cases) {
        w.set_mode(c.mode);
        g_popup = 0;
        CHECK(run(f.L, "return EEex_GameState_WouldWorldScreenProcessInput()") ==
              (c.expected ? "true" : "false"));
        g_popup = 1;  // a modal popup wins over every mode
        CHECK(run(f.L, "return EEex_GameState_WouldWorldScreenProcessInput()") == "false");
    }
    // popupActive returns a REAL boolean (0 would be true in Lua).
    g_popup = 0;
    CHECK(
        run(f.L,
            "return type(EngineGlobals.popupActive()) .. tostring(EngineGlobals.popupActive())") ==
        "booleanfalse");
    g_popup = 7;
    CHECK(run(f.L, "return tostring(EngineGlobals.popupActive())") == "true");

    // The call graph is part of the contract: replaced globals are honoured.
    g_popup = 0;
    w.set_mode(0x00001000u);
    CHECK(run(f.L,
              "local o = EEex_GameState_GetInputMode EEex_GameState_GetInputMode = function() "
              "return 0x800 end "
              "local r = EEex_GameState_WouldWorldScreenProcessInput() EEex_GameState_GetInputMode "
              "= o return r") == "true");
    CHECK(run(f.L,
              "local o = EEex_Flags EEex_Flags = function() return 0x1000 end "
              "local r = EEex_GameState_WouldWorldScreenProcessInput() EEex_Flags = o return r") ==
          "true");
    CHECK(run(f.L,
              "local o = EEex_BAnd EEex_BAnd = function() return 0 end "
              "w = nil EEex_GameState_InputMode.VALUE_DEATH = 0x800 "
              "local r = EEex_GameState_WouldWorldScreenProcessInput() EEex_BAnd = o return r") ==
          "false");
}

void test_toggle_pause(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    // Defaults: visual true, send true, player 0, log true, host false (engine argument order).
    run(f.L, "EEex_GameState_TogglePause()");
    CHECK(g_pause.calls == 1 && g_pause.world == w.screen);
    CHECK(g_pause.args[0] == 1 && g_pause.args[1] == 1 && g_pause.args[2] == 0 &&
          g_pause.args[3] == 1 && g_pause.args[4] == 0);
    // Explicit values land in the right slots: (bLogPause, bVisualPause, bRequireHostUnpause,
    // nIdPlayerPause, bSendMessage) -> engine (visual, send, player, log, host).
    run(f.L, "EEex_GameState_TogglePause(false, false, true, 5, false)");
    CHECK(g_pause.args[0] == 0 && g_pause.args[1] == 0 && g_pause.args[2] == 5 &&
          g_pause.args[3] == 0 && g_pause.args[4] == 1);
    run(f.L, "EEex_GameState_TogglePause(nil, false)");  // a nil argument takes its default
    CHECK(g_pause.args[0] == 0 && g_pause.args[1] == 1 && g_pause.args[3] == 1);
    run(f.L, "EEex_GameState_TogglePause(true, true, false, -3, true)");
    CHECK(g_pause.args[2] == -3);
    CHECK(run(f.L, "return select('#', EEex_GameState_TogglePause())") == "0");
    // Argument errors name the function and the Lua stack index.
    const int calls = g_pause.calls;
    CHECK(contains(run(f.L, "EEex_GameState_TogglePause(true, true, true, 2147483648)"),
                   "invalid integer '2147483648' for integer argument #4 in function "
                   "'TogglePauseGame'; '[-2147483648-2147483647]' expected."));
    CHECK(contains(run(f.L, "EEex_GameState_TogglePause(true, true, true, 'a')"),
                   "invalid type 'string' for integer argument #4 in function 'TogglePauseGame'"));
    CHECK(g_pause.calls == calls);
    // Without a game (no world screen pointer) the chain raises, as upstream's.
    w.g_pBaldurChitin = nullptr;
    CHECK(contains(run(f.L, "EEex_GameState_TogglePause()"), "attempt to index"));
}

// ---- Tests: listeners
// ----------------------------------------------------------------------------

void test_listeners(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    // Initialized listeners wait for the hook, then run once, in order; a failing one is skipped.
    CHECK(run(f.L,
              "log = {} EEex_GameState_AddInitializedListener(function() log[#log + 1] = 'a' end) "
              "EEex_GameState_AddInitializedListener(function() error('boom') end) "
              "EEex_GameState_AddInitializedListener(function() log[#log + 1] = 'c' end) "
              "return #log") == "0");
    CHECK(run(f.L, "EEex_GameState_LuaHook_OnInitialized() return table.concat(log)") == "ac");
    // After that a new listener runs immediately, and is not stored.
    CHECK(run(f.L,
              "EEex_GameState_AddInitializedListener(function() log[#log + 1] = 'd' end) return "
              "table.concat(log)") == "acd");
    CHECK(run(f.L, "return #EEex_GameState_Private_InitializedListeners") == "0");
    CHECK(run(f.L, "return tostring(EEex_GameState_Private_AlreadyInitialized)") == "true");
    // Running the hook again does not repeat the old listeners.
    CHECK(run(f.L, "EEex_GameState_LuaHook_OnInitialized() return table.concat(log)") == "acd");

    // The other listeners can be registered but nothing fires them by itself.
    CHECK(run(f.L,
              "n = 0 for _, add in ipairs({EEex_GameState_AddDestroyedListener, "
              "EEex_GameState_AddShutdownListener, "
              "EEex_GameState_AddBeforeIncludesListener, EEex_GameState_AddAfterIncludesListener}) "
              "do "
              "add(function() n = n + 1 end) end return n") == "0");
    // The hook functions (called by engine hooks when they exist) run them, each protected.
    CHECK(run(f.L,
              "EEex_GameState_Hook_OnDestroyed() EEex_GameState_Hook_OnBeforeShutdown() "
              "EEex_GameState_Hook_OnBeforeIncludes() EEex_GameState_Hook_OnAfterIncludes() return "
              "n") == "4");
    CHECK(run(f.L,
              "EEex_GameState_AddDestroyedListener(function() error('x') end) "
              "EEex_GameState_Hook_OnDestroyed() return n") == "5");
    // Which global runs the listeners is part of the contract.
    CHECK(run(f.L,
              "local o = EEex_Utility_TryIgnore local c = 0 EEex_Utility_TryIgnore = function() c "
              "= c + 1 end "
              "EEex_GameState_Hook_OnDestroyed() EEex_Utility_TryIgnore = o return c") == "2");
}

void test_flags(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    CHECK(run(f.L, "return EEex_Flags({})") == "0");
    CHECK(run(f.L, "return EEex_Flags({1, 2, 8})") == "11");
    CHECK(run(f.L, "return EEex_Flags({0x800, 0x800, 0x1})") == "2049");
    CHECK(run(f.L, "return EEex_Flags({1, nil, 4})") == "1");  // ipairs stops at the first hole
    CHECK(
        run(f.L,
            "local o = EEex_BOr local c = 0 EEex_BOr = function(a, b) c = c + 1 return o(a, b) end "
            "EEex_Flags({1, 2, 4}) EEex_BOr = o return c") == "3");
    CHECK(contains(run(f.L, "EEex_Flags(nil)"), "bad argument"));
}

void test_registration_needs_the_types() {
    // The types the natives extend (CGameSave, LCharString<32>, EEex_CScreenWorld, CVariableHash)
    // are in the SHARED list, so registration succeeds with only the shared types. (The bridge
    // still registers the natives only for a known build, lua_hooks.cpp.)
    World w(kIwd);
    Api api = eeex_test::real_lua_api();
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    lua_settop(L, 0);
    CHECK(eeex::lua::register_natives(api, L).ok);
    const auto types = eeex::userdata::register_types(api, L, eeex::layout::kArm64);
    CHECK(types.ok);
    eeex::gamestate::Engine engine = fake_engine();
    const auto state = eeex::gamestate::register_gamestate(api, L, engine);
    CHECK(state.ok && state.stack_restored);
    // An incomplete engine table is refused up front.
    eeex::gamestate::Engine incomplete = engine;
    incomplete.find_key = nullptr;
    const auto refused = eeex::gamestate::register_gamestate(api, L, incomplete);
    CHECK(!refused.ok && refused.stack_restored);
    lua_close(L);

    // With NO types registered at all the registration fails cleanly with a message.
    lua_State* L2 = luaL_newstate();
    luaL_requiref(L2, "_G", luaopen_base, 1);
    lua_settop(L2, 0);
    CHECK(eeex::lua::register_natives(api, L2).ok);
    const auto bare = eeex::gamestate::register_gamestate(api, L2, engine);
    CHECK(!bare.ok && bare.stack_restored);
    CHECK(std::string(bare.message).find("not registered") != std::string::npos);
    lua_close(L2);
}

}  // namespace

int main() {
    for (const Offsets* o : {&kIwd, &kPst}) {
        std::printf("build %s\n", o->name);
        test_global_variables(*o);
        test_variable_userdata_surface(*o);
        test_input_mode(*o);
        test_would_world_screen_process_input(*o);
        test_toggle_pause(*o);
        test_listeners(*o);
        test_flags(*o);
    }
    test_registration_needs_the_types();
    return TEST_MAIN_RETURN();
}

// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for EEex_Area_GetVisible and the userdata chain behind it (ADR-0015):
//   EngineGlobals.g_pBaldurChitin -> m_pObjectGame -> m_gameAreas:get(m_visibleArea)
//
// HOW THE ENGINE IS FAKED
//   Each fake object is a zeroed byte buffer. The tests write pointers and bytes at the byte
//   offsets of ADR-0013 facts 4-6 (spelled out here as literals, deliberately NOT read from
//   engine_layout.h: if someone edits a number in the table, a test must fail). The host is a
//   64-bit little-endian machine like the device. What these tests CANNOT show is that the offsets
//   are right for the real games: that is static analysis plus the device run recorded in ADR-0015.
//   They run against a real Lua 5.2 through the same Api table the device uses, and execute the
//   REAL embedded source lua/EEex_Area.lua.
#include <cstddef>
#include <cstdint>
#include <cstdio>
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
#include "lua_natives.h"
#include "lua_userdata.h"
#include "real_api.h"

using eeex::lua::Api;

namespace {

/// The per-build offsets of ADR-0013 facts 4-6, as literals.
struct Offsets {
    const char* name;
    std::size_t chitin_game;  // CBaldurChitin::m_pObjectGame
    std::size_t visible;      // CInfGame::m_visibleArea
    std::size_t areas;        // CInfGame::m_gameAreas
    const eeex::layout::Build* build;
};
const Offsets kIwd{"iwd", 0x10d8, 0x6590, 0x6598, &eeex::layout::kBuilds[0]};
const Offsets kPst{"pst", 0x10f8, 0xa178, 0xa180, &eeex::layout::kBuilds[1]};

/// A fake engine of one build: the chitin object, the game object, 12 areas and the engine's
/// `g_pBaldurChitin` variable.
struct World {
    const Offsets& at;
    alignas(16) unsigned char chitin[0x2000] = {};
    alignas(16) unsigned char game[0xb000] = {};
    alignas(16) unsigned char area[12][16] = {};
    void* g_pBaldurChitin = nullptr;

    explicit World(const Offsets& offsets) : at(offsets) {}
    void put(unsigned char* base, std::size_t offset, const void* pointer) {
        std::memcpy(base + offset, &pointer, sizeof pointer);
    }
    void connect() {
        g_pBaldurChitin = chitin;
        put(chitin, at.chitin_game, game);
        for (std::size_t i = 0; i < 12; ++i) put(game, at.areas + 8 * i, area[i]);
    }
};

std::string number_of(const void* p) {
    char text[32];
    std::snprintf(text, sizeof text, "%.0f",
                  static_cast<double>(reinterpret_cast<std::uintptr_t>(p)));
    return text;
}

lua_State* new_state() {
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "table", luaopen_table, 1);
    lua_settop(L, 0);
    return L;
}

std::string run(lua_State* L, const std::string& source) {
    const int top = lua_gettop(L);
    if (luaL_loadstring(L, source.c_str()) != 0 || lua_pcall(L, 0, 1, 0) != 0) {
        std::string message = std::string("ERR: ") + lua_tostring(L, -1);
        lua_settop(L, top);
        return message;
    }
    const char* text = lua_tostring(L, -1);
    std::string out = text != nullptr ? text : "<non-string>";
    lua_settop(L, top);
    return out;
}

/// Registers the types of `world`'s build with the static variable pointing at the fake engine's
/// `g_pBaldurChitin`, then loads the real EEex_Area.lua.
struct Fixture {
    lua_State* L = new_state();
    Api api = eeex_test::real_lua_api();
    eeex::userdata::Global globals[1];
    explicit Fixture(World& world, bool with_globals = true) {
        globals[0] = {"EngineGlobals", "g_pBaldurChitin", &world.g_pBaldurChitin,
                      "EEex_CBaldurChitin", "Pointer<EEex_CBaldurChitin>"};
        CHECK(eeex::lua::register_natives(api, L).ok);
        eeex::userdata::TypeSet set = world.at.build->types;
        if (with_globals) {
            set.globals = globals;
            set.global_count = 1;
        }
        const auto result = eeex::userdata::register_types(api, L, set);
        CHECK(result.ok && result.stack_restored);
        std::ifstream file(EEEX_AREA_LUA);
        CHECK(file.good());
        std::stringstream text;
        text << file.rdbuf();
        CHECK(luaL_loadbuffer(L, text.str().data(), text.str().size(), "EEex_Area.lua") == 0);
        CHECK(lua_pcall(L, 0, 0, 0) == 0);
    }
    ~Fixture() { lua_close(L); }
};

/// True when the Lua expression `ud_expr` is a userdata whose address is `p`. The comparison is
/// done in Lua because tostring() keeps only 14 significant digits: it cannot carry an address.
bool is_ptr(lua_State* L, const std::string& ud_expr, const void* p) {
    return run(L, "return tostring(EEex_UDToPtr(" + ud_expr + ") == " + number_of(p) + ")") ==
           "true";
}

bool contains(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

void test_get_visible_for(const Offsets& offsets) {
    World world(offsets);
    world.connect();
    Fixture f(world);
    const int top = lua_gettop(f.L);

    // Every visible index selects its own area (a wrong offset or a wrong stride fails here).
    for (unsigned i = 0; i < 12; ++i) {
        world.game[offsets.visible] = static_cast<unsigned char>(i);
        CHECK(is_ptr(f.L, "EEex_Area_GetVisible()", world.area[i]));
    }
    // The area is a typed userdata with the opaque CGameArea metatable.
    CHECK(run(f.L, "return tostring(getmetatable(EEex_Area_GetVisible()) == CGameArea)") == "true");

    // An empty slot is nil; so is any index beyond the 12 slots, up to the largest byte
    // (upstream's Array::get returns a null pointer there instead of failing).
    world.put(world.game, offsets.areas + 8 * 5, nullptr);
    world.game[offsets.visible] = 5;
    CHECK(run(f.L, "return tostring(EEex_Area_GetVisible())") == "nil");
    for (unsigned i : {12u, 13u, 200u, 255u}) {
        world.game[offsets.visible] = static_cast<unsigned char>(i);
        CHECK(run(f.L, "return tostring(EEex_Area_GetVisible())") == "nil");
    }

    // No null checks, as upstream: a missing game object is a Lua error from indexing nil.
    world.put(world.chitin, offsets.chitin_game, nullptr);
    CHECK(contains(run(f.L, "return EEex_Area_GetVisible()"), "attempt to index local 'game'"));
    // ... and so is a missing chitin object (the engine has not created it yet).
    world.g_pBaldurChitin = nullptr;
    CHECK(contains(run(f.L, "return EEex_Area_GetVisible()"),
                   "attempt to index field 'g_pBaldurChitin'"));
    // The variable is read at EVERY access: once the engine fills it the same call works.
    world.connect();
    world.game[offsets.visible] = 2;
    CHECK(is_ptr(f.L, "EEex_Area_GetVisible()", world.area[2]));

    // Globals are looked up at call time: a mod that replaces EngineGlobals is honoured.
    CHECK(run(f.L,
              "local saved = EngineGlobals "
              "EngineGlobals = nil "
              "local ok = pcall(EEex_Area_GetVisible) "
              "EngineGlobals = saved "
              "return tostring(ok)") == "false");
    CHECK(lua_gettop(f.L) == top);
}

void test_fields_and_wrappers(const Offsets& offsets) {
    World world(offsets);
    world.connect();
    Fixture f(world);
    const int top = lua_gettop(f.L);

    // Constants, from the class tables.
    CHECK(run(f.L, "return EEex_CInfGame['.offsetof'].m_visibleArea") ==
          std::to_string(offsets.visible));
    CHECK(run(f.L, "return EEex_CInfGame['.offsetof'].m_gameAreas") ==
          std::to_string(offsets.areas));
    CHECK(run(f.L, "return EEex_CBaldurChitin['.offsetof'].m_pObjectGame") ==
          std::to_string(offsets.chitin_game));
    CHECK(run(f.L, "return EEex_CInfGame.usertype_m_gameAreas") == "Array<CGameArea*,12>");
    CHECK(run(f.L, "return EEex_CInfGame.usertype_m_visibleArea") == "Primitive<__int8>");
    CHECK(run(f.L, "return EEex_CBaldurChitin.usertype_m_pObjectGame") == "EEex_CInfGame");
    CHECK(run(f.L, "return _G['Array<CGameArea*,12>'].size") == "12");
    CHECK(run(f.L, "return _G['Array<CGameArea*,12>'].lastIndex") == "11");
    CHECK(run(f.L, "return _G['Array<CGameArea*,12>'].sizeof") == "96");
    // sizeof of the big engine classes is not established: absent, never guessed.
    CHECK(run(f.L, "return tostring(EEex_CInfGame.sizeof)") == "nil");
    CHECK(run(f.L, "return tostring(EEex_CBaldurChitin.sizeof)") == "nil");

    // m_visibleArea: read, write, range.
    world.game[offsets.visible] = 7;
    const std::string game = "EngineGlobals.g_pBaldurChitin.m_pObjectGame";
    CHECK(run(f.L, "return " + game + ".m_visibleArea") == "7");
    CHECK(run(f.L, game + ".m_visibleArea = 3 return " + game + ".m_visibleArea") == "3");
    CHECK(world.game[offsets.visible] == 3);
    // An unsigned byte accepts a negative number as its wrapped value (upstream's setter does).
    CHECK(run(f.L, game + ".m_visibleArea = -1 return " + game + ".m_visibleArea") == "255");
    CHECK(run(f.L, game + ".m_visibleArea = true return " + game + ".m_visibleArea") == "1");
    CHECK(contains(run(f.L, game + ".m_visibleArea = 256"),
                   "invalid integer '256' in integer variable setter 'm_visibleArea'; "
                   "'[0-255]' expected."));
    CHECK(contains(run(f.L, game + ".m_visibleArea = 'x'"),
                   "invalid type 'string' in integer variable setter 'm_visibleArea'"));
    CHECK(world.game[offsets.visible] == 1);

    // reference_m_visibleArea is a Primitive<__int8> AT the byte; its `value` is a SIGNED byte.
    world.game[offsets.visible] = 200;
    CHECK(run(f.L, "return " + game + ".reference_m_visibleArea.value") == "-56");
    CHECK(run(f.L, "return EEex_UDToPtr(" + game +
                       ".reference_m_visibleArea) - "
                       "EEex_UDToPtr(" +
                       game + ")") == std::to_string(offsets.visible));

    // m_gameAreas is a sub-object at the field's address and is read-only (a write is stored on
    // the userdata like any unknown name, never in the engine's memory).
    CHECK(run(f.L, "return EEex_UDToPtr(" + game + ".m_gameAreas) - EEex_UDToPtr(" + game + ")") ==
          std::to_string(offsets.areas));
    void* before = nullptr;
    std::memcpy(&before, world.game + offsets.areas, sizeof before);
    CHECK(run(f.L, game + ".m_gameAreas = nil return tostring(" + game + ".m_gameAreas ~= nil)") ==
          "true");
    void* after = nullptr;
    std::memcpy(&after, world.game + offsets.areas, sizeof after);
    CHECK(before == after);
    CHECK(run(f.L, "return tostring(" + game + ".reference_m_gameAreas)") == "nil");

    // Chain through the wrappers: reference_m_pObjectGame is a Pointer<EEex_CInfGame> AT the field.
    CHECK(
        is_ptr(f.L, "EngineGlobals.g_pBaldurChitin.reference_m_pObjectGame.reference", world.game));
    CHECK(is_ptr(f.L, "EngineGlobals.reference_g_pBaldurChitin.reference", world.chitin));
    CHECK(is_ptr(f.L, "EngineGlobals.reference_g_pBaldurChitin", &world.g_pBaldurChitin));

    // Writing the static variable stores (or clears) the engine's pointer, as upstream's setter.
    CHECK(
        run(f.L,
            "EngineGlobals.g_pBaldurChitin = nil return tostring(EngineGlobals.g_pBaldurChitin)") ==
        "nil");
    CHECK(world.g_pBaldurChitin == nullptr);
    world.connect();
    CHECK(run(f.L,
              "local c = EngineGlobals.g_pBaldurChitin EngineGlobals.g_pBaldurChitin = nil "
              "EngineGlobals.g_pBaldurChitin = c return 'restored'") == "restored");
    CHECK(is_ptr(f.L, "EngineGlobals.g_pBaldurChitin", world.chitin));
    CHECK(run(f.L, "return tostring(EngineGlobals.nonexistent)") == "nil");
    CHECK(run(f.L, "EngineGlobals.other = 5 return EngineGlobals.other") == "5");
    CHECK(lua_gettop(f.L) == top);
}

void test_array_methods(const Offsets& offsets) {
    World world(offsets);
    world.connect();
    Fixture f(world);
    const std::string areas = "EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_gameAreas";

    CHECK(is_ptr(f.L, areas + ":get(4)", world.area[4]));
    CHECK(run(f.L, "return tostring(" + areas + ":get(12))") == "nil");
    CHECK(run(f.L, "return tostring(" + areas + ":get(-1))") == "nil");  // huge as size_t
    CHECK(is_ptr(f.L, areas + ":get(true)", world.area[1]));
    CHECK(is_ptr(f.L, areas + ":get(2.9)", world.area[2]));
    CHECK(
        contains(run(f.L, "return " + areas + ":get()"),
                 "integer argument #2 missing in function 'get'; 'number' or 'boolean' expected."));
    CHECK(contains(run(f.L, "return " + areas + ":get('x')"),
                   "invalid type 'string' for integer argument #2 in function 'get'"));
    CHECK(
        contains(run(f.L, "return " + areas + ":getReference({})"), "in function 'getReference'"));
    CHECK(contains(run(f.L, "return _G['Array<CGameArea*,12>'].get(nil, 1)"),
                   "invalid 'self' in calling function 'get'"));

    // getReference points AT the slot (element address), nil beyond the array.
    CHECK(run(f.L, "return EEex_UDToPtr(" + areas + ":getReference(3)) - EEex_UDToPtr(" + areas +
                       ")") == "24");
    CHECK(run(f.L, "return tostring(" + areas + ":getReference(12))") == "nil");
    CHECK(is_ptr(f.L, areas + ":getReference(3).reference", world.area[3]));

    // set stores the box content of a userdata; null for anything else; ignored beyond the array.
    CHECK(run(f.L, areas + ":set(2, " + areas + ":get(9)) return 'ok'") == "ok");
    CHECK(is_ptr(f.L, areas + ":get(2)", world.area[9]));
    CHECK(run(f.L, areas + ":set(2, nil) return tostring(" + areas + ":get(2))") == "nil");
    void* slot12 = nullptr;
    std::memcpy(&slot12, world.game + offsets.areas + 96, sizeof slot12);
    CHECK(run(f.L, areas + ":set(12, " + areas + ":get(9)) return 'ok'") == "ok");
    void* after = nullptr;
    std::memcpy(&after, world.game + offsets.areas + 96, sizeof after);
    CHECK(slot12 == after);  // the byte after the array was not touched
    // A userdata EEex did not create is refused (the one deliberate difference, ADR-0014 decision
    // 7).
    lua_newuserdata(f.L, 16);
    lua_setglobal(f.L, "foreign");
    CHECK(contains(run(f.L, areas + ":set(1, foreign)"),
                   "bad value for 'set' (userdata not created by EEex or the engine)"));
}

void test_unknown_build_has_no_chain() {
    // An unknown build registers only the shared types and no static variable: nothing of another
    // build's layout can leak in, and the call fails with Lua's own message.
    World world(kIwd);
    world.connect();
    lua_State* L = new_state();
    const Api api = eeex_test::real_lua_api();
    CHECK(eeex::lua::register_natives(api, L).ok);
    CHECK(eeex::userdata::register_types(api, L, eeex::layout::kArm64).ok);
    CHECK(run(L, "return tostring(EngineGlobals)") == "nil");
    CHECK(run(L, "return tostring(EEex_CInfGame)") == "nil");
    CHECK(contains(run(L, "return EEex_PtrToUD(" + number_of(world.game) + ", 'EEex_CInfGame')"),
                   "userdata type 'EEex_CInfGame' is not available on this build"));
    lua_close(L);
}

void test_builds_differ_and_are_distinct() {
    // Every offset differs between the two builds (ADR-0013 fact 9): a table shared by both
    // would be wrong for one. The ids are distinct and well-formed lowercase hex of 20 bytes.
    CHECK(std::strlen(eeex::layout::kBuilds[0].build_id) == 40);
    CHECK(std::strlen(eeex::layout::kBuilds[1].build_id) == 40);
    CHECK(std::strcmp(eeex::layout::kBuilds[0].build_id, eeex::layout::kBuilds[1].build_id) != 0);
    for (const auto& build : eeex::layout::kBuilds) {
        for (const char* c = build.build_id; *c != '\0'; ++c) {
            CHECK((*c >= '0' && *c <= '9') || (*c >= 'a' && *c <= 'f'));
        }
    }
}

}  // namespace

int main() {
    for (const Offsets* offsets : {&kIwd, &kPst}) {
        test_get_visible_for(*offsets);
        test_fields_and_wrappers(*offsets);
        test_array_methods(*offsets);
    }
    test_unknown_build_has_no_chain();
    test_builds_differ_and_are_distinct();
    return TEST_MAIN_RETURN();
}

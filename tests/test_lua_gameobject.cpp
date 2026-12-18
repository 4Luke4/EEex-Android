// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for EEex_GameObject_Get, EEex_GameObject_CastUserType/CastUT, EEex_RunWithStack,
// CGameObjectArray.GetShare, CGameObjectType and EEex_PointerSize (ADR-0017), and for
// EEex_GameObject_GetUnderCursor/GetUnderCursorID and the alias EEex_EngineGlobal_CBaldurChitin
// (ADR-0018).
//
// HOW THE ENGINE IS FAKED
//   * `fake_get_share` stands in for the engine's static `CGameObjectArray::GetShare`: it clears
//     `*out`, answers 3 for id -1, 0 plus an object for the ids in `g_objects`, and 2 otherwise.
//   * A fake game object is a zeroed byte buffer whose byte at +8 is its `CGameObjectType` and
//     (for the area test) whose area has a 32-bit `m_iPicked` at +0x240. The numbers are literals
//     here on purpose, NOT read from engine_layout.h: editing the table must make a test fail.
//   The tests run the REAL embedded sources lua/EEex_Support.lua and lua/EEex_GameObject.lua in a
//   real Lua 5.2 through the same Api table the device uses. What they cannot show is that the
//   real engine behaves like the fake: that is the device run recorded in ADR-0017.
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

// ---- The fake engine ---------------------------------------------------------------------------

struct FakeObject {
    std::int32_t id;
    unsigned char bytes[0x300];  // [8] = object type
};
FakeObject g_objects[20] = {};
std::size_t g_object_count = 0;
int g_calls = 0;
std::int32_t g_last_id = 0;

std::uint8_t fake_get_share(std::int32_t id, void** out) {
    ++g_calls;
    g_last_id = id;
    *out = nullptr;
    if (id == -1) return 3;
    for (std::size_t i = 0; i < g_object_count; ++i) {
        if (g_objects[i].id == id) {
            *out = g_objects[i].bytes;
            return 0;
        }
    }
    return 2;
}

void add_object(std::int32_t id, unsigned char type) {
    FakeObject& o = g_objects[g_object_count++];
    o.id = id;
    std::memset(o.bytes, 0, sizeof o.bytes);
    o.bytes[8] = type;
}

std::string g_printed;
void capture(const char* text) {
    g_printed += text;
    g_printed += '\n';
}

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
    explicit Fixture(const eeex::layout::Build& build, bool objects = true) {
        g_object_count = 0;
        g_calls = 0;
        g_printed.clear();
        L = luaL_newstate();
        luaL_requiref(L, "_G", luaopen_base, 1);
        luaL_requiref(L, "string", luaopen_string, 1);
        luaL_requiref(L, "table", luaopen_table, 1);
        luaL_requiref(L, "debug", luaopen_debug, 1);
        lua_settop(L, 0);
        eeex::lua::set_print_sink(&capture);
        CHECK(eeex::lua::register_natives(api, L).ok);
        const auto types = eeex::userdata::register_types(api, L, build.types);
        CHECK(types.ok && types.stack_restored);
        if (objects) {
            const auto result = eeex::userdata::register_game_objects(api, L, &fake_get_share);
            CHECK(result.ok && result.stack_restored);
        }
        load_file(L, EEEX_SUPPORT_LUA, "EEex_Support.lua");
        load_file(L, EEEX_GAMEOBJECT_LUA, "EEex_GameObject.lua");
        load_file(L, EEEX_USERDATA_GLOBALS_LUA, "EEex_UserDataGlobals.lua");
    }
    ~Fixture() { lua_close(L); }
};

/// The class name of the userdata returned by `expr` (its metatable's global name).
std::string class_of(lua_State* L, const std::string& expr) {
    return run(L,
               "local o = " + expr +
                   " if o == nil then return 'nil' end "
                   "for _, name in ipairs({'CGameObject','CGameAIArea','CGameAIBase','CGameAIGame',"
                   "'CGameContainer','CGameDoor','CGameFireball3d','CGameSound','CGameSpawning',"
                   "'CGameSprite','CGameStatic','CGameTemporal','CGameTiledObject','CGameTrigger',"
                   "'CObjectMarker'}) do if getmetatable(o) == _G[name] then return name end end "
                   "return 'other'");
}

// ---- Tests
// ---------------------------------------------------------------------------------------

void test_get_casts_every_type(const eeex::layout::Build& build) {
    Fixture f(build);
    // The enum values and class names of ADR-0017 fact A2 / upstream's table, as literals.
    const struct {
        unsigned char type;
        const char* cls;
    } table[] = {
        {1, "CGameAIBase"},       {16, "CGameSound"},    {17, "CGameContainer"},
        {32, "CGameSpawning"},    {33, "CGameDoor"},     {48, "CGameStatic"},
        {49, "CGameSprite"},      {64, "CObjectMarker"}, {65, "CGameTrigger"},
        {81, "CGameTiledObject"}, {96, "CGameTemporal"}, {97, "CGameAIArea"},
        {112, "CGameFireball3d"}, {113, "CGameAIGame"},
    };
    std::int32_t id = 100;
    for (const auto& row : table) {
        add_object(id, row.type);
        CHECK(class_of(f.L, "EEex_GameObject_Get(" + std::to_string(id) + ")") == row.cls);
        // The userdata really is the object (address and the one inherited field).
        CHECK(run(f.L, "return EEex_GameObject_Get(" + std::to_string(id) + ").m_objectType") ==
              std::to_string(row.type));
        ++id;
    }
    // Type NONE (0) and a byte that is no enum value are returned UNCAST (a plain CGameObject).
    add_object(200, 0);
    add_object(201, 0x50);
    CHECK(class_of(f.L, "EEex_GameObject_Get(200)") == "CGameObject");
    CHECK(class_of(f.L, "EEex_GameObject_Get(201)") == "CGameObject");
    // Invalid ids are nil: -1 (status 3), unknown (status 2).
    CHECK(run(f.L, "return tostring(EEex_GameObject_Get(-1))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_GameObject_Get(999))") == "nil");
    CHECK(g_last_id == 999);
    CHECK(run(f.L, "return tostring(EEex_GameObject_CastUserType(nil))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_GameObject_CastUT == EEex_GameObject_CastUserType)") ==
          "true");
}

void test_no_global_leak(const eeex::layout::Build& build) {
    Fixture f(build);
    add_object(5, 49);
    // Upstream leaks a global `ptr`; here no global is created or changed (named difference).
    CHECK(run(f.L, "ptr = 'mine' EEex_GameObject_Get(5) return ptr") == "mine");
    CHECK(
        run(f.L, "ptr = nil EEex_GameObject_Get(5) EEex_GameObject_Get(-1) return tostring(ptr)") ==
        "nil");
    // And the set of globals is unchanged by a call.
    CHECK(run(f.L,
              "local before = {} for k in pairs(_G) do before[k] = true end "
              "EEex_GameObject_Get(5) "
              "for k in pairs(_G) do if not before[k] then return 'new global ' .. k end end "
              "return 'ok'") == "ok");
}

void test_error_swallowing_and_globals(const eeex::layout::Build& build) {
    Fixture f(build);
    add_object(5, 49);
    // A failing GetShare is swallowed by RunWithStack: Get returns nil, and the message is logged.
    g_printed.clear();
    CHECK(run(f.L,
              "local saved = CGameObjectArray.GetShare "
              "CGameObjectArray.GetShare = function() error('boom') end "
              "local r = tostring(EEex_GameObject_Get(5)) "
              "CGameObjectArray.GetShare = saved "
              "return r") == "nil");
    CHECK(contains(g_printed, "EEex_RunWithStack() - "));
    CHECK(contains(g_printed, "boom"));
    CHECK(contains(g_printed, "stack traceback:"));
    // The engine binding's own argument errors are swallowed the same way (a string id).
    g_printed.clear();
    CHECK(run(f.L, "return tostring(EEex_GameObject_Get('x'))") == "nil");
    CHECK(contains(g_printed, "invalid type 'string' for integer argument #1"));
    // Get calls the ALIAS global at call time: replacing it is honoured ...
    CHECK(run(f.L,
              "local saved = EEex_GameObject_CastUT "
              "EEex_GameObject_CastUT = function(o) return 'replaced' end "
              "local r = EEex_GameObject_Get(5) "
              "EEex_GameObject_CastUT = saved "
              "return r") == "replaced");
    // ... while replacing CastUserType (the alias's target) is not: the alias keeps the original.
    CHECK(class_of(f.L,
                   "(function() local saved = EEex_GameObject_CastUserType "
                   "EEex_GameObject_CastUserType = function() return 'x' end "
                   "local r = EEex_GameObject_Get(5) "
                   "EEex_GameObject_CastUserType = saved return r end)()") == "CGameSprite");
}

void test_get_share_arguments(const eeex::layout::Build& build) {
    Fixture f(build);
    add_object(1, 49);
    add_object(2, 33);
    const std::string prelude =
        "local mem = EEex_Malloc(8) local p = EEex_PtrToUD(mem, 'Pointer<CGameObject>') ";
    // Result code and the object stored through the pointer.
    CHECK(run(f.L, prelude + "return CGameObjectArray.GetShare(1, p)") == "0");
    CHECK(run(f.L, prelude + "return CGameObjectArray.GetShare(-1, p)") == "3");
    CHECK(run(f.L, prelude + "return CGameObjectArray.GetShare(77, p)") == "2");
    // A boolean is an integer, as in upstream's binding; a fraction truncates.
    CHECK(run(f.L, prelude + "return CGameObjectArray.GetShare(true, p)") == "0");
    CHECK(g_last_id == 1);
    CHECK(run(f.L, prelude + "return CGameObjectArray.GetShare(2.9, p)") == "0");
    CHECK(g_last_id == 2);
    // The 32-bit range is enforced for argument 1.
    CHECK(run(f.L, prelude + "return CGameObjectArray.GetShare(2147483647, p)") == "2");
    CHECK(run(f.L, prelude + "return CGameObjectArray.GetShare(-2147483648, p)") == "2");
    const int calls = g_calls;
    CHECK(contains(run(f.L, prelude + "return CGameObjectArray.GetShare(2147483648, p)"),
                   "invalid integer"));
    CHECK(contains(run(f.L, prelude + "return CGameObjectArray.GetShare(-2147483649.7, p)"),
                   "invalid integer '-2147483649' for integer argument #1 in function 'GetShare'"));
    CHECK(contains(run(f.L, prelude + "return CGameObjectArray.GetShare(nil, p)"),
                   "invalid type 'nil' for integer argument #1"));
    CHECK(contains(run(f.L, "return CGameObjectArray.GetShare()"),
                   "integer argument #1 missing in function 'GetShare'"));
    // Argument 2 must be a pointer userdata: a number, nil, a missing argument or a null box would
    // make the engine write through NULL (upstream crashes); here they are Lua errors, and the
    // engine is NOT called.
    CHECK(contains(run(f.L, "return CGameObjectArray.GetShare(1, 5)"), "bad argument #2"));
    CHECK(contains(run(f.L, "return CGameObjectArray.GetShare(1)"), "bad argument #2"));
    CHECK(contains(run(f.L, "return CGameObjectArray.GetShare(1, nil)"), "bad argument #2"));
    CHECK(g_calls == calls);  // none of the refused calls reached the engine
}

void test_run_with_stack(const eeex::layout::Build& build) {
    Fixture f(build);
    // The block has the requested size, the callback gets its address, nothing is returned.
    CHECK(run(f.L,
              "local seen "
              "local n = select('#', EEex_RunWithStack(16, function(mem) "
              "  EEex_Write32(mem, 7) EEex_Write32(mem + 12, 9) seen = EEex_Read32(mem) + "
              "EEex_Read32(mem + 12) end)) "
              "return seen .. ':' .. n") == "16:0");
    // Sizes (ADR-0017 fact 3): a fraction is truncated, a negative size is a Lua error that is NOT
    // swallowed (it happens before the protected call), and a non-number size acts as 0.
    CHECK(run(f.L, "local a EEex_RunWithStack(2.9, function(m) a = m end) return type(a)") ==
          "number");
    CHECK(contains(run(f.L, "EEex_RunWithStack(-5, function() end)"), "ERR:"));
    CHECK(run(f.L, "local a EEex_RunWithStack('x', function(m) a = m end) return type(a)") ==
          "number");
    // The block is released exactly once on a normal return AND when the callback raises.
    CHECK(run(f.L,
              "local real, freed = EEex_Free, 0 "
              "EEex_Free = function(p) freed = freed + 1 return real(p) end "
              "EEex_RunWithStack(8, function() end) "
              "EEex_RunWithStack(8, function() error('x') end) "
              "EEex_Free = real return freed") == "2");
    // An error inside is swallowed, logged, and the call returns normally.
    g_printed.clear();
    CHECK(run(f.L, "EEex_RunWithStack(8, function() error('inner') end) return 'returned'") ==
          "returned");
    CHECK(contains(g_printed, "inner"));
    // debug.traceback is looked up when the call is made (a mod's replacement is honoured).
    g_printed.clear();
    CHECK(run(f.L,
              "local saved = debug.traceback "
              "debug.traceback = function(e) return 'TB:' .. tostring(e) end "
              "EEex_RunWithStack(8, function() error('x', 0) end) "
              "debug.traceback = saved return 'ok'") == "ok");
    CHECK(contains(g_printed, "TB:x"));
}

void test_constants_and_fields(const eeex::layout::Build& build) {
    Fixture f(build);
    CHECK(run(f.L, "return EEex_PointerSize") == std::to_string(sizeof(void*)));
    const struct {
        const char* name;
        int value;
    } enumeration[] = {{"NONE", 0},       {"AIBASE", 1},        {"SOUND", 16},
                       {"CONTAINER", 17}, {"SPAWNING", 32},     {"DOOR", 33},
                       {"STATIC", 48},    {"SPRITE", 49},       {"OBJECT_MARKER", 64},
                       {"TRIGGER", 65},   {"TILED_OBJECT", 81}, {"TEMPORAL", 96},
                       {"AREA_AI", 97},   {"FIREBALL", 112},    {"GAME_AI", 113}};
    for (const auto& e : enumeration) {
        CHECK(run(f.L, std::string("return CGameObjectType.") + e.name) == std::to_string(e.value));
    }
    // Field offsets (ADR-0017 facts A1 and A3), identical in both builds.
    CHECK(run(f.L, "return CGameObject['.offsetof'].m_objectType") == "8");
    CHECK(run(f.L, "return CGameSprite['.offsetof'].m_objectType") == "8");
    CHECK(run(f.L, "return CGameArea['.offsetof'].m_iPicked") == "576");  // 0x240
    CHECK(run(f.L, "return CGameArea.usertype_m_iPicked") == "Primitive<int>");
    // A signed-byte read of the type and a 32-bit read of m_iPicked, through real userdata.
    static unsigned char object[0x20] = {};
    static unsigned char area[0x300] = {};
    object[8] = 113;
    const std::int32_t picked = -2;
    std::memcpy(area + 0x240, &picked, sizeof picked);
    double object_ptr = 0, area_ptr = 0;
    CHECK(eeex::lua::pointer_to_number(object, object_ptr));
    CHECK(eeex::lua::pointer_to_number(area, area_ptr));
    char text[96];
    std::snprintf(text, sizeof text, "return EEex_PtrToUD(%.0f, 'CGameObject').m_objectType",
                  object_ptr);
    CHECK(run(f.L, text) == "113");
    std::snprintf(text, sizeof text, "return EEex_PtrToUD(%.0f, 'CGameArea').m_iPicked", area_ptr);
    CHECK(run(f.L, text) == "-2");
}

void test_unregistered_without_engine_function(const eeex::layout::Build& build) {
    // An unknown build or an unresolved GetShare registers no game-object bindings: Get RAISES a
    // clear error (not nil, which would look like an invalid id; ADR-0017 decision 5).
    Fixture f(build, /*objects=*/false);
    CHECK(run(f.L, "return tostring(CGameObjectArray)") == "nil");
    CHECK(contains(run(f.L, "return EEex_GameObject_Get(1)"),
                   "the game-object bindings are not available on this game build"));
}

void test_rejects_incomplete_registration() {
    lua_State* L = luaL_newstate();
    Api api = eeex_test::real_lua_api();
    CHECK(eeex::lua::register_natives(api, L).ok);
    CHECK(!eeex::userdata::register_game_objects(api, L, nullptr).ok);
    lua_close(L);
}

// ---- The object under the cursor (ADR-0018) ---------------------------------------------------

/// Per-build offsets of ADR-0013 facts 4-6, as LITERALS (not read from engine_layout.h).
struct ChainOffsets {
    std::size_t chitin_game, visible, areas;
};
const ChainOffsets kIwdChain{0x10d8, 0x6590, 0x6598};
const ChainOffsets kPstChain{0x10f8, 0xa178, 0xa180};

/// A fake engine: application object -> game object -> 12 areas (0x300 bytes, `m_iPicked` at
/// +0x240) plus the engine's `g_pBaldurChitin` variable.
struct Chain {
    ChainOffsets at;
    alignas(16) unsigned char chitin[0x2000] = {};
    alignas(16) unsigned char game[0xb000] = {};
    alignas(16) unsigned char area[12][0x300] = {};
    void* g_pBaldurChitin = nullptr;
    explicit Chain(ChainOffsets offsets) : at(offsets) {}
    void put(unsigned char* base, std::size_t offset, const void* pointer) {
        std::memcpy(base + offset, &pointer, sizeof pointer);
    }
    void connect() {
        g_pBaldurChitin = chitin;
        put(chitin, at.chitin_game, game);
        for (std::size_t i = 0; i < 12; ++i) put(game, at.areas + 8 * i, area[i]);
    }
    void pick(std::size_t index, std::int32_t id) { std::memcpy(area[index] + 0x240, &id, 4); }
};

void test_under_cursor(const eeex::layout::Build& build, ChainOffsets offsets) {
    Chain world(offsets);
    world.connect();
    // Fixture registers the types of `build` without globals; add the engine variable here.
    Fixture f(build);
    eeex::userdata::Global global{"EngineGlobals", "g_pBaldurChitin", &world.g_pBaldurChitin,
                                  "EEex_CBaldurChitin", "Pointer<EEex_CBaldurChitin>"};
    eeex::userdata::TypeSet set = build.types;
    set.globals = &global;
    set.global_count = 1;
    CHECK(eeex::userdata::register_types(f.api, f.L, set).ok);
    add_object(77, 49);
    add_object(78, 33);

    // Each visible slot has its own picked id; the id function follows m_visibleArea.
    world.pick(0, -1);
    world.pick(3, 77);
    world.pick(4, 78);
    world.game[offsets.visible] = 0;
    CHECK(run(f.L, "return EEex_GameObject_GetUnderCursorID()") == "-1");
    CHECK(run(f.L, "return tostring(EEex_GameObject_GetUnderCursor())") == "nil");
    world.game[offsets.visible] = 3;
    CHECK(run(f.L, "return EEex_GameObject_GetUnderCursorID()") == "77");
    CHECK(class_of(f.L, "EEex_GameObject_GetUnderCursor()") == "CGameSprite");
    world.game[offsets.visible] = 4;
    CHECK(run(f.L, "return EEex_GameObject_GetUnderCursorID()") == "78");
    CHECK(class_of(f.L, "EEex_GameObject_GetUnderCursor()") == "CGameDoor");
    // A negative id other than -1 is returned as stored (32-bit signed read).
    world.pick(4, -2);
    CHECK(run(f.L, "return EEex_GameObject_GetUnderCursorID()") == "-2");
    // A valid-looking id the engine does not know gives nil.
    world.pick(4, 999);
    CHECK(run(f.L, "return tostring(EEex_GameObject_GetUnderCursor())") == "nil");

    // The id is passed on through the GLOBAL Get: a replacement sees it, and the two public
    // functions do not call each other (replacing ID must not change GetUnderCursor).
    world.pick(4, 78);
    CHECK(run(f.L,
              "local saved, seen = EEex_GameObject_Get, nil "
              "EEex_GameObject_Get = function(id) seen = id return 'x' end "
              "local r = EEex_GameObject_GetUnderCursor() "
              "EEex_GameObject_Get = saved return seen .. r") == "78x");
    CHECK(run(f.L,
              "local saved = EEex_GameObject_GetUnderCursorID "
              "EEex_GameObject_GetUnderCursorID = function() return 5 end "
              "local r = EEex_GameObject_GetUnderCursor() "
              "EEex_GameObject_GetUnderCursorID = saved return type(r)") == "userdata");

    // No null checks (upstream): an empty visible slot, a missing game object and a missing
    // application object are Lua errors, never nil/-1.
    world.put(world.game, offsets.areas + 8 * 4, nullptr);
    CHECK(contains(run(f.L, "return EEex_GameObject_GetUnderCursorID()"), "ERR:"));
    CHECK(contains(run(f.L, "return EEex_GameObject_GetUnderCursor()"), "ERR:"));
    world.connect();
    world.put(world.chitin, offsets.chitin_game, nullptr);
    CHECK(contains(run(f.L, "return EEex_GameObject_GetUnderCursorID()"),
                   "attempt to index local 'game'"));
    world.g_pBaldurChitin = nullptr;
    CHECK(contains(run(f.L, "return EEex_GameObject_GetUnderCursorID()"),
                   "attempt to index field 'g_pBaldurChitin'"));
    // The variable is read at every access: once the engine fills it, the same call works.
    world.connect();
    world.game[offsets.visible] = 3;
    CHECK(run(f.L, "return EEex_GameObject_GetUnderCursorID()") == "77");

    // A mod that replaces the alias is honoured (looked up at call time).
    CHECK(run(f.L,
              "local saved = EEex_EngineGlobal_CBaldurChitin "
              "EEex_EngineGlobal_CBaldurChitin = nil "
              "local ok = pcall(EEex_GameObject_GetUnderCursorID) "
              "EEex_EngineGlobal_CBaldurChitin = saved return tostring(ok)") == "false");
}

void test_alias(const eeex::layout::Build& build, ChainOffsets offsets) {
    Chain world(offsets);
    Fixture f(build);
    eeex::userdata::Global global{"EngineGlobals", "g_pBaldurChitin", &world.g_pBaldurChitin,
                                  "EEex_CBaldurChitin", "Pointer<EEex_CBaldurChitin>"};
    eeex::userdata::TypeSet set = build.types;
    set.globals = &global;
    set.global_count = 1;
    CHECK(eeex::userdata::register_types(f.api, f.L, set).ok);
    const int top = lua_gettop(f.L);

    // Available before the engine created the object, and failing the same way as EngineGlobals.
    CHECK(run(f.L, "return type(EEex_EngineGlobal_CBaldurChitin)") == "table");
    CHECK(contains(run(f.L, "return EEex_EngineGlobal_CBaldurChitin.m_pObjectGame"),
                   "attempt to index field 'g_pBaldurChitin'"));
    // Live: reads follow the variable (same field, two different engines).
    world.connect();
    CHECK(run(f.L, "return tostring(EEex_EngineGlobal_CBaldurChitin.m_pObjectGame ~= nil)") ==
          "true");
    CHECK(run(f.L,
              "return tostring(getmetatable(EEex_EngineGlobal_CBaldurChitin.m_pObjectGame) == "
              "EEex_CInfGame)") == "true");
    world.put(world.chitin, offsets.chitin_game, nullptr);
    CHECK(run(f.L, "return tostring(EEex_EngineGlobal_CBaldurChitin.m_pObjectGame)") == "nil");
    // Only evidenced fields exist: anything else reads nil (ADR-0014), as on EngineGlobals.
    CHECK(run(f.L, "return tostring(EEex_EngineGlobal_CBaldurChitin.cMousePosition)") == "nil");
    CHECK(run(f.L, "return tostring(EngineGlobals.g_pBaldurChitin.cMousePosition)") == "nil");
    // Both ways of writing behave alike: the write goes to the same userdata.
    const std::string via_alias =
        run(f.L, "EEex_EngineGlobal_CBaldurChitin.m_nosuch = 1 return 'ok'");
    const std::string direct = run(f.L, "EngineGlobals.g_pBaldurChitin.m_nosuch = 1 return 'ok'");
    CHECK(via_alias == direct);
    // A forwarded write to a REAL field lands in the engine object: point m_pObjectGame at a second
    // game object through the alias and read it back through both paths.
    world.connect();
    static unsigned char other_game[0xb000] = {};
    double other_ptr = 0;
    CHECK(eeex::lua::pointer_to_number(other_game, other_ptr));
    char write[192];
    std::snprintf(
        write, sizeof write,
        "EEex_EngineGlobal_CBaldurChitin.m_pObjectGame = EEex_PtrToUD(%.0f, 'EEex_CInfGame') "
        "return tostring(EEex_UDToPtr(EngineGlobals.g_pBaldurChitin.m_pObjectGame) == %.0f)",
        other_ptr, other_ptr);
    CHECK(run(f.L, write) == "true");
    void* stored = nullptr;
    std::memcpy(&stored, world.chitin + offsets.chitin_game, sizeof stored);
    CHECK(stored == other_game);
    CHECK(lua_gettop(f.L) == top);
}

void test_alias_without_engine_globals(const eeex::layout::Build& build) {
    // A build without the variable registered: the alias exists, every access fails with Lua's
    // own "global 'EngineGlobals'" error (no silent nil).
    Fixture f(build);
    CHECK(run(f.L, "return type(EEex_EngineGlobal_CBaldurChitin)") == "table");
    CHECK(contains(run(f.L, "return EEex_EngineGlobal_CBaldurChitin.m_pObjectGame"),
                   "attempt to index global 'EngineGlobals'"));
    CHECK(contains(run(f.L, "return EEex_GameObject_GetUnderCursorID()"),
                   "attempt to index global 'EngineGlobals'"));
}

}  // namespace

int main() {
    for (const auto& build : eeex::layout::kBuilds) {
        test_get_casts_every_type(build);
        test_no_global_leak(build);
        test_error_swallowing_and_globals(build);
        test_get_share_arguments(build);
        test_run_with_stack(build);
        test_constants_and_fields(build);
        test_unregistered_without_engine_function(build);
        test_alias_without_engine_globals(build);
    }
    test_under_cursor(eeex::layout::kBuilds[0], kIwdChain);
    test_under_cursor(eeex::layout::kBuilds[1], kPstChain);
    test_alias(eeex::layout::kBuilds[0], kIwdChain);
    test_alias(eeex::layout::kBuilds[1], kPstChain);
    test_rejects_incomplete_registration();
    return TEST_MAIN_RETURN();
}

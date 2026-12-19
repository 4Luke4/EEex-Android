// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for the EEex_Sprite selection/portrait functions, the deprecated
// EEex_GameObject_*Selected* names and the userdata additions behind them (ADR-0019):
//   signed 16-bit and 64-bit fields, `Array<int,6>`, `CAIGroup`, `CTypedPtrList<CPtrList,long>`.
//
// HOW THE ENGINE IS FAKED
//   * The chitin object, the game object and the list nodes are zeroed byte buffers. The tests
//     write at the byte offsets of ADR-0019 facts A1-A5, spelled out here as LITERALS and
//     deliberately NOT read from engine_layout.h: editing a number in the table must fail a test.
//   * `fake_get_share` stands in for the engine's `CGameObjectArray::GetShare`; the fake objects
//     are type-49 (sprite) buffers, so `EEex_GameObject_Get` casts them to CGameSprite.
//   The tests run the REAL sources lua/EEex_Support.lua, EEex_GameObject.lua,
//   EEex_UserDataGlobals.lua and EEex_Sprite.lua in a real Lua 5.2 through the Api table the
//   device uses. What they cannot show is that the real engine matches the fake: that is the
//   device run recorded in ADR-0019.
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

/// The per-build offsets of ADR-0019, as literals.
struct Offsets {
    const char* name;
    std::size_t chitin_game;  // CBaldurChitin::m_pObjectGame          (ADR-0013 fact 6)
    std::size_t portrait;     // CInfGame::m_charactersPortrait       (ADR-0019 A4)
    std::size_t count;        // CInfGame::m_nCharacters, int16       (ADR-0019 A5)
    std::size_t group;        // CInfGame::m_group                    (ADR-0019 A3)
    const eeex::layout::Build* build;
};
const Offsets kIwd{"iwd", 0x10d8, 0x6618, 0x6630, 0x66b0, &eeex::layout::kBuilds[0]};
const Offsets kPst{"pst", 0x10f8, 0xa200, 0xa218, 0xa290, &eeex::layout::kBuilds[1]};

// Inside a CAIGroup (ADR-0019 A1): the list head pointer is at +0x10, the count at +0x20; a node
// is {next @0, prev @8, data @0x10 (64-bit)}.
constexpr std::size_t kHeadInGroup = 0x10;
constexpr std::size_t kCountInGroup = 0x20;

// ---- The fake engine ---------------------------------------------------------------------------

struct FakeObject {
    std::int32_t id;
    unsigned char bytes[0x300];
};
FakeObject g_objects[16] = {};
std::size_t g_object_count = 0;

std::uint8_t fake_get_share(std::int32_t id, void** out) {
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

void add_sprite(std::int32_t id) {
    FakeObject& o = g_objects[g_object_count++];
    o.id = id;
    std::memset(o.bytes, 0, sizeof o.bytes);
    o.bytes[8] = 49;  // CGameObject::TYPE_SPRITE
}

struct Node {
    alignas(8) unsigned char bytes[0x18] = {};
};

/// A fake application object -> game object -> party group, with up to 6 list nodes.
struct World {
    const Offsets& at;
    alignas(16) unsigned char chitin[0x2000] = {};
    alignas(16) unsigned char game[0xb000] = {};
    Node nodes[6];
    void* g_pBaldurChitin = nullptr;

    explicit World(const Offsets& offsets) : at(offsets) {}
    static void put(unsigned char* base, std::size_t offset, const void* pointer) {
        std::memcpy(base + offset, &pointer, sizeof pointer);
    }
    void connect() {
        g_pBaldurChitin = chitin;
        put(chitin, at.chitin_game, game);
    }
    /// Makes the party group's list hold `ids` (each stored as a 64-bit value, sign-extended like
    /// the engine's `AddTail(void*)` of a 32-bit id, ADR-0019 A2).
    void set_members(std::initializer_list<std::int32_t> ids) {
        std::size_t n = 0;
        for (std::int32_t id : ids) {
            const std::int64_t wide = id;
            std::memcpy(nodes[n].bytes + 0x10, &wide, sizeof wide);
            ++n;
        }
        for (std::size_t i = 0; i < n; ++i) {
            put(nodes[i].bytes, 0, i + 1 < n ? nodes[i + 1].bytes : nullptr);
            put(nodes[i].bytes, 8, i > 0 ? nodes[i - 1].bytes : nullptr);
        }
        unsigned char* group = game + at.group;
        put(group, kHeadInGroup, n > 0 ? nodes[0].bytes : nullptr);
        const std::int32_t count = static_cast<std::int32_t>(n);
        std::memcpy(group + kCountInGroup, &count, sizeof count);
    }
    void set_portrait(std::size_t slot, std::int32_t id) {
        std::memcpy(game + at.portrait + 4 * slot, &id, sizeof id);
    }
    void set_count(std::int16_t n) { std::memcpy(game + at.count, &n, sizeof n); }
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
    eeex::userdata::Global globals[1];
    explicit Fixture(World& world) {
        g_object_count = 0;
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
        const auto objects = eeex::userdata::register_game_objects(api, L, &fake_get_share);
        CHECK(objects.ok && objects.stack_restored);
        load_file(L, EEEX_SUPPORT_LUA, "EEex_Support.lua");
        load_file(L, EEEX_GAMEOBJECT_LUA, "EEex_GameObject.lua");
        load_file(L, EEEX_USERDATA_GLOBALS_LUA, "EEex_UserDataGlobals.lua");
        load_file(L, EEEX_SPRITE_LUA, "EEex_Sprite.lua");
    }
    ~Fixture() { lua_close(L); }
};

// ---- Tests -------------------------------------------------------------------------------------

void test_selection_empty_and_filled(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    const int top = lua_gettop(f.L);

    // An empty list: -1, no sprite, no iteration, empty collections.
    w.set_members({});
    CHECK(run(f.L, "return EEex_Sprite_GetSelectedID()") == "-1");
    CHECK(run(f.L, "return tostring(EEex_Sprite_GetSelected())") == "nil");
    CHECK(
        run(f.L, "local n = 0 EEex_Sprite_IterateSelectedIDs(function() n = n + 1 end) return n") ==
        "0");
    CHECK(run(f.L, "return #EEex_Sprite_GetAllSelectedIDs()") == "0");
    CHECK(run(f.L, "return #EEex_Sprite_GetAllSelected()") == "0");

    // Three members, in list order.
    add_sprite(10);
    add_sprite(20);
    add_sprite(30);
    w.set_members({10, 20, 30});
    CHECK(run(f.L, "return EEex_Sprite_GetSelectedID()") == "10");
    CHECK(run(f.L, "return getmetatable(EEex_Sprite_GetSelected()) == CGameSprite and 'sprite'") ==
          "sprite");
    CHECK(run(f.L, "return table.concat(EEex_Sprite_GetAllSelectedIDs(), ',')") == "10,20,30");
    CHECK(run(f.L,
              "local out = {} for _, s in ipairs(EEex_Sprite_GetAllSelected()) do "
              "out[#out + 1] = (getmetatable(s) == CGameSprite) and 's' or '?' end "
              "return table.concat(out)") == "sss");
    CHECK(run(f.L,
              "local seen = {} EEex_Sprite_IterateSelectedIDs(function(id) "
              "seen[#seen + 1] = id end) return table.concat(seen, ',')") == "10,20,30");

    // An id the engine does not know gives a nil sprite, and `table.insert(t, nil)` adds nothing
    // visible: the collected table keeps length 1.
    w.set_members({10, 99});
    CHECK(run(f.L, "local t = EEex_Sprite_GetAllSelected() return #t .. ':' .. tostring(t[2])") ==
          "1:nil");  // table.insert(t, nil) appends nothing visible: length stays 1

    // ids are 64-bit values holding a sign-extended 32-bit id: a negative id reads back negative.
    w.set_members({-5});
    CHECK(run(f.L, "return EEex_Sprite_GetSelectedID()") == "-5");
    CHECK(lua_gettop(f.L) == top);
}

void test_early_stop(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    add_sprite(1);
    add_sprite(2);
    add_sprite(3);
    w.set_members({1, 2, 3});
    // Any true value stops the walk, not only `true`.
    for (const char* stop : {"true", "1", "'x'", "{}"}) {
        const std::string code =
            std::string(
                "local n = 0 EEex_Sprite_IterateSelectedIDs(function(id) n = n + 1 "
                "if id == 2 then return ") +
            stop + " end end) return n";
        CHECK(run(f.L, code) == "2");
        const std::string code2 =
            std::string(
                "local n = 0 EEex_Sprite_IterateSelected(function(s) n = n + 1 "
                "if n == 2 then return ") +
            stop + " end end) return n";
        CHECK(run(f.L, code2) == "2");
    }
    // A false value does not stop it.
    CHECK(run(f.L,
              "local n = 0 EEex_Sprite_IterateSelectedIDs(function() n = n + 1 return false end) "
              "return n") == "3");
    // The iterator functions return nothing.
    CHECK(run(f.L, "return select('#', EEex_Sprite_IterateSelectedIDs(function() end))") == "0");
    CHECK(run(f.L, "return select('#', EEex_Sprite_IterateSelected(function() end))") == "0");
    // IterateSelected hands the callback a sprite per id and turns any true value into `true` for
    // the ID iterator (checked through a replaced ID iterator that records what the closure gives).
    CHECK(run(f.L,
              "local saved = EEex_Sprite_IterateSelectedIDs "
              "local got "
              "EEex_Sprite_IterateSelectedIDs = function(cb) got = cb(1) end "
              "EEex_Sprite_IterateSelected(function() return 'yes' end) "
              "EEex_Sprite_IterateSelectedIDs = saved "
              "return tostring(got)") == "true");
    CHECK(run(f.L,
              "local saved = EEex_Sprite_IterateSelectedIDs "
              "local got = 'unset' "
              "EEex_Sprite_IterateSelectedIDs = function(cb) got = cb(1) end "
              "EEex_Sprite_IterateSelected(function() return false end) "
              "EEex_Sprite_IterateSelectedIDs = saved "
              "return tostring(got)") == "nil");
}

void test_call_graph_through_globals(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    add_sprite(7);
    w.set_members({7});

    // GetSelected calls the GLOBAL GetSelectedID and the GLOBAL EEex_GameObject_Get.
    CHECK(run(f.L,
              "local saved = EEex_Sprite_GetSelectedID "
              "EEex_Sprite_GetSelectedID = function() return 123 end "
              "local seen "
              "local savedGet = EEex_GameObject_Get "
              "EEex_GameObject_Get = function(id) seen = id return 'obj' end "
              "local r = EEex_Sprite_GetSelected() "
              "EEex_Sprite_GetSelectedID = saved EEex_GameObject_Get = savedGet "
              "return r .. seen") == "obj123");
    // GetAllSelectedIDs / GetAllSelected use the global table.insert and the global iterators.
    CHECK(run(f.L,
              "local saved = table.insert local n = 0 "
              "table.insert = function(t, v) n = n + 1 saved(t, v) end "
              "EEex_Sprite_GetAllSelectedIDs() EEex_Sprite_GetAllSelected() "
              "table.insert = saved return n") == "2");
    CHECK(run(f.L,
              "local saved = EEex_Sprite_IterateSelected "
              "EEex_Sprite_IterateSelected = function(cb) cb('S1') cb('S2') end "
              "local t = EEex_Sprite_GetAllSelected() "
              "EEex_Sprite_IterateSelected = saved "
              "return table.concat(t, ',')") == "S1,S2");
    CHECK(run(f.L,
              "local saved = EEex_Sprite_IterateSelectedIDs "
              "EEex_Sprite_IterateSelectedIDs = function(cb) cb(4) cb(5) end "
              "local t = EEex_Sprite_GetAllSelectedIDs() "
              "EEex_Sprite_IterateSelectedIDs = saved "
              "return table.concat(t, ',')") == "4,5");
    // GetInPortrait goes through the global EEex_GameObject_Get.
    w.set_portrait(2, 7);
    CHECK(run(f.L,
              "local savedGet = EEex_GameObject_Get "
              "local seen EEex_GameObject_Get = function(id) seen = id return 'o' end "
              "local r = EEex_Sprite_GetInPortrait(2) EEex_GameObject_Get = savedGet "
              "return r .. seen") == "o7");
    // The other functions do not call the Sprite functions: replacing GetSelectedID changes
    // neither the iterator nor the ID collection.
    CHECK(run(f.L,
              "local saved = EEex_Sprite_GetSelectedID "
              "EEex_Sprite_GetSelectedID = function() return 1 end "
              "local r = EEex_Sprite_GetAllSelectedIDs()[1] "
              "EEex_Sprite_GetSelectedID = saved return r") == "7");
}

void test_deprecated_names(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    add_sprite(7);
    w.set_members({7});
    // Each deprecated name IS the function that existed when the file loaded.
    for (const char* pair : {"GetSelectedID", "GetSelected", "IterateSelectedIDs",
                             "IterateSelected", "GetAllSelectedIDs"}) {
        const std::string code = std::string("return tostring(EEex_GameObject_") + pair +
                                 " == EEex_Sprite_" + pair + ")";
        CHECK(run(f.L, code) == "true");
    }
    // There is no EEex_GameObject_GetAllSelected (upstream defines none).
    CHECK(run(f.L, "return tostring(EEex_GameObject_GetAllSelected)") == "nil");
    // Replacing the new name afterwards does not change the old name (load-time assignment).
    CHECK(run(f.L,
              "local saved = EEex_Sprite_GetSelectedID "
              "EEex_Sprite_GetSelectedID = function() return -77 end "
              "local old = EEex_GameObject_GetSelectedID() "
              "EEex_Sprite_GetSelectedID = saved "
              "return old") == "7");
    // But an old name whose body calls a GLOBAL still sees a replacement of that global.
    CHECK(run(f.L,
              "local saved = EEex_Sprite_GetSelectedID "
              "EEex_Sprite_GetSelectedID = function() return -1 end "
              "local obj = EEex_GameObject_GetSelected() "
              "EEex_Sprite_GetSelectedID = saved "
              "return tostring(obj)") == "nil");
}

void test_party_size_and_portraits(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    const int top = lua_gettop(f.L);

    // m_nCharacters is a SIGNED 16-bit integer.
    w.set_count(6);
    CHECK(run(f.L, "return EEex_Sprite_GetNumCharacters()") == "6");
    w.set_count(-2);
    CHECK(run(f.L, "return EEex_Sprite_GetNumCharacters()") == "-2");
    w.set_count(0);
    CHECK(run(f.L, "return EEex_Sprite_GetNumCharacters()") == "0");
    // A neighbouring byte pair must not leak into the 16-bit read.
    w.game[o.count + 2] = 0x7f;
    w.set_count(3);
    CHECK(run(f.L, "return EEex_Sprite_GetNumCharacters()") == "3");

    // Six ids, one per slot (a wrong offset or stride fails here).
    add_sprite(100);
    add_sprite(101);
    const std::int32_t ids[6] = {100, 101, -1, 7, 8, 9};
    for (std::size_t i = 0; i < 6; ++i) w.set_portrait(i, ids[i]);
    for (int i = 0; i < 6; ++i) {
        CHECK(run(f.L, "return EEex_Sprite_GetInPortraitID(" + std::to_string(i) + ")") ==
              std::to_string(ids[i]));
    }
    CHECK(run(f.L, "return getmetatable(EEex_Sprite_GetInPortrait(0)) == CGameSprite and 'ok'") ==
          "ok");
    // An empty slot (-1) and an unknown id give nil.
    CHECK(run(f.L, "return tostring(EEex_Sprite_GetInPortrait(2))") == "nil");
    CHECK(run(f.L, "return tostring(EEex_Sprite_GetInPortrait(3))") == "nil");

    // Out-of-range indexes: the ID is 0 (upstream's Array::get returns a null value), never nil
    // and never -1. A negative index is huge once converted to unsigned.
    for (const char* index : {"6", "7", "255", "-1", "-6", "1e10"}) {
        CHECK(run(f.L, std::string("return EEex_Sprite_GetInPortraitID(") + index + ")") == "0");
    }
    // A fractional index is truncated; a boolean is 0 or 1.
    CHECK(run(f.L, "return EEex_Sprite_GetInPortraitID(1.9)") == "101");
    CHECK(run(f.L, "return EEex_Sprite_GetInPortraitID(true)") == "101");
    CHECK(run(f.L, "return EEex_Sprite_GetInPortraitID(false)") == "100");
    // Wrong argument kinds raise the upstream-style messages.
    // (The Lua function always passes its argument on, so a missing one is `nil`; the "missing"
    // message is only reachable by calling the array's method without any argument.)
    CHECK(contains(run(f.L,
                       "return EEex_EngineGlobal_CBaldurChitin.m_pObjectGame."
                       "m_charactersPortrait:get()"),
                   "integer argument #2 missing in function 'get'"));
    CHECK(contains(run(f.L, "return EEex_Sprite_GetInPortraitID(nil)"),
                   "invalid type 'nil' for integer argument #2 in function 'get'"));
    CHECK(contains(run(f.L, "return EEex_Sprite_GetInPortraitID('2')"),
                   "invalid type 'string' for integer argument #2 in function 'get'"));

    // GetNumCharacters uses EngineGlobals, not the alias: it still works when the alias is gone,
    // while the alias-based functions fail.
    w.set_count(4);
    CHECK(run(f.L,
              "local saved = EEex_EngineGlobal_CBaldurChitin "
              "EEex_EngineGlobal_CBaldurChitin = nil "
              "local n = EEex_Sprite_GetNumCharacters() "
              "local ok1 = pcall(EEex_Sprite_GetSelectedID) "
              "local ok2 = pcall(EEex_Sprite_GetInPortraitID, 0) "
              "local ok3 = pcall(EEex_Sprite_IterateSelectedIDs, function() end) "
              "EEex_EngineGlobal_CBaldurChitin = saved "
              "return n .. tostring(ok1) .. tostring(ok2) .. tostring(ok3)") == "4falsefalsefalse");
    CHECK(lua_gettop(f.L) == top);
}

void test_missing_objects_fail_like_upstream(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    // No game object yet: indexing nil is a Lua error (no null checks).
    World::put(w.chitin, o.chitin_game, nullptr);
    for (const char* call : {"EEex_Sprite_GetSelectedID()", "EEex_Sprite_GetSelected()",
                             "EEex_Sprite_IterateSelectedIDs(function() end)",
                             "EEex_Sprite_GetAllSelectedIDs()", "EEex_Sprite_GetNumCharacters()",
                             "EEex_Sprite_GetInPortraitID(0)", "EEex_Sprite_GetInPortrait(0)"}) {
        CHECK(contains(run(f.L, std::string("return ") + call), "attempt to index"));
    }
    // No chitin object at all.
    w.connect();
    w.g_pBaldurChitin = nullptr;
    CHECK(contains(run(f.L, "return EEex_Sprite_GetNumCharacters()"),
                   "attempt to index field 'g_pBaldurChitin'"));
    CHECK(contains(run(f.L, "return EEex_Sprite_GetSelectedID()"), "attempt to index"));
}

void test_userdata_surface(const Offsets& o) {
    World w(o);
    w.connect();
    Fixture f(w);
    const std::string group = std::to_string(o.group);
    CHECK(run(f.L, "return EEex_CInfGame['.offsetof'].m_group") == group);
    CHECK(run(f.L, "return EEex_CInfGame['.offsetof'].m_charactersPortrait") ==
          std::to_string(o.portrait));
    CHECK(run(f.L, "return EEex_CInfGame['.offsetof'].m_nCharacters") == std::to_string(o.count));
    CHECK(run(f.L, "return EEex_CInfGame.usertype_m_nCharacters") == "Primitive<__int16>");
    CHECK(run(f.L, "return EEex_CInfGame.usertype_m_charactersPortrait") == "Array<int,6>");
    CHECK(run(f.L, "return EEex_CInfGame.usertype_m_group") == "CAIGroup");
    CHECK(run(f.L, "return CAIGroup['.offsetof'].m_memberList") == "8");
    CHECK(run(f.L, "return CAIGroup.usertype_m_memberList") == "CTypedPtrList<CPtrList,long>");
    CHECK(run(f.L, "return _G['CTypedPtrList<CPtrList,long>']['.offsetof'].m_pNodeHead") == "8");
    CHECK(run(f.L, "return _G['CTypedPtrList<CPtrList,long>']['.offsetof'].m_nCount") == "24");
    CHECK(run(f.L, "return _G['CTypedPtrList<CPtrList,long>::CNode']['.offsetof'].data") == "16");
    CHECK(run(f.L, "return _G['CTypedPtrList<CPtrList,long>::CNode'].sizeof") == "24");
    CHECK(run(f.L, "return _G['Array<int,6>'].sizeof") == "24");
    CHECK(run(f.L, "return _G['Array<int,6>'].size") == "6");
    CHECK(run(f.L, "return _G['Array<int,6>'].lastIndex") == "5");
    // sizeof of the group and of the engine classes stays undefined (never guessed).
    CHECK(run(f.L, "return tostring(CAIGroup.sizeof)") == "nil");

    // The list header's count and the nodes are visible through the typed userdata.
    w.set_members({4, 5});
    CHECK(run(f.L,
              "local l = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList "
              "return l.m_nCount .. ':' .. l.m_pNodeHead.data .. ':' .. l.m_pNodeHead.pNext.data "
              ".. ':' .. tostring(l.m_pNodeHead.pNext.pNext)") == "2:4:5:nil");
    // m_pNodeTail is NOT maintained by this fake, so it is only checked for being a field.
    CHECK(run(f.L,
              "local l = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList "
              "return tostring(l.m_pNodeTail)") == "nil");
    // reference_data is a userdata AT the payload; reading it as a number is a Primitive<long>.
    CHECK(run(f.L,
              "local n = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList"
              ".m_pNodeHead return tostring(getmetatable(n.reference_data) == "
              "_G['Primitive<long>'])") == "true");
    CHECK(run(f.L,
              "local n = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList"
              ".m_pNodeHead return n.reference_data.value") == "4");

    // 64-bit writes are a loud stub, nothing is stored.
    CHECK(contains(run(f.L,
                       "EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList"
                       ".m_pNodeHead.data = 9"),
                   "writing the 64-bit field 'data' is not implemented"));
    CHECK(run(f.L,
              "return EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList"
              ".m_pNodeHead.data") == "4");

    // 16-bit writes work and are range checked.
    CHECK(run(f.L,
              "EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_nCharacters = -3 "
              "return EEex_Sprite_GetNumCharacters()") == "-3");
    std::int16_t stored = 0;
    std::memcpy(&stored, w.game + o.count, sizeof stored);
    CHECK(stored == -3);
    CHECK(contains(run(f.L, "EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_nCharacters = 40000"),
                   "invalid integer '40000'"));

    // getReference gives a Primitive<int> AT the slot; out of range it is nil; set is a stub.
    w.set_portrait(4, 55);
    CHECK(run(f.L,
              "local a = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_charactersPortrait "
              "return a:getReference(4).value") == "55");
    CHECK(run(f.L,
              "local a = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_charactersPortrait "
              "return tostring(a:getReference(6))") == "nil");
    CHECK(contains(run(f.L,
                       "local a = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame."
                       "m_charactersPortrait a:set(0, 1)"),
                   "set() on an integer array is not implemented"));
    // An out-of-range set is ignored before the stub is reached, as upstream.
    CHECK(run(f.L,
              "local a = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_charactersPortrait "
              "a:set(9, 1) return 'ok'") == "ok");
    // Embedded sub-objects are read-only fields: assigning to them is stored like an unknown name.
    CHECK(run(f.L,
              "local g = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame "
              "g.m_group = nil return tostring(getmetatable(g.m_group) == CAIGroup)") == "true");
}

}  // namespace

int main() {
    for (const Offsets* o : {&kIwd, &kPst}) {
        test_selection_empty_and_filled(*o);
        test_early_stop(*o);
        test_call_graph_through_globals(*o);
        test_deprecated_names(*o);
        test_party_size_and_portraits(*o);
        test_missing_objects_fail_like_upstream(*o);
        test_userdata_surface(*o);
    }
    return TEST_MAIN_RETURN();
}

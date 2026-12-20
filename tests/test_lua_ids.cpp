// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for the IDS functions of EEex_Resource and the natives behind them (ADR-0024):
// lua/EEex_Resource.lua (IDS part) and src/lua_resource.cpp (CAIIdList natives).
//
// HOW THE ENGINE IS FAKED
//   * A `CAIIdList` is a 0x70-byte block. The tests read and write it at the byte offsets of
//     ADR-0024 facts A1-A4, written here as LITERALS and deliberately NOT read from
//     engine_layout.h or lua_resource.h: editing a number in either must fail a test.
//   * The fake engine does what ADR-0024 records of the real one:
//       - the constructor writes the vtable, the empty entry list and the "no array" flag (+0x58 =
//       0)
//         but NEVER touches +0x60 / +0x68 (so the tests fill the block with 0xAA first, as `malloc`
//         memory that was not cleared, and expect the native to have zeroed those fields);
//       - `LoadList(CResRef, int)` builds one 0x18-byte `CAIId` per line (id at +0, line at +8,
//         start at +0x10), appends it to the list (head at +0x28, tail +0x30, count +0x38; a node
//         is next +0, prev +8, data +0x10) and, when `faster` is non-zero AND no id is negative,
//         also an array of `max id + 1` pointers (+0x60) with its length at +0x68 and the flag at
//         +0x58;
//       - an unknown resource leaves the block as the constructor made it;
//       - the destructor frees every entry, node and the array (only when the flag is set).
//   The real sources run in a real Lua 5.2 through the same Api table the device uses. What the
//   tests cannot show is that the real engine matches the fake: that is the device run in the ADR
//   (pending at the time of writing).
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include "check.h"
#include "engine_layout.h"
#include "lua_natives.h"
#include "lua_resource.h"
#include "lua_userdata.h"
#include "real_api.h"

using eeex::lua::Api;

namespace {

// ---- The fake engine ---------------------------------------------------------------------------

const char kNilData[1] = {0};
void* g_nil_slot = const_cast<char*>(kNilData);
int g_live_strings = 0;
int g_live_nodes = 0;
int g_construct_calls = 0;
int g_destruct_calls = 0;
int g_load_calls = 0;
std::string g_last_resref;  // the resource name the last LoadList received
int g_last_faster = -1;

char* copy_text(const std::string& text) {
    char* copy = static_cast<char*>(std::malloc(text.size() + 1));
    std::memcpy(copy, text.c_str(), text.size() + 1);
    ++g_live_strings;
    return copy;
}
void free_text(char* text) {
    if (text == nullptr || text == kNilData) return;
    std::free(text);
    --g_live_strings;
}

template <typename T>
T get(const void* base, std::size_t offset) {
    T value;
    std::memcpy(&value, static_cast<const unsigned char*>(base) + offset, sizeof value);
    return value;
}
template <typename T>
void put(void* base, std::size_t offset, T value) {
    std::memcpy(static_cast<unsigned char*>(base) + offset, &value, sizeof value);
}

// Minimal CString fakes for the 2DA half of the engine table (the IDS natives need none of them,
// but `Engine::complete()` asks for the group, as on a device).
void fake_cstring_construct(void* self, const char* text) {
    char* copy = copy_text(text);
    std::memcpy(self, &copy, sizeof copy);
}
void fake_cstring_destruct(void* self) {
    free_text(get<char*>(self, 0));
}
void fake_cstring_make_upper(void*) {}
void fake_c2da_destruct(void*) {}
void fake_c2da_load(void*, const void*) {}

/// CResRef::operator=: zero the 8 bytes, copy up to 8 characters, upper-casing.
std::uint64_t fake_resref_assign(void* resref, const char* text) {
    std::memset(resref, 0, 8);
    auto* bytes = static_cast<unsigned char*>(resref);
    for (int i = 0; i < 8 && text[i] != '\0'; ++i) {
        bytes[i] = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(text[i])));
    }
    return 0;
}

/// One line of a fake .IDS file.
struct Line {
    std::int32_t id;
    std::string line;
    std::string start;
};
std::map<std::string, std::vector<Line>> g_sources;

void reset_fake() {
    g_live_strings = 0;
    g_live_nodes = 0;
    g_construct_calls = 0;
    g_destruct_calls = 0;
    g_load_calls = 0;
    g_last_resref.clear();
    g_last_faster = -1;
    g_sources.clear();
    // Ids are not sorted and not contiguous on purpose (an array indexed by id has empty slots),
    // and 7 appears twice (the first line must win on the linear path).
    g_sources["TEST"] = {{5, "FIVE(X)", "FIVE"},
                         {2, "TWO", "TWO"},
                         {7, "SEVEN(A,B)", "SEVEN"},
                         {7, "SEVEN_AGAIN", "SEVEN_AGAIN"},
                         {0, "ZERO", "ZERO"}};
    g_sources["NEG"] = {{-5, "MINUS_FIVE", "MINUS_FIVE"}, {3, "THREE", "THREE"}};
    g_sources["EMPTY"] = {};
}

/// `CAIIdList::CAIIdList()`: vtable marker, empty list, "no array" flag; NOT +0x60 / +0x68.
void fake_ids_construct(void* self) {
    ++g_construct_calls;
    put<std::uint64_t>(self, 0x00, 0x1111222233334444ULL);  // the vtable pointer
    put<void*>(self, 0x08, nullptr);                        // the resource
    put<void*>(self, 0x28, nullptr);                        // list head
    put<void*>(self, 0x30, nullptr);                        // list tail
    put<std::int32_t>(self, 0x38, 0);                       // list count
    put<std::int32_t>(self, 0x58, 0);                       // "array built" flag
}

/// `CAIIdList::LoadList(CResRef, int)`.
void fake_ids_load(void* self, std::uint64_t resref, int faster) {
    ++g_load_calls;
    char name[9] = {};
    std::memcpy(name, &resref, 8);
    g_last_resref = name;
    g_last_faster = faster;
    const auto found = g_sources.find(name);
    if (found == g_sources.end()) return;  // the engine has no such resource
    void* previous = nullptr;
    bool negative = false;
    std::int32_t max_id = 0;
    for (const Line& source : found->second) {
        auto* entry = static_cast<unsigned char*>(std::calloc(1, 0x18));
        put<std::int32_t>(entry, 0x00, source.id);
        put<char*>(entry, 0x08, copy_text(source.line));
        put<char*>(entry, 0x10, copy_text(source.start));
        auto* node = static_cast<unsigned char*>(std::calloc(1, 0x18));
        ++g_live_nodes;
        put<void*>(node, 0x00, nullptr);   // next
        put<void*>(node, 0x08, previous);  // prev
        put<void*>(node, 0x10, entry);     // data
        if (previous != nullptr) {
            put<void*>(previous, 0x00, node);
        } else {
            put<void*>(self, 0x28, node);
        }
        put<void*>(self, 0x30, node);
        put<std::int32_t>(self, 0x38, get<std::int32_t>(self, 0x38) + 1);
        previous = node;
        if (source.id < 0) negative = true;
        if (source.id > max_id) max_id = source.id;
    }
    put<void*>(self, 0x60, nullptr);
    const bool build_array = faster != 0 && !negative;
    put<std::int32_t>(self, 0x58, build_array ? 1 : 0);
    if (build_array) {
        const std::int32_t length = max_id + 1;
        put<std::int32_t>(self, 0x68, length);
        auto* array = static_cast<void**>(std::calloc(static_cast<std::size_t>(length), 8));
        for (void* node = get<void*>(self, 0x28); node != nullptr; node = get<void*>(node, 0)) {
            auto* entry = get<unsigned char*>(node, 0x10);
            const std::int32_t id = get<std::int32_t>(entry, 0);
            // `LoadList` stores every entry in turn, so the LAST line of a duplicated id wins here.
            array[id] = entry;
        }
        put<void*>(self, 0x60, array);
    }
}

/// `~CAIIdList()`.
void fake_ids_destruct(void* self) {
    ++g_destruct_calls;
    void* node = get<void*>(self, 0x28);
    while (node != nullptr) {
        void* next = get<void*>(node, 0);
        auto* entry = get<unsigned char*>(node, 0x10);
        free_text(get<char*>(entry, 0x08));
        free_text(get<char*>(entry, 0x10));
        std::free(entry);
        std::free(node);
        --g_live_nodes;
        node = next;
    }
    put<void*>(self, 0x28, nullptr);
    if (get<std::int32_t>(self, 0x58) != 0 && get<void*>(self, 0x60) != nullptr) {
        std::free(get<void*>(self, 0x60));
    }
}

eeex::resource::Engine fake_engine(bool with_ids = true) {
    eeex::resource::Engine e;
    e.c2da_destruct = &fake_c2da_destruct;
    e.c2da_load = &fake_c2da_load;
    e.resref_assign = &fake_resref_assign;
    e.cstring_construct = &fake_cstring_construct;
    e.cstring_destruct = &fake_cstring_destruct;
    e.cstring_make_upper = &fake_cstring_make_upper;
    e.cstring_nil = &g_nil_slot;
    if (with_ids) {
        e.ids_construct = &fake_ids_construct;
        e.ids_destruct = &fake_ids_destruct;
        e.ids_load_list = &fake_ids_load;
    }
    return e;
}

// ---- Lua helpers -------------------------------------------------------------------------------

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
    if (lua_isnil(L, -1)) out = "nil";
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
    eeex::resource::Engine engine;
    explicit Fixture(const eeex::userdata::TypeSet& types, bool with_ids = true) {
        reset_fake();
        engine = fake_engine(with_ids);
        L = luaL_newstate();
        luaL_requiref(L, "_G", luaopen_base, 1);
        luaL_requiref(L, "string", luaopen_string, 1);
        luaL_requiref(L, "table", luaopen_table, 1);
        luaL_requiref(L, "debug", luaopen_debug, 1);
        luaL_requiref(L, "math", luaopen_math, 1);
        lua_settop(L, 0);
        CHECK(eeex::lua::register_natives(api, L).ok);
        const auto registered = eeex::userdata::register_types(api, L, types);
        CHECK(registered.ok && registered.stack_restored);
        const auto res = eeex::resource::register_resource(api, L, engine);
        // 9 natives of the 2DA group, plus 4 of the IDS group when its engine pieces exist.
        CHECK(res.ok && res.stack_restored && res.count == (with_ids ? 13u : 9u));
        load_file(L, EEEX_UTILITY_LUA, "EEex_Utility.lua");
        load_file(L, EEEX_SUPPORT_LUA, "EEex_Support.lua");
        load_file(L, EEEX_RESOURCE_LUA, "EEex_Resource.lua");
    }
    ~Fixture() { lua_close(L); }
};

// ---- Tests: the natives ------------------------------------------------------------------------

void test_construct_zeroes_what_the_engine_leaves(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    alignas(16) unsigned char block[0x70];
    std::memset(block, 0xAA, sizeof block);  // malloc'd memory that was not cleared
    eeex::userdata::push_typed(f.L, "CAIIdList", block);
    lua_setglobal(f.L, "ids");
    CHECK(run(f.L, "ids:Construct1() return 'ok'") == "ok");
    CHECK(g_construct_calls == 1);
    CHECK(get<std::uint64_t>(block, 0x00) == 0x1111222233334444ULL);  // the engine ran
    CHECK(get<std::int32_t>(block, 0x58) == 0);
    // The engine's constructor does not write these two; the native zeroed the block before it.
    CHECK(get<void*>(block, 0x60) == nullptr);
    CHECK(get<std::int32_t>(block, 0x68) == 0);
    // Consequently a list that was never loaded reads as "no array, no slots, no entries".
    CHECK(run(f.L, "return ids.m_pIdArray") == "nil");
    CHECK(run(f.L, "return ids.m_nArray") == "0");
    CHECK(run(f.L, "return EEex_Resource_GetIDSCount(ids)") == "0");
    CHECK(run(f.L, "return ids:getEntry(5)") == "nil");
    CHECK(run(f.L, "return ids:hasID(5)") == "false");
    // The two overload names and the short names are the same functions.
    CHECK(run(f.L, "return CAIIdList.Construct1 == CAIIdList.Construct_Overload_Default") ==
          "true");
    CHECK(run(f.L, "return CAIIdList.LoadList2 == CAIIdList.LoadList_Overload_Resref") == "true");
}

void test_load_list_arguments(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    alignas(16) unsigned char block[0x70];
    eeex::userdata::push_typed(f.L, "CAIIdList", block);
    lua_setglobal(f.L, "ids");
    alignas(8) unsigned char resref[8] = {'T', 'E', 'S', 'T', 0, 0, 0, 0};
    eeex::userdata::push_typed(f.L, "CResRef", resref);
    lua_setglobal(f.L, "ref");
    CHECK(run(f.L, "ids:Construct1() ids:LoadList2(ref, false) return 'ok'") == "ok");
    CHECK(g_last_resref == "TEST" && g_last_faster == 0);
    // A Lua string goes through the engine's CResRef::operator= (upper-cased, 8 characters).
    CHECK(run(f.L, "ids:Destruct() ids:Construct1() ids:LoadList2('test', true) return 'ok'") ==
          "ok");
    CHECK(g_last_resref == "TEST" && g_last_faster == 1);
    // `faster` may also be a number or absent.
    CHECK(run(f.L, "ids:Destruct() ids:Construct1() ids:LoadList2('test', 7) return 'ok'") == "ok");
    CHECK(g_last_faster == 7);
    // `faster` is required (upstream's wording for a missing integer argument).
    CHECK(contains(run(f.L, "ids:Destruct() ids:Construct1() ids:LoadList2('test')"),
                   "integer argument #3 missing in function 'LoadList_Overload_Resref'"));
    CHECK(run(f.L, "ids:Destruct() return 'ok'") == "ok");
    CHECK(g_load_calls == 3);
    CHECK(g_live_strings == 0 && g_live_nodes == 0);
    // Errors are raised before the engine is called.
    const int loads = g_load_calls;
    CHECK(run(f.L, "ids:LoadList2(5, false)") ==
          "ERR: [string \"ids:LoadList2(5, false)\"]:1: bad argument #2 to "
          "'LoadList_Overload_Resref' (CResRef or string expected, got number)");
    CHECK(contains(run(f.L, "ids:LoadList2('TEST', {})"),
                   "invalid type 'table' for integer argument #3 in function "
                   "'LoadList_Overload_Resref'"));
    CHECK(contains(run(f.L, "ids:LoadList2('TEST', 2^40)"), "'LoadList_Overload_Resref'"));
    CHECK(contains(run(f.L, "return CAIIdList.Construct1(nil)"),
                   "invalid 'self' in calling function 'Construct_Overload_Default'"));
    CHECK(g_load_calls == loads);
}

// ---- Tests: the Lua functions over a loaded list -----------------------------------------------

void test_linear_lookup(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "ids = EEex_Resource_LoadIDS('TEST') return 'ok'") == "ok");
    CHECK(g_last_resref == "TEST" && g_last_faster == 0);  // `cacheAsArray` nil -> false
    CHECK(run(f.L, "return ids.m_pIdArray") == "nil");
    CHECK(run(f.L, "return EEex_Resource_GetIDSCount(ids)") == "0");
    CHECK(run(f.L, "return EEex_Resource_GetIDSLine(ids, 5)") == "FIVE(X)");
    CHECK(run(f.L, "return EEex_Resource_GetIDSStart(ids, 5)") == "FIVE");
    CHECK(run(f.L, "return ids:getLine(2) .. '|' .. ids:getStart(2)") == "TWO|TWO");
    CHECK(run(f.L, "return ids:getLine(0)") == "ZERO");  // id 0 exists
    // The first of two lines with the same id wins on the linear path.
    CHECK(run(f.L, "return ids:getLine(7)") == "SEVEN(A,B)");
    CHECK(run(f.L, "return ids:getStart(7)") == "SEVEN");
    CHECK(run(f.L, "return ids:getEntry(5).m_id") == "5");
    CHECK(run(f.L, "return ids:getLine(99)") == "nil");
    CHECK(run(f.L, "return ids:getStart(-1)") == "nil");
    CHECK(run(f.L, "return ids:getEntry(99)") == "nil");
    CHECK(run(f.L, "return ids:hasID(7)") == "true");
    CHECK(run(f.L, "return ids:hasID(8)") == "false");
}

void test_iteration(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "ids = EEex_Resource_LoadIDS('TEST', false) return 'ok'") == "ok");
    CHECK(run(f.L,
              "local t = {} ids:iterateEntries(function(e) t[#t+1] = e.m_id end) "
              "return table.concat(t, ',')") == "5,2,7,7,0");
    CHECK(run(f.L,
              "local t = {} EEex_Resource_IterateIDSEntries(ids, function(e) t[#t+1] = e.m_id "
              "return e.m_id == 2 end) return table.concat(t, ',')") == "5,2");
    CHECK(run(f.L,
              "local t = {} ids:iterateUnpackedEntries(function(id, line, start) "
              "t[#t+1] = id .. '=' .. line .. '/' .. start end) return table.concat(t, ';')") ==
          "5=FIVE(X)/FIVE;2=TWO/TWO;7=SEVEN(A,B)/SEVEN;7=SEVEN_AGAIN/SEVEN_AGAIN;0=ZERO/ZERO");
    // A true answer from the unpacked callback ends the walk too.
    CHECK(run(f.L,
              "local n = 0 ids:iterateUnpackedEntries(function(id) n = n + 1 return id == 7 end) "
              "return n") == "3");
    // `getEntry` goes through the instance method `iterateEntries`: a replaced one is honoured.
    CHECK(run(f.L,
              "local old = CAIIdList.iterateEntries local calls = 0 "
              "CAIIdList.iterateEntries = function(...) calls = calls + 1 return old(...) end "
              "ids:getEntry(2) CAIIdList.iterateEntries = old return calls") == "1");
}

void test_cached_array(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "ids = EEex_Resource_LoadIDS('TEST', true) return 'ok'") == "ok");
    CHECK(g_last_faster == 1);
    CHECK(run(f.L, "return ids.m_nArray") == "8");  // highest id 7, plus one
    CHECK(run(f.L, "return EEex_Resource_GetIDSCount(ids)") == "8");
    CHECK(run(f.L, "return ids.m_pIdArray ~= nil") == "true");
    // The lookup must not walk the list: break `iterateEntries` and read through the array.
    CHECK(run(f.L,
              "CAIIdList.iterateEntries = function() error('walked the list') end "
              "return ids:getLine(5) .. '|' .. ids:getStart(2)") == "FIVE(X)|TWO");
    // The array holds the LAST line of a duplicated id in this fake (the real loader stores every
    // line in turn); the point is that the array, not the list order, answers.
    CHECK(run(f.L, "return ids:getLine(7)") == "SEVEN_AGAIN");
    CHECK(run(f.L, "return ids:getLine(0)") == "ZERO");
    // Empty slots inside the range, ids past the end, and negative ids all answer nil.
    CHECK(run(f.L, "return ids:getEntry(1)") == "nil");
    CHECK(run(f.L, "return ids:getEntry(6)") == "nil");
    CHECK(run(f.L, "return ids:hasID(1)") == "false");
    CHECK(run(f.L, "return ids:getEntry(8)") == "nil");
    CHECK(run(f.L, "return ids:getEntry(1000000)") == "nil");
    CHECK(run(f.L, "return ids:getEntry(-1)") == "nil");
    CHECK(run(f.L, "return ids:getLine(-100)") == "nil");
    CHECK(run(f.L, "return ids:hasID(5)") == "true");
}

void test_negative_ids_disable_the_array(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "ids = EEex_Resource_LoadIDS('NEG', true) return 'ok'") == "ok");
    CHECK(g_last_faster == 1);  // it was asked for; the engine declined
    CHECK(run(f.L, "return ids.m_pIdArray") == "nil");
    CHECK(run(f.L, "return ids.m_nArray") == "0");  // the native zeroed the block first
    CHECK(run(f.L, "return ids:getLine(-5)") == "MINUS_FIVE");
    CHECK(run(f.L, "return ids:getLine(3)") == "THREE");
    CHECK(run(f.L, "return ids:getLine(4)") == "nil");
}

void test_unknown_and_empty_files(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "ids = EEex_Resource_LoadIDS('NOSUCH', true) return 'ok'") == "ok");
    CHECK(run(f.L, "return ids.m_pIdArray") == "nil");
    CHECK(run(f.L, "return ids:getCount()") == "0");
    CHECK(run(f.L, "return ids:getEntry(0)") == "nil");
    CHECK(run(f.L, "local n = 0 ids:iterateEntries(function() n = n + 1 end) return n") == "0");
    CHECK(run(f.L, "e = EEex_Resource_LoadIDS('EMPTY', true) return e:hasID(0)") == "false");
}

void test_array_get_rules(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "ids = EEex_Resource_LoadIDS('TEST', true) return 'ok'") == "ok");
    CHECK(run(f.L, "return ids.m_pIdArray:get(5).m_id") == "5");
    CHECK(run(f.L, "return ids.m_pIdArray:get(3)") == "nil");  // a null slot
    CHECK(contains(run(f.L, "return ids.m_pIdArray:get(-1)"), "'get'"));
    CHECK(contains(run(f.L, "return ids.m_pIdArray:get('a')"),
                   "invalid type 'string' for integer argument #2 in function 'get'"));
}

// ---- Tests: ownership --------------------------------------------------------------------------

void test_collector_releases_a_loaded_list(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L,
              "a = EEex_Resource_LoadIDS('TEST', true) b = EEex_Resource_LoadIDS('TEST') "
              "return 'ok'") == "ok");
    CHECK(g_destruct_calls == 0);
    CHECK(run(f.L, "a = nil b = nil collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 2);  // each list released exactly once
    CHECK(g_live_strings == 0 && g_live_nodes == 0);
}

void test_a_second_box_keeps_a_list_alive(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L,
              "a = EEex_Resource_LoadIDS('TEST') c = EEex_CastUD(a, 'CAIIdList') a = nil "
              "collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 0);
    CHECK(run(f.L, "return c:getLine(2)") == "TWO");  // still readable: no use after free
    CHECK(run(f.L, "c = nil collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 1);
}

void test_free_detaches_the_finalizer(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L,
              "a = EEex_Resource_LoadIDS('TEST', true) a:free() a = nil collectgarbage() "
              "collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 1);  // freed once by `free`, not again by the collector
    CHECK(g_live_strings == 0 && g_live_nodes == 0);
}

// ---- Tests: layout literals and registration ---------------------------------------------------

void test_layout_literals(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "return CAIIdList.sizeof") == "112");
    CHECK(run(f.L, "return CAIIdList['.offsetof'].m_idList") == "32");
    CHECK(run(f.L, "return CAIIdList['.offsetof'].m_pIdArray") == "96");
    CHECK(run(f.L, "return CAIIdList['.offsetof'].m_nArray") == "104");
    CHECK(run(f.L, "return CAIId.sizeof") == "24");
    CHECK(run(f.L, "return CAIId['.offsetof'].m_id") == "0");
    CHECK(run(f.L, "return CAIId['.offsetof'].m_line") == "8");
    CHECK(run(f.L, "return CAIId['.offsetof'].m_start") == "16");
}

void test_ids_group_is_optional(const eeex::userdata::TypeSet& types) {
    // An engine table without the IDS pieces still registers the 2DA natives, and the IDS ones
    // are absent (a loud Lua error on use, never a fake success).
    Fixture f(types, /*with_ids=*/false);
    CHECK(run(f.L, "return CAIIdList.Construct_Overload_Default") == "nil");
    CHECK(contains(run(f.L, "return EEex_Resource_LoadIDS('TEST')"), "attempt to call method"));
    CHECK(run(f.L, "return type(C2DArray.Load)") == "function");
}

void run_all(const eeex::userdata::TypeSet& types) {
    test_construct_zeroes_what_the_engine_leaves(types);
    test_load_list_arguments(types);
    test_linear_lookup(types);
    test_iteration(types);
    test_cached_array(types);
    test_negative_ids_disable_the_array(types);
    test_unknown_and_empty_files(types);
    test_array_get_rules(types);
    test_collector_releases_a_loaded_list(types);
    test_a_second_box_keeps_a_list_alive(types);
    test_free_detaches_the_finalizer(types);
    test_layout_literals(types);
    test_ids_group_is_optional(types);
}

}  // namespace

int main() {
    // The IDS types are shared by every arm64 build (ADR-0024 fact A2), so the bare common set and
    // both known builds must all offer them.
    run_all(eeex::layout::kArm64);
    for (const auto& build : eeex::layout::kBuilds) run_all(build.types);
    return TEST_MAIN_RETURN();
}

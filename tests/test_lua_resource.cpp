// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for the 2DA functions of EEex_Resource, EEex_SetUDGCFunc and the natives behind them
// (ADR-0023): lua/EEex_Resource.lua, src/lua_resource.cpp and the finalizer part of
// src/lua_userdata.cpp.
//
// HOW THE ENGINE IS FAKED
//   * `FakeTable` is a C2DArray-sized byte block. The tests read and write it at the byte offsets
//     of ADR-0023 facts A1-A4, written here as LITERALS and deliberately NOT read from
//     engine_layout.h or lua_resource.h: editing a number in either must fail a test.
//   * The fake engine follows what ADR-0023 records of the real one: a CString is ONE pointer to
//     NUL-terminated characters, the empty string is a shared "nil" buffer that is never freed,
//     `Load` frees what the table holds, then sets `m_nSizeX` to the column count plus one,
//     `m_nSizeY` to the row count, stores the column labels UPPER-CASED and the cells row by row
//     with a stride of `m_nSizeX`, and an unknown resource leaves the table empty.
//   The real sources run in a real Lua 5.2 through the same Api table the device uses. What the
//   tests cannot show is that the real engine matches the fake: that is the device run in the ADR.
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

const char kNilData[1] = {0};                    // the shared data of the empty string
void* g_nil_slot = const_cast<char*>(kNilData);  // the variable `_afxPchNil`
int g_live_strings = 0;
int g_destruct_calls = 0;
int g_load_calls = 0;
std::string g_last_assign;  // the last text given to CResRef::operator=

char* copy_text(const char* text) {
    char* copy = static_cast<char*>(std::malloc(std::strlen(text) + 1));
    std::strcpy(copy, text);
    ++g_live_strings;
    return copy;
}
void free_text(char* text) {
    if (text == nullptr || text == kNilData) return;
    std::free(text);
    --g_live_strings;
}

void fake_cstring_construct(void* self, const char* text) {
    char* copy = copy_text(text);
    std::memcpy(self, &copy, sizeof copy);
}
void fake_cstring_destruct(void* self) {
    char* copy = nullptr;
    std::memcpy(&copy, self, sizeof copy);
    free_text(copy);
}
void fake_cstring_make_upper(void* self) {
    char* text = nullptr;
    std::memcpy(&text, self, sizeof text);
    for (; *text != '\0'; ++text) *text = static_cast<char>(std::toupper(*text));
}
std::uint64_t fake_resref_assign(void* resref, const char* text) {
    g_last_assign = text;
    std::memset(resref, 0, 8);
    auto* bytes = static_cast<unsigned char*>(resref);
    for (int i = 0; i < 8 && text[i] != '\0'; ++i) {
        bytes[i] = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(text[i])));
    }
    return 0;
}

/// One 2DA of the fake game: default value, column labels, and rows (label + values).
struct Source {
    std::string deflt;
    std::vector<std::string> columns;
    std::vector<std::pair<std::string, std::vector<std::string>>> rows;
};
std::map<std::string, Source> g_sources;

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

/// Frees an array of `count` CStrings (the engine's `delete[]` of a CString array).
void free_strings(void* array, int count) {
    if (array == nullptr) return;
    auto** items = static_cast<char**>(array);
    for (int i = 0; i < count; ++i) free_text(items[i]);
    std::free(array);
}

/// What `~C2DArray` does: release the three arrays and the default, zero the resource pointer.
void fake_destruct(void* self) {
    ++g_destruct_calls;
    const int size_x = get<std::int16_t>(self, 0x30);
    const int size_y = get<std::int16_t>(self, 0x32);
    free_strings(get<void*>(self, 0x10), size_x);
    free_strings(get<void*>(self, 0x18), size_y);
    free_strings(get<void*>(self, 0x20), size_x * size_y);
    free_text(get<char*>(self, 0x28));
    put<void*>(self, 0x00, nullptr);
}

char** new_strings(int count) {
    auto** items = static_cast<char**>(std::calloc(count > 0 ? count : 1, sizeof(char*)));
    for (int i = 0; i < count; ++i) items[i] = const_cast<char*>(kNilData);
    return items;
}
void set_item(char** items, int index, const std::string& text, bool upper) {
    free_text(items[index]);
    items[index] = copy_text(text.c_str());
    if (upper) {
        for (char* p = items[index]; *p != '\0'; ++p) *p = static_cast<char>(std::toupper(*p));
    }
}

/// What `C2DArray::Load` leaves behind, from `g_sources` (ADR-0023 facts A2-A4).
void fake_load(void* self, const void* resref) {
    ++g_load_calls;
    // Release the previous content first, as the real Load does.
    free_strings(get<void*>(self, 0x10), get<std::int16_t>(self, 0x30));
    free_strings(get<void*>(self, 0x18), get<std::int16_t>(self, 0x32));
    free_strings(get<void*>(self, 0x20),
                 get<std::int16_t>(self, 0x30) * get<std::int16_t>(self, 0x32));
    put<std::int16_t>(self, 0x30, 0);
    put<std::int16_t>(self, 0x32, 0);
    put<void*>(self, 0x10, nullptr);
    put<void*>(self, 0x18, nullptr);
    put<void*>(self, 0x20, nullptr);
    char name[9] = {};
    std::memcpy(name, resref, 8);
    const auto found = g_sources.find(name);
    if (found == g_sources.end()) return;  // an unknown resource leaves the table empty
    const Source& source = found->second;
    const int columns = static_cast<int>(source.columns.size());
    const int rows = static_cast<int>(source.rows.size());
    const int size_x = columns + 1;
    char** names_x = new_strings(size_x);
    char** names_y = new_strings(rows);
    char** cells = new_strings(size_x * rows);
    for (int x = 0; x < columns; ++x) set_item(names_x, x, source.columns[x], true);
    for (int y = 0; y < rows; ++y) {
        set_item(names_y, y, source.rows[y].first, true);
        for (int x = 0; x < columns; ++x) {
            set_item(cells, y * size_x + x, source.rows[y].second[x], false);
        }
    }
    char* old_default = get<char*>(self, 0x28);
    free_text(old_default);
    put<char*>(self, 0x28, copy_text(source.deflt.c_str()));
    put<std::int16_t>(self, 0x30, static_cast<std::int16_t>(size_x));
    put<std::int16_t>(self, 0x32, static_cast<std::int16_t>(rows));
    put<void*>(self, 0x10, names_x);
    put<void*>(self, 0x18, names_y);
    put<void*>(self, 0x20, cells);
}

eeex::resource::Engine fake_engine() {
    eeex::resource::Engine e;
    e.c2da_destruct = &fake_destruct;
    e.c2da_load = &fake_load;
    e.resref_assign = &fake_resref_assign;
    e.cstring_construct = &fake_cstring_construct;
    e.cstring_destruct = &fake_cstring_destruct;
    e.cstring_make_upper = &fake_cstring_make_upper;
    e.cstring_nil = &g_nil_slot;
    return e;
}

void reset_fake() {
    g_live_strings = 0;
    g_destruct_calls = 0;
    g_load_calls = 0;
    g_last_assign.clear();
    g_sources.clear();
    // TEST: 2 columns, 3 rows. The cells of row R3 are upper-case so that the value searches
    // (which compare with an upper-cased needle) can find them.
    g_sources["TEST"] = {
        "DEF", {"Alpha", "Beta"}, {{"r1", {"x", "y"}}, {"r2", {"z", "*"}}, {"r3", {"Q", "W"}}}};
    // WIDE: 3 columns and 2 rows, so `m_nSizeX` (4) and `m_nSizeY` (2) differ: a wrong stride in
    // the cell index cannot hide behind a square table.
    g_sources["WIDE"] = {
        "-", {"A", "B", "C"}, {{"top", {"1", "2", "3"}}, {"bottom", {"4", "5", "6"}}}};
    g_sources["EMPTY"] = {"-", {}, {}};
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
    eeex::resource::Engine engine = fake_engine();
    explicit Fixture(const eeex::userdata::TypeSet& types) {
        reset_fake();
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
        CHECK(res.ok && res.stack_restored && res.count == 9);
        load_file(L, EEEX_UTILITY_LUA, "EEex_Utility.lua");
        load_file(L, EEEX_SUPPORT_LUA, "EEex_Support.lua");
        load_file(L, EEEX_RESOURCE_LUA, "EEex_Resource.lua");
    }
    ~Fixture() { lua_close(L); }
};

// ---- Tests: the structure and the engine natives
// -------------------------------------------------

void test_construct_writes_the_engines_empty_state(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    alignas(16) unsigned char block[0x38];
    std::memset(block, 0xAA, sizeof block);  // as malloc'd memory that was not cleared
    eeex::userdata::push_typed(f.L, "C2DArray", block);
    lua_setglobal(f.L, "arr");
    CHECK(run(f.L, "arr:Construct() return 'ok'") == "ok");
    for (std::size_t i = 0; i < sizeof block; ++i) {
        if (i >= 0x28 && i < 0x30) continue;  // m_default: checked below
        CHECK(block[i] == 0);
    }
    CHECK(get<void*>(block, 0x28) == g_nil_slot);  // the VALUE of _afxPchNil, not its address
    CHECK(g_last_assign.empty());                  // the name was assigned "" (a zeroed CResRef)
    // An empty table: every read gives the default, which is the empty string.
    CHECK(run(f.L, "return EEex_Resource_Get2DADefault(arr) == ''") == "true");
    CHECK(run(f.L, "return EEex_Resource_GetAt2DAPoint(arr, 0, 0) == ''") == "true");
    CHECK(run(f.L, "return select('#', EEex_Resource_Get2DADimensions(arr))") == "2");
    CHECK(run(f.L, "return EEex_Resource_Get2DADimensions(arr)") == "0");
    CHECK(g_live_strings == 0);
}

void test_load_accepts_string_and_resref(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    alignas(16) unsigned char block[0x38];
    eeex::userdata::push_typed(f.L, "C2DArray", block);
    lua_setglobal(f.L, "arr");
    alignas(8) unsigned char resref[8] = {'T', 'E', 'S', 'T', 0, 0, 0, 0};
    eeex::userdata::push_typed(f.L, "CResRef", resref);
    lua_setglobal(f.L, "ref");
    CHECK(run(f.L, "arr:Construct() arr:Load(ref) return EEex_Resource_Get2DADimensions(arr)") ==
          "3");
    CHECK(g_load_calls == 1);
    // A Lua string goes through the engine's CResRef::operator= (upper-casing, 8 characters).
    CHECK(run(f.L, "arr:Load('test') return EEex_Resource_GetAt2DAPoint(arr, 0, 0)") == "x");
    CHECK(g_last_assign == "test");
    CHECK(g_load_calls == 2);
    CHECK(run(f.L, "arr:Destruct() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 1);
    CHECK(g_live_strings == 0);
}

void test_argument_errors(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    alignas(16) unsigned char block[0x38];
    eeex::userdata::push_typed(f.L, "C2DArray", block);
    lua_setglobal(f.L, "arr");
    CHECK(run(f.L, "arr:Construct() arr:Load(5)") ==
          "ERR: [string \"arr:Construct() arr:Load(5)\"]:1: bad argument #2 to 'Load' (CResRef or "
          "string expected, got number)");
    CHECK(contains(run(f.L, "arr:GetAtPoint('a', 1)"),
                   "invalid type 'string' for integer argument #2 in function 'GetAtPoint'"));
    CHECK(contains(run(f.L, "arr:GetAtPoint(1)"),
                   "integer argument #3 missing in function 'GetAtPoint'"));
    CHECK(contains(run(f.L, "arr:GetAtLabels({}, 'a')"),
                   "bad argument #2 to 'GetAtLabels' (string expected, got table)"));
    CHECK(contains(run(f.L, "return arr.m_pNamesX == nil"), "true"));
    CHECK(contains(run(f.L, "return C2DArray.Construct(nil)"),
                   "invalid 'self' in calling function 'Construct'"));
    CHECK(g_live_strings == 0);
}

// ---- Tests: the Lua functions over a loaded table
// ------------------------------------------------

void test_reading(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "a = EEex_Resource_Load2DA('TEST') return EEex_Resource_Get2DADimensions(a)") ==
          "3");
    CHECK(run(f.L, "local x, y = EEex_Resource_Get2DADimensions(a) return x .. ',' .. y") == "3,3");
    CHECK(run(f.L, "local x, y = a:getMaxIndices() return x .. ',' .. y") == "1,2");
    CHECK(run(f.L, "return a:getDefault()") == "DEF");
    // Labels are stored upper-cased; indexes outside the table give "".
    CHECK(run(f.L, "return a:getColumnLabel(0) .. a:getColumnLabel(1)") == "ALPHABETA");
    CHECK(run(f.L, "return a:getColumnLabel(2) == '' and a:getColumnLabel(-1) == ''") == "true");
    CHECK(run(f.L, "return a:getRowLabel(0) .. a:getRowLabel(2)") == "R1R3");
    CHECK(run(f.L, "return a:getRowLabel(3) == '' and a:getRowLabel(-1) == ''") == "true");
    // Cells by index: inside, and every kind of outside gives the default.
    CHECK(run(f.L,
              "return a:getAtPoint(0, 0) .. a:getAtPoint(1, 0) .. a:getAtPoint(0, 1) .. "
              "a:getAtPoint(1, 2)") == "xyzW");
    // Column index 2 is the slot of the row-label column: inside `m_nSizeX`, so it reads the
    // (empty) cell the engine allocated there, not the default (ADR-0023 fact A4).
    CHECK(run(f.L, "return a:getAtPoint(2, 0) == ''") == "true");
    CHECK(run(f.L, "return a:getAtPoint(3, 0)") == "DEF");
    CHECK(run(f.L, "return a:getAtPoint(-1, 0)") == "DEF");
    CHECK(run(f.L, "return a:getAtPoint(0, 3)") == "DEF");
    CHECK(run(f.L, "return a:getAtPoint(0, -1)") == "DEF");
    // Cells by label: case does not matter; a missing label gives the default.
    CHECK(run(f.L, "return a:getAtLabels('beta', 'R1') .. a:getAtLabels('ALPHA', 'r3')") == "yQ");
    CHECK(run(f.L, "return a:getAtLabels('nope', 'r1')") == "DEF");
    CHECK(run(f.L, "return a:getAtLabels('alpha', 'nope')") == "DEF");
    // The functions and the instance methods are the same objects.
    CHECK(run(f.L,
              "return a.getAtPoint == EEex_Resource_GetAt2DAPoint and a.free == "
              "EEex_Resource_Free2DA") == "true");
    // Label searches.
    CHECK(run(f.L, "return a:findColumnLabel('beta') .. a:findRowLabel('r3')") == "12");
    CHECK(run(f.L, "return a:findColumnLabel('zzz') .. a:findRowLabel('zzz')") == "-1-1");
    // Value searches: the needle is upper-cased, the cells are not, so lower-case cells are never
    // found (upstream's behaviour, ADR-0023 "What upstream does" fact U4).
    CHECK(run(f.L, "return a:findColumnIndex(2, 'w')") == "1");
    CHECK(run(f.L, "return a:findRowIndex(0, 'q')") == "2");
    CHECK(run(f.L, "return a:findColumnIndex(0, 'x')") == "-1");
    CHECK(run(f.L, "return a:findColumnIndex(9, 'w')") == "-1");
    CHECK(g_destruct_calls == 0);
}

void test_non_square_table(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L,
              "w = EEex_Resource_Load2DA('WIDE') local x, y = w:getDimensions() return x .. ',' .. "
              "y") == "4,2");
    CHECK(run(f.L,
              "local s = '' for r = 0, 1 do for c = 0, 2 do s = s .. w:getAtPoint(c, r) end end "
              "return s") == "123456");
    CHECK(run(f.L,
              "return w:getAtLabels('c', 'bottom') .. w:getAtLabels('a', 'bottom') .. "
              "w:getAtLabels('b', 'top')") == "642");
    CHECK(
        run(f.L, "local s = '' w:iterateColumnIndex(2, function(i, v) s = s .. v end) return s") ==
        "36");
    CHECK(run(f.L, "local s = '' w:iterateRowIndex(1, function(i, v) s = s .. v end) return s") ==
          "456");
}

void test_iteration(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "a = EEex_Resource_Load2DA('TEST') return 'ok'") == "ok");
    CHECK(
        run(f.L,
            "local s = '' a:iterateColumnIndex(1, function(i, v) s = s .. i .. v end) return s") ==
        "0y1*2W");
    CHECK(run(f.L,
              "local s = '' a:iterateColumnIndex(1, function(i, v) s = s .. v return i == 1 end) "
              "return s") == "y*");
    CHECK(
        run(f.L,
            "local s = '' a:iterateColumnLabel('alpha', function(i, v) s = s .. v end) return s") ==
        "xzQ");
    CHECK(run(f.L,
              "local s = '' a:iterateRowIndex(2, function(i, v) s = s .. i .. v end) return s") ==
          "0Q1W");
    CHECK(
        run(f.L, "local s = '' a:iterateRowLabel('r2', function(i, v) s = s .. v end) return s") ==
        "z*");
    // Out-of-range or unknown does nothing.
    CHECK(run(f.L,
              "local n = 0 a:iterateColumnIndex(3, function() n = n + 1 end) a:iterateRowIndex(3, "
              "function() n = n + 1 end) a:iterateColumnLabel('zzz', function() n = n + 1 end) "
              "a:iterateRowLabel('zzz', function() n = n + 1 end) return n") == "0");
    // Row iterators.
    CHECK(run(f.L,
              "local s = '' for row in a:getRowTableItr() do s = s .. table.concat(row, ',') .. "
              "';' end return s") == "x,y;z,*;Q,W;");
    CHECK(run(f.L,
              "local s = '' for row in a:getRowTableIterator(true) do s = s .. table.concat(row, "
              "',') .. ';' end return s") == "R1,x,y;R2,z,*;R3,Q,W;");
    CHECK(run(f.L,
              "local s = '' for label, p, q in a:getRowValuesItr(true) do s = s .. label .. p .. q "
              ".. ';' end return s") == "R1xy;R2z*;R3QW;");
    CHECK(run(f.L,
              "local s = '' for p, q in a:getRowValuesIterator() do s = s .. p .. q .. ';' end "
              "return s") == "xy;z*;QW;");
    CHECK(run(f.L,
              "local s = '' for q, p in a:getRowColumnsItr(nil, 1, 0) do s = s .. q .. p .. ';' "
              "end return s") == "yx;*z;WQ;");
    CHECK(run(f.L,
              "local s = '' for p, label, q in a:getRowColumnsIterator(2, 0, 1) do s = s .. p .. "
              "label .. q .. ';' end return s") == "xR1y;zR2*;QR3W;");
    CHECK(run(f.L,
              "local s = '' for q, p in a:getRowColumnsByLabelItr(nil, 'beta', 'alpha') do s = s "
              ".. q .. p .. ';' end return s") == "yx;*z;WQ;");
    CHECK(run(f.L,
              "local s = '' for label, q in a:getRowColumnsByLabelIterator(1, 'beta') do s = s .. "
              "label .. q .. ';' end return s") == "R1y;R2*;R3W;");
    // A label that does not exist reads the default (index -1 is outside the table).
    CHECK(run(f.L,
              "local s = '' for q in a:getRowColumnsByLabelItr(nil, 'nope') do s = s .. q .. ';' "
              "end return s") == "DEF;DEF;DEF;");
}

void test_load_of_unknown_and_empty_tables(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "u = EEex_Resource_Load2DA('NOPE') return EEex_Resource_Get2DADimensions(u)") ==
          "0");
    CHECK(run(f.L, "return u:getAtPoint(0, 0) == '' and u:getDefault() == ''") == "true");
    CHECK(run(f.L, "local n = 0 for row in u:getRowTableItr() do n = n + 1 end return n") == "0");
    CHECK(run(f.L, "e = EEex_Resource_Load2DA('EMPTY') return e:getDefault()") == "-");
    CHECK(run(f.L, "local x, y = e:getDimensions() return x .. ',' .. y") == "1,0");
    CHECK(run(f.L, "local x, y = e:getMaxIndices() return x .. ',' .. y") == "-1,-1");
}

// ---- Tests: ownership and the garbage collector
// ---------------------------------------------------

void test_garbage_collection_releases_a_loaded_table(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L,
              "a = EEex_Resource_Load2DA('TEST') b = EEex_Resource_Load2DA('TEST') return 'ok'") ==
          "ok");
    CHECK(g_live_strings > 0);
    CHECK(run(f.L, "a = nil collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 1);  // only the table that became unreachable
    CHECK(run(f.L, "b = nil collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 2);
    CHECK(g_live_strings == 0);  // every string the fake engine allocated was released
}

void test_a_second_box_keeps_a_loaded_table_alive(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L,
              "a = EEex_Resource_Load2DA('TEST') c = EEex_CastUD(a, 'C2DArray') a = nil return "
              "'ok'") == "ok");
    CHECK(run(f.L, "collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 0);  // c still refers to the table: it must stay usable
    CHECK(run(f.L, "return c:getAtPoint(1, 1)") == "*");
    CHECK(run(f.L, "c = nil collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 1);
    CHECK(g_live_strings == 0);
}

void test_free_detaches_the_finalizer(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L, "a = EEex_Resource_Load2DA('TEST') a:free() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 1);
    CHECK(run(f.L, "a = nil collectgarbage() collectgarbage() return 'ok'") == "ok");
    CHECK(g_destruct_calls == 1);  // the collector must not release it a second time
    CHECK(g_live_strings == 0);
}

// ---- Tests: EEex_SetUDGCFunc on its own
// ------------------------------------------------------------

void test_set_udgc_func(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    // A block of the evidenced size, owned by the test (never freed by the collector).
    alignas(16) unsigned char block[0x18];
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(run(f.L,
              "calls = {} EEex_SetUDGCFunc(obj, function(o) calls[#calls + 1] = EEex_UDToPtr(o) "
              "end) return 'ok'") == "ok");
    CHECK(run(f.L, "obj = nil collectgarbage() collectgarbage() return #calls") == "1");
    // The function received a userdata that refers to the same object.
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(run(f.L, "return calls[1] == EEex_UDToPtr(obj)") == "true");

    // Replacing: only the last function runs. Clearing with nil: nothing runs.
    CHECK(run(f.L,
              "log = '' EEex_SetUDGCFunc(obj, function() log = log .. 'first' end) "
              "EEex_SetUDGCFunc(obj, function() log = log .. 'second' end) obj = nil "
              "collectgarbage() collectgarbage() return log") == "second");
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(run(f.L,
              "log = '' EEex_SetUDGCFunc(obj, function() log = 'ran' end) EEex_SetUDGCFunc(obj, "
              "nil) obj = nil collectgarbage() collectgarbage() return log == ''") == "true");

    // The finalizer belongs to the OBJECT, not to one box (upstream counts boxes per pointer): a
    // second box made after the registration keeps the object alive, and the function runs once,
    // when the LAST box is collected, with that last box.
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(
        run(f.L,
            "calls = {} EEex_SetUDGCFunc(obj, function(o) calls[#calls + 1] = EEex_UDToPtr(o) end) "
            "second = EEex_CastUD(obj, 'CPtrList::CNode') third = EEex_PtrToUD(EEex_UDToPtr(obj), "
            "'CPtrList::CNode') obj = nil collectgarbage() collectgarbage() return #calls") == "0");
    CHECK(run(f.L, "second = nil collectgarbage() collectgarbage() return #calls") == "0");
    CHECK(run(f.L, "third = nil collectgarbage() collectgarbage() return #calls") == "1");
    CHECK(run(f.L, "collectgarbage() collectgarbage() return #calls") == "1");  // never twice
    // Clearing the function with nil from ANY box clears it for the object, and the boxes still
    // count: nothing runs, and nothing breaks, when they die.
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(run(f.L,
              "log = '' EEex_SetUDGCFunc(obj, function() log = 'ran' end) other = EEex_CastUD(obj, "
              "'CPtrList::CNode') EEex_SetUDGCFunc(other, nil) obj = nil other = nil "
              "collectgarbage() "
              "collectgarbage() return log == ''") == "true");
    // After the record is gone a new registration for the same address starts afresh.
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(run(f.L,
              "log = '' EEex_SetUDGCFunc(obj, function() log = log .. 'again' end) obj = nil "
              "collectgarbage() collectgarbage() return log") == "again");

    // A failing function never reaches the caller of the collector.
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(run(f.L,
              "EEex_SetUDGCFunc(obj, function() error('boom') end) obj = nil collectgarbage() "
              "collectgarbage() return 'survived'") == "survived");

    // Bad arguments.
    CHECK(contains(run(f.L, "EEex_SetUDGCFunc(1, nil)"),
                   "bad argument #1 to 'EEex_SetUDGCFunc' (userdata expected, got number)"));
    eeex::userdata::push_typed(f.L, "CPtrList::CNode", block);
    lua_setglobal(f.L, "obj");
    CHECK(contains(run(f.L, "EEex_SetUDGCFunc(obj, 5)"),
                   "bad argument #2 to 'EEex_SetUDGCFunc' (function or nil expected, got number)"));
    // A full userdata that is not an engine object (no registered metatable) is refused.
    lua_newuserdata(f.L, sizeof(void*));
    lua_setglobal(f.L, "plain");
    CHECK(contains(run(f.L, "EEex_SetUDGCFunc(plain, nil)"),
                   "bad argument #1 to 'EEex_SetUDGCFunc' (an engine object expected)"));
    CHECK(contains(run(f.L, "EEex_SetUDGCFunc()"),
                   "bad argument #1 to 'EEex_SetUDGCFunc' (userdata expected, got no value)"));
}

void test_array_helpers(const eeex::userdata::TypeSet& types) {
    Fixture f(types);
    CHECK(run(f.L,
              "a = EEex_Resource_Load2DA('TEST') return "
              "a.m_pNamesX:getReference(1).m_pchData:get()") == "BETA");
    CHECK(run(f.L, "return a.m_pArray:getReference(3).m_pchData:get()") ==
          "z");  // row 1, column 0: stride 3
    CHECK(contains(run(f.L, "return a.m_pNamesX:getReference(-1)"), "integer"));
    CHECK(run(f.L, "return a.m_default.m_pchData:get()") == "DEF");
    CHECK(run(f.L, "return a.m_nSizeX .. ',' .. a.m_nSizeY") == "3,3");
    CHECK(run(f.L, "return C2DArray.sizeof") == "56");
    CHECK(run(f.L, "return C2DArray['.offsetof'].m_pArray") == "32");
}

void run_all(const eeex::userdata::TypeSet& types) {
    test_construct_writes_the_engines_empty_state(types);
    test_load_accepts_string_and_resref(types);
    test_argument_errors(types);
    test_reading(types);
    test_non_square_table(types);
    test_iteration(types);
    test_load_of_unknown_and_empty_tables(types);
    test_garbage_collection_releases_a_loaded_table(types);
    test_a_second_box_keeps_a_loaded_table_alive(types);
    test_free_detaches_the_finalizer(types);
    test_set_udgc_func(types);
    test_array_helpers(types);
}

}  // namespace

int main() {
    // The 2DA types are shared by every arm64 build, so every type set that includes the common
    // list must offer them: the bare common set and both known builds.
    run_all(eeex::layout::kArm64);
    for (const auto& build : eeex::layout::kBuilds) run_all(build.types);
    return TEST_MAIN_RETURN();
}

// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_resource.cpp - see lua_resource.h. Behaviour, evidence and the named differences from
// upstream are in docs/adr/0023-resource-2da.md.
//
// LUA ERRORS AND C++ OBJECTS
//   `Api::error` leaves the C function with a `longjmp`, which skips destructors. So every
//   function below validates ALL its arguments before it touches an engine object that must be
//   cleaned up (the temporary CString of a label search), and no Lua call sits between the
//   "construct" and the "destruct" of such an object.
#include "lua_resource.h"

#include <cstddef>
#include <cstring>

#include "lua_args.h"
#include "lua_userdata.h"

namespace eeex::resource {

namespace {

constexpr int kTypeString = 4;
constexpr int kTypeTable = 5;
constexpr int kTypeUserdata = 7;

const lua::Api* g_api = nullptr;
const Engine* g_engine = nullptr;

// ---- Reading the engine's structure ------------------------------------------------------------
//
// All reads go through memcpy: the offsets are not guaranteed to be aligned for the host's
// strictest rules and the compiler must not assume what the engine's memory holds.

template <typename T>
T read_at(const void* base, std::size_t offset) {
    T value;
    std::memcpy(&value, static_cast<const unsigned char*>(base) + offset, sizeof value);
    return value;
}

/// The address of the CString at index `index` of the CString array that starts at `array`.
unsigned char* cstring_at(void* array, std::int64_t index) {
    return static_cast<unsigned char*>(array) + static_cast<std::size_t>(index) * sizeof(void*);
}

/// The cell CString at (x, y), or `m_default` when the point is outside the table. This is the
/// whole of upstream's `GetAtPoint` (an inline function there, read in its code) and what the
/// engine's own `GetAtLong` does before it converts the text to a number (ADR-0023 fact A2).
void* cell_or_default(void* self, std::int64_t x, std::int64_t y) {
    const std::int64_t size_x = read_at<std::int16_t>(self, kSizeXOffset);
    const std::int64_t size_y = read_at<std::int16_t>(self, kSizeYOffset);
    void* cells = read_at<void*>(self, kCellsOffset);
    if (x >= 0 && x < size_x && y >= 0 && y < size_y && cells != nullptr) {
        return cstring_at(cells, y * size_x + x);
    }
    return static_cast<unsigned char*>(self) + kDefaultOffset;
}

/// The index of the label `label` in the `count` CStrings at `names`, or -1. The label is
/// upper-cased by the engine's own `CString::MakeUpper` (the same function `Load` used when it
/// stored the labels, so the two always agree) and compared byte for byte.
std::int64_t find_label(const void* names, std::int64_t count, const char* label) {
    alignas(8) unsigned char wanted[sizeof(void*)];
    g_engine->cstring_construct(wanted, label);
    g_engine->cstring_make_upper(wanted);
    const char* wanted_text = read_at<const char*>(wanted, 0);
    std::int64_t found = -1;
    if (names != nullptr) {
        for (std::int64_t i = 0; i < count; ++i) {
            const char* existing = read_at<const char*>(names, static_cast<std::size_t>(i) * 8);
            if (existing != nullptr && std::strcmp(existing, wanted_text) == 0) {
                found = i;
                break;
            }
        }
    }
    g_engine->cstring_destruct(wanted);
    return found;
}

/// Pushes the CString at `address` as a typed userdata.
void push_cstring(lua_State* L, void* address) {
    userdata::push_typed(L, "CString", address);
}

// ---- The natives of C2DArray
// ----------------------------------------------------------------------

/// Lua: `array:Construct()`. Writes the state the engine's inlined constructor writes (ADR-0023
/// fact A3, read from `GetMovieStrings`): every byte zero, the resource name assigned the empty
/// text, and `m_default` set to the shared empty string. NOT zeroing `m_default` is the point:
/// `Load` assigns to it and `~C2DArray` destroys it, both of which need a real CString.
int c2da_construct(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "Construct");
    if (self == nullptr) return 0;
    std::memset(self, 0, kC2DArraySize);
    (void)g_engine->resref_assign(static_cast<unsigned char*>(self) + kResRefOffset, "");
    // `m_default` takes the VALUE of `_afxPchNil` (a pointer to the empty string's data), not the
    // address of the variable.
    void* nil_data = *g_engine->cstring_nil;
    std::memcpy(static_cast<unsigned char*>(self) + kDefaultOffset, &nil_data, sizeof nil_data);
    return 0;
}

/// Lua: `array:Destruct()`. Frees what the table owns; the memory of `array` itself stays.
int c2da_destruct(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "Destruct");
    if (self == nullptr) return 0;
    g_engine->c2da_destruct(self);
    return 0;
}

/// Lua: `array:Load(resref)`. `resref` is a `CResRef` userdata (upstream's form). A Lua string is
/// also accepted and turned into a CResRef with the engine's own `CResRef::operator=`: an
/// extension that lets scripts skip the stack-manager dance (ADR-0023 decision 3).
int c2da_load(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "Load");
    if (self == nullptr) return 0;
    const int tag = g_api->type(L, 2);
    if (tag == kTypeString) {
        const char* text = g_api->tolstring(L, 2, nullptr);
        alignas(8) unsigned char resref[kResRefSize];
        (void)g_engine->resref_assign(resref, text);
        g_engine->c2da_load(self, resref);
        return 0;
    }
    if (tag != kTypeUserdata) {
        g_api->error(L, "bad argument #2 to 'Load' (CResRef or string expected, got %s)",
                     g_api->typename_of(L, tag));
        return 0;
    }
    void* resref = userdata::box_address(L, 2);
    if (resref == nullptr) {
        g_api->error(L, "invalid 'resref' in calling function 'Load'");
        return 0;
    }
    g_engine->c2da_load(self, resref);
    return 0;
}

/// Lua: `array:GetAtPoint(x, y)`: a CString userdata (the cell, or `m_default` out of range).
int c2da_get_at_point(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "GetAtPoint");
    if (self == nullptr) return 0;
    std::int64_t x = 0;
    std::int64_t y = 0;
    if (!lua::args::integer_argument(*g_api, L, 2, "GetAtPoint", -2147483648LL, 2147483647LL, false,
                                     x) ||
        !lua::args::integer_argument(*g_api, L, 3, "GetAtPoint", -2147483648LL, 2147483647LL, false,
                                     y)) {
        return 0;
    }
    push_cstring(L, cell_or_default(self, x, y));
    return 1;
}

/// The column index of `label` in `self`, or -1.
std::int64_t column_of(void* self, const char* label) {
    return find_label(read_at<void*>(self, kNamesXOffset),
                      read_at<std::int16_t>(self, kSizeXOffset), label);
}

/// The row index of `label` in `self`, or -1.
std::int64_t row_of(void* self, const char* label) {
    return find_label(read_at<void*>(self, kNamesYOffset),
                      read_at<std::int16_t>(self, kSizeYOffset), label);
}

/// Lua: `array:GetAtLabels(columnLabel, rowLabel)`: the cell where the two (upper-cased) labels
/// meet, or `m_default` when either is missing.
int c2da_get_at_labels(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "GetAtLabels");
    if (self == nullptr) return 0;
    const char* column = lua::args::text_argument(*g_api, L, 2, "GetAtLabels");
    if (column == nullptr) return 0;
    const char* row = lua::args::text_argument(*g_api, L, 3, "GetAtLabels");
    if (row == nullptr) return 0;
    const std::int64_t x = column_of(self, column);
    const std::int64_t y = x < 0 ? -1 : row_of(self, row);
    push_cstring(L, x < 0 || y < 0 ? static_cast<unsigned char*>(self) + kDefaultOffset
                                   : cell_or_default(self, x, y));
    return 1;
}

/// Lua: `array:FindColumnLabel(label)`: the column index, or -1.
int c2da_find_column_label(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "FindColumnLabel");
    if (self == nullptr) return 0;
    const char* label = lua::args::text_argument(*g_api, L, 2, "FindColumnLabel");
    if (label == nullptr) return 0;
    g_api->pushnumber(L, static_cast<double>(column_of(self, label)));
    return 1;
}

/// Lua: `array:FindRowLabel(label)`: the row index, or -1.
int c2da_find_row_label(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "FindRowLabel");
    if (self == nullptr) return 0;
    const char* label = lua::args::text_argument(*g_api, L, 2, "FindRowLabel");
    if (label == nullptr) return 0;
    g_api->pushnumber(L, static_cast<double>(row_of(self, label)));
    return 1;
}

// ---- The helper types
// ---------------------------------------------------------------------------------

/// Lua: `names:getReference(index)`: the CString at `index` of a label or cell array. Like
/// upstream there is NO bounds check (the array does not know its own length): the caller reads
/// `m_nSizeX` / `m_nSizeY`. Unlike upstream a NEGATIVE index is refused instead of wrapping to a
/// huge unsigned offset (ADR-0023 decision 4).
int variable_array_get_reference(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "getReference");
    if (self == nullptr) return 0;
    std::int64_t index = 0;
    if (!lua::args::integer_argument(*g_api, L, 2, "getReference", 0, 2147483647LL, false, index)) {
        return 0;
    }
    push_cstring(L, cstring_at(self, index));
    return 1;
}

/// Lua: `chars:get()`: the NUL-terminated text a `CharString` refers to (the value of a
/// `CString.m_pchData`, which the engine always keeps NUL-terminated).
int char_string_get(lua_State* L) {
    const void* self = lua::args::self_argument(*g_api, L, "get");
    if (self == nullptr) return 0;
    g_api->pushstring(L, static_cast<const char*>(self));
    return 1;
}

// ---- The natives of CAIIdList (ADR-0024)
// -------------------------------------------------------------------

/// Lua: `ids:Construct_Overload_Default()` (upstream's `Construct1`). The engine's constructor
/// writes the vtable, the empty resource name, the empty entry list and the "no array" flag, but
/// NOT the array pointer and its length at +0x60 / +0x68 (ADR-0024 fact A3). Memory from
/// `EEex_NewUD` is not cleared (ADR-0016), so the whole block is zeroed first: a list that was
/// never loaded then reads `m_pIdArray` as nil and `m_nArray` as 0 instead of garbage.
int ids_construct(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "Construct_Overload_Default");
    if (self == nullptr) return 0;
    std::memset(self, 0, kCAIIdListSize);
    g_engine->ids_construct(self);
    return 0;
}

/// Lua: `ids:Destruct()`. The engine frees every entry, the entry list and the array; the memory
/// of `ids` itself stays (the caller frees it with `EEex_FreeUD`).
int ids_destruct(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "Destruct");
    if (self == nullptr) return 0;
    g_engine->ids_destruct(self);
    return 0;
}

/// Lua: `ids:LoadList_Overload_Resref(resref, faster)`. `resref` is a `CResRef` userdata or (an
/// extension, ADR-0024 decision 3) a Lua string. `faster` asks for the array indexed by id; the
/// engine builds it only when no id is negative. It is required, and a Lua boolean is accepted as
/// well as a number (upstream's code passes `cacheAsArray or false`): true is 1, false is 0.
int ids_load_list(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "LoadList_Overload_Resref");
    if (self == nullptr) return 0;
    // Validate every argument before any engine object exists (see the file comment).
    const int tag = g_api->type(L, 2);
    const char* text = nullptr;
    std::uint64_t resref = 0;
    if (tag == kTypeString) {
        text = g_api->tolstring(L, 2, nullptr);
    } else if (tag == kTypeUserdata) {
        const void* box = userdata::box_address(L, 2);
        if (box == nullptr) {
            g_api->error(L, "invalid 'resref' in calling function 'LoadList_Overload_Resref'");
            return 0;
        }
        resref = read_at<std::uint64_t>(box, 0);
    } else {
        g_api->error(
            L, "bad argument #2 to 'LoadList_Overload_Resref' (CResRef or string expected, got %s)",
            g_api->typename_of(L, tag));
        return 0;
    }
    // `faster` follows the shared integer rules (lua_args.h): a boolean is 0 or 1, a number is
    // truncated, a missing argument raises with upstream's wording.
    std::int64_t faster = 0;
    if (!lua::args::integer_argument(*g_api, L, 3, "LoadList_Overload_Resref", -2147483648LL,
                                     2147483647LL, false, faster)) {
        return 0;
    }
    if (text != nullptr) {
        alignas(8) unsigned char name[kResRefSize];
        (void)g_engine->resref_assign(name, text);
        resref = read_at<std::uint64_t>(name, 0);
    }
    g_engine->ids_load_list(self, resref, static_cast<int>(faster));
    return 0;
}

/// Lua: `array:get(index)`: the `CAIId` the pointer at `index` refers to, or nil for a null slot.
/// Like upstream there is no upper bound (the array does not know its length: the caller compares
/// with `m_nArray`); a negative index is refused (ADR-0024 decision 4).
int id_array_get(lua_State* L) {
    void* self = lua::args::self_argument(*g_api, L, "get");
    if (self == nullptr) return 0;
    std::int64_t index = 0;
    if (!lua::args::integer_argument(*g_api, L, 2, "get", 0, 2147483647LL, false, index)) {
        return 0;
    }
    void* entry = read_at<void*>(self, static_cast<std::size_t>(index) * sizeof(void*));
    if (entry == nullptr) {
        g_api->pushnil(L);
    } else {
        userdata::push_typed(L, "CAIId", entry);
    }
    return 1;
}

// ---- Registration
// ---------------------------------------------------------------------------------------

/// Stores the C function `function` as `<global table named table>.<name>`; the table must exist.
void add_method(lua_State* L, const char* table, const char* name, lua::CFunction function) {
    g_api->getglobal(L, table);
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->error(L, "type '%s' is not registered", table);
        return;
    }
    g_api->pushcclosure(L, function, 0);
    g_api->setfield(L, -2, name);
    g_api->settop(L, -2);  // pop the table
}

/// Runs INSIDE lua_pcallk (see register_resource).
int register_body(lua_State* L) {
    add_method(L, "C2DArray", "Construct", &c2da_construct);
    add_method(L, "C2DArray", "Destruct", &c2da_destruct);
    add_method(L, "C2DArray", "Load", &c2da_load);
    add_method(L, "C2DArray", "GetAtPoint", &c2da_get_at_point);
    add_method(L, "C2DArray", "GetAtLabels", &c2da_get_at_labels);
    add_method(L, "C2DArray", "FindColumnLabel", &c2da_find_column_label);
    add_method(L, "C2DArray", "FindRowLabel", &c2da_find_row_label);
    add_method(L, "VariableArray<CString>", "getReference", &variable_array_get_reference);
    add_method(L, "CharString", "get", &char_string_get);
    return 0;
}

/// The IDS natives; registered only when every IDS engine piece resolved (ADR-0024).
int register_ids_body(lua_State* L) {
    add_method(L, "CAIIdList", "Construct_Overload_Default", &ids_construct);
    add_method(L, "CAIIdList", "Destruct", &ids_destruct);
    add_method(L, "CAIIdList", "LoadList_Overload_Resref", &ids_load_list);
    add_method(L, "VariableArray<CAIId*>", "get", &id_array_get);
    return 0;
}

constexpr std::size_t kRegisteredCount = 9;
constexpr std::size_t kRegisteredIdsCount = 4;

}  // namespace

lua::RegisterResult register_resource(const lua::Api& api, lua_State* L,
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
    if (result.ok && engine.ids_complete()) {
        api.pushcclosure(L, &register_ids_body, 0);
        result.status = api.pcallk(L, 0, 0, 0, 0, nullptr);
        result.ok = result.status == 0;
        if (result.ok) result.count += kRegisteredIdsCount;
    }
    if (!result.ok) {
        const char* text = api.tolstring(L, -1, nullptr);
        if (text != nullptr) std::strncpy(result.message, text, sizeof result.message - 1);
    }
    api.settop(L, top_before);
    result.stack_restored = api.gettop(L) == top_before;
    return result;
}

}  // namespace eeex::resource

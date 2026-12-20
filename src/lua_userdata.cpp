// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_userdata.cpp - typed userdata for engine structures. See lua_userdata.h for the concept.
//
// LUA 5.2 BACKGROUND (reference manual, sections 2.4 and 4)
//   * A "full userdata" is a block of memory owned by Lua with an optional METATABLE. Lua code
//     cannot read the block; only C functions can.
//   * When Lua code does `obj.name` and `obj` has no such key, Lua calls the metatable's `__index`
//     metamethod with (obj, "name"); `obj.name = v` calls `__newindex` with (obj, "name", v).
//     Both metamethods here are C closures that carry ONE upvalue, a light userdata pointing at
//     the `Type` description, so a single C function serves every type.
//   * The REGISTRY is a table the C side owns (pseudo-index kRegistryIndex). We store each type's
//     metatable there under the address of its `Type` (a light userdata key, lua_rawsetp), so
//     finding a type's metatable is one raw lookup and no string is built on the hot path.
//   * Errors are raised with luaL_error, which `longjmp`s out of the C function: no C++ object
//     with a destructor may be alive across it (this file has none, and is built without
//     exceptions).
#include "lua_userdata.h"

#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "lua_arith.h"

namespace eeex::userdata {

namespace {

// Lua type tags (lua.h, manual 4.8).
constexpr int kTypeNil = 0;
constexpr int kTypeLightUserdata = 2;
constexpr int kTypeNumber = 3;
constexpr int kTypeString = 4;
constexpr int kTypeTable = 5;
constexpr int kTypeUserdata = 7;

constexpr int kRegistry = lua::kRegistryIndex;
constexpr const char kTypeKey[] = ".type";          // metatable key holding the Type pointer
constexpr const char kOffsetofKey[] = ".offsetof";  // metatable key holding the offsets table
constexpr const char kReferencePrefix[] = "reference_";
constexpr std::size_t kReferencePrefixLength = sizeof kReferencePrefix - 1;

const lua::Api* g_api = nullptr;
ptr::TagTable* g_tags = nullptr;
TypeSet g_set{nullptr, 0};
// Only its ADDRESS matters: it is the registry key of the per-object side table.
char g_peer_key = 0;

// ---- Small helpers ---------------------------------------------------------------------------

/// The registered type called `name`, or nullptr.
const Type* find_type(const char* name) {
    for (std::size_t i = 0; i < g_set.count; ++i) {
        if (std::strcmp(g_set.types[i].name, name) == 0) return &g_set.types[i];
    }
    return nullptr;
}

// ---- Finalizers of engine objects: EEex_SetUDGCFunc (ADR-0023 decision 2)
// -------------------------
//
// WHAT UPSTREAM DOES (read from InfinityLoader's tolua overrides, not from comments)
//   Every time the engine hands Lua a pointer, a NEW box is created and a counter kept for that
//   POINTER goes up by one; the `__gc` of each box counts it down; when the count reaches zero the
//   function stored for the pointer (`EEex_SetUDGCFunc`) is called with the box that died last, and
//   the record is removed. So a finalizer runs when the LAST box of an object is collected, however
//   many boxes the script made (`EEex_CastUD`, `EEex_PtrToUD(EEex_UDToPtr(x), ...)`).
//
// WHAT WE DO
//   Our boxes share one metatable per TYPE, so a box cannot carry a `__gc` of its own. Instead:
//     * `records`  (registry, strong): pointer (light userdata) -> record {1 = func, 2 = count}.
//     * `boxes`    (registry, weak KEYS): box -> companion table {1 = box, 2 = pointer}. The
//       companion's metatable has `__gc`; it is referenced only from this table, so it becomes
//       garbage together with its box, and its finalizer runs with the box still intact.
//   `EEex_SetUDGCFunc` creates the record and gives the passed box a companion (count + 1). From
//   then on `push_object` gives every NEW box of that pointer a companion too, at the price of one
//   registry lookup per box (only after the first call to `EEex_SetUDGCFunc`; before it, none).
//   DIFFERENCE: boxes created BEFORE the first `EEex_SetUDGCFunc` for a pointer are not counted
//   (we cannot find them), where upstream counts every box since the pointer was first pushed.
//   `Load2DA` registers its table at once, so no earlier box of it exists.
char g_gc_records_key = 0;
char g_gc_boxes_key = 0;
char g_gc_meta_key = 0;
bool g_gc_in_use = false;  // set by the first EEex_SetUDGCFunc; keeps push_object free before
constexpr int kTypeFunction = 6;

int gc_finalizer(lua_State* L);

/// With the box on top of the stack: counts it on the record of `address` and gives it a
/// companion. With `create`, a missing record is created; without it nothing happens when there is
/// no record (the common case of `push_object`). The stack is restored to the box on top.
void gc_track_top_box(lua_State* L, void* address, bool create) {
    const int box = g_api->gettop(L);
    // records [box+1]
    g_api->rawgetp(L, kRegistry, &g_gc_records_key);
    if (g_api->type(L, -1) != kTypeTable) {
        if (!create) {
            g_api->settop(L, box);
            return;
        }
        g_api->settop(L, box);
        g_api->createtable(L, 0, 4);
        g_api->pushvalue(L, -1);
        g_api->rawsetp(L, kRegistry, &g_gc_records_key);
    }
    // record [box+2]
    g_api->pushlightuserdata(L, address);
    g_api->rawget(L, box + 1);
    if (g_api->type(L, -1) != kTypeTable) {
        if (!create) {
            g_api->settop(L, box);
            return;
        }
        g_api->settop(L, box + 1);
        g_api->createtable(L, 2, 0);
        g_api->pushnumber(L, 2);
        g_api->pushnumber(L, 0);
        g_api->rawset(L, box + 2);  // record[2] = 0
        g_api->pushlightuserdata(L, address);
        g_api->pushvalue(L, box + 2);
        g_api->rawset(L, box + 1);  // records[address] = record
    }
    // boxes [box+3], weak keys
    g_api->rawgetp(L, kRegistry, &g_gc_boxes_key);
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, box + 2);
        g_api->createtable(L, 0, 4);
        g_api->createtable(L, 0, 1);
        g_api->pushstring(L, "k");
        g_api->setfield(L, -2, "__mode");
        g_api->setmetatable(L, -2);
        g_api->pushvalue(L, -1);
        g_api->rawsetp(L, kRegistry, &g_gc_boxes_key);
    }
    g_api->pushvalue(L, box);
    g_api->rawget(L, box + 3);
    if (g_api->type(L, -1) == kTypeTable) {  // this box is already counted
        g_api->settop(L, box);
        return;
    }
    // companion [box+4]
    g_api->settop(L, box + 3);
    g_api->createtable(L, 2, 0);
    g_api->pushnumber(L, 1);
    g_api->pushvalue(L, box);
    g_api->rawset(L, box + 4);  // companion[1] = box
    g_api->pushnumber(L, 2);
    g_api->pushlightuserdata(L, address);
    g_api->rawset(L, box + 4);  // companion[2] = pointer
    g_api->rawgetp(L, kRegistry, &g_gc_meta_key);
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, box + 4);
        g_api->createtable(L, 0, 1);
        g_api->pushcclosure(L, &gc_finalizer, 0);
        g_api->setfield(L, -2, "__gc");
        g_api->pushvalue(L, -1);
        g_api->rawsetp(L, kRegistry, &g_gc_meta_key);
    }
    // `__gc` must exist in the metatable BEFORE it is set, or Lua 5.2 never finalizes.
    g_api->setmetatable(L, box + 4);
    g_api->pushvalue(L, box);
    g_api->pushvalue(L, box + 4);
    g_api->rawset(L, box + 3);  // boxes[box] = companion
    g_api->rawgeti(L, box + 2, 2);
    const double count = g_api->tonumberx(L, -1, nullptr);
    g_api->settop(L, box + 4);
    g_api->pushnumber(L, 2);
    g_api->pushnumber(L, count + 1);
    g_api->rawset(L, box + 2);  // record[2] = count + 1
    g_api->settop(L, box);
}

/// `__gc` of a companion table (argument 1): counts its pointer down and, at zero, removes the
/// record and runs the stored function with the box. A failing function must not escape (an error
/// inside a Lua 5.2 finalizer propagates out of whatever allocation triggered the collection), so
/// its message goes to the log through the global `EEex_Print`, when there is one.
int gc_finalizer(lua_State* L) {
    g_api->rawgeti(L, 1, 2);  // [2] pointer
    g_api->rawgetp(L, kRegistry, &g_gc_records_key);
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, 1);
        return 0;
    }
    g_api->pushvalue(L, 2);
    g_api->rawget(L, 3);  // [4] record
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, 1);
        return 0;
    }
    g_api->rawgeti(L, 4, 2);
    const double remaining = g_api->tonumberx(L, -1, nullptr) - 1;
    g_api->settop(L, 4);
    if (remaining > 0) {
        g_api->pushnumber(L, 2);
        g_api->pushnumber(L, remaining);
        g_api->rawset(L, 4);
        g_api->settop(L, 1);
        return 0;
    }
    g_api->rawgeti(L, 4, 1);  // [5] func
    g_api->pushvalue(L, 2);
    g_api->pushnil(L);
    g_api->rawset(L, 3);  // records[pointer] = nil
    if (g_api->type(L, 5) == kTypeFunction) {
        g_api->rawgeti(L, 1, 1);  // [6] the box
        if (g_api->pcallk(L, 1, 0, 0, 0, nullptr) != 0) {
            // The error value is at index 5. Report it, never raise.
            g_api->getglobal(L, "EEex_Print");
            if (g_api->type(L, -1) == kTypeFunction) {
                g_api->pushstring(L, "EEex_SetUDGCFunc() - the finalizer failed:");
                if (g_api->pcallk(L, 1, 0, 0, 0, nullptr) == 0) {
                    g_api->getglobal(L, "EEex_Print");
                    g_api->pushvalue(L, 5);
                    (void)g_api->pcallk(L, 1, 0, 0, 0, nullptr);
                }
            }
        }
    }
    g_api->settop(L, 1);
    return 0;
}

/// Pushes a new box holding `address`, typed `type` (nothing else is touched).
void push_object(lua_State* L, const Type& type, void* address) {
    void** box = static_cast<void**>(g_api->newuserdata(L, sizeof(void*)));
    *box = address;
    g_api->rawgetp(L, kRegistry, &type);  // the type's metatable
    g_api->setmetatable(L, -2);           // pops it, applies it to the box below
    // A pointer that has a finalizer (EEex_SetUDGCFunc) counts every box of it.
    if (g_gc_in_use) gc_track_top_box(L, address, false);
}

/// Pushes a userdata of the type NAMED `name`; raises a Lua error when no such type exists.
/// An unregistered type is a layout that is still pending: failing loudly beats an untyped value.
void push_object_named(lua_State* L, const char* name, void* address) {
    const Type* type = find_type(name);
    if (type == nullptr) {
        g_api->error(L, "userdata type '%s' is not available on this build", name);
        return;
    }
    push_object(L, *type, address);
}

/// The box of the userdata at `index` when it is one of OURS (its metatable carries the `.type`
/// marker) or one of the ENGINE's own tolua objects, else nullptr. `index` must be absolute
/// (positive).
///
/// WHY THE ENGINE'S OBJECTS TOO (ADR-0016 fact 7, device-verified): the game's own Lua binding
/// (stock tolua) hands scripts userdata such as the global `e` (a `CBaldurChitin`) and the result
/// of `e:GetActiveEngine()`, and upstream's scripts pass exactly these to `EEex_CastUD`. Stock
/// tolua stores the object pointer in an 8-byte box, like ours, and records every class metatable
/// in the registry as `registry[metatable] = "<class name>"`. A full userdata whose metatable has
/// such a string entry is therefore a tolua object; any other userdata (no metatable, or a
/// metatable nobody registered, e.g. one a script made with `debug.setmetatable`) is still refused.
void** to_box(lua_State* L, int index) {
    if (g_api->type(L, index) != kTypeUserdata) return nullptr;
    const int top = g_api->gettop(L);
    if (g_api->getmetatable(L, index) == 0) return nullptr;  // nothing pushed
    g_api->pushstring(L, kTypeKey);
    g_api->rawget(L, -2);
    bool usable = g_api->type(L, -1) == kTypeLightUserdata;  // ours
    g_api->settop(L, -2);                                    // pop the marker
    if (!usable) {
        g_api->pushvalue(L, -1);  // the metatable again, as the key
        g_api->rawget(L, kRegistry);
        usable = g_api->type(L, -1) == kTypeString;  // engine (tolua) class name
    }
    g_api->settop(L, top);
    return usable ? static_cast<void**>(g_api->touserdata(L, index)) : nullptr;
}

/// The address a field is read from or written to: `base` (the object) plus the field's offset.
unsigned char* field_address(void* base, const Field& field) {
    return static_cast<unsigned char*>(base) + field.offset;
}

/// The object address stored in the box at argument 1; raises upstream's error for a null object.
void* object_base(lua_State* L, const char* field_name) {
    void** box = static_cast<void**>(g_api->touserdata(L, 1));
    void* base = box != nullptr ? *box : nullptr;
    if (base == nullptr) {
        g_api->error(L, "invalid 'self' in accessing variable '%s'", field_name);
    }
    return base;
}

// ---- The per-object side table (writes of names that are not fields) ----------------------------
//
// Upstream lets a script store any value on an engine object; it lives in a table keyed by the
// userdata. We keep it in a weak-keyed table in the registry, created on the first such write, so
// reads of ordinary fields cost one registry lookup when no script ever did this.

/// Pushes the value stored for (argument 1, argument 2), or nothing and returns false.
bool peer_get(lua_State* L) {
    const int top = g_api->gettop(L);
    g_api->rawgetp(L, kRegistry, &g_peer_key);
    if (g_api->type(L, -1) == kTypeTable) {
        g_api->pushvalue(L, 1);
        g_api->rawget(L, -2);  // the object's own table, or nil
        if (g_api->type(L, -1) == kTypeTable) {
            g_api->pushvalue(L, 2);
            g_api->rawget(L, -2);
            if (g_api->type(L, -1) != kTypeNil) return true;  // value on top
        }
    }
    g_api->settop(L, top);
    return false;
}

/// Stores argument 3 under argument 2 in the side table of argument 1.
void peer_set(lua_State* L) {
    if (g_api->type(L, 2) == kTypeNil) {
        g_api->error(L, "table index is nil");
        return;
    }
    g_api->rawgetp(L, kRegistry, &g_peer_key);
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, -2);
        g_api->createtable(L, 0, 4);  // peers
        g_api->createtable(L, 0,
                           1);  // its metatable: weak keys, so a collected box frees its entry
        g_api->pushstring(L, "k");
        g_api->setfield(L, -2, "__mode");
        g_api->setmetatable(L, -2);
        g_api->pushvalue(L, -1);
        g_api->rawsetp(L, kRegistry, &g_peer_key);  // pops the copy
    }
    g_api->pushvalue(L, 1);
    g_api->rawget(L, -2);  // this object's table?
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, -2);
        g_api->createtable(L, 0, 2);
        g_api->pushvalue(L, 1);
        g_api->pushvalue(L, -2);
        g_api->rawset(L, -4);  // peers[object] = table (pops key and value)
    }
    g_api->pushvalue(L, 2);
    g_api->pushvalue(L, 3);
    g_api->rawset(L, -3);  // table[key] = value
}

// ---- __index and __newindex
// ----------------------------------------------------------------------

/// Reads `field` of the object at argument 1 and pushes it.
void push_field(lua_State* L, const Field& field, void* base) {
    const unsigned char* at = field_address(base, field);
    switch (field.kind) {
        case Kind::Int8: {
            std::int8_t value;
            std::memcpy(&value, at, sizeof value);
            g_api->pushnumber(L, static_cast<double>(value));
            return;
        }
        case Kind::Uint8:
            g_api->pushnumber(L, static_cast<double>(*at));
            return;
        case Kind::Int16: {
            std::int16_t value;
            std::memcpy(&value, at, sizeof value);
            g_api->pushnumber(L, static_cast<double>(value));
            return;
        }
        case Kind::Int32: {
            std::int32_t value;
            std::memcpy(&value, at, sizeof value);
            g_api->pushnumber(L, static_cast<double>(value));
            return;
        }
        case Kind::Uint32: {
            std::uint32_t value;
            std::memcpy(&value, at, sizeof value);
            g_api->pushnumber(L, static_cast<double>(value));
            return;
        }
        case Kind::Int64: {
            // A C `long` on this ABI. Lua numbers are doubles: exact up to 2^53, which holds
            // every object id (a 32-bit value sign-extended, ADR-0019 fact A2).
            std::int64_t value;
            std::memcpy(&value, at, sizeof value);
            g_api->pushnumber(L, static_cast<double>(value));
            return;
        }
        case Kind::Embedded:
            // The sub-object lives inside this one: a box at the field's address, never nil.
            push_object_named(L, field.target, const_cast<unsigned char*>(at));
            return;
        case Kind::Pointer:
            break;
    }
    void* target = nullptr;
    std::memcpy(&target, at, sizeof target);
    if (target == nullptr) {
        g_api->pushnil(L);  // a null pointer is nil, as upstream
        return;
    }
    push_object_named(L, field.target, target);
}

/// Lua: `__index(object, key)`.
int index_event(lua_State* L) {
    const Type* type = static_cast<const Type*>(g_api->touserdata(L, lua::upvalue_index(1)));
    const int top = g_api->gettop(L);
    if (peer_get(L)) return 1;  // values a script stored on this very object win, for any key
    if (g_api->type(L, 2) != kTypeString) {
        g_api->pushnil(L);  // no field is found for a key that is not a name (upstream: nil)
        return 1;
    }
    const char* key = g_api->tolstring(L, 2, nullptr);
    for (std::size_t i = 0; i < type->field_count; ++i) {
        const Field& field = type->fields[i];
        if (std::strcmp(key, field.name) == 0) {
            push_field(L, field, object_base(L, key));
            return 1;
        }
        if (field.reference_type != nullptr &&
            std::strncmp(key, kReferencePrefix, kReferencePrefixLength) == 0 &&
            std::strcmp(key + kReferencePrefixLength, field.name) == 0) {
            push_object_named(L, field.reference_type, field_address(object_base(L, key), field));
            return 1;
        }
    }
    // Constants (sizeof, usertype_*, .offsetof) live in the metatable itself.
    if (g_api->getmetatable(L, 1) != 0) {
        g_api->pushvalue(L, 2);
        g_api->rawget(L, -2);
        if (g_api->type(L, -1) != kTypeNil) return 1;
    }
    g_api->settop(L, top);
    g_api->pushnil(L);
    return 1;
}

constexpr int kTypeBoolean = 1;

/// Reads argument 3 as an integer of the range [`min`, `max`] for field `key`, with upstream's
/// rules and messages (`tolua_setter_tointeger<T>`): a boolean is 1 or 0; a number is truncated
/// to a 64-bit integer, a negative one is first wrapped to the field's width when the field is
/// UNSIGNED (upstream lets a script pass -1 for 255), and the result must fit; anything else
/// raises. Returns false after raising.
bool integer_argument(lua_State* L, const char* key, std::int64_t min, std::int64_t max,
                      bool is_unsigned, std::int64_t& out) {
    const int tag = g_api->type(L, 3);
    if (tag == kTypeBoolean) {
        out = g_api->toboolean(L, 3) != 0 ? 1 : 0;
        return true;
    }
    if (tag == kTypeNumber) {
        std::int64_t value = arith::to_int64(g_api->tonumberx(L, 3, nullptr));
        if (is_unsigned && value < 0) {
            value = static_cast<std::int64_t>(static_cast<std::uint64_t>(value) &
                                              static_cast<std::uint64_t>(max));
        }
        if (value < min || value > max) {
            char text[24];
            arith::to_decimal(value, text);
            g_api->error(L,
                         "invalid integer '%s' in integer variable setter '%s'; "
                         "'[%d-%d]' expected.",
                         text, key, static_cast<int>(min), static_cast<int>(max));
            return false;
        }
        out = value;
        return true;
    }
    g_api->error(L,
                 "invalid type '%s' in integer variable setter '%s'; 'number' or 'boolean' "
                 "expected.",
                 g_api->typename_of(L, tag), key);
    return false;
}

/// Stores argument `index` into the pointer at `at` the way upstream's pointer setters do: the
/// box content of ANY userdata, null for anything else. The one difference: a userdata that EEex
/// did not create is refused (reading 8 bytes out of an arbitrary block is not safe). Returns
/// false after raising.
bool store_pointer(lua_State* L, int index, const char* key, unsigned char* at) {
    void* target = nullptr;
    if (g_api->type(L, index) == kTypeUserdata) {
        void** box = to_box(L, index);
        if (box == nullptr) {
            g_api->error(L, "bad value for '%s' (userdata not created by EEex or the engine)", key);
            return false;
        }
        target = *box;
    }
    std::memcpy(at, &target, sizeof target);
    return true;
}

/// Lua: `__newindex(object, key, value)`.
int newindex_event(lua_State* L) {
    const Type* type = static_cast<const Type*>(g_api->touserdata(L, lua::upvalue_index(1)));
    int key_is_number = 0;
    (void)g_api->tonumberx(L, 2, &key_is_number);
    if (key_is_number != 0) {
        // Upstream sends numeric keys to an indexed-setter hook that these types do not have.
        g_api->error(L, "Attempt to set indexed value on an invalid operand");
        return 0;
    }
    if (g_api->type(L, 2) == kTypeString) {
        const char* key = g_api->tolstring(L, 2, nullptr);
        for (std::size_t i = 0; i < type->field_count; ++i) {
            const Field& field = type->fields[i];
            if (std::strcmp(key, field.name) != 0) continue;
            if (field.kind == Kind::Embedded) break;  // read-only: stored like an unknown name
            unsigned char* at = field_address(object_base(L, key), field);
            std::int64_t value = 0;
            switch (field.kind) {
                case Kind::Int8:
                    if (!integer_argument(L, key, -128, 127, false, value)) return 0;
                    *reinterpret_cast<std::int8_t*>(at) = static_cast<std::int8_t>(value);
                    return 0;
                case Kind::Uint8:
                    if (!integer_argument(L, key, 0, 255, true, value)) return 0;
                    *at = static_cast<unsigned char>(value);
                    return 0;
                case Kind::Int16: {
                    if (!integer_argument(L, key, SHRT_MIN, SHRT_MAX, false, value)) return 0;
                    const auto narrow = static_cast<std::int16_t>(value);
                    std::memcpy(at, &narrow, sizeof narrow);
                    return 0;
                }
                case Kind::Int32: {
                    if (!integer_argument(L, key, INT_MIN, INT_MAX, false, value)) return 0;
                    const auto narrow = static_cast<std::int32_t>(value);
                    std::memcpy(at, &narrow, sizeof narrow);
                    return 0;
                }
                case Kind::Uint32:
                    // Loud stub (ADR-0020 decision 6): the only unsigned 32-bit field is the input
                    // mode, which must be changed through the engine's SetInputMode (it also hides
                    // the interface and updates the cursor), never by a raw store.
                    g_api->error(L, "writing the unsigned 32-bit field '%s' is not implemented",
                                 key);
                    return 0;
                case Kind::Int64:
                    // Loud stub (ADR-0019 decision 2): the range-check message for 64-bit
                    // values has not been derived from upstream, and nothing needs the write.
                    g_api->error(L, "writing the 64-bit field '%s' is not implemented", key);
                    return 0;
                case Kind::Pointer:
                    (void)store_pointer(L, 3, key, at);
                    return 0;
                case Kind::Embedded:
                    break;
            }
        }
    }
    peer_set(L);  // not a writable field (unknown, a constant, or reference_*)
    return 0;
}

// ---- Array<T*,N>: get / getReference / set -----------------------------------------------------
//
// Upstream's wrapper is a C++ template whose three methods all bounds-check the index and then
// act: an index >= N makes `get` and `getReference` return a null pointer (which Lua sees as nil)
// and makes `set` do nothing. There is NO error for an out-of-range index (read in the generated
// binding and in the template's code, ADR-0015 fact 5).

/// The array's address: the box at argument 1, or an error as upstream's "invalid 'self'" one.
/// A userdata that EEex did not create is treated like a non-userdata (see store_pointer).
unsigned char* array_self(lua_State* L, const char* function) {
    void** box = to_box(L, 1);
    if (box == nullptr || *box == nullptr) {
        g_api->error(L, "invalid 'self' in calling function '%s'", function);
        return nullptr;
    }
    return static_cast<unsigned char*>(*box);
}

/// Reads argument 2 as `size_t` with `tolua_function_tointeger<size_t>`'s rules: a missing
/// argument, a type other than boolean/number raise; a boolean is 0/1; a number is truncated to
/// 64 bits, and a negative value becomes a huge unsigned index (the unsigned comparison in
/// upstream's range check lets it through, so it simply fails the array bounds check).
bool index_argument(lua_State* L, const char* function, std::uint64_t& out) {
    if (g_api->gettop(L) < 2) {
        g_api->error(L,
                     "integer argument #2 missing in function '%s'; 'number' or 'boolean' "
                     "expected.",
                     function);
        return false;
    }
    const int tag = g_api->type(L, 2);
    if (tag == kTypeBoolean) {
        out = g_api->toboolean(L, 2) != 0 ? 1 : 0;
        return true;
    }
    if (tag == kTypeNumber) {
        out = static_cast<std::uint64_t>(arith::to_int64(g_api->tonumberx(L, 2, nullptr)));
        return true;
    }
    g_api->error(L,
                 "invalid type '%s' for integer argument #2 in function '%s'; 'number' or "
                 "'boolean' expected.",
                 g_api->typename_of(L, tag), function);
    return false;
}

/// Lua: `array:get(index)`.
int array_get(lua_State* L) {
    const Type* type = static_cast<const Type*>(g_api->touserdata(L, lua::upvalue_index(1)));
    unsigned char* self = array_self(L, "get");
    std::uint64_t index = 0;
    if (!index_argument(L, "get", index)) return 0;
    if (index >= type->array->length) {
        if (type->array->int32_elements) {
            g_api->pushnumber(L, 0);  // upstream returns `(T)NULL`, i.e. 0 for an int array
        } else {
            g_api->pushnil(L);
        }
        return 1;
    }
    if (type->array->int32_elements) {
        std::int32_t number;
        std::memcpy(&number, self + index * sizeof number, sizeof number);
        g_api->pushnumber(L, static_cast<double>(number));
        return 1;
    }
    void* element = nullptr;
    std::memcpy(&element, self + index * sizeof(void*), sizeof element);
    if (element == nullptr) {
        g_api->pushnil(L);
        return 1;
    }
    push_object_named(L, type->array->element_target, element);
    return 1;
}

/// Lua: `array:getReference(index)`.
int array_get_reference(lua_State* L) {
    const Type* type = static_cast<const Type*>(g_api->touserdata(L, lua::upvalue_index(1)));
    unsigned char* self = array_self(L, "getReference");
    std::uint64_t index = 0;
    if (!index_argument(L, "getReference", index)) return 0;
    if (index >= type->array->length) {
        g_api->pushnil(L);
        return 1;
    }
    const std::size_t stride = type->array->int32_elements ? sizeof(std::int32_t) : sizeof(void*);
    push_object_named(L, type->array->reference_type, self + index * stride);
    return 1;
}

/// Lua: `array:set(index, value)`.
int array_set(lua_State* L) {
    const Type* type = static_cast<const Type*>(g_api->touserdata(L, lua::upvalue_index(1)));
    unsigned char* self = array_self(L, "set");
    std::uint64_t index = 0;
    if (!index_argument(L, "set", index)) return 0;
    if (index >= type->array->length) return 0;  // upstream: silently ignored
    if (type->array->int32_elements) {
        // Loud stub (ADR-0019 decision 2): the setter's error texts are not derived yet.
        g_api->error(L, "set() on an integer array is not implemented");
        return 0;
    }
    (void)store_pointer(L, 3, "set", self + index * sizeof(void*));
    return 0;
}

// ---- Static engine variables (EngineGlobals.g_pBaldurChitin) ------------------------------------
//
// The table that carries them is empty; Lua finds a variable through __index (read) and
// __newindex (write), which look the name up in the Global list at every access, so the pointer
// is always the engine's CURRENT one. Its one upvalue is the table's name.

/// The Global called `key` of the table named by upvalue 1 (or its `reference_` form:
/// `is_reference` is then set), or nullptr.
const Global* find_global(lua_State* L, const char* key, bool& is_reference) {
    const char* table = g_api->tolstring(L, lua::upvalue_index(1), nullptr);
    is_reference = false;
    for (std::size_t i = 0; i < g_set.global_count; ++i) {
        const Global& global = g_set.globals[i];
        if (std::strcmp(global.table, table) != 0) continue;
        if (std::strcmp(key, global.name) == 0) return &global;
        if (global.reference_type != nullptr &&
            std::strncmp(key, kReferencePrefix, kReferencePrefixLength) == 0 &&
            std::strcmp(key + kReferencePrefixLength, global.name) == 0) {
            is_reference = true;
            return &global;
        }
    }
    return nullptr;
}

/// Lua: `__index(table, key)` of a table of static variables; nil for any other key.
int globals_index_event(lua_State* L) {
    if (g_api->type(L, 2) == kTypeString) {
        bool is_reference = false;
        const Global* global = find_global(L, g_api->tolstring(L, 2, nullptr), is_reference);
        if (global != nullptr && global->slot != nullptr) {
            if (is_reference) {
                push_object_named(L, global->reference_type, const_cast<void**>(global->slot));
                return 1;
            }
            void* value = *global->slot;  // read now: the engine fills the variable later
            if (value == nullptr) {
                g_api->pushnil(L);
            } else {
                push_object_named(L, global->target, value);
            }
            return 1;
        }
    }
    g_api->pushnil(L);
    return 1;
}

/// Lua: `__newindex(table, key, value)`: a writable variable stores the pointer; any other name
/// is stored in the table itself (as for a class table in upstream).
int globals_newindex_event(lua_State* L) {
    if (g_api->type(L, 2) == kTypeString) {
        const char* key = g_api->tolstring(L, 2, nullptr);
        bool is_reference = false;
        const Global* global = find_global(L, key, is_reference);
        if (global != nullptr && !is_reference && global->slot != nullptr) {
            (void)store_pointer(L, 3, key,
                                reinterpret_cast<unsigned char*>(const_cast<void**>(global->slot)));
            return 0;
        }
    }
    g_api->rawset(L, 1);  // pops key and value
    return 0;
}

/// Runs INSIDE lua_pcallk (see register_types).
int register_all_types(lua_State* L) {
    for (std::size_t i = 0; i < g_set.count; ++i) {
        const Type& type = g_set.types[i];
        char name[128];
        g_api->createtable(L, 0, static_cast<int>(4 + 2 * type.field_count));  // the metatable
        if (type.size != 0) {
            g_api->pushnumber(L, static_cast<double>(type.size));
            g_api->setfield(L, -2, "sizeof");
        }
        for (std::size_t f = 0; f < type.field_count; ++f) {
            std::snprintf(name, sizeof name, "usertype_%s", type.fields[f].name);
            g_api->pushstring(L, type.fields[f].target);
            g_api->setfield(L, -2, name);
        }
        g_api->createtable(L, 0, static_cast<int>(type.field_count));
        for (std::size_t f = 0; f < type.field_count; ++f) {
            g_api->pushnumber(L, static_cast<double>(type.fields[f].offset));
            g_api->setfield(L, -2, type.fields[f].name);
        }
        g_api->setfield(L, -2, kOffsetofKey);
        g_api->pushlightuserdata(L, const_cast<Type*>(&type));
        g_api->setfield(L, -2, kTypeKey);
        g_api->pushlightuserdata(L, const_cast<Type*>(&type));
        g_api->pushcclosure(L, &index_event, 1);
        g_api->setfield(L, -2, "__index");
        g_api->pushlightuserdata(L, const_cast<Type*>(&type));
        g_api->pushcclosure(L, &newindex_event, 1);
        g_api->setfield(L, -2, "__newindex");
        if (type.array != nullptr) {
            const struct {
                const char* name;
                lua::CFunction function;
            } methods[] = {
                {"get", &array_get}, {"getReference", &array_get_reference}, {"set", &array_set}};
            for (const auto& method : methods) {
                g_api->pushlightuserdata(L, const_cast<Type*>(&type));
                g_api->pushcclosure(L, method.function, 1);
                g_api->setfield(L, -2, method.name);
            }
            g_api->pushnumber(L, static_cast<double>(type.array->length));
            g_api->setfield(L, -2, "size");
            g_api->pushnumber(L, static_cast<double>(type.array->length) - 1);
            g_api->setfield(L, -2, "lastIndex");
        }
        g_api->pushvalue(L, -1);
        g_api->rawsetp(L, kRegistry, &type);  // registry[&type] = metatable
        g_api->setglobal(L, type.name);       // _G[name] = metatable (pops it)
    }
    // One table per distinct `table` name among the static variables, created once.
    for (std::size_t i = 0; i < g_set.global_count; ++i) {
        const char* table = g_set.globals[i].table;
        bool seen = false;
        for (std::size_t j = 0; j < i; ++j) {
            seen = seen || std::strcmp(g_set.globals[j].table, table) == 0;
        }
        if (seen) continue;
        g_api->createtable(L, 0, 0);  // the table
        g_api->createtable(L, 0, 2);  // its metatable
        g_api->pushstring(L, table);
        g_api->pushcclosure(L, &globals_index_event, 1);
        g_api->setfield(L, -2, "__index");
        g_api->pushstring(L, table);
        g_api->pushcclosure(L, &globals_newindex_event, 1);
        g_api->setfield(L, -2, "__newindex");
        g_api->setmetatable(L, -2);
        g_api->setglobal(L, table);
    }
    return 0;
}

// ---- CGameObjectArray.GetShare and CGameObjectType (ADR-0017) --------------------------------

GetShareFn g_get_share = nullptr;

/// `CGameObjectArray.GetShare(objectID, pointer)`: the engine function, called with an integer id
/// and the address a `Pointer<CGameObject>` userdata holds; returns its status code as a number.
///
/// WHAT UPSTREAM'S BINDING DOES (read from its code, ADR-0017 fact 1): argument 1 must be a
/// number or a boolean (anything else, or a missing argument, is a Lua error) and a number must
/// fit a 32-bit int; argument 2 is read as "whatever pointer the userdata holds", and a
/// non-userdata silently becomes NULL, which the engine then writes through (a crash). We keep the
/// first rule and replace the second by an error, so a script mistake cannot take the game down
/// (named difference): argument 2 must be a box EEex or the engine made, holding a non-null
/// address.
int game_object_array_get_share(lua_State* L) {
    if (g_api->gettop(L) < 1) {
        return g_api->error(L,
                            "integer argument #1 missing in function 'GetShare'; 'number' or "
                            "'boolean' expected.");
    }
    std::int32_t id = 0;
    const int type = g_api->type(L, 1);
    if (type == kTypeBoolean) {
        id = g_api->toboolean(L, 1) != 0 ? 1 : 0;
    } else if (type == kTypeNumber) {
        const double number = g_api->tonumberx(L, 1, nullptr);
        // lua_tointeger truncates toward zero; the range test is on the truncated value.
        if (!(number > -2147483649.0 && number < 2147483648.0)) {
            // Upstream names the value (truncated to an integer); `%f` is Lua's number format.
            return g_api->error(L,
                                "invalid integer '%f' for integer argument #1 in function "
                                "'GetShare'; '[-2147483648-2147483647]' expected.",
                                std::trunc(number));
        }
        id = static_cast<std::int32_t>(number);
    } else {
        return g_api->error(L,
                            "invalid type '%s' for integer argument #1 in function 'GetShare'; "
                            "'number' or 'boolean' expected.",
                            g_api->typename_of(L, type));
    }
    void** box = g_api->gettop(L) >= 2 ? to_box(L, 2) : nullptr;
    if (box == nullptr || *box == nullptr) {
        return g_api->error(L,
                            "bad argument #2 to 'GetShare' (a non-null pointer userdata "
                            "expected)");
    }
    g_api->pushnumber(L, static_cast<double>(g_get_share(id, static_cast<void**>(*box))));
    return 1;
}

/// Runs INSIDE lua_pcallk (see register_game_objects).
int register_game_objects_body(lua_State* L) {
    g_api->createtable(L, 0, 1);
    g_api->pushcclosure(L, &game_object_array_get_share, 0);
    g_api->setfield(L, -2, "GetShare");
    g_api->setglobal(L, "CGameObjectArray");
    g_api->createtable(L, 0,
                       static_cast<int>(sizeof kGameObjectTypes / sizeof kGameObjectTypes[0]));
    for (const GameObjectTypeConstant& constant : kGameObjectTypes) {
        g_api->pushnumber(L, static_cast<double>(constant.value));
        g_api->setfield(L, -2, constant.name);
    }
    g_api->setglobal(L, "CGameObjectType");
    return 0;
}

}  // namespace

lua::RegisterResult register_game_objects(const lua::Api& api, lua_State* L,
                                          GetShareFn get_share) noexcept {
    lua::RegisterResult result;
    if (!api.complete() || L == nullptr || g_tags == nullptr || get_share == nullptr) {
        result.status = -1;
        std::strncpy(result.message, "incomplete Lua API table, null state/function or unbound",
                     sizeof result.message - 1);
        return result;
    }
    g_api = &api;
    g_get_share = get_share;
    const int top_before = api.gettop(L);
    api.pushcclosure(L, &register_game_objects_body, 0);
    result.status = api.pcallk(L, 0, 0, 0, 0, nullptr);
    result.ok = result.status == 0;
    result.count = result.ok ? 2 : 0;
    if (!result.ok) {
        const char* text = api.tolstring(L, -1, nullptr);
        if (text != nullptr) std::strncpy(result.message, text, sizeof result.message - 1);
    }
    api.settop(L, top_before);
    result.stack_restored = api.gettop(L) == top_before;
    return result;
}

void push_typed(lua_State* L, const char* type_name, void* address) {
    push_object_named(L, type_name, address);
}

void* box_address(lua_State* L, int index) {
    void** box = to_box(L, index);
    return box != nullptr ? *box : nullptr;
}

void bind(const lua::Api& api, ptr::TagTable& tags) noexcept {
    g_api = &api;
    g_tags = &tags;
}

lua::RegisterResult register_types(const lua::Api& api, lua_State* L, const TypeSet& set) noexcept {
    lua::RegisterResult result;
    if (!api.complete() || L == nullptr || g_tags == nullptr) {
        result.status = -1;
        std::strncpy(result.message, "incomplete Lua API table, null state or bridge not bound",
                     sizeof result.message - 1);
        return result;
    }
    g_api = &api;
    g_set = set;
    const int top_before = api.gettop(L);
    api.pushcclosure(L, &register_all_types, 0);
    result.status = api.pcallk(L, 0, 0, 0, 0, nullptr);
    result.ok = result.status == 0;
    result.count = result.ok ? set.count : 0;
    if (!result.ok) {
        const char* text = api.tolstring(L, -1, nullptr);
        if (text != nullptr) std::strncpy(result.message, text, sizeof result.message - 1);
    }
    api.settop(L, top_before);
    result.stack_restored = api.gettop(L) == top_before;
    return result;
}

int ptr_to_ud(lua_State* L) {
    const double number = g_api->tonumberx(L, 1, nullptr);
    if (number == 0) {  // also a missing/non-numeric argument: upstream reads it as 0
        g_api->pushnil(L);
        return 1;
    }
    const char* name = g_api->type(L, 2) == kTypeString ? g_api->tolstring(L, 2, nullptr) : nullptr;
    if (name == nullptr) {
        g_api->error(L, "arg #2 (type name) must be a string");
        return 0;
    }
    std::uint64_t address = 0;
    if (!ptr::decode_address(*g_tags, number, address) ||
        (address & ptr::kVaMask) < ptr::kMinAddress || address > UINTPTR_MAX) {
        g_api->error(L,
                     "arg #1 is not a pointer (it was not returned by an EEex pointer function)");
        return 0;
    }
    push_object_named(L, name, reinterpret_cast<void*>(static_cast<std::uintptr_t>(address)));
    return 1;
}

int ud_to_ptr(lua_State* L) {
    if (g_api->type(L, 1) != kTypeUserdata) {
        g_api->pushnil(L);  // upstream: nil for anything that is not a userdata
        return 1;
    }
    void** box = to_box(L, 1);
    if (box == nullptr) {
        g_api->error(L, "arg #1 is a userdata that was not created by EEex or the engine");
        return 0;
    }
    double number = 0;
    if (!ptr::encode_known(*g_tags, reinterpret_cast<std::uintptr_t>(*box), number)) {
        g_api->error(L, "this pointer cannot be represented as a Lua number (unknown tag)");
        return 0;
    }
    g_api->pushnumber(L, number);
    return 1;
}

// ---- EEex_NewUD / EEex_CastUD / EEex_FreeUD / EEex_LightUDToPtr (ADR-0016)
// -----------------------
//
// Upstream reads the first 8 bytes of ANY userdata block (light or full) in the first three. This
// port follows ADR-0014 decision 7 instead: only boxes EEex created are read, so a script cannot
// make us dereference an arbitrary Lua block. No real caller passes anything else (ADR-0016 fact
// 7).

/// The box of argument `index` for CastUD/FreeUD: a userdata created by EEex. Raises (and returns
/// nullptr) for a light userdata or a full userdata of another origin; the caller has already
/// established that the argument is a userdata of some kind.
void** require_own_box(lua_State* L, int index) {
    void** box = to_box(L, index);
    if (box == nullptr) {
        g_api->error(L, "arg #%d is a userdata that was not created by EEex or the engine", index);
    }
    return box;
}

/// True when argument `index` is a light or a full userdata.
bool is_any_userdata(lua_State* L, int index) {
    const int tag = g_api->type(L, index);
    return tag == kTypeUserdata || tag == kTypeLightUserdata;
}

int new_ud(lua_State* L) {
    const char* name = g_api->type(L, 1) == kTypeString ? g_api->tolstring(L, 1, nullptr) : nullptr;
    if (name == nullptr) {
        g_api->error(L, "arg #1 (type name) must be a string");
        return 0;
    }
    const Type* type = find_type(name);
    if (type == nullptr) {
        g_api->error(L, "userdata type '%s' is not available on this build", name);
        return 0;
    }
    if (type->size == 0) {
        g_api->error(L, "the size of userdata type '%s' is not established on this build", name);
        return 0;
    }
    void* memory = std::malloc(type->size);  // not cleared: upstream's p_malloc does not either
    if (memory == nullptr) {
        g_api->pushnil(L);  // upstream pushes the null pointer, which Lua sees as nil
        return 1;
    }
    unsigned index = 0;
    (void)g_tags->intern(ptr::tag_of(reinterpret_cast<std::uintptr_t>(memory)), index);
    push_object(L, *type, memory);
    return 1;
}

int cast_ud(lua_State* L) {
    if (!is_any_userdata(L, 1)) {
        g_api->pushnil(L);  // upstream: nil, and the type name is not even looked at
        return 1;
    }
    void** box = require_own_box(L, 1);
    if (*box == nullptr) {
        g_api->pushnil(L);  // upstream: a null pointer is nil whatever the type name is
        return 1;
    }
    const char* name = g_api->type(L, 2) == kTypeString ? g_api->tolstring(L, 2, nullptr) : nullptr;
    if (name == nullptr) {
        g_api->error(L, "arg #2 (type name) must be a string");
        return 0;
    }
    push_object_named(L, name, *box);
    return 1;
}

int free_ud(lua_State* L) {
    if (!is_any_userdata(L, 1)) return 0;  // upstream: free(NULL)
    void** box = require_own_box(L, 1);
    std::free(*box);  // free(NULL) is legal; the box deliberately keeps the old address
    return 0;
}

int light_ud_to_ptr(lua_State* L) {
    const int tag = g_api->type(L, 1);
    if (tag == kTypeUserdata) {
        g_api->error(L, "arg #1 must be a light userdata, not a full userdata");
        return 0;
    }
    void* address = tag == kTypeLightUserdata ? g_api->touserdata(L, 1) : nullptr;
    if (address == nullptr) {
        g_api->pushnil(L);
        return 1;
    }
    double number = 0;
    if (!ptr::encode_known(*g_tags, reinterpret_cast<std::uintptr_t>(address), number)) {
        g_api->error(L, "this pointer cannot be represented as a Lua number (unknown tag)");
        return 0;
    }
    g_api->pushnumber(L, number);
    return 1;
}

int set_udgc_func(lua_State* L) {
    const int box_tag = g_api->type(L, 1);
    if (box_tag != kTypeUserdata) {
        g_api->error(L, "bad argument #1 to 'EEex_SetUDGCFunc' (userdata expected, got %s)",
                     g_api->typename_of(L, box_tag));
        return 0;
    }
    const int func_tag = g_api->gettop(L) >= 2 ? g_api->type(L, 2) : kTypeNil;
    if (func_tag != kTypeFunction && func_tag != kTypeNil) {
        g_api->error(L, "bad argument #2 to 'EEex_SetUDGCFunc' (function or nil expected, got %s)",
                     g_api->typename_of(L, func_tag));
        return 0;
    }
    void* address = box_address(L, 1);
    if (address == nullptr) {
        g_api->error(L, "bad argument #1 to 'EEex_SetUDGCFunc' (an engine object expected)");
        return 0;
    }
    g_api->settop(L, 2);  // [box, func-or-nil]
    g_gc_in_use = true;
    g_api->pushvalue(L, 1);              // [box, func, box]
    gc_track_top_box(L, address, true);  // counts the box, creates the record
    g_api->settop(L, 2);
    g_api->rawgetp(L, kRegistry, &g_gc_records_key);  // [box, func, records]
    g_api->pushlightuserdata(L, address);
    g_api->rawget(L, 3);  // [box, func, records, record]
    g_api->pushnumber(L, 1);
    g_api->pushvalue(L, 2);
    g_api->rawset(L, 4);  // record[1] = func (nil clears: the record keeps counting boxes)
    g_api->settop(L, 2);
    return 0;
}

}  // namespace eeex::userdata

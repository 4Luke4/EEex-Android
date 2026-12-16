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
#include <cstdio>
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

/// Pushes a new box holding `address`, typed `type` (nothing else is touched).
void push_object(lua_State* L, const Type& type, void* address) {
    void** box = static_cast<void**>(g_api->newuserdata(L, sizeof(void*)));
    *box = address;
    g_api->rawgetp(L, kRegistry, &type);  // the type's metatable
    g_api->setmetatable(L, -2);           // pops it, applies it to the box below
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
/// marker), else nullptr. `index` must be absolute (positive).
void** to_box(lua_State* L, int index) {
    if (g_api->type(L, index) != kTypeUserdata) return nullptr;
    if (g_api->getmetatable(L, index) == 0) return nullptr;  // nothing pushed
    g_api->pushstring(L, kTypeKey);
    g_api->rawget(L, -2);
    const bool ours = g_api->type(L, -1) == kTypeLightUserdata;
    g_api->settop(L, -3);  // pop the marker and the metatable
    return ours ? static_cast<void**>(g_api->touserdata(L, index)) : nullptr;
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
    if (field.kind == Kind::Int32) {
        std::int32_t value;
        std::memcpy(&value, at, sizeof value);
        g_api->pushnumber(L, static_cast<double>(value));
        return;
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

/// Reads argument 3 as a 32-bit integer for field `key`, with upstream's rules and messages
/// (`tolua_setter_tointeger<int>`): a boolean is 1 or 0; a number is truncated to a 64-bit integer
/// and must fit 32 bits; anything else raises. Returns false after raising.
bool int32_argument(lua_State* L, const char* key, std::int32_t& out) {
    const int tag = g_api->type(L, 3);
    if (tag == kTypeBoolean) {
        out = g_api->toboolean(L, 3) != 0 ? 1 : 0;
        return true;
    }
    if (tag == kTypeNumber) {
        const std::int64_t value = arith::to_int64(g_api->tonumberx(L, 3, nullptr));
        if (value < INT_MIN || value > INT_MAX) {
            char text[24];
            arith::to_decimal(value, text);
            g_api->error(L,
                         "invalid integer '%s' in integer variable setter '%s'; "
                         "'[-2147483648-2147483647]' expected.",
                         text, key);
            return false;
        }
        out = static_cast<std::int32_t>(value);
        return true;
    }
    g_api->error(L,
                 "invalid type '%s' in integer variable setter '%s'; 'number' or 'boolean' "
                 "expected.",
                 g_api->typename_of(L, tag), key);
    return false;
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
            unsigned char* at = field_address(object_base(L, key), field);
            if (field.kind == Kind::Int32) {
                std::int32_t narrow = 0;
                if (!int32_argument(L, key, narrow)) return 0;
                std::memcpy(at, &narrow, sizeof narrow);
                return 0;
            }
            // Upstream stores the box content of ANY userdata and a null pointer for anything
            // else (nil, numbers, strings, ...). The one difference: a userdata that EEex did not
            // create is refused, because reading 8 bytes out of an arbitrary block is not safe.
            void* target = nullptr;
            if (g_api->type(L, 3) == kTypeUserdata) {
                void** box = to_box(L, 3);
                if (box == nullptr) {
                    g_api->error(L, "bad value for '%s' (userdata not created by EEex)", key);
                    return 0;
                }
                target = *box;
            }
            std::memcpy(at, &target, sizeof target);
            return 0;
        }
    }
    peer_set(L);  // not a writable field (unknown, a constant, or reference_*)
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
        g_api->pushvalue(L, -1);
        g_api->rawsetp(L, kRegistry, &type);  // registry[&type] = metatable
        g_api->setglobal(L, type.name);       // _G[name] = metatable (pops it)
    }
    return 0;
}

}  // namespace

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
        g_api->error(L, "arg #1 is a userdata that was not created by EEex");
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

}  // namespace eeex::userdata

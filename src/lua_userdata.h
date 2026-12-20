// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_userdata.h - typed Lua userdata for engine structures (ADR-0014), and the two natives that
// convert between a raw address and such a userdata: EEex_PtrToUD and EEex_UDToPtr.
//
// WHAT A "TYPED USERDATA" IS
//   An engine object lives in the game's memory; Lua only ever holds a small "box" (a Lua full
//   userdata of 8 bytes) that stores the object's ADDRESS. The box has a metatable that makes
//   `object.m_nCount` read the 32-bit value at `address + offset` and `object.m_pNodeHead = other`
//   write it. This is the same shape upstream EEex gives its objects (a box holding the pointer),
//   so `EEex_UDToPtr(object)` is simply "read the box".
//
//   Which fields exist, at which byte offsets and of which kind, is DATA (the tables in
//   engine_layout.h, derived from the Android libraries and recorded in ADR-0013). This file knows
//   nothing about any particular engine type: it is pure logic driven by those tables and is
//   unit-tested on the host against a real Lua 5.2 (tests/test_lua_userdata.cpp).
//
// THE SURFACE OF ONE TYPE (maintainer decision, ADR-0013 decision 1: full surface)
//   For a type `T` with a field `f`, registered as the global table `T` (the same table is the
//   metatable of every `T` userdata, so constants can be read from the class or from an object):
//     obj.f                  read the field (a number, or a userdata, or nil for a null pointer)
//     obj.f = v              write it (numbers and pointers; see engine_layout.h)
//     obj.reference_f        a userdata that points AT the field (its address, not its value)
//     T.usertype_f           the name of the field's type, as a string
//     T.sizeof               the size of T in bytes (absent when not yet established)
//     T[".offsetof"].f       the byte offset of the field
//   An `Array<T*,N>` type also has the methods get/getReference/set and the constants size and
//   lastIndex (ArrayInfo). A static engine variable (Global) is read as `Table.name` and, like
//   a field, has `Table.reference_name`.
//   Reading a name that is none of these gives nil (what upstream does, ADR-0014 fact 2); writing
//   one stores it in a per-object side table, as upstream does (and as upstream, the value is lost
//   when the box is collected).
#pragma once

#include <cstddef>
#include <cstdint>

#include "lua_api.h"
#include "lua_natives.h"
#include "lua_ptr.h"

namespace eeex::userdata {

/// How a field's bytes are read and written.
enum class Kind : std::uint8_t {
    Int8,      ///< an 8-bit signed integer (`__int8`), seen by Lua as a number
    Uint8,     ///< an 8-bit unsigned integer (`unsigned __int8`), seen by Lua as a number
    Int16,     ///< a 16-bit signed integer (`__int16`), seen by Lua as a number (ADR-0019)
    Int32,     ///< a 32-bit signed integer, seen by Lua as a number
    Uint32,    ///< a 32-bit UNSIGNED integer, seen by Lua as a non-negative number (0xFFFFFFFF
               ///< reads as 4294967295, as upstream's `lua_pushinteger((lua_Integer)value)` does);
               ///< READ-ONLY for now: a write raises "not implemented" (ADR-0020 decision 6)
    Int64,     ///< a 64-bit signed integer (a C `long` on this ABI), seen by Lua as a number;
               ///< READ-ONLY for now: a write raises "not implemented" (ADR-0019 decision 2)
    Pointer,   ///< a 64-bit pointer, seen by Lua as a userdata of type `target` (nil when null)
    Embedded,  ///< a sub-object stored IN the structure: seen as a userdata of type `target` at
               ///< the field's address (never nil); read-only, as upstream's `tolua_variable`
               ///< with a null setter
};

/// One field of an engine structure. The strings are literals (they outlive the Lua state).
struct Field {
    const char* name;      ///< the upstream field name, e.g. "m_nCount" (public contract)
    std::uint32_t offset;  ///< byte offset inside the structure (from the Android library)
    Kind kind;
    /// Int32: the field's type string (`usertype_<name>`, e.g. "Primitive<int>").
    /// Pointer: the name of the userdata type the pointer is pushed as (and `usertype_<name>`).
    const char* target;
    /// Type name of `reference_<name>` (a userdata at the field's address), or nullptr for none.
    const char* reference_type;
};

/// What makes a type a fixed-length ARRAY (upstream's `Array<T,N>` wrapper): the methods
/// `get(i)`, `getReference(i)` and `set(i, v)` and the constants `size` and `lastIndex`. The
/// elements are laid out one after the other from the object's address, and are either 8-byte
/// pointers (the default; `get` of a null one and every out-of-range `get` give nil) or 32-bit
/// integers (`Array<int,N>`: `get` gives a number, **0** out of range, ADR-0019 fact 10; `set` is
/// not implemented yet and raises).
struct ArrayInfo {
    std::uint32_t length;         ///< N
    const char* element_target;   ///< type name of what `get` pushes (pointer arrays only)
    const char* reference_type;   ///< type name of what `getReference` pushes (at the element)
    bool int32_elements = false;  ///< true: the elements are 32-bit integers, not pointers
};

/// One engine type.
struct Type {
    const char* name;    ///< Lua-visible type name, also the global it is registered under
    std::uint32_t size;  ///< sizeof in bytes; 0 = not established, `sizeof` is then not defined
    const Field* fields;
    std::size_t field_count;
    const ArrayInfo* array = nullptr;  ///< non-null for an `Array<T*,N>` type
};

/// A STATIC VARIABLE of the engine that Lua reads as `<table>.<name>`: upstream's
/// `EngineGlobals.g_pBaldurChitin`. The variable holds a pointer; the address of the VARIABLE
/// (`slot`, resolved from the library's exports at start-up) is stored, never its value, so each
/// access reads the current content (the engine creates the object long after our start-up).
struct Global {
    const char* table;   ///< the Lua global table that carries the variable, e.g. "EngineGlobals"
    const char* name;    ///< the variable's name, e.g. "g_pBaldurChitin"
    void* const* slot;   ///< address of the engine's pointer variable (null = not resolved)
    const char* target;  ///< type name the pointer is pushed as (nil when null)
    const char* reference_type;  ///< type name of `reference_<name>` (a userdata AT the variable)
};

/// The set of types to register (all of them are visible to each other by name).
struct TypeSet {
    const Type* types;
    std::size_t count;
    const Global* globals = nullptr;  ///< static engine variables, registered with the types
    std::size_t global_count = 0;
};

/// Gives the natives the pointer-tag table of the memory natives (a Lua number for an address
/// must use the same codec everywhere). Called by lua::register_natives(); `api` and `tags` must
/// outlive the Lua state.
void bind(const lua::Api& api, ptr::TagTable& tags) noexcept;

/// Registers every type of `set` as a global table (and in the registry), inside a protected call
/// that leaves the Lua stack as it found it. `bind()` must have run (register_natives does it).
lua::RegisterResult register_types(const lua::Api& api, lua_State* L, const TypeSet& set) noexcept;

/// EEex_PtrToUD(address, typeName): a typed userdata for `address`; nil for address 0. Raises a
/// Lua error for a number that is not an EEex pointer or a type that is not registered (never
/// returns an untyped userdata: an unregistered type means its layout is still pending).
int ptr_to_ud(lua_State* L);

/// EEex_UDToPtr(userdata): the address the userdata refers to, as an EEex pointer number; nil
/// when the argument is not a userdata. Raises a Lua error for a userdata of another origin.
int ud_to_ptr(lua_State* L);

/// EEex_NewUD(typeName): allocates `sizeof` bytes of the registered type with `malloc` (not
/// cleared, as upstream) and returns a userdata of that type; nil when `malloc` fails. Raises a
/// Lua error for an unregistered type or a type whose size is not established (ADR-0016
/// decision 1). The new address's tag is learned: it is a real allocation.
int new_ud(lua_State* L);

/// EEex_CastUD(userdata, typeName): the same address as a userdata of another type. nil for a
/// non-userdata (the type name is not looked at) and for a null address; a light userdata or one
/// EEex did not create raises a Lua error (ADR-0016 decision 2).
int cast_ud(lua_State* L);

/// EEex_FreeUD(userdata): `free()`s the address a userdata created by EEex holds (null: no-op).
/// A non-userdata is a no-op; a light userdata or one EEex did not create raises a Lua error
/// (ADR-0016 decision 3). The box keeps the dangling address, as upstream.
int free_ud(lua_State* L);

/// EEex_SetUDGCFunc(userdata, func): attaches `func` to the OBJECT the userdata refers to (not to
/// one box): `func` is called, with the last box, when the LAST box of that object is garbage
/// collected, however many boxes a script made. Boxes made after this call are counted; boxes made
/// before it are not (ADR-0023 decision 2). A later call replaces `func` and nil clears it (the
/// boxes are still counted, so nothing runs, and nothing breaks, when they die). A non-userdata, a
/// userdata that is not an engine object, or a `func` that is neither a function nor nil raises a
/// Lua error. A failing `func` never propagates: its message goes to `EEex_Print`.
int set_udgc_func(lua_State* L);

/// EEex_LightUDToPtr(lightUserdata): the address of a light userdata as an EEex pointer number;
/// nil for a NULL light userdata or a non-userdata. A full userdata raises a Lua error, and so
/// does an address whose tag was never learned (ADR-0016 decision 4).
int light_ud_to_ptr(lua_State* L);

// ---- Helpers for modules that add engine-backed natives (ADR-0020)
// ---------------------------------

/// Pushes a userdata of the registered type `type_name` holding `address`; raises a Lua error when
/// the type is not registered (a layout that is still pending), exactly as a field read does.
void push_typed(lua_State* L, const char* type_name, void* address);

/// The object address stored in the box at the ABSOLUTE stack index `index`, when that userdata is
/// one EEex created or one of the engine's own tolua objects (the rule of `EEex_CastUD`,
/// ADR-0016); nullptr for anything else (a non-userdata, a foreign userdata) and for a null box.
void* box_address(lua_State* L, int index);

// ---- Game objects (ADR-0017) -----------------------------------------------------------------

/// The engine's `CGameObjectArray::GetShare(int id, CGameObject** out)`: a STATIC function that
/// clears `*out`, then stores the object with that id there and returns 0, or leaves it null and
/// returns a non-zero code (ADR-0013 fact 2: 3 for id -1 or an id out of range, 2 for a stale id).
using GetShareFn = std::uint8_t (*)(std::int32_t id, void** out);

/// The `CGameObjectType` values (the engine's `CGameObject::TYPE_*` constants, ADR-0017 fact A2),
/// as `{name, value}` pairs; `register_game_objects` publishes them as the global table
/// `CGameObjectType`.
struct GameObjectTypeConstant {
    const char* name;
    std::int32_t value;
};
inline constexpr GameObjectTypeConstant kGameObjectTypes[] = {
    {"NONE", 0},           {"AIBASE", 1},     {"SOUND", 16},        {"CONTAINER", 17},
    {"SPAWNING", 32},      {"DOOR", 33},      {"STATIC", 48},       {"SPRITE", 49},
    {"OBJECT_MARKER", 64}, {"TRIGGER", 65},   {"TILED_OBJECT", 81}, {"TEMPORAL", 96},
    {"AREA_AI", 97},       {"FIREBALL", 112}, {"GAME_AI", 113},
};

/// Registers the global table `CGameObjectArray` (with the function `GetShare(id, pointer)`, which
/// calls `get_share`) and the global table `CGameObjectType`. `register_types` must have run.
/// Protected like `register_types`; leaves the stack as it found it.
lua::RegisterResult register_game_objects(const lua::Api& api, lua_State* L,
                                          GetShareFn get_share) noexcept;

}  // namespace eeex::userdata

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
    Int32,    ///< a 32-bit signed integer, seen by Lua as a number
    Pointer,  ///< a 64-bit pointer, seen by Lua as a userdata of type `target` (nil when null)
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

/// One engine type.
struct Type {
    const char* name;    ///< Lua-visible type name, also the global it is registered under
    std::uint32_t size;  ///< sizeof in bytes; 0 = not established, `sizeof` is then not defined
    const Field* fields;
    std::size_t field_count;
};

/// The set of types to register (all of them are visible to each other by name).
struct TypeSet {
    const Type* types;
    std::size_t count;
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

}  // namespace eeex::userdata

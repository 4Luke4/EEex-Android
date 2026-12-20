// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_resource.h - the engine-backed natives behind the 2DA functions of EEex_Resource (ADR-0023).
//
// WHAT THIS MODULE ADDS
//   `lua/EEex_Resource.lua` is plain Lua over the typed userdata of a `C2DArray` (the engine's
//   in-memory 2DA table). A few operations cannot be plain Lua because they call the engine or
//   must read strings the engine owns. They are stored as entries of the type tables (which are
//   the userdata metatables, ADR-0014), so `array:Load(...)` works as upstream scripts write it:
//
//     C2DArray.Construct(array)              put a raw block into the engine's "empty table" state
//     C2DArray.Destruct(array)               the engine's destructor (frees names and cells)
//     C2DArray.Load(array, resref)           the engine's loader; `resref` is a CResRef userdata,
//                                            or (an extension) a Lua string
//     C2DArray.GetAtPoint(array, x, y)       the CString of a cell, or `m_default` out of range
//     C2DArray.GetAtLabels(array, col, row)  the same, found by (upper-cased) labels
//     C2DArray.FindColumnLabel / FindRowLabel(array, label)   index, or -1
//     VariableArray<CString>.getReference(array, index)       the CString at that index
//     CharString.get(chars)                  the NUL-terminated text a char pointer refers to
//
//   and, for the IDS tables (ADR-0024), on the type `CAIIdList` (its upstream instance names are
//   aliases defined in lua/EEex_Resource.lua):
//
//     CAIIdList.Construct_Overload_Default(ids)       zero the block, run the engine's constructor
//     CAIIdList.Destruct(ids)                         the engine's destructor (frees every entry)
//     CAIIdList.LoadList_Overload_Resref(ids, resref, faster)
//                                                     the engine's loader; `resref` is a CResRef
//                                                     userdata or a Lua string, `faster` a boolean
//                                                     or a number (required)
//     VariableArray<CAIId*>.get(array, index)         the CAIId at that index, or nil when null
//
// WHY A FUNCTION TABLE (`Engine`)
//   As in lua_gamestate.h: the engine functions are resolved by their exported names at install
//   time (lua_hooks.cpp) and handed in as plain pointers, so the host tests pass fakes that act on
//   ordinary memory laid out like the engine's structures (tests/test_lua_resource.cpp).
#pragma once

#include <cstdint>

#include "lua_api.h"
#include "lua_natives.h"

namespace eeex::resource {

/// The engine pieces the natives use. Every one is exported by the arm64 `libBaldursGate.so` of
/// both known builds (ADR-0023 fact A6); the signatures are the AArch64 Itanium-ABI translation of
/// the C++ ones (a `CString` PARAMETER or `this` is passed by address).
struct Engine {
    /// `C2DArray::~C2DArray()` (the exported name is the `D2` / base-object destructor).
    void (*c2da_destruct)(void* self) = nullptr;
    /// `C2DArray::Load(CResRef const&)`: reads the 2DA named by the 8-byte resource name.
    void (*c2da_load)(void* self, const void* resref) = nullptr;
    /// `CResRef::operator=(char const*)`: zeroes the 8 bytes, then copies up to 8 characters,
    /// upper-casing letters (ADR-0023 fact A7). The returned 8 bytes are ignored.
    std::uint64_t (*resref_assign)(void* resref, const char* text) = nullptr;
    /// `CString::CString(char const*)` / `~CString()` / `MakeUpper()`.
    void (*cstring_construct)(void* self, const char* text) = nullptr;
    void (*cstring_destruct)(void* self) = nullptr;
    void (*cstring_make_upper)(void* self) = nullptr;
    /// ADDRESS of the engine's variable `_afxPchNil`: a pointer to the shared data of the empty
    /// string. A CString holding it is a valid empty string (ADR-0023 fact A3).
    void* const* cstring_nil = nullptr;

    /// The IDS pieces (ADR-0024 facts A1-A5). They are a SEPARATE group: a build that lacks one
    /// of them still gets the 2DA natives.
    /// `CAIIdList::CAIIdList()` (the exported name is the `C1` complete-object constructor).
    void (*ids_construct)(void* self) = nullptr;
    /// `CAIIdList::~CAIIdList()` (`D1`, the complete-object destructor; never the deleting `D0`).
    void (*ids_destruct)(void* self) = nullptr;
    /// `CAIIdList::LoadList(CResRef, int)`. The `CResRef` is an 8-byte class that this ABI passes
    /// BY VALUE in a register (the engine's own code stores `x1` straight into the member), so it
    /// is declared as the 64-bit integer holding its bytes.
    void (*ids_load_list)(void* self, std::uint64_t resref, int faster) = nullptr;

    [[nodiscard]] bool ids_complete() const noexcept {
        return ids_construct != nullptr && ids_destruct != nullptr && ids_load_list != nullptr &&
               resref_assign != nullptr;
    }

    [[nodiscard]] bool complete() const noexcept {
        return c2da_destruct != nullptr && c2da_load != nullptr && resref_assign != nullptr &&
               cstring_construct != nullptr && cstring_destruct != nullptr &&
               cstring_make_upper != nullptr && cstring_nil != nullptr;
    }
};

/// `sizeof(C2DArray)` and its members' offsets (ADR-0023 facts A1-A4). Exposed for the tests, which
/// also write them as literals so that editing one of these numbers fails a test.
inline constexpr std::uint32_t kC2DArraySize = 0x38;
inline constexpr std::uint32_t kResRefOffset = 0x08;
inline constexpr std::uint32_t kNamesXOffset = 0x10;
inline constexpr std::uint32_t kNamesYOffset = 0x18;
inline constexpr std::uint32_t kCellsOffset = 0x20;
inline constexpr std::uint32_t kDefaultOffset = 0x28;
inline constexpr std::uint32_t kSizeXOffset = 0x30;
inline constexpr std::uint32_t kSizeYOffset = 0x32;
inline constexpr std::uint32_t kResRefSize = 8;

/// `sizeof(CAIIdList)` (ADR-0024 fact A2) and the offsets `construct` clears: the constructor
/// leaves +0x60 and +0x68 untouched, so the native zeroes the whole block first.
inline constexpr std::uint32_t kCAIIdListSize = 0x70;

/// Registers the natives listed above in `L`, inside a protected call that leaves the stack as it
/// found it. `userdata::register_types` must have run (the type tables must exist) and the
/// userdata layer must be bound. A missing type table is an error. `engine` must outlive the
/// Lua state.
lua::RegisterResult register_resource(const lua::Api& api, lua_State* L,
                                      const Engine& engine) noexcept;

}  // namespace eeex::resource

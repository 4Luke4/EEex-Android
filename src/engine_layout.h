// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// engine_layout.h - the engine structures exposed to Lua, as DATA: field names (upstream's, a
// public contract), byte offsets and kinds (from the Android library, never from upstream's
// Windows headers: a different compiler and ABI, e.g. `long` is 4 bytes there and 8 here).
//
// EVERY NUMBER BELOW CITES ITS EVIDENCE in docs/adr/0013-engine-structures.md (facts 3 and 10),
// obtained with `tools/analyze_lib.py` on the arm64-v8a `libBaldursGate.so` of IWD:EE 2.7.3.2 and
// PST:EE 3.2.2.0. The two builds agree on every offset in this file, and BG, BG2 and SoD 2.7.3.2
// ship the very same library as IWD, so one table serves all five games on arm64. Offsets of the
// 32-bit ABIs are NOT established: this table is only used on arm64-v8a (lua_hooks.cpp).
//
// HOW TO READ A ROW: { "m_nCount", 0x18, Int32, "Primitive<int>", "Primitive<int>" } means: the
// field `m_nCount` is a 32-bit integer at +0x18, `usertype_m_nCount` is "Primitive<int>", and
// `reference_m_nCount` is a userdata of type "Primitive<int>" located at the field's address.
#pragma once

#include "lua_userdata.h"

namespace eeex::layout {

using userdata::Field;
using userdata::Kind;
using userdata::Type;

// ---- CPtrList (ADR-0013 fact 3) -------------------------------------------------------------
// Offsets come from the constructor `CPtrList::CPtrList(int)` (zeroes +0x08..+0x28, stores its
// argument at +0x30), `AddTail`, `RemoveHead` and `FindIndex`. The vtable pointer is at +0x0 and
// is not a Lua-visible field. `sizeof(CPtrList)` is NOT established (instances are mostly stack
// objects of other types), so `CPtrList.sizeof` stays undefined instead of being guessed.
inline constexpr Field kCPtrListFields[] = {
    {"m_pNodeHead", 0x08, Kind::Pointer, "CPtrList::CNode", "Pointer<CPtrList::CNode>"},
    {"m_pNodeTail", 0x10, Kind::Pointer, "CPtrList::CNode", "Pointer<CPtrList::CNode>"},
    {"m_nCount", 0x18, Kind::Int32, "Primitive<int>", "Primitive<int>"},
    {"m_pNodeFree", 0x20, Kind::Pointer, "CPtrList::CNode", "Pointer<CPtrList::CNode>"},
    {"m_pBlocks", 0x28, Kind::Pointer, "CPlex", "Pointer<CPlex>"},
    {"m_nBlockSize", 0x30, Kind::Int32, "Primitive<int>", "Primitive<int>"},
};

// ---- CPtrList::CNode (ADR-0013 fact 3): 0x18 bytes, the size `AddTail` passes to CPlex::Create.
inline constexpr Field kCNodeFields[] = {
    {"pNext", 0x00, Kind::Pointer, "CPtrList::CNode", "Pointer<CPtrList::CNode>"},
    {"pPrev", 0x08, Kind::Pointer, "CPtrList::CNode", "Pointer<CPtrList::CNode>"},
    // `data` is an untyped pointer: upstream's generated binding calls it "UnmappedUserType", and
    // `reference_data` is a "VoidPointer" (ADR-0013 fact 10).
    {"data", 0x10, Kind::Pointer, "UnmappedUserType", "VoidPointer"},
};

// ---- Wrapper types that `reference_<field>` hands out (ADR-0013 fact 10). A wrapper has one
// field at offset 0 that is the pointed-to value. Upstream's wrappers also have getValue/setValue
// methods: PENDING (they copy whole structures; ADR-0014 "Not implemented yet").
inline constexpr Field kPointerCNodeFields[] = {
    {"reference", 0x00, Kind::Pointer, "CPtrList::CNode", nullptr},
};
inline constexpr Field kPointerCPlexFields[] = {
    {"reference", 0x00, Kind::Pointer, "CPlex", nullptr},
};
inline constexpr Field kVoidPointerFields[] = {
    {"reference", 0x00, Kind::Pointer, "UnmappedUserType", nullptr},
};
inline constexpr Field kPrimitiveIntFields[] = {
    {"value", 0x00, Kind::Int32, "Primitive<int>", nullptr},
};

// `CPlex` (the block list of CPtrList) and `UnmappedUserType` (what upstream calls any pointer
// whose type has no binding) have no fields here: they are opaque handles that can be passed
// around and converted with EEex_UDToPtr.
inline constexpr Type kArm64Types[] = {
    {"CPtrList", 0, kCPtrListFields, sizeof kCPtrListFields / sizeof kCPtrListFields[0]},
    {"CPtrList::CNode", 0x18, kCNodeFields, sizeof kCNodeFields / sizeof kCNodeFields[0]},
    {"Pointer<CPtrList::CNode>", 8, kPointerCNodeFields, 1},
    {"Pointer<CPlex>", 8, kPointerCPlexFields, 1},
    {"VoidPointer", 8, kVoidPointerFields, 1},
    {"Primitive<int>", 4, kPrimitiveIntFields, 1},
    {"CPlex", 0, nullptr, 0},
    {"UnmappedUserType", 0, nullptr, 0},
};

/// The types that are valid on arm64-v8a (the only ABI whose offsets are established).
inline constexpr userdata::TypeSet kArm64 = {kArm64Types,
                                             sizeof kArm64Types / sizeof kArm64Types[0]};

}  // namespace eeex::layout

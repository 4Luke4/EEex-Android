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

#include <array>
#include <cstddef>
#include <cstdint>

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

// ---- The party group's member list (ADR-0019) -----------------------------------------------
//
// `CInfGame::m_group` is a `CAIGroup`; its `m_memberList` (a `CTypedPtrList<CPtrList,long>`: a
// CPtrList whose payloads are object ids) is embedded at +0x8 of the group, the same in both
// builds (ADR-0019 fact A1: `CAIGroup::GetGroupLeader()` reads the head at group +0x10 and the
// count at group +0x20, i.e. list +0x8 and +0x18). The list has exactly the CPtrList fields (fact 3
// above) but its nodes carry a 64-bit signed `data` (ADR-0019 fact A2: the id is stored
// sign-extended by `CPtrList::AddTail(void*)`). Only `m_memberList` of the group is evidenced.
inline constexpr Field kCAIGroupFields[] = {
    {"m_memberList", 0x08, Kind::Embedded, "CTypedPtrList<CPtrList,long>", nullptr},
};
inline constexpr Field kLongListFields[] = {
    {"m_pNodeHead", 0x08, Kind::Pointer, "CTypedPtrList<CPtrList,long>::CNode",
     "Pointer<CTypedPtrList<CPtrList,long>::CNode>"},
    {"m_pNodeTail", 0x10, Kind::Pointer, "CTypedPtrList<CPtrList,long>::CNode",
     "Pointer<CTypedPtrList<CPtrList,long>::CNode>"},
    {"m_nCount", 0x18, Kind::Int32, "Primitive<int>", "Primitive<int>"},
    {"m_pNodeFree", 0x20, Kind::Pointer, "CTypedPtrList<CPtrList,long>::CNode",
     "Pointer<CTypedPtrList<CPtrList,long>::CNode>"},
    {"m_pBlocks", 0x28, Kind::Pointer, "CPlex", "Pointer<CPlex>"},
    {"m_nBlockSize", 0x30, Kind::Int32, "Primitive<int>", "Primitive<int>"},
};
inline constexpr Field kLongNodeFields[] = {
    {"pNext", 0x00, Kind::Pointer, "CTypedPtrList<CPtrList,long>::CNode",
     "Pointer<CTypedPtrList<CPtrList,long>::CNode>"},
    {"pPrev", 0x08, Kind::Pointer, "CTypedPtrList<CPtrList,long>::CNode",
     "Pointer<CTypedPtrList<CPtrList,long>::CNode>"},
    {"data", 0x10, Kind::Int64, "Primitive<long>", "Primitive<long>"},
};
inline constexpr Field kPointerLongNodeFields[] = {
    {"reference", 0x00, Kind::Pointer, "CTypedPtrList<CPtrList,long>::CNode", nullptr},
};
inline constexpr Field kPrimitiveLongFields[] = {
    {"value", 0x00, Kind::Int64, "Primitive<long>", nullptr},
};
inline constexpr Field kPrimitiveInt16Fields[] = {
    {"value", 0x00, Kind::Int16, "Primitive<__int16>", nullptr},
};
// `Array<int,6>`: six consecutive 32-bit integers, 24 bytes (ADR-0019 fact A4).
inline constexpr userdata::ArrayInfo kInt6Array = {6, nullptr, "Primitive<int>", true};

// ---- Variables, the input mode and the world screen (ADR-0020) -------------------------------
//
// `CVariable` is the engine's global/local/area variable record. Its layout is the same in IWD
// and PST (ADR-0020 facts A1-A3, read from the engine's own `CVariableHash::CVariableHash(int)`,
// `AddKey` and `CGameAIBase::SetGlobal()`): 0x54 bytes = a 32-byte name at +0x0, an integer at
// +0x28 and a 32-byte string value at +0x34. The name and the string value are fixed 32-byte
// character arrays, which upstream exposes as the type `LCharString<32>` with the methods `get`
// and `set` (registered natively by lua_gamestate.cpp, not as fields).
inline constexpr Field kCVariableFields[] = {
    {"m_name", 0x00, Kind::Embedded, "LCharString<32>", nullptr},
    {"m_intValue", 0x28, Kind::Int32, "Primitive<int>", "Primitive<int>"},
    {"m_stringValue", 0x34, Kind::Embedded, "LCharString<32>", nullptr},
};
// `CGameSave::m_inputMode`: an UNSIGNED 32-bit value at +0x0 of the embedded CGameSave (ADR-0020
// fact A5: `CGameSave::SetInputMode` compares `[this]` with the cut-scene mode; the offset of the
// CGameSave inside CInfGame is per build).
inline constexpr Field kCGameSaveFields[] = {
    {"m_inputMode", 0x00, Kind::Uint32, "Primitive<unsigned int>", "Primitive<unsigned int>"},
};
inline constexpr Field kPrimitiveUintFields[] = {
    {"value", 0x00, Kind::Uint32, "Primitive<unsigned int>", nullptr},
};
inline constexpr Field kPointerScreenWorldFields[] = {
    {"reference", 0x00, Kind::Pointer, "EEex_CScreenWorld", nullptr},
};

// ---- SDL events (ADR-0022) -------------------------------------------------------------------
//
// The engine statically links SDL 2.0.4 (`SDL_GetVersion` stores 2, 0, 4 in both libraries,
// ADR-0022 A2), and its `CChitin::ProcessEvents()` reads the buffer that `SDL_PollEvent` fills at
// fixed offsets (ADR-0022 A3, identical in IWD and PST): the event type (a 32-bit value) at +0x0,
// the key code at +0x14, the mouse button (a byte) at +0x10. Those are the fields EEex's key hook
// needs, plus `repeat` at +0xd, which the engine never reads: it comes from the public SDL 2.0.4
// header layout and is confirmed by the device run (ADR-0022 D3). Every other field of
// the SDL structures is left out (evidenced fields only, ADR-0015); sizes are not established (0).
//
// `SDL_Event` is a union: `key` and `button` are the same bytes seen as two different structures,
// so both are embedded at +0x0.
inline constexpr Field kSdlEventFields[] = {
    {"type", 0x00, Kind::Uint32, "Primitive<unsigned int>", nullptr},
    {"key", 0x00, Kind::Embedded, "SDL_KeyboardEvent", nullptr},
    {"button", 0x00, Kind::Embedded, "SDL_MouseButtonEvent", nullptr},
};
inline constexpr Field kSdlKeyboardEventFields[] = {
    {"type", 0x00, Kind::Uint32, "Primitive<unsigned int>", nullptr},
    {"repeat", 0x0d, Kind::Uint8, "Primitive<unsigned __int8>", nullptr},
    {"keysym", 0x10, Kind::Embedded, "SDL_Keysym", nullptr},
};
// `SDL_Keysym` starts at +0x10 of the keyboard event; its `sym` (the SDL_Keycode, signed) is at
// +0x4 of it, i.e. +0x14 of the event.
inline constexpr Field kSdlKeysymFields[] = {
    {"sym", 0x04, Kind::Int32, "Primitive<int>", nullptr},
};
inline constexpr Field kSdlMouseButtonEventFields[] = {
    {"type", 0x00, Kind::Uint32, "Primitive<unsigned int>", nullptr},
    {"button", 0x10, Kind::Uint8, "Primitive<unsigned __int8>", nullptr},
};

// ---- 2DA tables (ADR-0023) --------------------------------------------------------------------
//
// `C2DArray` is 0x38 bytes with NO vtable, identical in IWD and PST (ADR-0023 facts A1-A4, from
// `C2DArray::GetAt`, `GetAtLong`, `~C2DArray`, `Load` and the constructor the compiler inlined
// into `GetMovieStrings`): +0x00 the resource pointer, +0x08 the resource name (a CResRef, 8
// bytes), +0x10 / +0x18 / +0x20 three heap arrays of CString (column labels, row labels, cells),
// +0x28 the default value (a CString) and two signed 16-bit counts at +0x30 / +0x32. The first two
// members are not exposed to Lua (no script needs them, evidenced fields only, ADR-0015).
//
// The counts follow upstream's documented meaning, which `Load` confirms: `m_nSizeX` is the number
// of column labels PLUS ONE, `m_nSizeY` the number of rows; the label arrays hold that many
// entries; the cell at (x, y) is `m_pArray[y * m_nSizeX + x]` (`GetAtLong`).
inline constexpr Field kC2DArrayFields[] = {
    {"m_pNamesX", 0x10, Kind::Pointer, "VariableArray<CString>", nullptr},
    {"m_pNamesY", 0x18, Kind::Pointer, "VariableArray<CString>", nullptr},
    {"m_pArray", 0x20, Kind::Pointer, "VariableArray<CString>", nullptr},
    {"m_default", 0x28, Kind::Embedded, "CString", nullptr},
    {"m_nSizeX", 0x30, Kind::Int16, "Primitive<__int16>", "Primitive<__int16>"},
    {"m_nSizeY", 0x32, Kind::Int16, "Primitive<__int16>", "Primitive<__int16>"},
};
// `CString` is ONE pointer, to the first character of a NUL-terminated buffer that has a header
// before it (ADR-0023 fact A5: `~C2DArray` and `Load` read the length 8 bytes before the data).
// Upstream calls the field `m_pchData`; reading it gives a `CharString` userdata (`get()` reads the
// text, lua_resource.cpp).
inline constexpr Field kCStringFields[] = {
    {"m_pchData", 0x00, Kind::Pointer, "CharString", nullptr},
};

// ---- IDS tables (ADR-0024) --------------------------------------------------------------------
//
// `CAIIdList` is 0x70 bytes WITH a vtable, identical in IWD and PST (ADR-0024 facts A1-A4, from the
// engine's `CAIIdList::CAIIdList()`, `LoadList(int)`, `Find(int)` and `~CAIIdList()`; the
// consecutive members of `CAIScriptFile` sit 0x70 apart). Layout: +0x00 vtable, +0x08 the resource
// pointer, +0x10 the resource name (a CResRef), +0x18 a CString, +0x20 the entry list (a CPtrList
// whose payloads are `CAIId*`), +0x58 the "array was built" flag, +0x60 the array of entries
// indexed by id and +0x68 its length. Only the three fields upstream's code reads are exposed
// (ADR-0015).
//
// `CAIId` is 0x18 bytes (the size `LoadList(int)` passes to `operator new`): +0x00 the id (a 32-bit
// integer), +0x08 the text after the id ("line") and +0x10 the part of that text before the first
// '(' ("start"), both CStrings.
inline constexpr Field kCAIIdFields[] = {
    {"m_id", 0x00, Kind::Int32, "Primitive<int>", "Primitive<int>"},
    {"m_line", 0x08, Kind::Embedded, "CString", nullptr},
    {"m_start", 0x10, Kind::Embedded, "CString", nullptr},
};
inline constexpr Field kCAIIdListFields[] = {
    {"m_idList", 0x20, Kind::Embedded, "CTypedPtrList<CPtrList,CAIId*>", nullptr},
    {"m_pIdArray", 0x60, Kind::Pointer, "VariableArray<CAIId*>", nullptr},
    {"m_nArray", 0x68, Kind::Int32, "Primitive<int>", "Primitive<int>"},
};
// The entry list has exactly the CPtrList fields; its nodes carry a `CAIId*` in `data`.
inline constexpr Field kIdListFields[] = {
    {"m_pNodeHead", 0x08, Kind::Pointer, "CTypedPtrList<CPtrList,CAIId*>::CNode",
     "Pointer<CTypedPtrList<CPtrList,CAIId*>::CNode>"},
    {"m_pNodeTail", 0x10, Kind::Pointer, "CTypedPtrList<CPtrList,CAIId*>::CNode",
     "Pointer<CTypedPtrList<CPtrList,CAIId*>::CNode>"},
    {"m_nCount", 0x18, Kind::Int32, "Primitive<int>", "Primitive<int>"},
    {"m_pNodeFree", 0x20, Kind::Pointer, "CTypedPtrList<CPtrList,CAIId*>::CNode",
     "Pointer<CTypedPtrList<CPtrList,CAIId*>::CNode>"},
    {"m_pBlocks", 0x28, Kind::Pointer, "CPlex", "Pointer<CPlex>"},
    {"m_nBlockSize", 0x30, Kind::Int32, "Primitive<int>", "Primitive<int>"},
};
inline constexpr Field kIdNodeFields[] = {
    {"pNext", 0x00, Kind::Pointer, "CTypedPtrList<CPtrList,CAIId*>::CNode",
     "Pointer<CTypedPtrList<CPtrList,CAIId*>::CNode>"},
    {"pPrev", 0x08, Kind::Pointer, "CTypedPtrList<CPtrList,CAIId*>::CNode",
     "Pointer<CTypedPtrList<CPtrList,CAIId*>::CNode>"},
    {"data", 0x10, Kind::Pointer, "CAIId", nullptr},
};
inline constexpr Field kPointerIdNodeFields[] = {
    {"reference", 0x00, Kind::Pointer, "CTypedPtrList<CPtrList,CAIId*>::CNode", nullptr},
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
    {"CAIGroup", 0, kCAIGroupFields, sizeof kCAIGroupFields / sizeof kCAIGroupFields[0]},
    {"CTypedPtrList<CPtrList,long>", 0, kLongListFields,
     sizeof kLongListFields / sizeof kLongListFields[0]},
    {"CTypedPtrList<CPtrList,long>::CNode", 0x18, kLongNodeFields,
     sizeof kLongNodeFields / sizeof kLongNodeFields[0]},
    {"Pointer<CTypedPtrList<CPtrList,long>::CNode>", 8, kPointerLongNodeFields, 1},
    {"Primitive<long>", 8, kPrimitiveLongFields, 1},
    {"Primitive<__int16>", 2, kPrimitiveInt16Fields, 1},
    {"Array<int,6>", 24, nullptr, 0, &kInt6Array},
    // ADR-0020. The sizes of CVariableHash, CGameSave and CScreenWorld are NOT established (0).
    {"LCharString<32>", 32, nullptr, 0},
    {"CVariable", 0x54, kCVariableFields, sizeof kCVariableFields / sizeof kCVariableFields[0]},
    {"CVariableHash", 0, nullptr, 0},
    {"CGameSave", 0, kCGameSaveFields, sizeof kCGameSaveFields / sizeof kCGameSaveFields[0]},
    {"Primitive<unsigned int>", 4, kPrimitiveUintFields, 1},
    {"EEex_CScreenWorld", 0, nullptr, 0},
    {"Pointer<EEex_CScreenWorld>", 8, kPointerScreenWorldFields, 1},
    // ADR-0022: the SDL event structures the key hook reads. Sizes are not established (0).
    {"SDL_Event", 0, kSdlEventFields, sizeof kSdlEventFields / sizeof kSdlEventFields[0]},
    {"SDL_KeyboardEvent", 0, kSdlKeyboardEventFields,
     sizeof kSdlKeyboardEventFields / sizeof kSdlKeyboardEventFields[0]},
    {"SDL_Keysym", 0, kSdlKeysymFields, sizeof kSdlKeysymFields / sizeof kSdlKeysymFields[0]},
    {"SDL_MouseButtonEvent", 0, kSdlMouseButtonEventFields,
     sizeof kSdlMouseButtonEventFields / sizeof kSdlMouseButtonEventFields[0]},
    // ADR-0023: 2DA tables. `VariableArray<CString>` (an array whose length only the owner knows)
    // and `CharString` (a text buffer) are opaque apart from their natives; `CResRef` is the
    // engine's 8-byte, zero-padded resource name.
    {"C2DArray", 0x38, kC2DArrayFields, sizeof kC2DArrayFields / sizeof kC2DArrayFields[0]},
    {"VariableArray<CString>", 0, nullptr, 0},
    {"CString", 8, kCStringFields, sizeof kCStringFields / sizeof kCStringFields[0]},
    {"CharString", 0, nullptr, 0},
    {"CResRef", 8, nullptr, 0},
    // ADR-0024: IDS tables. `VariableArray<CAIId*>` is opaque apart from its native `get`.
    {"CAIIdList", 0x70, kCAIIdListFields, sizeof kCAIIdListFields / sizeof kCAIIdListFields[0]},
    {"CAIId", 0x18, kCAIIdFields, sizeof kCAIIdFields / sizeof kCAIIdFields[0]},
    {"CTypedPtrList<CPtrList,CAIId*>", 0, kIdListFields,
     sizeof kIdListFields / sizeof kIdListFields[0]},
    {"CTypedPtrList<CPtrList,CAIId*>::CNode", 0x18, kIdNodeFields,
     sizeof kIdNodeFields / sizeof kIdNodeFields[0]},
    {"Pointer<CTypedPtrList<CPtrList,CAIId*>::CNode>", 8, kPointerIdNodeFields, 1},
    {"VariableArray<CAIId*>", 0, nullptr, 0},
};

/// The types shared by every arm64 build (the CPtrList layouts are identical in IWD and PST); the
/// build-specific types are added by `kBuilds` below.
inline constexpr userdata::TypeSet kArm64 = {kArm64Types,
                                             sizeof kArm64Types / sizeof kArm64Types[0]};

// ---- Types whose layout DIFFERS per game build (ADR-0015) -----------------------------------
//
// The offsets below come from static analysis of the two arm64 `libBaldursGate.so` builds
// (ADR-0013 facts 4-6): IWD:EE 2.7.3.2 (byte-identical in BG:EE, BG2:EE and SoD 2.7.3.2) and
// PST:EE 3.2.2.0. They were read back on one device, except the m_visibleArea offsets, which were
// only seen as zero (ADR-0015 "Verified on a device" and "Pending").
//
// SCOPE (maintainer decision, ADR-0015): CBaldurChitin, CInfGame and CGameArea expose only the
// fields established by evidence; every other upstream field reads nil until it is derived.
// The Lua-visible names are upstream's (`EEex_CBaldurChitin`, `EEex_CInfGame`).

// CBaldurChitin::m_pObjectGame (a CInfGame*): +0x10d8 IWD, +0x10f8 PST (ADR-0013 fact 6).
// CBaldurChitin::m_pEngineWorld (a CScreenWorld*): +0x1158 IWD, +0x1178 PST (ADR-0020 fact A6:
// `CGameSave::SetInputMode` passes it as `this` to `CScreenWorld::HideInterface()` /
// `UnhideInterface()`).
inline constexpr Field kChitinFieldsIwd[] = {
    {"m_pObjectGame", 0x10d8, Kind::Pointer, "EEex_CInfGame", "Pointer<EEex_CInfGame>"},
    {"m_pEngineWorld", 0x1158, Kind::Pointer, "EEex_CScreenWorld", "Pointer<EEex_CScreenWorld>"},
};
inline constexpr Field kChitinFieldsPst[] = {
    {"m_pObjectGame", 0x10f8, Kind::Pointer, "EEex_CInfGame", "Pointer<EEex_CInfGame>"},
    {"m_pEngineWorld", 0x1178, Kind::Pointer, "EEex_CScreenWorld", "Pointer<EEex_CScreenWorld>"},
};

// CInfGame::m_visibleArea (1 byte): +0x6590 IWD, +0xa178 PST (fact 4); CInfGame::m_gameAreas
// (12 `CGameArea*`, embedded, so it is a sub-object at the field's address): +0x6598 IWD,
// +0xa180 PST (fact 5).
//
// ADR-0019 adds the party fields (facts A3-A5): `m_group` (an embedded CAIGroup) IWD +0x66b0 /
// PST +0xa290, `m_charactersPortrait` (an embedded `Array<int,6>`) +0x6618 / +0xa200 and
// `m_nCharacters` (signed 16-bit) +0x6630 / +0xa218.
inline constexpr Field kInfGameFieldsIwd[] = {
    {"m_visibleArea", 0x6590, Kind::Uint8, "Primitive<__int8>", "Primitive<__int8>"},
    {"m_gameAreas", 0x6598, Kind::Embedded, "Array<CGameArea*,12>", nullptr},
    {"m_charactersPortrait", 0x6618, Kind::Embedded, "Array<int,6>", nullptr},
    {"m_nCharacters", 0x6630, Kind::Int16, "Primitive<__int16>", "Primitive<__int16>"},
    {"m_group", 0x66b0, Kind::Embedded, "CAIGroup", nullptr},
    // ADR-0020 facts A4, A5: the GLOBAL variable table and the embedded CGameSave.
    {"m_variables", 0x9248, Kind::Embedded, "CVariableHash", nullptr},
    {"m_gameSave", 0x7978, Kind::Embedded, "CGameSave", nullptr},
};
inline constexpr Field kInfGameFieldsPst[] = {
    {"m_visibleArea", 0xa178, Kind::Uint8, "Primitive<__int8>", "Primitive<__int8>"},
    {"m_gameAreas", 0xa180, Kind::Embedded, "Array<CGameArea*,12>", nullptr},
    {"m_charactersPortrait", 0xa200, Kind::Embedded, "Array<int,6>", nullptr},
    {"m_nCharacters", 0xa218, Kind::Int16, "Primitive<__int16>", "Primitive<__int16>"},
    {"m_group", 0xa290, Kind::Embedded, "CAIGroup", nullptr},
    {"m_variables", 0xcb20, Kind::Embedded, "CVariableHash", nullptr},
    {"m_gameSave", 0xb558, Kind::Embedded, "CGameSave", nullptr},
};

// Wrappers and opaque types reachable from the chain (upstream's wrapper types). `setValue`
// of the Pointer wrappers is pending (ADR-0014 "Not implemented yet").
inline constexpr Field kPointerChitinFields[] = {
    {"reference", 0x00, Kind::Pointer, "EEex_CBaldurChitin", nullptr},
};
inline constexpr Field kPointerInfGameFields[] = {
    {"reference", 0x00, Kind::Pointer, "EEex_CInfGame", nullptr},
};
inline constexpr Field kPointerAreaFields[] = {
    {"reference", 0x00, Kind::Pointer, "CGameArea", nullptr},
};
// `Primitive<__int8>::value` is a SIGNED byte in upstream's binding.
inline constexpr Field kPrimitiveInt8Fields[] = {
    {"value", 0x00, Kind::Int8, "Primitive<__int8>", nullptr},
};
// `Array<CGameArea*,12>` is 12 consecutive 8-byte pointers: 96 bytes (ADR-0013 fact 5).
inline constexpr userdata::ArrayInfo kGameAreasArray = {12, "CGameArea", "Pointer<CGameArea>"};

// ---- Game objects (ADR-0017) -----------------------------------------------------------------
//
// `CGameObject::m_objectType` is ONE byte at +0x8 in both builds: `CGameObject::GetObjectType()`
// (exported; IWD 0x63e334, PST 0x6d5e2c) is `ldrb w0, [x0, #0x8]; ret`. The enum's values are the
// `CGameObject::TYPE_*` constants the libraries export (ADR-0017 fact A2). Every game-object class
// derives from CGameObject, so each of them has the same evidenced field; the classes' OWN fields
// are not exposed (maintainer decision, ADR-0017: evidenced fields only, opaque subtypes).
inline constexpr Field kGameObjectFields[] = {
    {"m_objectType", 0x08, Kind::Int8, "Primitive<CGameObjectType>", "Primitive<CGameObjectType>"},
};
inline constexpr Field kPointerGameObjectFields[] = {
    {"reference", 0x00, Kind::Pointer, "CGameObject", nullptr},
};
inline constexpr Field kPrimitiveGameObjectTypeFields[] = {
    {"value", 0x00, Kind::Int8, "Primitive<CGameObjectType>", nullptr},
};
// `CGameArea::m_iPicked`, a 32-bit object id at +0x240 in BOTH builds (ADR-0017 fact A3):
// `CGameArea::OnActionButtonClickObject` passes `*(int*)(this + 0x240)` to `GetShare` and compares
// the object's `m_pArea` with `this`.
inline constexpr Field kGameAreaFields[] = {
    {"m_iPicked", 0x240, Kind::Int32, "Primitive<int>", "Primitive<int>"},
};

/// The CGameObject subclasses `EEex_GameObject_CastUserType` can return for an object type of
/// `CGameObjectType` (all but NONE). Opaque apart from the inherited `m_objectType`.
inline constexpr const char* kGameObjectClasses[] = {
    "CGameObject", "CGameAIArea",     "CGameAIBase",      "CGameAIGame",   "CGameContainer",
    "CGameDoor",   "CGameFireball3d", "CGameSound",       "CGameSpawning", "CGameSprite",
    "CGameStatic", "CGameTemporal",   "CGameTiledObject", "CGameTrigger",  "CObjectMarker",
};
inline constexpr std::size_t kGameObjectClassCount =
    sizeof kGameObjectClasses / sizeof kGameObjectClasses[0];

inline constexpr std::size_t kCommonTypeCount = sizeof kArm64Types / sizeof kArm64Types[0];
inline constexpr std::size_t kBuildTypeCount = kCommonTypeCount + 8 + kGameObjectClassCount + 2;

/// Builds the full type list of one game build: the shared types, then the build-specific ones.
template <std::size_t M, std::size_t N>
constexpr std::array<Type, kBuildTypeCount> make_types(const Field (&chitin)[M],
                                                       const Field (&inf_game)[N]) {
    std::array<Type, kBuildTypeCount> all{};
    for (std::size_t i = 0; i < kCommonTypeCount; ++i) all[i] = kArm64Types[i];
    std::size_t n = kCommonTypeCount;
    all[n++] = {"EEex_CBaldurChitin", 0, chitin, M};
    all[n++] = {"EEex_CInfGame", 0, inf_game, N};
    all[n++] = {"CGameArea", 0, kGameAreaFields, 1};
    all[n++] = {"Pointer<EEex_CBaldurChitin>", 8, kPointerChitinFields, 1};
    all[n++] = {"Pointer<EEex_CInfGame>", 8, kPointerInfGameFields, 1};
    all[n++] = {"Pointer<CGameArea>", 8, kPointerAreaFields, 1};
    all[n++] = {"Primitive<__int8>", 1, kPrimitiveInt8Fields, 1};
    all[n++] = {"Array<CGameArea*,12>", 96, nullptr, 0, &kGameAreasArray};
    for (const char* name : kGameObjectClasses) all[n++] = {name, 0, kGameObjectFields, 1};
    all[n++] = {"Pointer<CGameObject>", 8, kPointerGameObjectFields, 1};
    all[n++] = {"Primitive<CGameObjectType>", 1, kPrimitiveGameObjectTypeFields, 1};
    return all;
}

inline constexpr auto kIwdTypes = make_types(kChitinFieldsIwd, kInfGameFieldsIwd);
inline constexpr auto kPstTypes = make_types(kChitinFieldsPst, kInfGameFieldsPst);

/// One known game build: how to recognise it and which layouts it has.
struct Build {
    const char* name;      ///< for the log only
    const char* build_id;  ///< lower-case hex of the `NT_GNU_BUILD_ID` of its `libBaldursGate.so`
    userdata::TypeSet types;
};

// The build ids were read from the PT_NOTE segment of each arm64 library (ADR-0015 fact A1). They
// identify the compiled library; they are not addresses. An unknown id selects NO layout: the
// build-dependent types are then not registered, never borrowed from another build.
inline constexpr Build kBuilds[] = {
    {"IWD/BG/BG2/SoD 2.7.3.2",
     "91ad1cbb9a434eaeaed9bd03924ad44c6fbe91f2",
     {kIwdTypes.data(), kIwdTypes.size()}},
    {"PST 3.2.2.0",
     "d0339bb7a150133d25ec0816a86e456ac9f9dd2d",
     {kPstTypes.data(), kPstTypes.size()}},
};

}  // namespace eeex::layout

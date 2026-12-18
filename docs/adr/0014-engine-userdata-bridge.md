# ADR-0014: typed engine userdata (`CPtrList`, `CPtrList::CNode`), `EEex_PtrToUD` / `EEex_UDToPtr` and `EEex_Utility_IterateCPtrList`

- **Status:** Accepted for the design and the host-tested behaviour. The arm64 offsets are static analysis (ADR-0013 fact 3) and were **checked on one device** (PST:EE 3.2.2.0, fact D1-D3 below); other games and devices are *pending*.
- **Date:** 2026-12-16
- **Deciders:** project maintainer (scope and the full-surface rule, ADR-0013 decisions 1 and 3); design decisions 1-4 below follow from the facts.
- **Relates to:** [ADR-0007](0007-lua-bridge.md), [ADR-0012](0012-engine-memory-natives.md), [ADR-0013](0013-engine-structures.md); InfinityLoader-Android ADR-0008 (the engine's Lua); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

Most of the remaining upstream Lua API hands engine objects to scripts as typed userdata (`list.m_pNodeHead`, `node.pNext`, `sprite.m_nCount`). ADR-0013 established the layouts needed for the first slice; this ADR records how Lua gets to see them, what upstream does in the same places (read from its **code**, never its comments), and what this slice does not cover.

## Method

Upstream's binding layer lives in the InfinityLoader repository (`LuaBindingsCore`, the generated `EEexLua_generated.cpp`) and the Lua side in the EEex repository (both local read-only checkouts, pinned commit in `api/eeex_api.json`). The behaviour below was written down in our own words, implemented independently and checked by `tests/test_lua_userdata.cpp`, the executable specification in `tests/lua/utility_spec.lua` and the differential test `tools/lua/diff_cptrlist.lua`. Engine facts were read with `tools/analyze_lib.py` (InfinityLoader-Android) on the arm64 `libBaldursGate.so` of IWD:EE 2.7.3.2 (sha256 `02214cb6...`).

## What upstream does (read from its code)

| # | Fact | Where it was read |
| --- | --- | --- |
| 1 | `EEex_Utility_IterateCPtrList(list, func)`: start at `list.m_pNodeHead`; while the node is truthy: call `func(node.data)`, stop (returning nothing) if that result is truthy, else continue with `node.pNext`, read **after** the call. It uses field reads only. | EEex `EEex_Utility.lua` |
| 2 | An object is a Lua userdata of **8 bytes holding the raw pointer**, with a per-type metatable. Pushing a **null pointer pushes `nil`**. A new box is created on every push (two pushes of one address are two different userdata). | `tolua_pushusertype` replacement in `tolua_infinityloader_overrides.cpp` |
| 3 | Reading a name that is neither a field, a constant nor a stored value gives **`nil`**, not an error (a numeric key too). A getter raises `invalid 'self' in accessing variable '<name>'` when the object's pointer is null. Writing a name that is not a writable field stores the value in a per-object table (lost with the box); **writing a numeric key raises `Attempt to set indexed value on an invalid operand`** (`callSetI`: no `.seti` hook on these types). An integer field setter (`tolua_setter_tointeger<int>`) accepts a boolean (1/0) or a number (truncated to 64 bits, then range-checked) and raises `invalid integer '<n>' in integer variable setter '<field>'; '[-2147483648-2147483647]' expected.` or `invalid type '<t>' in integer variable setter '<field>'; 'number' or 'boolean' expected.`. A pointer field setter (`tolua_tousertype_dynamic`) stores the box content of **any** userdata and **null for any other value** (nil, number, string, ...); it also applies base-class offset adjustments, which none of our types need. | `class_index_event`, `class_newindex_event`, `callGetDynamic`, `callSetI`, `storeatpeer`, `tolua_setter_tointeger`, `tolua_tousertype_dynamic` |
| 4 | Each type is also a global table (the same table is the metatable) holding `sizeof`, `usertype_<field>` (a string naming the field's type) and a `.offsetof` table. Each field has a read-only `reference_<field>`: a userdata of a wrapper type (`Pointer<T>`, `VoidPointer`, `Primitive<int>`) located AT the field. Wrappers expose `reference` / `value` and, for some, `getValue`/`setValue`. | generated binding for `CPtrList`, `CPtrList::CNode`, `Pointer<...>`, `Primitive<int>`, `VoidPointer` |
| 5 | `EEex_PtrToUD(ptr, typeName)` returns nil for a null pointer, else a userdata of that type; `EEex_UDToPtr(ud)` returns nil when the argument is not a userdata, else the stored pointer. | `lua_bindings_core.cpp` |
| 5b | **Equality:** upstream's `__eq` falls back to `rawequal` unless the type has an `.eq` hook, and none of these types has one. Since every push creates a new userdata, two reads of the same field are **not equal** (`list.m_pNodeHead == list.m_pNodeHead` is false); scripts compare `EEex_UDToPtr` values. We have no `__eq`, which gives the same result, and a test pins it. | `class_eq_event` / `do_operator` in `tolua_event.cpp` |
| 6 | Real callers pass lists of many types (sprite effect lists, action lists, object-id lists, ...), and read `node.data` as those types. | grep of upstream scripts (`EEex_Area`, `EEex_Sprite`, `EEex_Opcode`, `EEex_Trigger`, `EEex_Action`, `EEex_Debug`, `B3EffMen`, ...) |

## Decisions

1. **Own userdata layer on plain Lua C API, not the engine's tolua.** The engine exports a stock tolua 5.2.0 (`tolua_pushusertype` `0x991ac0`, `tolua_cclass` `0x990700` in IWD), which is not what upstream's behaviour comes from (fact 2-3: upstream *replaces* those functions), and its binding module `tolua_BaldurLUA_open` runs only from `CLUAConsole::LuaInit()+0x18` (`0x6ccb7c`), i.e. after our `bootstrapLua()` registration. No Lua-visible type-name string such as `CPtrList` exists in the library (`analyze_lib.py strings`), so there is no collision. Using `lua_newuserdata`, a metatable per type and C closures for `__index`/`__newindex` makes the layer independent of tolua's start-up order and internals and puts null, unknown-field and error behaviour under our tests. The box layout is upstream's (fact 2), so `EEex_UDToPtr` is a plain read of the box.
2. **Unknown field reads as `nil` (upstream, fact 3).** This **supersedes ADR-0013 decision 1's recommendation to raise an error**, which was explicitly unverified: mods probe fields with `nil` checks. A null `self` still raises upstream's message.
3. **An unregistered type name is a Lua error in `EEex_PtrToUD`** (`userdata type 'X' is not available on this build`). Upstream would produce an untyped value; for us an unregistered type means "layout still pending" (or a 32-bit ABI) and failing loudly follows the project rule that stubs never fake success.
4. **Offsets are data, keyed by ABI.** `src/engine_layout.h` holds one table for arm64-v8a. ADR-0013 fact 3 shows identical `CPtrList`/node layouts in IWD and PST (two distinct libraries), and BG/BG2/SoD share IWD's library, so no run-time game detection is needed for this slice (it is for `CInfGame`, whose offsets differ per game). The bridge itself (`lua_hooks.cpp`) is AArch64-only, so on armeabi-v7a, x86 and x86_64 no EEex native exists at all (ADR-0007); `register_types` with an empty set exists for tests and would make `EEex_PtrToUD` refuse every type.
5. **Pointers cross into Lua through the existing codec** (`lua_ptr.h`, ADR-0012): `EEex_PtrToUD` decodes strictly (a number the codec did not produce is an error), `EEex_UDToPtr` encodes with tags learned from real allocations only. A pointer whose tag is unknown is an error, not a corrupt number.
6. **Guard against stale pointers: null checks only.** No page probing (ADR-0012 decision 4); type-information guards belong with `CGameObject`/`CGameSprite`.
7. **Writes follow upstream (fact 3) with one deliberate difference.** (Widened by ADR-0016: the engine's own tolua objects count as created by "EEex or the engine".) Integer and pointer setters and numeric-key writes behave and fail as upstream does, including its messages (`tolua_typename`'s richer names for userdata and tables are not reproduced: we print Lua's basic type name). The difference: a pointer field assigned a userdata that EEex did **not** create (a mod can make one with the `debug` library, or a light userdata is passed) is refused with `bad value for '<field>' (userdata not created by EEex)` instead of reading 8 bytes out of an arbitrary block; a light userdata is a non-userdata for upstream's check and stores null. Our userdata are accepted for any pointer field regardless of their type (upstream's dynamic cast only adjusts offsets between related classes, and these types have no base classes). The foreign-userdata check is a sanity check, not a security boundary: a script that copies a metatable can still forge a box.

## What is exposed (arm64)

| Type | Fields (offset, kind) | `sizeof` |
| --- | --- | --- |
| `CPtrList` | `m_pNodeHead` +0x08 ptr, `m_pNodeTail` +0x10 ptr, `m_nCount` +0x18 int32, `m_pNodeFree` +0x20 ptr, `m_pBlocks` +0x28 ptr (`CPlex`), `m_nBlockSize` +0x30 int32 | **not defined** (not established) |
| `CPtrList::CNode` | `pNext` +0x00, `pPrev` +0x08, `data` +0x10 (`UnmappedUserType`) | 0x18 (the size `AddTail` passes to `CPlex::Create`, ADR-0013 fact 3) |
| `Pointer<CPtrList::CNode>`, `Pointer<CPlex>`, `VoidPointer` | `reference` at +0 | 8 |
| `Primitive<int>` | `value` at +0 | 4 |
| `CPlex`, `UnmappedUserType` | opaque (no fields) | not defined |

Plus `usertype_<field>`, `[".offsetof"]` and `reference_<field>` for every field of the first two rows.

## Not implemented yet (deliberately)

- `getValue` / `setValue` of the `Pointer<T>` wrappers and `reference_value` of `Primitive<int>` (upstream copies whole structures through them; ADR-0016 fact 8 and decision 6 explain why this is still deferred).
- (Since ADR-0016: `EEex_NewUD`, `EEex_CastUD`, `EEex_FreeUD`, `EEex_LightUDToPtr` and `EEex_Utility_FreeCPtrList` exist; the typed lists that carry `RemoveHead`/`Destruct` do not.) Every other engine type. Most real callers of `IterateCPtrList` (fact 6) therefore still lack the types of their lists; `node.data` is exposed as the opaque `UnmappedUserType`, as upstream's binding declares it.
- 32-bit ABIs (offsets not established).
- Speed: a field access does a linear string comparison over the type's fields and a pointer read finds its target type by name in a linear list. That is fine for the eight types and six fields here; before types with hundreds of fields (`CGameSprite`) are added, resolve the target `Type*` once at registration and look fields up in a sorted or hashed table, and measure on a device.
- The names in a setter error for userdata and tables use Lua's basic type name, not `tolua_typename`'s.

## Verified here (host)

- `tests/test_lua_userdata.cpp` (real Lua 5.2.4 through the same function table the device uses, a fake object laid out at the table's offsets): constants, reads, a three-node walk, null pointer fields, writes and range errors, `reference_*`, per-object stored values, `EEex_PtrToUD`/`EEex_UDToPtr` edge cases, foreign userdata, types unavailable, and that the Lua stack height is unchanged. Mutating an offset, the null-to-nil rule or the order of `pNext`/callback each fails a check.
- `tests/lua/utility_spec.lua`: 12 checks of `EEex_Utility_IterateCPtrList`.
- `tools/lua/diff_cptrlist.lua`: **0 mismatches per run** (20,000 random lists plus 2 bad-argument cases, seeds 1 and 99) against upstream's function at the pinned commit, comparing what the callback saw, **the order of every field read**, the result and the error text; swapping `pNext` for `pPrev` produces 14,366 mismatches.
- Build with `-fno-exceptions -fno-rtti -Werror` for all four ABIs.

## Verified on a device (2026-12-16)

One device: Xiaomi 2107113SG, Android 14, arm64, PST:EE 3.2.2.0 patched with the maintainer's test key, updated in place with the build of this change and restored afterwards (the installed APK's SHA-256 was checked equal to the one that was there before). The opt-in probe (`debug.eeex.lua_probe=1`, off by default) builds a **list with the engine's own functions**: a zeroed 256-byte heap block, `CPtrList::CPtrList(int)` with 10, then `CPtrList::AddTail(void*)` three times with three `malloc`'d payloads (mangled names `_ZN8CPtrListC2Ei`, `_ZN8CPtrList7AddTailEPv`, `_ZN8CPtrList9RemoveAllEv`, identical in IWD and PST), and a Lua chunk reads it through the userdata. Result, identical in every line: the two earlier observation points (after `bootstrapLua()`, after `CLUAConsole::LuaInit()`) in the first launch, and all three (adding frame 150) in each of the next two launches, 8 lines in all:

| # | Observed | Meaning |
| --- | --- | --- |
| D1 | `count=3 blockSize=10` | `m_nCount` (+0x18) and `m_nBlockSize` (+0x30) were read from the bytes the engine wrote (10 is the constructor argument). |
| D2 | `walk=true early=2 back=true tailNext=nil headPrev=nil headIsTailPrev2=true` | `m_pNodeHead`/`m_pNodeTail`, `pNext`/`pPrev` and `data` (+0x10, the three payload addresses in order, as `EEex_UDToPtr` numbers) are right; `EEex_Utility_IterateCPtrList` visits the three nodes in order and stops after two when asked; null `pNext`/`pPrev` read as `nil`. |
| D3 | `refCountOffset=24 sizeofNode=24`, payload and list pointers `0xb4...`, bits 48-55 zero | `reference_m_nCount` points 24 bytes into the list; the heap tag `0xb4` round-trips through `EEex_UDToPtr` and `EEex_PtrToUD`. The log also shows `registered 35 native function(s)` and `registered 8 engine type(s)`, and the Lua stack height 0 before and after each chunk. |

**Not clean:** on the **first launch right after the in-place install** the game crashed about 5 ms after the last probe line (`SIGSEGV` in `strstr` called from `DrawInit_GL` in `CVidMode::SetDisplayMode`, i.e. engine graphics start-up, null address); the next two launches ran for 25 s each with no crash and all three probe lines. I did not establish the cause (it is not in code this change touches, but a first launch of the restored previous APK was not repeated, so I cannot rule out that it is related); treat it as an observation, not a conclusion.

## Pending

- BG, BG2, SoD (same library as IWD; not run), IWD on a device, other devices, 32-bit ABIs.
- The first-launch crash above: whether it happens with the previous APK too. The device went offline right after the restore, so the one-shot check (first launch of the restored previous APK, the same condition) could not be made; the test build was installed incrementally and the restore was streamed, a difference that was not examined.
- The 15 Lua C functions this change adds to the bridge's table are exported by IWD 2.7.3.2 and PST 3.2.2.0 arm64 (`analyze_lib.py symbols`); a missing one would make `install()` fail and with it every native, so a new function added to the `Api` table must be checked the same way.
- `sizeof(CPtrList)`.

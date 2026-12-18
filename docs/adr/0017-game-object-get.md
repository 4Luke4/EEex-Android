# ADR-0017: `EEex_GameObject_Get`, `EEex_GameObject_CastUserType`/`CastUT` and `EEex_RunWithStack`

- **Status:** Accepted for the design and the host-tested behaviour. Device-run on one phone: PST:EE 3.2.2.0 (one real object, id 0, read through the whole path) and SoD 2.7.3.2 (registration and invalid ids only: no object was found). See "Verified on a device" for what is **not** shown.
- **Date:** 2026-12-18
- **Deciders:** project maintainer (slice `EEex_GameObject_Get`; decisions 1, 2 and the id source of decision 5, 2026-12-18); the other decisions follow from the facts.
- **Relates to:** [ADR-0013](0013-engine-structures.md) (facts 1-2: `GetShare`), [ADR-0014](0014-engine-userdata-bridge.md), [ADR-0015](0015-area-get-visible.md), [ADR-0016](0016-userdata-natives.md); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

`EEex_GameObject_Get(objectID)` is the way mods turn an object id into an object. It needs a native call into the engine (`CGameObjectArray::GetShare`), a scratch block (`EEex_RunWithStack`, `EEex_PointerSize`) and a cast of the result to its true class (`EEex_GameObject_CastUserType`, alias `CastUT`).

## What upstream does (read from its code, not its documentation)

| # | Fact | Where it was read |
| --- | --- | --- |
| 1 | The Lua binding of `CGameObjectArray.GetShare(id, ptr)` converts argument 1 with `tolua_function_tointeger<int>`: a missing argument, or any type other than number/boolean, is a Lua error; a number outside the 32-bit range is a Lua error; a boolean is 0/1; a number is truncated. Argument 2 goes through `tolua_tousertype_dynamic`: any userdata gives the pointer in its box, **a non-userdata or a missing argument gives NULL**, which the engine function then writes through (a crash). The result is the engine's status byte as a number. `EEex_PointerSize` is a number global published by the loader. | `LuaBindings-v2.7.3.0/.../EEexLua_generated.cpp` (`tolua_function_CGameObjectArray_GetShare`), `LuaBindingsCore/.../lua_bindings_core_api.h`, `tolua_infinityloader_overrides.cpp`, `infinity_loader_dll.cpp` |
| 2 | `EEex_GameObject_Get(objectID)`: inside `EEex_RunWithStack(EEex_PointerSize, f)`, `ptr = EEex_PtrToUD(mem, "Pointer<CGameObject>")` (**no `local`: it writes a global `ptr` on every call**), `CGameObjectArray.GetShare(objectID, ptr)`, `object = ptr.reference`; then `return EEex_GameObject_CastUT(object)`. The status code is ignored. It calls the **alias** global. | `EEex_GameObject.lua` |
| 3 | `EEex_RunWithStack(size, f)` is native: `alloca(size)`, then a protected call of `f(address)` with `debug.traceback` (looked up at call time) as the message handler. **A failing `f` is swallowed**: the message is printed (`FPrint`) and the call returns normally; results of `f` are discarded. `size` goes through `castLuaIntArg` -> `CheckLuaArgBoundsSizeT` (`LuaProvider52/.../lua_pointers.cpp`), which reads `lua_tointeger` (so a **non-number becomes 0**, a fraction is truncated) and raises a Lua error `arg #1 (-5) too small (min: 0)` for a negative value, **before** the protected call (not swallowed); it is not capped. `EEex_PointerSize` is `lua_pushinteger(sizeof(void*))`. `tolua_pushusertype` allocates a **new box on every push** (no per-pointer cache), so upstream's `Get(5) == Get(5)` is false too. | `infinity_loader_dll.cpp` (`runWithStackLua`) |
| 4 | `EEex_GameObject_CastUserType(object)`: nil -> nil; otherwise maps `object.m_objectType` through the 14 non-NONE `CGameObjectType` values to a class name and returns `EEex_CastUD(object, name)`; when the type has no class it falls back to a table keyed by the **vtable pointer** (projectiles, text, visual effects), and returns the uncast object when that fails too. The table is built on every call. | `EEex_GameObject.lua` |

## What the Android libraries show (arm64-v8a, `tools/analyze_lib.py` of InfinityLoader-Android; IWD 2.7.3.2 and PST 3.2.2.0)

| # | Fact | Evidence |
| --- | --- | --- |
| A1 | `CGameObject::m_objectType` is **one byte at +0x8** in both builds: the exported `CGameObject::GetObjectType()` is `ldrb w0, [x0, #0x8]; ret` (IWD `0x63e334`, PST `0x6d5e2c`). | `analyze_lib.py disasm` |
| A2 | The enum values are exported by the engine as the one-byte constants `CGameObject::TYPE_*`; both builds hold **identical** values: NONE 0, AIBASE 1, SOUND 16, CONTAINER 17, SPAWNING 32, DOOR 33, STATIC 48, SPRITE 49, OBJECT_MARKER 64, TRIGGER 65, TILED_OBJECT 81, TEMPORAL 96, AREA_AI 97, FIREBALL 112, GAME_AI 113. (They also equal the values in upstream's generated header, which was not used as the source.) | `analyze_lib.py dump --symbol _ZN11CGameObject<n>TYPE_<NAME>E`, 15 symbols x 2 builds |
| A3 | `CGameArea::m_iPicked` is a **32-bit integer at +0x240** in both builds: `CGameArea::OnActionButtonClickObject(CPoint const&)` (IWD `0x64e6fc`, PST `0x70180c`) loads `w0 = [this + 0x240]`, calls `CGameObjectArray::GetShare(w0, &local)` and, on success, compares the object's `m_pArea` (+0x18) with `this` before calling a virtual method. | `analyze_lib.py disasm` on both |
| A4 | `CGameObjectArray::GetShare(int, CGameObject**)` is exported as `_ZN16CGameObjectArray8GetShareEiPP11CGameObject` and is a static function returning a byte (ADR-0013 facts 1-2). It is resolved by name through the loader, never by pattern or address. | ADR-0013 |
| A5 | None of `CGameObjectType`, `CGameObjectArray`, `CGameObject`, `CGameSprite`, `CGameAIBase`, `CGameArea`, `CObjectMarker`, `CGameDoor`, `Pointer<CGameObject>` or `EEex_PointerSize` occurs as a standalone C string in either library, so the stock Lua bindings do not register globals by those names (a static hint only; D6 is the run-time evidence). | `analyze_lib.py strings` with an anchored regex: 0 matches in both |

## Decisions

1. **No global `ptr`** (maintainer, 2026-12-18). Upstream's leak (fact 2) is an accident; ours uses a local. Named difference; `tools/lua/diff_gameobject.lua` expects exactly this one leak upstream-side and none ours.
2. **`CastUserType` is evidenced-only** (maintainer, 2026-12-18; same rule as ADR-0015). The 14 classes are registered as types carrying only the inherited `m_objectType`; every other field of them reads nil. The **vtable fallback is deferred**: it needs per-build `_ZTV` addresses plus a guard (`+16` on arm64) that are not established. An object whose type is NONE or has no class (fact 4) is therefore returned **uncast** (a plain `CGameObject`) where upstream may return a projectile/text/effect class.
3. **`EEex_RunWithStack` is embedded Lua over `EEex_Malloc`/`EEex_Free` and `xpcall`** (no new native): it reproduces the observable contract of fact 3 (swallowed error, message and traceback logged through `EEex_Print`, `debug.traceback` read at call time, results discarded, block released on every path). Difference: the block is heap, not stack, so its address is a normal heap pointer the codec already knows (ADR-0012), instead of a stack address whose tag was never studied; there is no size cap beyond `malloc`'s. `EEex_Malloc` converts its size with the same bounds helper (`arg_bounded`), and the host tests pin the result: a fraction is truncated, a non-number acts as 0 (a valid block is still handed out) and a negative size is a Lua error that is **not** swallowed, all as upstream. One addition: if the allocation fails (`EEex_Malloc` returns 0) `RunWithStack` raises an error instead of calling `f(0)` (upstream's `alloca` would crash).
4. **`CGameObjectArray.GetShare` refuses a non-pointer second argument** with a Lua error instead of letting the engine write through NULL (fact 1). Argument 1 follows upstream (errors for missing/non-number/out-of-range, boolean as 0/1, truncation). The error is swallowed by `RunWithStack` inside `Get`, so `Get` returns nil, as it would for any failing call.
5. **Registration is conditional**: `CGameObjectArray`, `CGameObjectType` and the object types exist only when the game build is known (ADR-0015) **and** `GetShare` resolved; otherwise `EEex_GameObject_Get` **raises a clear error** (`the game-object bindings are not available on this game build`) before touching `RunWithStack`, because returning nil would be indistinguishable from an invalid id (rule 5: fail loudly; same stance as `EEex_Area_GetVisible`, ADR-0015). This wording of the failure mode is the implementer's, not a maintainer decision; no supported game build is affected. `EEex_PointerSize` is always defined, from `sizeof(void*)`. `CGameArea.m_iPicked` is exposed as the id source for device checks (maintainer's choice). **`EEex_GameObject_GetUnderCursor` is NOT in this slice**: it needs `EEex_EngineGlobal_CBaldurChitin`, an alias this repository does not define yet (ADR-0015 fact 7).

## Verified here (host)

- `tests/test_lua_gameobject.cpp` (real Lua 5.2.4, the device's `Api` table, a fake engine `GetShare`; both builds): every one of the 14 types casts to its class, NONE and an unknown byte stay uncast, invalid ids give nil, no global is created (`ptr` included), a failing `GetShare` is swallowed and logged with its traceback, `Get` raises on a build without bindings, the alias and `debug.traceback` are read at call time, argument conversion and refusals of `GetShare`, `RunWithStack` contract, constants, `EEex_PointerSize`, field offsets and signed reads, no bindings without the engine function.
- `tools/lua/diff_gameobject.lua`: **0 mismatches in 22 runs** (incl. a mod replacing `CGameObjectType` with a permutation of its values) against upstream's `EEex_GameObject.lua` (all 14 types, an invalid id, a failing `GetShare`, a replaced alias; the two named differences asserted separately). A deliberately wrong class mapping makes it fail.
- Build with `-fno-exceptions -fno-rtti -Werror` for all four ABIs. Not shown by host tests: that the offsets and `GetShare` behave on the real engine.

## Verified on a device (2026-12-18)

One device: Xiaomi 2107113SG, Android 14, arm64, adb over Wi-Fi (the link dropped about five times during the session; after each drop the original APK was restored with the address the maintainer gave). PST:EE 3.2.2.0 and SoD 2.7.3.2 (already patched with the maintainer's test key) were updated in place with the build under test and the opt-in probe on, then **restored**: installed APK SHA-256 equals the one pulled before (PST `681dcb34...`, SoD `bc79eeef...`) and `debug.eeex.lua_probe` was cleared. Artefacts (test APKs, rollback APKs, logcats) are kept outside the repository.

| # | Observed | Meaning |
| --- | --- | --- |
| D1 | both games: `game build ... (build id 91ad1cbb...)` / PST's, `registered CGameObjectArray and CGameObjectType`; `ptrSize=8 types=49/113` at every observation point | the bindings register on the real engine's Lua; `EEex_PointerSize` and the enum table are right |
| D2 | both games: `EEex_GameObject_Get(-1)` and `Get(2147483647)` return nil, and **neither logcat holds a single `EEex_RunWithStack() - ` line** (`grep -c`: 0 and 0), so no error was swallowed | `GetShare` and the scratch block work on the engine's Lua and refuse nothing valid |
| D3 | PST: from the first watch tick on (while no area slot was filled yet, and again once `GetVisible` returned an area) a scan of ids 0..4095 found exactly one object, `0:CGameAIGame:113`: **`Get(0)` returned a userdata whose metatable is `CGameAIGame` and whose `m_objectType` reads 113** | the full path (`RunWithStack`, `PtrToUD`, `GetShare`, `reference`, `m_objectType` at +0x8, `CastUD` to the right class) works on a real object |
| D4 | PST, at a tick where `GetVisible()` returned an area: `m_iPicked` read -1 and `Get(-1)` nil | `m_iPicked` (+0x240) reads a plausible value (-1 = nothing picked); **a non-negative picked id was not observed** |
| D5 | no `fatal`/`SIGSEGV` in either log; stack height unchanged by every chunk | |
| D6 | the `CGameObjectArray` and `CGameObjectType` tables are still ours at the three observation points after `LuaInit` and in every later watch tick (`types=49/113`, `Get` working) | nothing in the engine's own Lua start-up replaced them (see A5) |

A **second SoD cycle** (after the first one) was cut short when the session ended: its three observation points again showed the build recognised, the bindings registered, `ptrSize=8`, invalid ids nil, `scanFound=0`, no swallowed error; its later watch ticks were never read. SoD was then restored and its SHA-256 `bc79eeef...` verified.

**Not shown:** a sprite or any other class than `CGameAIGame` through the real engine (no other id in 0..4095 resolved; valid ids need not be small, because `GetShare` checks a key, ADR-0013 fact 2, and no evidenced field leads to the party's ids), a non-negative `m_iPicked`, any real object on SoD (its scans found nothing in four observations, and the adb link dropped about 20 s after launch; SoD shares IWD's library with BG/BG2/IWD, but those were not run), other devices, 32-bit ABIs.

## Pending

- **Clean-room note:** the first version of `lua/EEex_GameObject.lua` mirrored upstream's file (same table, same expression). A review caught it before merge; it was rewritten from facts 2 and 4 (own data structure, own names) and compared with upstream's text, and the shared lines are API names and the forced order of the engine calls only.

- The vtable-based cast (decision 2) and the classes' own fields.
- `EEex_GameObject_GetUnderCursor` and the `EEex_EngineGlobal_CBaldurChitin` alias (decision 5).
- An evidenced source of party/sprite ids (for example `CInfGame::m_charactersPortrait`) to run the positive path on sprites on a device.
- Whether the status byte of `GetShare` is a `byte` in the engine's own signature (it is read as `uint8_t`, consistent with ADR-0013 fact 2 and with the callers' `tst w0, #0xff`).

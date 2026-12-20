// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_probe.cpp - answers, on a real device, the questions that static analysis left open about the
// engine's embedded Lua (InfinityLoader-Android ADR-0008 and ADR-0009). By itself it changes no
// game behaviour; the optional second switch only prepares an environment variable (see SAFETY).
//
// WHAT IS KNOWN STATICALLY (from the game libraries; see ADR-0008)
//   * The engine's `SDL_main` calls the exported function `bootstrapLua()` before anything else of
//     the game's own start-up (before dimmInitPathNames, the CBaldurChitin constructor, ...).
//   * Later, after the CBaldurChitin constructor and Init, `SDL_main` calls
//     `CLUAConsole::LuaInit()`, which also uses `g_lua`. What it adds to the state is not known
//     statically; the probe looks.
//   * `bootstrapLua()` calls `luaL_newstate`, stores the result in the exported global `g_lua`,
//     opens six libraries with `luaL_requiref` (_G, table, string, bit32, math, debug) and runs a
//     few built-in Lua chunks.
//   * `CChitin::Update()` runs once per frame.
//
// WHAT THIS PROBE ESTABLISHES AT RUN TIME
//   1. ORDER. The module's init function, which runs while the game library is being loaded (i.e.
//      before SDL_main), subscribes to the shared hook on `bootstrapLua()` (lua_hooks.h). If the
//      callbacks below ever run, then the loader and this module were initialised before the Lua
//      state existed. The log also prints the value of `g_lua` before and after the original runs
//      (expected: null, then non-null). The hook itself belongs to lua_hooks.cpp, because the
//      loader refuses a second hook on the same function.
//   2. CONTENT. We run one small Lua chunk through the engine's own exported C API at three
//      points: right after `bootstrapLua()` returns, after `CLUAConsole::LuaInit()` returns, and
//      once more after the 150th `CChitin::Update()` (late enough for Lua files that run at
//      start-up to have defined their callbacks and counters). It logs which global libraries
//      exist (`io`, `os`, `coroutine`, `package`, ...), the keys inside
//      `io`/`os`/`package.preload`,
//      `_VERSION`, and the text of the global `eeex_probe_marker`, which a test file may set.
//
// SAFETY
//   * Off by default: nothing is resolved, subscribed or hooked unless `debug.eeex.lua_probe` is
//   "1".
//   * `debug.eeex.cucumber_root` (only read when the probe is on) makes the module call
//     setenv("CUCUMBER_TEST_ROOT", value) during init; see kRootProperty. That is the one thing
//     the probe changes besides observing, and only when that second property is set.
//   * The chunk only reads globals (it may call a `__tostring` that a test file installed on the
//     marker, and the bridge's side-effect-free `EEex_Utility_GetMicroseconds`). The Lua stack is
//     restored to its previous height, so the engine sees no difference. A Lua error is caught by
//     lua_pcallk and logged, never propagated.
//   * Everything runs on the game's main thread, from inside the hooked engine functions, never
//     from inside a Lua call, so the Lua state is not in use while the chunk runs.
#include "lua_probe.h"

#include <android/log.h>
#include <sys/prctl.h>
#include <sys/system_properties.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "lua_hooks.h"
#include "lua_natives.h"

namespace eeex::luaprobe {

namespace {

constexpr const char* kTag = "EEex";
// Read on every ABI (the early "disabled" return is architecture independent).
constexpr const char* kProperty = "debug.eeex.lua_probe";
// Second switch, only read when the probe is enabled: a directory to hand to the engine's Cucumber
// test mode as the environment variable CUCUMBER_TEST_ROOT (InfinityLoader-Android ADR-0008 fact
// 16). An app cannot be given an environment variable from `adb shell` (the `wrap.<package>`
// property is refused on this device), so the module sets it itself during init, i.e. before
// SDL_main reads it.
constexpr const char* kRootProperty = "debug.eeex.cucumber_root";
// ADR-0022: `debug.eeex.key_swallow=<SDL key name>` (e.g. `Space`) makes the probe's pressed
// listener swallow that one key, so a device run can show that the game no longer sees it. Only
// letters and digits, at most 16: the value is put into a Lua string.
// Only read by the AArch64 probe code; the other ABIs have no bridge to probe.
[[maybe_unused]] constexpr const char* kSwallowProperty = "debug.eeex.key_swallow";
constexpr const char* kRootEnv = "CUCUMBER_TEST_ROOT";

#if defined(__aarch64__)

constexpr const char* kEngineLib = "libBaldursGate.so";

// Exact exported names, read with `tools/analyze_lib.py symbols --mangled` (InfinityLoader-Android
// ADR-0008). (`bootstrapLua()` and `CLUAConsole::LuaInit()` are hooked by lua_hooks.cpp.)
constexpr const char* kSymUpdate = "_ZN7CChitin6UpdateEv";  // CChitin::Update(): once per frame
constexpr const char* kSymGlobalState = "g_lua";  // lua_State* g_lua (8-byte object in .bss)
constexpr const char* kSymLoadString = "luaL_loadstring";
constexpr const char* kSymPcallk = "lua_pcallk";
constexpr const char* kSymToLString = "lua_tolstring";
constexpr const char* kSymGetTop = "lua_gettop";
constexpr const char* kSymSetTop = "lua_settop";
// The engine's own CPtrList code, used to build a REAL list whose bytes the engine itself wrote
// (read with `analyze_lib.py symbols --mangled`; identical names in IWD 2.7.3.2 and PST 3.2.2.0).
constexpr const char* kSymListCtor = "_ZN8CPtrListC2Ei";  // CPtrList::CPtrList(int nBlockSize)
constexpr const char* kSymListAddTail = "_ZN8CPtrList7AddTailEPv";  // POSITION AddTail(void*)
constexpr const char* kSymListRemoveAll = "_ZN8CPtrList9RemoveAllEv";

// Lua 5.2.4 C API as declared in the official lua.h / lauxlib.h (ADR-0008 fact 10). `lua_State` is
// opaque to us, so a plain void pointer stands in for it.
using LoadStringFn = int (*)(void* L, const char* s);
using PcallkFn = int (*)(void* L, int nargs, int nresults, int errfunc, int ctx, void* k);
using ToLStringFn = const char* (*)(void* L, int idx, std::size_t* len);
using GetTopFn = int (*)(void* L);
using SetTopFn = void (*)(void* L, int idx);
using ListCtorFn = void (*)(void* self, int block_size);
using ListAddTailFn = void* (*)(void* self, void* data);
using ListRemoveAllFn = void (*)(void* self);

// Filled once during install (loader init phase) and then only read.
// CChitin::Update(this). Treated as returning a full register so that whatever the original leaves
// in x0 is handed back unchanged (correct for a void or an int/bool result alike).
using UpdateFn = std::uintptr_t (*)(void* self);
UpdateFn g_original_update = nullptr;
std::atomic<int> g_updates{0};
// A late observation point: by the 150th frame a Lua file run at start-up has had time to define
// callbacks that the engine calls every frame (e.g. Cucumber mode's `tick_cucumber`).
constexpr int kObserveAfterUpdates = 150;
// After that, only the area chain is observed again every this many frames, so that a tester can
// load a game and see the chain change when the world screen exists (ADR-0015).
constexpr int kAreaWatchEveryUpdates = 600;
void** g_state_slot = nullptr;  // address of the engine's global `g_lua`
LoadStringFn g_load_string = nullptr;
PcallkFn g_pcallk = nullptr;
ToLStringFn g_to_lstring = nullptr;
GetTopFn g_get_top = nullptr;
SetTopFn g_set_top = nullptr;
std::int64_t g_installed_at_ms = 0;
ListCtorFn g_list_ctor = nullptr;  // all three null when the symbols could not be resolved
ListAddTailFn g_list_add_tail = nullptr;
ListRemoveAllFn g_list_remove_all = nullptr;

std::int64_t monotonic_ms() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// The chunk is Lua 5.2 source (the version proven in ADR-0008). It reports the type of each name in
// the global table; a missing library shows up as "nil". `require` is listed because `package` is
// the library that provides it.
constexpr const char* kChunk =
    "local names = {'_G','table','string','bit32','math','debug','io','os','coroutine','package',"
    "'require','lpeg','socket','mime'}\n"
    "local out = {}\n"
    "for i = 1, #names do out[#out + 1] = names[i] .. '=' .. type(_G[names[i]]) end\n"
    // Names stored INSIDE tables: the engine's optional "Cucumber" test mode replaces io/os by
    // small stub tables and registers package.preload loaders instead of creating globals
    // (InfinityLoader-Android ADR-0008 fact 16), so type() of the globals alone would hide it.
    "local function keys(t)\n"
    "  local r = {}\n"
    "  if type(t) == 'table' then for k in pairs(t) do r[#r + 1] = tostring(k) end table.sort(r) "
    "end\n"
    "  return table.concat(r, ',')\n"
    "end\n"
    // A pure computation with the embedded EEex_Utility.lua helpers (no side effects), so the
    // device log shows that the chunks ran in the engine's real state: the odd numbers of 1..9
    // through a filter, and a deep copy that must not share its inner table with the original.
    "local function utility()\n"
    "  local odd = EEex_Utility_CollectIteratorValue(1, EEex_Utility_FilterIterator(\n"
    "    EEex_Utility_RangeIterator(1, 9), function(v) return v % 2 == 1 end))\n"
    "  local original = { a = { b = 7 } }\n"
    "  local copy = EEex_Utility_DeepCopy(original)\n"
    "  return table.concat(odd, ',') .. ';b=' .. copy.a.b .. ';shared=' .. tostring(copy.a == "
    "original.a)\n"
    "end\n"
    "local utilityOk, utilityText = pcall(utility)\n"
    // The general-purpose helpers (ADR-0010), read-only apart from one `print` call: a natural-sort
    // comparison, a split, a protected call that fails, and the string collation of the engine's
    // C library (`'a' < 'B'` is false and `'Z' < 'a'` true in the C locale, where bytes compare).
    // `print` is called once so the log shows whether its output is visible on a device.
    "local function helpers()\n"
    "  local pieces = EEex_Split('a,b,,c', ',')\n"
    "  local caught = EEex_Utility_TryCatch(function() error('x', 0) end)\n"
    "  print('EEex-print-probe')\n"
    "  return tostring(EEex_Utility_AlphanumericCompare('item2', 'item10')) .. ';split=' .. "
    "table.concat(pieces, '|') .. ';caught=' .. tostring(caught[1]) .. ';collate=' .. "
    "tostring('a' < 'B') .. tostring('Z' < 'a')\n"
    "end\n"
    "local helpersOk, helpersText = pcall(helpers)\n"
    // The engine-independent natives (ADR-0011): one call each (the expected values are the ones
    // the host test asserts, tests/test_lua_natives.cpp). The failing call checks that a Lua error
    // raised by a native unwinds cleanly through the engine's protected call. EEex_Print is called
    // once (it appears in the log under the tag "EEex").
    "local function natives()\n"
    "  local failed, failure = pcall(EEex_SelectFromTables, 1, 2)\n"
    "  EEex_Print('EEex-native-print-probe')\n"
    "  return table.concat({ EEex_BAnd(0xFF0, 0x0FF), EEex_BOr(0xF0, 0x0F), EEex_BNot(0),\n"
    "    EEex_LShift(1, 10), EEex_RShift(-1, 63), EEex_ToDecStr(-12345),\n"
    "    table.concat({ EEex_SelectFromTables(2, 2, { 10, 20, 30 }) }, '/'),\n"
    "    tostring(EEex_LShift(1, 64)), tostring(EEex_BOr(2^63, 0) == -2^63),\n"
    "    tostring(failed) .. ':' .. tostring(failure),\n"
    "    tostring(EEex_GetMicroseconds() >= 0) }, ',')\n"
    "end\n"
    "local nativesOk, nativesText = pcall(natives)\n"
    // The memory natives (ADR-0012): allocate, store a pointer inside a block and read it back
    // (twice: the second time the value read is written back first, which must leave it equal),
    // read a string through a pointer, free. The pointer number is logged: its index above bit 48
    // shows which tag slot the codec used.
    "local function memory()\n"
    "  local a, b = EEex_Malloc(16), EEex_WriteStringAuto('memory-probe')\n"
    "  EEex_WritePtr(a, b)\n"
    "  local first = EEex_ReadPtr(a) == b\n"
    "  EEex_WritePtr(a, EEex_ReadPtr(a))\n"
    "  EEex_WriteU32(a + 8, 4294967295)\n"
    "  local text = tostring(first) .. ':' .. tostring(EEex_ReadPtr(a) == b) .. ':' .. "
    "EEex_ReadString(b) .. ':' .. EEex_Read32(a + 8) .. ',' .. EEex_ReadU32(a + 8) .. ':' .. "
    "string.format('%.0f', b)\n"
    "  EEex_Free(b) EEex_Free(a)\n"
    "  return text\n"
    "end\n"
    "local memoryOk, memoryText = pcall(memory)\n"
    "return _VERSION .. ' ' .. table.concat(out, ' ') .. ' | io{' .. keys(io) .. '} os{' .. "
    "keys(os)\n"
    "  .. '} preload{' .. keys(type(package) == 'table' and package.preload or nil) .. '}'\n"
    // The Lua bridge (lua_hooks.cpp) registers its natives right after bootstrapLua(), so every
    // observation point must see them. Calling the clock function is the one thing the chunk
    // does besides reading; it has no side effect.
    "  .. ' bridge=' .. type(rawget(_G, 'EEex_Utility_GetMicroseconds')) .. ':' .. tostring(\n"
    "    type(rawget(_G, 'EEex_Utility_GetMicroseconds')) == 'function' and "
    "EEex_Utility_GetMicroseconds() or nil)\n"
    "  .. ' utility=' .. tostring(utilityOk) .. ':' .. tostring(utilityText)\n"
    "  .. ' helpers=' .. tostring(helpersOk) .. ':' .. tostring(helpersText)\n"
    "  .. ' natives=' .. tostring(nativesOk) .. ':' .. tostring(nativesText)\n"
    "  .. ' memory=' .. tostring(memoryOk) .. ':' .. tostring(memoryText)\n"
    "  .. ' marker=' .. tostring(rawget(_G, 'eeex_probe_marker'))";

/// Bits 56-63 of a pointer (defined below).
std::uint8_t top_byte(const void* p);

/// Run `chunk` (Lua source) on `L` and log its result. Leaves the Lua stack exactly as it found it.
void run_text(const char* when, void* L, const char* chunk);

// ---- A real engine list for the userdata layer (ADR-0014 "Pending") ---------------------------
//
// The userdata types read an engine `CPtrList` at offsets found by static analysis (ADR-0013 fact
// 3). To check those offsets against bytes the ENGINE wrote, we build a list with the engine's own
// constructor and `AddTail`, then let a Lua chunk read it through `CPtrList`/`CPtrList::CNode`
// userdata and walk it with EEex_Utility_IterateCPtrList. The buffer is a plain zeroed heap block
// bigger than any plausible size (we do not claim `sizeof(CPtrList)`); it and the three payload
// blocks are leaked on purpose (a few hundred bytes, only with the probe on) after RemoveAll gives
// the engine's node blocks back.
constexpr std::size_t kListBuffer = 256;
constexpr int kListItems = 3;

// The Lua side. `%.0f` placeholders receive the list pointer and the three payload pointers as
// the numbers the EEex pointer natives use. Every claim is printed as a value, never assumed.
constexpr const char* kListChunkFormat =
    "local LIST, DATA = %.0f, { %.0f, %.0f, %.0f }\n"
    "local function check()\n"
    "  local l = EEex_PtrToUD(LIST, 'CPtrList')\n"
    "  local walk, early = {}, {}\n"
    "  EEex_Utility_IterateCPtrList(l, function(d) walk[#walk + 1] = EEex_UDToPtr(d) end)\n"
    "  EEex_Utility_IterateCPtrList(l, function(d)\n"
    "    early[#early + 1] = EEex_UDToPtr(d) return #early == 2 end)\n"
    "  local inOrder = #walk == 3 and walk[1] == DATA[1] and walk[2] == DATA[2] and walk[3] == "
    "DATA[3]\n"
    "  local tail = l.m_pNodeTail\n"
    "  local back = EEex_UDToPtr(tail.pPrev.pPrev.data) == DATA[1]\n"
    "  return 'count=' .. l.m_nCount .. ' blockSize=' .. l.m_nBlockSize .. ' walk=' .. "
    "tostring(inOrder) .. ' early=' .. #early .. ' back=' .. tostring(back) .. ' tailNext=' .. "
    "tostring(tail.pNext) .. ' headPrev=' .. tostring(l.m_pNodeHead.pPrev) .. ' headIsTailPrev2=' "
    ".. tostring(EEex_UDToPtr(l.m_pNodeHead) == EEex_UDToPtr(tail.pPrev.pPrev)) .. ' "
    "refCountOffset=' .. (EEex_UDToPtr(l.reference_m_nCount) - EEex_UDToPtr(l)) .. ' sizeofNode=' "
    ".. _G['CPtrList::CNode'].sizeof\n"
    "end\n"
    "local ok, text = pcall(check)\n"
    "return tostring(ok) .. ':' .. tostring(text)";

/// Builds the list with the engine's own functions and runs kListChunkFormat on `L`.
void run_list_probe(const char* when, void* L) {
    if (g_list_ctor == nullptr || g_list_add_tail == nullptr || g_list_remove_all == nullptr) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "lua probe [%s]: engine CPtrList functions not resolved; skipped",
                            when);
        return;
    }
    void* list = std::calloc(1, kListBuffer);
    void* items[kListItems] = {};
    double list_number = 0;
    double item_numbers[kListItems] = {};
    bool ok = list != nullptr && lua::pointer_to_number(list, list_number);
    for (int i = 0; i < kListItems && ok; ++i) {
        items[i] = std::malloc(16);  // payloads: heap blocks, so their pointers carry the heap tag
        ok = items[i] != nullptr && lua::pointer_to_number(items[i], item_numbers[i]);
    }
    if (!ok) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "lua probe [%s]: list set-up failed", when);
        return;
    }
    g_list_ctor(list, 10);
    for (void* item : items) (void)g_list_add_tail(list, item);
    char chunk[1536];
    const int length = std::snprintf(chunk, sizeof chunk, kListChunkFormat, list_number,
                                     item_numbers[0], item_numbers[1], item_numbers[2]);
    if (length > 0 && static_cast<std::size_t>(length) < sizeof chunk) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "lua probe [%s]: engine list at %p, payload tops %02x %02x %02x", when,
                            list, static_cast<unsigned>(top_byte(items[0])),
                            static_cast<unsigned>(top_byte(items[1])),
                            static_cast<unsigned>(top_byte(items[2])));
        run_text(when, L, chunk);
    }
    g_list_remove_all(list);  // gives the engine's node blocks back
}

// Observation of the userdata natives (ADR-0016): allocate a block of a registered type with
// EEex_NewUD, write a value through the memory natives, read it back through EEex_CastUD as another
// type, release it with EEex_FreeUD, and check that a type without a size is refused (the engine's
// Lua has no way to make a light or foreign userdata, so those refusals are host-tested only).
// Every step is in a protected call and the result is printed as values, so a device log shows what
// the natives did on the real engine's Lua.
constexpr const char kUdChunk[] = R"LUA(
local function try(f, ...) local ok, v = pcall(f, ...) return ok, ok and v or tostring(v) end
local out = {}
local ok, node = try(EEex_NewUD, 'CPtrList::CNode')
out[#out + 1] = 'new=' .. tostring(ok) .. ':' .. type(node)
if ok and node then
  EEex_Write32(EEex_UDToPtr(node), 1234)
  local okCast, cast = try(EEex_CastUD, node, 'Primitive<int>')
  out[#out + 1] = 'cast=' .. tostring(okCast) .. ':' .. tostring(okCast and cast.value)
  out[#out + 1] = 'free=' .. tostring((try(EEex_FreeUD, node)))
end
out[#out + 1] = 'noSize=' .. tostring((try(EEex_NewUD, 'CPtrList')))
-- What the ENGINE's own tolua userdata look like (ADR-0016 fact 7): the global `e` and what
-- `e:GetActiveEngine()` returns. `reg[mt]` is where stock tolua records a class metatable's name.
local function describe(v)
  local mt = type(v) == 'userdata' and getmetatable(v) or nil
  local reg = debug and debug.getregistry and debug.getregistry() or nil
  local name = mt and reg and reg[mt]
  return type(v) .. ' mt=' .. tostring(mt ~= nil) .. ' regname=' .. tostring(name)
end
local okE, eDescription = pcall(function()
  local engine = e:GetActiveEngine()
  local okPtr, ptr = pcall(EEex_UDToPtr, e)
  local okCast, cast = pcall(EEex_CastUD, e, 'EEex_CBaldurChitin')
  local chitin = EngineGlobals and EngineGlobals.g_pBaldurChitin
  return 'e=' .. describe(e) .. ' active=' .. describe(engine) .. ' UDToPtr(e)=' ..
    tostring(okPtr) .. ' CastUD(e)=' .. tostring(okCast) .. ':' .. tostring(okCast and cast and
    chitin and EEex_UDToPtr(cast) == EEex_UDToPtr(chitin))
end)
out[#out + 1] = 'engineUD=' .. tostring(okE) .. ':' .. tostring(eDescription)
return 'userdata natives: ' .. table.concat(out, ' ')
)LUA";

// Observation of the area chain (ADR-0015): EngineGlobals.g_pBaldurChitin -> m_pObjectGame ->
// m_visibleArea / m_gameAreas, then EEex_Area_GetVisible(). It only READS and every step is in a
// protected call, because before the world screen exists the game object is null (indexing it is a
// Lua error by design) and an address whose tag the codec has not learned cannot be shown as a
// number. The log line says which step is nil, so a device run can be compared with the layouts.
constexpr const char kAreaChunk[] = R"LUA(
local function address(value)
  if value == nil then return 'nil' end
  local ok, number = pcall(EEex_UDToPtr, value)
  if not ok then return 'unencodable' end
  return string.format('%.0f', number)
end
local out = { 'area chain: globals=' .. tostring(EngineGlobals ~= nil) }
local ok, chitin = pcall(function() return EngineGlobals.g_pBaldurChitin end)
out[#out + 1] = 'chitin=' .. (ok and address(chitin) or 'error')
local game
if ok and chitin ~= nil then
  local okGame, value = pcall(function() return chitin.m_pObjectGame end)
  game = okGame and value or nil
  out[#out + 1] = 'game=' .. (okGame and address(game) or 'error')
end
if game ~= nil then
  out[#out + 1] = 'visible=' .. tostring(game.m_visibleArea)
  local slots = {}
  for i = 0, 11 do
    if game.m_gameAreas:get(i) ~= nil then slots[#slots + 1] = i end
  end
  out[#out + 1] = 'filledSlots=' .. table.concat(slots, ',')
end
local okArea, area = pcall(EEex_Area_GetVisible)
out[#out + 1] = 'GetVisible=' .. (okArea and address(area) or ('error: ' .. tostring(area)))
return table.concat(out, ' ')
)LUA";

// Observation of the game-object functions (ADR-0017): EEex_PointerSize, the CGameObjectType table,
// invalid ids (-1 and a huge one must give nil), then a SCAN of small ids 0..4095 reporting the
// first objects the engine hands out with their class, and CGameArea::m_iPicked of the visible
// area. It only READS; every call is protected. A scan hit is the only way, without an evidenced
// party field, to see a real object: if none is found the positive path stays unverified.
constexpr const char kObjectChunk[] = R"LUA(
local out = {}
out[#out + 1] = 'ptrSize=' .. tostring(EEex_PointerSize)
out[#out + 1] = 'types=' .. tostring(CGameObjectType and CGameObjectType.SPRITE) .. '/' ..
  tostring(CGameObjectType and CGameObjectType.GAME_AI)
local function try(f, ...) local ok, v = pcall(f, ...) return ok, v end
local okA, a = try(EEex_GameObject_Get, -1)
local okB, b = try(EEex_GameObject_Get, 2147483647)
out[#out + 1] = 'invalid=' .. tostring(okA) .. ':' .. tostring(a) .. ' ' .. tostring(okB) .. ':' .. tostring(b)
local function classOf(o)
  for _, name in ipairs({'CGameAIArea','CGameAIBase','CGameAIGame','CGameContainer','CGameDoor',
    'CGameFireball3d','CGameSound','CGameSpawning','CGameSprite','CGameStatic','CGameTemporal',
    'CGameTiledObject','CGameTrigger','CObjectMarker','CGameObject'}) do
    if getmetatable(o) == _G[name] then return name end
  end
  return 'other'
end
local hits, found = {}, 0
for id = 0, 4095 do
  local ok, o = pcall(EEex_GameObject_Get, id)
  if ok and o ~= nil then
    found = found + 1
    if #hits < 8 then hits[#hits + 1] = id .. ':' .. classOf(o) .. ':' .. tostring(o.m_objectType) end
  end
end
out[#out + 1] = 'scanFound=' .. found .. ' [' .. table.concat(hits, ' ') .. ']'
local okV, area = pcall(EEex_Area_GetVisible)
if okV and area ~= nil then
  out[#out + 1] = 'picked=' .. tostring(area.m_iPicked)
  local okP, picked = pcall(EEex_GameObject_Get, area.m_iPicked)
  out[#out + 1] = 'pickedObject=' .. tostring(okP) .. ':' .. (picked and classOf(picked) or 'nil')
else
  out[#out + 1] = 'picked=no visible area'
end
-- ADR-0018: the cursor functions and the alias. Read-only; a failure is reported, never raised.
local okAlias, game = pcall(function() return EEex_EngineGlobal_CBaldurChitin.m_pObjectGame end)
out[#out + 1] = 'alias=' .. tostring(okAlias) .. ':' ..
  (okAlias and (game ~= nil and 'object' or 'nil') or tostring(game))
local okId, cursorId = pcall(EEex_GameObject_GetUnderCursorID)
out[#out + 1] = 'underCursorID=' .. tostring(okId) .. ':' .. tostring(cursorId)
local okObj, cursorObj = pcall(EEex_GameObject_GetUnderCursor)
out[#out + 1] = 'underCursor=' .. tostring(okObj) .. ':' ..
  (okObj and (cursorObj and classOf(cursorObj) or 'nil') or tostring(cursorObj))
return 'game objects: ' .. table.concat(out, ' ')
)LUA";

// Observation of the party functions (ADR-0019): the selection (leader, all ids, the engine's own
// list count), the party size, the six portrait ids and the sprite class behind the first slot. It
// only READS; every call is protected, a failure is printed as the real error, never raised. Run at
// every observation point: the selection changes while the tester taps portraits, so the periodic
// ticks are the useful ones.
constexpr const char kSpriteChunk[] = R"LUA(
local out = {}
local function try(f, ...)
  local ok, v = pcall(f, ...)
  return ok and tostring(v) or ('error: ' .. tostring(v))
end
local function classOf(o)
  if o == nil then return 'nil' end
  for _, name in ipairs({'CGameSprite','CGameAIBase','CGameObject'}) do
    if getmetatable(o) == _G[name] then return name end
  end
  return 'other'
end
out[#out + 1] = 'numCharacters=' .. try(EEex_Sprite_GetNumCharacters)
out[#out + 1] = 'selectedID=' .. try(EEex_Sprite_GetSelectedID)
local okIds, ids = pcall(EEex_Sprite_GetAllSelectedIDs)
out[#out + 1] = 'allSelectedIDs=' .. (okIds and table.concat(ids, ',') or ('error: ' .. tostring(ids)))
local okSel, sel = pcall(EEex_Sprite_GetSelected)
out[#out + 1] = 'selected=' .. (okSel and classOf(sel) or ('error: ' .. tostring(sel)))
local okAll, all = pcall(EEex_Sprite_GetAllSelected)
out[#out + 1] = 'allSelected=' .. (okAll and #all or ('error: ' .. tostring(all)))
local okCount, count = pcall(function()
  return EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList.m_nCount end)
out[#out + 1] = 'listCount=' .. (okCount and tostring(count) or ('error: ' .. tostring(count)))
local portraits = {}
for i = 0, 6 do portraits[#portraits + 1] = i .. ':' .. try(EEex_Sprite_GetInPortraitID, i) end
out[#out + 1] = 'portraitIDs=[' .. table.concat(portraits, ' ') .. ']'
local okP, p0 = pcall(EEex_Sprite_GetInPortrait, 0)
out[#out + 1] = 'portrait0=' .. (okP and classOf(p0) or ('error: ' .. tostring(p0)))
return 'party: ' .. table.concat(out, ' ')
)LUA";

// 2DA probe (ADR-0023). Loads real game tables through EEex_Resource_Load2DA and cross-checks
// the readers against each other on REAL data: the cell at (x, y) must be the same through
// getAtPoint, getAtLabels (column and row labels read back from the table) and the iterators, and
// an explicit free() must be accepted. It allocates and releases tables of its own, and the engine
// reads the same game files itself. It runs ONCE, after the first frames, and
// prints facts, never raises (the C++ side runs it once). A table that does not exist in this game
// reads as empty (0 columns).
constexpr const char kResourceChunk[] = R"LUA(
local out = {}
local function try(f, ...)
  local ok, v = pcall(f, ...)
  return ok and v or ('error: ' .. tostring(v))
end
for _, name in ipairs({'KITLIST', 'CLASWEAP', 'RACES', 'SPLSTATE', 'NOSUCH'}) do
  local ok, a = pcall(EEex_Resource_Load2DA, name)
  if not ok then
    out[#out + 1] = name .. ': error: ' .. tostring(a)
  else
    local sx, sy = a:getDimensions()
    local line = name .. ': dims=' .. sx .. 'x' .. sy .. ' default=' .. tostring(a:getDefault())
    if sx > 1 and sy > 0 then
      line = line .. ' col0=' .. tostring(a:getColumnLabel(0)) .. ' row0=' .. tostring(a:getRowLabel(0))
      line = line .. ' cell00=' .. tostring(a:getAtPoint(0, 0))
      -- Cross-checks over EVERY cell: by index, by labels, by the row iterator.
      local mismatches, cells = 0, 0
      for y = 0, sy - 1 do
        local rowLabel = a:getRowLabel(y)
        local fromRow = {}
        a:iterateRowIndex(y, function(x, v) fromRow[x] = v end)
        for x = 0, sx - 2 do
          cells = cells + 1
          local byPoint = a:getAtPoint(x, y)
          local byLabels = a:getAtLabels(a:getColumnLabel(x), rowLabel)
          -- Duplicate labels make the by-label read return the FIRST match: only count a
          -- mismatch when the labels are unique.
          if byPoint ~= fromRow[x] then mismatches = mismatches + 1 end
          if byLabels ~= byPoint and a:findRowLabel(rowLabel) == y and a:findColumnLabel(a:getColumnLabel(x)) == x then
            mismatches = mismatches + 1
          end
        end
      end
      line = line .. ' cells=' .. cells .. ' mismatches=' .. mismatches
      line = line .. ' outside=' .. tostring(a:getAtPoint(sx, 0) == a:getDefault()) .. '/' ..
        tostring(a:getAtLabels('ZZNOPE', 'ZZNOPE') == a:getDefault())
    end
    if name == 'KITLIST' then a:free() line = line .. ' freed' end
    out[#out + 1] = line
  end
end
-- The collector, for real: count the engine's destructor calls (Free2DA reaches it through the
-- type table). Two tables are loaded and dropped, a third is kept alive by a SECOND box of the
-- same object (a cast): only the two dropped ones may be destroyed until that box dies as well.
-- The tables live in globals and the work happens in functions, so no dead stack slot keeps them.
collectgarbage() collectgarbage()  -- the tables of the loop above are finalized BEFORE counting
local destructs = 0
local realDestruct = C2DArray.Destruct
C2DArray.Destruct = function(self) destructs = destructs + 1 return realDestruct(self) end
local function make()
  EEex_Probe_T1 = EEex_Resource_Load2DA('CLASWEAP')
  EEex_Probe_T2 = EEex_Resource_Load2DA('CLASWEAP')
  EEex_Probe_T3 = EEex_Resource_Load2DA('CLASWEAP')
  EEex_Probe_Box = EEex_CastUD(EEex_Probe_T3, 'C2DArray')
end
local function dropTables() EEex_Probe_T1, EEex_Probe_T2, EEex_Probe_T3 = nil, nil, nil end
local function dropBox() EEex_Probe_Box = nil end
local okMake, errMake = pcall(make)
dropTables()
collectgarbage() collectgarbage()
local afterTables = destructs
local stillReadable = pcall(function() return EEex_Probe_Box:getAtPoint(0, 0) end)
dropBox()
collectgarbage() collectgarbage()
C2DArray.Destruct = realDestruct
out[#out + 1] = 'gc: made=' .. tostring(okMake) .. (okMake and '' or (' ' .. tostring(errMake))) ..
  ' destructsAfterDroppingTables=' .. afterTables .. ' (expect 2) boxStillReadable=' ..
  tostring(stillReadable) .. ' destructsAfterDroppingBox=' .. destructs .. ' (expect 3)'
return '2da: ' .. table.concat(out, ' | ')
)LUA";

// GameState probe (ADR-0020). The READ-ONLY part runs at every observation point: the input mode,
// whether the world screen would take key input, whether a popup is open, a read of a global that
// cannot exist, and how often the initialized listener (registered by kRegisterChunk below, BEFORE
// LuaInit ran) was called (expected: exactly 1 once LuaInit returned).
constexpr const char kGameStateChunk[] = R"LUA(
local out = {}
local function try(f, ...)
  local ok, v = pcall(f, ...)
  return ok and tostring(v) or ('error: ' .. tostring(v))
end
out[#out + 1] = 'initListenerCalls=' .. tostring(EEEX_PROBE_INIT)
do
  local counts = {}
  for _, kind in ipairs({'before-includes', 'after-includes', 'initialized', 'destroyed', 'shutdown'}) do
    counts[#counts + 1] = kind .. '=' .. tostring((EEEX_PROBE_COUNTS or {})[kind] or 0)
  end
  out[#out + 1] = 'listenerCounts{' .. table.concat(counts, ' ') .. '}'
  out[#out + 1] = 'firstFirings=' .. table.concat(EEEX_PROBE_ORDER or {}, '>')
end
out[#out + 1] = 'alreadyInitialized=' .. tostring(EEex_GameState_Private_AlreadyInitialized)
out[#out + 1] = 'inputMode=' .. try(EEex_GameState_GetInputMode)
out[#out + 1] = 'wouldProcess=' .. try(EEex_GameState_WouldWorldScreenProcessInput)
out[#out + 1] = 'popupActive=' .. try(EngineGlobals.popupActive)
out[#out + 1] = 'missingGlobal=' .. try(EEex_GameState_GetGlobalInt, 'EEEXANDROIDNOSUCHVARIABLE')
out[#out + 1] = 'probeVar=' .. try(EEex_GameState_GetGlobalInt, 'EEEXANDROIDPROBE')
return 'gamestate: ' .. table.concat(out, ' ')
)LUA";

// Registers the listeners at bootstrap time (before LuaInit), to test the REAL firing.
// ADR-0021: it also registers one listener of every other kind. Each logs one `lua probe listener`
// line with a running sequence number, so the order in which the engine fires them (before/after
// includes, initialized, destroyed, shutdown) can be read from the log without any mod.
constexpr const char kRegisterChunk[] = R"LUA(
EEEX_PROBE_INIT = 0
EEEX_PROBE_SEQ = 0
-- The counters are repeated in the periodic `gamestate` line: the device drops log lines over a
-- per-process quota at start-up, so a single early line is not proof that a listener did not run.
EEEX_PROBE_COUNTS = {}
EEEX_PROBE_ORDER = {}
local function note(kind)
  EEEX_PROBE_SEQ = EEEX_PROBE_SEQ + 1
  EEEX_PROBE_COUNTS[kind] = (EEEX_PROBE_COUNTS[kind] or 0) + 1
  if #EEEX_PROBE_ORDER < 8 then EEEX_PROBE_ORDER[#EEEX_PROBE_ORDER + 1] = kind end
  EEex_Print('lua probe listener ' .. kind .. ' seq=' .. EEEX_PROBE_SEQ)
end
EEex_GameState_AddInitializedListener(function()
  EEEX_PROBE_INIT = EEEX_PROBE_INIT + 1
  note('initialized')
end)
EEex_GameState_AddBeforeIncludesListener(function() note('before-includes') end)
EEex_GameState_AddAfterIncludesListener(function() note('after-includes') end)
EEex_GameState_AddDestroyedListener(function() note('destroyed') end)
EEex_GameState_AddShutdownListener(function() note('shutdown') end)
return 'listeners registered; already=' .. tostring(EEex_GameState_Private_AlreadyInitialized)
)LUA";

// Key probe (ADR-0022). The REGISTRATION part (run from kRegisterChunk's time, i.e. right after
// bootstrapLua) counts and logs key events through the real EEex_Key functions and times every call
// of the hook. The READ-ONLY part below repeats the counters in the periodic line, because the
// tested devices drop log lines over a per-process quota.
constexpr const char kKeyRegisterChunk[] = R"LUA(
EEEX_PROBE_KEY = { down = 0, up = 0, repeats = 0, calls = 0, totalUs = 0, maxUs = 0, types = {},
                   recent = {}, swallowed = 0 }
local function remember(text)
  local recent = EEEX_PROBE_KEY.recent
  recent[#recent + 1] = text
  if #recent > 6 then table.remove(recent, 1) end
end
local function describe(tag, key)
  return tag .. ':' .. key .. '=' .. EEex_Key_GetName(key) .. ' down=' .. tostring(EEex_Key_IsDown(key)) ..
         ' n=' .. EEex_Key_GetPressedCount() .. ' stack=' .. table.concat(EEex_Key_GetPressedStack(), ',')
end
EEex_Key_AddPressedListener(function(key, isRepeat)
  local k = EEEX_PROBE_KEY
  if isRepeat then k.repeats = k.repeats + 1 else k.down = k.down + 1 end
  local text = describe(isRepeat and 'repeat' or 'down', key)
  remember(text)
  if k.down + k.repeats <= 40 then EEex_Print('lua probe key ' .. text) end
  if EEEX_PROBE_SWALLOW ~= nil and key == EEex_Key_GetFromName(EEEX_PROBE_SWALLOW) then
    k.swallowed = k.swallowed + 1
    return true
  end
end, true)
EEex_Key_AddReleasedListener(function(key)
  local k = EEEX_PROBE_KEY
  k.up = k.up + 1
  local text = describe('up', key)
  remember(text)
  if k.up <= 40 then EEex_Print('lua probe key ' .. text) end
end)
-- Time the hook (opt-in probe only): wraps the global the native side calls.
local realHook = EEex_Key_Hook_AfterEventsPoll
EEex_Key_Hook_AfterEventsPoll = function(event)
  local k = EEEX_PROBE_KEY
  local start = EEex_Utility_GetMicroseconds()
  local kind = event.type
  k.types[kind] = (k.types[kind] or 0) + 1
  local result = realHook(event)
  local elapsed = EEex_Utility_GetMicroseconds() - start
  k.calls = k.calls + 1
  k.totalUs = k.totalUs + elapsed
  if elapsed > k.maxUs then k.maxUs = elapsed end
  return result
end
return 'key probe registered; swallow=' .. tostring(EEEX_PROBE_SWALLOW)
)LUA";

constexpr const char kKeyWatchChunk[] = R"LUA(
local k = EEEX_PROBE_KEY
if k == nil then return 'key: probe not registered' end
local types = {}
for kind, count in pairs(k.types) do types[#types + 1] = string.format('0x%x=%d', kind, count) end
table.sort(types)
local average = k.calls > 0 and (k.totalUs / k.calls) or 0
return string.format('key: down=%d up=%d repeats=%d swallowed=%d hookCalls=%d avgUs=%.1f maxUs=%d types{%s} recent=[%s]',
  k.down, k.up, k.repeats, k.swallowed, k.calls, average, k.maxUs, table.concat(types, ' '),
  table.concat(k.recent, ' | '))
)LUA";

// The WRITE part, run exactly ONCE per process (maintainer-approved protocol, ADR-0020): one
// uniquely named global, set, read back (also through a differently written name: the engine
// ignores case and spaces), then reset to 0 / "". Then the pause is toggled and toggled back at
// once. The game is not saved by the probe.
constexpr const char kGameStateWriteChunk[] = R"LUA(
if EEEX_PROBE_WRITTEN then return 'gamestate write: already done' end
local okArea, area = pcall(EEex_Area_GetVisible)
if not okArea or area == nil then return 'gamestate write: skipped (no area loaded yet)' end
EEEX_PROBE_WRITTEN = true
local out = {}
local NAME = 'EEEXANDROIDPROBE'
local function try(f, ...)
  local ok, v = pcall(f, ...)
  return ok and tostring(v) or ('error: ' .. tostring(v))
end
out[#out + 1] = 'before=' .. try(EEex_GameState_GetGlobalInt, NAME)
out[#out + 1] = 'setInt=' .. try(EEex_GameState_SetGlobalInt, NAME, 7357)
out[#out + 1] = 'readInt=' .. try(EEex_GameState_GetGlobalInt, NAME)
out[#out + 1] = 'readIntOtherCase=' .. try(EEex_GameState_GetGlobalInt, 'eeex android probe')
out[#out + 1] = 'setString=' .. try(EEex_GameState_SetGlobalString, NAME, 'probe-ok')
out[#out + 1] = 'readString=' .. try(EEex_GameState_GetGlobalString, NAME)
out[#out + 1] = 'intAfterString=' .. try(EEex_GameState_GetGlobalInt, NAME)
out[#out + 1] = 'setLong=' .. try(EEex_GameState_SetGlobalString, NAME, string.rep('x', 40))
out[#out + 1] = 'readLongLength=' .. try(function() return #EEex_GameState_GetGlobalString(NAME) end)
out[#out + 1] = 'resetInt=' .. try(EEex_GameState_SetGlobalInt, NAME, 0)
out[#out + 1] = 'resetString=' .. try(EEex_GameState_SetGlobalString, NAME, '')
out[#out + 1] = 'afterResetInt=' .. try(EEex_GameState_GetGlobalInt, NAME)
out[#out + 1] = 'afterResetString=[' .. try(EEex_GameState_GetGlobalString, NAME) .. ']'
out[#out + 1] = 'pause1=' .. try(EEex_GameState_TogglePause)
out[#out + 1] = 'pause2=' .. try(EEex_GameState_TogglePause)
return 'gamestate write: ' .. table.concat(out, ' ')
)LUA";

/// Run kChunk on `L` and log its result. Leaves the Lua stack exactly as it found it.
void run_chunk(const char* when, void* L) {
    run_text(when, L, kChunk);
    run_text(when, L, kAreaChunk);
    run_text(when, L, kUdChunk);
    run_text(when, L, kObjectChunk);
    run_text(when, L, kSpriteChunk);
    run_text(when, L, kGameStateChunk);
    run_text(when, L, kKeyWatchChunk);
    run_list_probe(when, L);
}

void run_text(const char* when, void* L, const char* chunk) {
    const int top_before = g_get_top(L);
    const int load_rc = g_load_string(L, chunk);
    int rc = load_rc;
    if (load_rc == 0) {
        // 0 arguments, exactly 1 result, no message handler, no continuation (plain pcall).
        rc = g_pcallk(L, 0, 1, 0, 0, nullptr);
    }
    const char* text = g_to_lstring(L, -1, nullptr);  // result string, or the error message
    if (rc == 0) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "lua probe [%s]: %s", when,
                            text != nullptr ? text : "(not a string)");
    } else {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "lua probe [%s]: chunk failed (status %d, loaded=%d): %s", when, rc,
                            load_rc == 0, text != nullptr ? text : "(no message)");
    }
    g_set_top(L, top_before);  // pop the result/error: the engine must not see an extra value
    __android_log_print(ANDROID_LOG_INFO, kTag, "lua probe [%s]: stack height %d before, %d after",
                        when, top_before, g_get_top(L));
}

/// Runs just before the engine's bootstrapLua() (callback of the shared hook, lua_hooks.h).
void before_bootstrap() {
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "lua probe: bootstrapLua() entered %lld ms after the module installed its hook; "
        "g_lua before = %p",
        static_cast<long long>(monotonic_ms() - g_installed_at_ms), *g_state_slot);
}

/// Bits 56-63 of a pointer (the heap tag on a device with tagged pointers).
std::uint8_t top_byte(const void* p) {
    return static_cast<std::uint8_t>(reinterpret_cast<std::uintptr_t>(p) >> 56);
}
/// Bits 48-55 of a pointer: the codec needs them to be zero (lua_ptr.h).
std::uint8_t middle_byte(const void* p) {
    return static_cast<std::uint8_t>(reinterpret_cast<std::uintptr_t>(p) >> 48);
}

/// Logs the facts the pointer codec relies on (ADR-0012), measured in THIS process: the top byte of
/// real heap pointers and whether the kernel reports tagged-address mode. Nothing is dereferenced
/// through a modified pointer (under memory tagging that would kill the game).
void log_pointer_facts() {
    constexpr int kGetTaggedAddrCtrl = 56;  // PR_GET_TAGGED_ADDR_CTRL (linux/prctl.h)
    void* blocks[4];
    for (void*& block : blocks) block = std::malloc(24);
    const int ctrl = prctl(kGetTaggedAddrCtrl, 0, 0, 0, 0);
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "lua probe: pointer facts: sizeof(void*)=%zu, malloc tops %02x %02x %02x "
                        "%02x, bits 48-55 %02x, PR_GET_TAGGED_ADDR_CTRL=%d (errno %d)",
                        sizeof(void*), static_cast<unsigned>(top_byte(blocks[0])),
                        static_cast<unsigned>(top_byte(blocks[1])),
                        static_cast<unsigned>(top_byte(blocks[2])),
                        static_cast<unsigned>(top_byte(blocks[3])),
                        static_cast<unsigned>(middle_byte(blocks[0])), ctrl, ctrl < 0 ? errno : 0);
    for (void* block : blocks) std::free(block);
}

/// True when `text` is 1-16 ASCII letters or digits: safe to put between quotes in a Lua chunk.
bool is_plain_key_name(const char* text) {
    const std::size_t n = std::strlen(text);
    if (n == 0 || n > 16) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const char c = text[i];
        const bool plain =
            (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        if (!plain) return false;
    }
    return true;
}

/// Registers the key probe (ADR-0022): sets the optional swallow key from the property, then runs
/// kKeyRegisterChunk. A property value that is not a plain key name is refused and logged.
void register_key_probe(void* L) {
    char value[PROP_VALUE_MAX] = {};
    if (__system_property_get(kSwallowProperty, value) > 0) {
        if (is_plain_key_name(value)) {
            char assign[96];
            std::snprintf(assign, sizeof assign,
                          "EEEX_PROBE_SWALLOW = '%s' return 'swallow key set'", value);
            run_text("key swallow", L, assign);
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "lua probe: %s ignored (letters and digits only, 1-16)",
                                kSwallowProperty);
        }
    }
    run_text("register key probe", L, kKeyRegisterChunk);
}

/// Runs after bootstrapLua() returned (and after the bridge registered its natives).
void after_bootstrap(lua_State* state) {
    void* L = state;
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "lua probe: bootstrapLua() returned; g_lua after = %p", *g_state_slot);
    log_pointer_facts();
    if (L != nullptr) {
        run_text("register listener", L, kRegisterChunk);
        register_key_probe(L);
        run_chunk("after bootstrapLua", L);
    }
}

/// Runs after CLUAConsole::LuaInit() returned (the bridge owns that hook since ADR-0020: the loader
/// allows ONE hook per function, so the probe subscribes instead of hooking it a second time).
void after_lua_init(lua_State* state) {
    void* L = state;
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "lua probe: CLUAConsole::LuaInit() returned; g_lua = %p", L);
    if (L != nullptr) {
        run_chunk("after LuaInit", L);
    }
}

std::atomic<bool> g_resource_probe_done{false};  // the 2DA probe runs once (ADR-0023)
std::atomic<int> g_watch_ticks{0};  // area-watch ticks seen, to thin out the object scan

/// Replacement for CChitin::Update(): delegate, count the frame, observe at frame 150 and then
/// watch the area chain every kAreaWatchEveryUpdates frames.
std::uintptr_t update_replacement(void* self) {
    const std::uintptr_t result = g_original_update(self);
    const int frame = g_updates.fetch_add(1) + 1;
    if (frame == kObserveAfterUpdates && *g_state_slot != nullptr) {
        run_chunk("after 150 updates", *g_state_slot);
    } else if (frame > kObserveAfterUpdates && frame % kAreaWatchEveryUpdates == 0 &&
               *g_state_slot != nullptr) {
        run_text("area watch", *g_state_slot, kAreaChunk);
        run_text("party watch", *g_state_slot, kSpriteChunk);         // ADR-0019: cheap, every tick
        run_text("gamestate watch", *g_state_slot, kGameStateChunk);  // ADR-0020: read-only
        run_text("key watch", *g_state_slot, kKeyWatchChunk);         // ADR-0022: read-only
        if (!g_resource_probe_done.exchange(true)) {
            run_text("2da watch", *g_state_slot, kResourceChunk);  // ADR-0023: once
        }
        // The write protocol runs ONCE, as soon as an area is loaded (the chunk checks that itself
        // and remembers it has run).
        run_text("gamestate write", *g_state_slot, kGameStateWriteChunk);
        // The id scan is heavier and its line longer: only every 3rd watch tick (ADR-0017).
        if (++g_watch_ticks % 3 == 1) run_text("object watch", *g_state_slot, kObjectChunk);
    }
    return result;
}

#endif  // __aarch64__

}  // namespace

InstallResult install_lua_probe(const il_host_info* host) noexcept {
    char value[PROP_VALUE_MAX] = {};
    __system_property_get(kProperty, value);
    if (value[0] != '1') {
        return InstallResult::Disabled;  // the default: not even a log line, nothing resolved
    }
    // Optional: export CUCUMBER_TEST_ROOT for the engine (see kRootProperty). Done first and
    // independently of the hooks below, because it only prepares the process environment.
    char root[PROP_VALUE_MAX] = {};
    if (__system_property_get(kRootProperty, root) > 0) {
        if (setenv(kRootEnv, root, 1) == 0) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "lua probe: set %s=%s", kRootEnv, root);
        } else {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "lua probe: setenv(%s) failed: %s",
                                kRootEnv, strerror(errno));
        }
    }
    if (host == nullptr || host->abi_version != IL_ABI_VERSION || host->api == nullptr ||
        host->api->size < sizeof(il_api) || host->api->resolve_symbol == nullptr ||
        host->api->install_hook == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "lua probe: loader does not offer the required API");
        return InstallResult::IncompatibleLoader;
    }
#if !defined(__aarch64__)
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "lua probe: not supported on this CPU architecture yet");
    return InstallResult::Unsupported;
#else
    const il_api* api = host->api;

    // Resolve everything BEFORE changing any code, so a missing symbol leaves the game untouched.
    struct Wanted {
        const char* name;
        void* address;
        std::size_t size;
    };
    Wanted update{kSymUpdate, nullptr, 0};  // optional: only the late observation point needs it
    Wanted state{kSymGlobalState, nullptr, 0};
    Wanted load_string{kSymLoadString, nullptr, 0};
    Wanted pcallk{kSymPcallk, nullptr, 0};
    Wanted to_lstring{kSymToLString, nullptr, 0};
    Wanted get_top{kSymGetTop, nullptr, 0};
    Wanted set_top{kSymSetTop, nullptr, 0};
    Wanted* all[] = {&state, &load_string, &pcallk, &to_lstring, &get_top, &set_top};
    for (Wanted* w : all) {
        const int32_t rc = api->resolve_symbol(kEngineLib, w->name, &w->address, &w->size);
        if (rc != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "lua probe: cannot resolve %s (status %d)",
                                w->name, rc);
            return InstallResult::Failed;
        }
    }
    g_state_slot = static_cast<void**>(state.address);
    g_load_string = reinterpret_cast<LoadStringFn>(load_string.address);
    g_pcallk = reinterpret_cast<PcallkFn>(pcallk.address);
    g_to_lstring = reinterpret_cast<ToLStringFn>(to_lstring.address);
    g_get_top = reinterpret_cast<GetTopFn>(get_top.address);
    g_set_top = reinterpret_cast<SetTopFn>(set_top.address);
    g_installed_at_ms = monotonic_ms();

    // The engine's CPtrList functions are optional: without them only the list check is skipped.
    Wanted list_ctor{kSymListCtor, nullptr, 0};
    Wanted list_add_tail{kSymListAddTail, nullptr, 0};
    Wanted list_remove_all{kSymListRemoveAll, nullptr, 0};
    if (api->resolve_symbol(kEngineLib, list_ctor.name, &list_ctor.address, &list_ctor.size) == 0 &&
        api->resolve_symbol(kEngineLib, list_add_tail.name, &list_add_tail.address,
                            &list_add_tail.size) == 0 &&
        api->resolve_symbol(kEngineLib, list_remove_all.name, &list_remove_all.address,
                            &list_remove_all.size) == 0) {
        g_list_ctor = reinterpret_cast<ListCtorFn>(list_ctor.address);
        g_list_add_tail = reinterpret_cast<ListAddTailFn>(list_add_tail.address);
        g_list_remove_all = reinterpret_cast<ListRemoveAllFn>(list_remove_all.address);
    } else {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "lua probe: engine CPtrList functions not found; no list check");
    }

    // Report the state value NOW: if it is already non-null, bootstrapLua() ran before this module
    // and the hook below will never fire (that outcome would itself be the answer to question 1).
    __android_log_print(ANDROID_LOG_INFO, kTag, "lua probe: g_lua at install time = %p",
                        *g_state_slot);

    // Observe bootstrapLua() through the shared hook. The subscription only takes effect if
    // lua_hooks::install() runs afterwards (eeex_module.cpp does that), and it is refused when
    // that already happened or the subscriber table is full.
    if (!luahooks::subscribe(&before_bootstrap, &after_bootstrap, &after_lua_init)) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "lua probe: cannot subscribe to bootstrapLua()");
        return InstallResult::Failed;
    }
    // The third observation point (frame 150) is best effort in the same way.
    uint32_t update_handle = 0;
    if (api->resolve_symbol(kEngineLib, kSymUpdate, &update.address, &update.size) == 0) {
        const int32_t update_rc =
            api->install_hook("CChitin::Update", update.address, update.size,
                              reinterpret_cast<void*>(&update_replacement),
                              reinterpret_cast<void**>(&g_original_update), &update_handle);
        if (update_rc != 0) {
            update_handle = 0;
            __android_log_print(ANDROID_LOG_WARN, kTag, "lua probe: Update hook failed (status %d)",
                                update_rc);
        }
    } else {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "lua probe: cannot resolve %s; no late observation point", kSymUpdate);
    }
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "lua probe installed (bootstrapLua and LuaInit subscriptions, update hook %u)",
        update_handle);
    return InstallResult::Installed;
#endif
}

}  // namespace eeex::luaprobe

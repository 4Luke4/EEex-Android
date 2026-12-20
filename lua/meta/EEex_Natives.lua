---@meta
-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Natives.lua - LuaCATS declarations of the EEex functions that are implemented in C++
-- (src/lua_natives.cpp). This file is ONLY for editors and the Lua Language Server (`---@meta`
-- marks it as declarations): it lives in lua/meta/ on purpose, because only lua/*.lua is embedded
-- into libEEex.so and run, and running these empty bodies would overwrite the real functions.
-- Add an entry here whenever a function is added to `kNatives`.

--- Returns the number of microseconds that have elapsed since EEex's initialization (the start of
--- the module's init function), measured with a monotonic clock.
---@return integer microseconds
function EEex_Utility_GetMicroseconds() end

--- Same clock as `EEex_Utility_GetMicroseconds`, under the name upstream also exports. The origin
--- is the start of this module's initialization, which is later than the loader's start.
---@return integer microseconds
function EEex_GetMicroseconds() end

--- Bitwise AND of two numbers, each truncated to a 64-bit integer (values that do not fit become
--- -2^63, as on x86-64). Lua 5.2 numbers are doubles, so results beyond 2^53 are rounded.
---@param a integer
---@param b integer
---@return integer result
function EEex_BAnd(a, b) end

--- Bitwise OR; see `EEex_BAnd` for the number rules.
---@param a integer
---@param b integer
---@return integer result
function EEex_BOr(a, b) end

--- Bitwise NOT (all 64 bits inverted: `EEex_BNot(0)` is -1).
---@param a integer
---@return integer result
function EEex_BNot(a) end

--- Shifts left; only the low 6 bits of `count` are used (64 acts like 0).
---@param a integer
---@param count integer
---@return integer result
function EEex_LShift(a, count) end

--- Logical shift right (zero-filling, so a negative `a` becomes a large positive number); only
--- the low 6 bits of `count` are used.
---@param a integer
---@param count integer
---@return integer result
function EEex_RShift(a, count) end

--- Formats a number, truncated to a 64-bit integer, as a signed decimal string.
---@param value integer
---@return string text
function EEex_ToDecStr(value) end

--- Returns, in order, values taken from one or more tables. Arguments come in triples
--- `start, length, table`; `length` -1 means "up to the first nil". Errors when the number of
--- values would exceed the Lua stack.
---@param ... any triples of start (number), length (number), table
---@return any ... the selected values
function EEex_SelectFromTables(...) end

--- Writes `text` to the diagnostic log (Android log, tag `EEex`). Upstream's callers end their text with their own newline; none is added.
---@param text string
function EEex_Print(text) end

-- ---- Memory functions ---------------------------------------------------------------------
-- A "pointer" is a Lua number returned by EEex_Malloc, EEex_WriteStringAuto, EEex_ReadPtr or
-- EEex_Read64 (or one of those plus a byte offset). On Android such a number also encodes the
-- heap tag of the address, so it must be passed back unchanged; a number that was not produced
-- by these functions is refused with an error. Reads and writes are unchecked beyond that: an
-- invalid address that is not null still crashes the game, as in upstream EEex.

---@alias EEex_Pointer integer A native address as a Lua number (see the note above).

--- Allocates `size` bytes from the process allocator. Returns 0 when the allocation fails.
---@param size integer Number of bytes.
---@return EEex_Pointer pointer
function EEex_Malloc(size) end

--- Releases a block obtained from the process allocator. `EEex_Free(0)` does nothing.
---@param pointer EEex_Pointer
function EEex_Free(pointer) end

--- Copies `size` bytes; the blocks must not overlap.
---@param destination EEex_Pointer
---@param source EEex_Pointer
---@param size integer Number of bytes.
function EEex_Memcpy(destination, source, size) end

--- Sets `size` bytes to the low 8 bits of `value`.
---@param destination EEex_Pointer
---@param value integer
---@param size integer Number of bytes.
function EEex_Memset(destination, value, size) end

--- Reads a signed 8-bit integer.
---@param address EEex_Pointer
---@return integer value
function EEex_Read8(address) end

--- Reads a signed 16-bit integer.
---@param address EEex_Pointer
---@return integer value
function EEex_Read16(address) end

--- Reads a signed 32-bit integer.
---@param address EEex_Pointer
---@return integer value
function EEex_Read32(address) end

--- Reads a 64-bit value. Pointer-shaped values are returned as pointers; any other value is the
--- signed integer rounded to a Lua number (beyond 2^53 it is not exact).
---@param address EEex_Pointer
---@return integer value
function EEex_Read64(address) end

--- Reads an unsigned 8-bit integer.
---@param address EEex_Pointer
---@return integer value
function EEex_ReadU8(address) end

--- Reads an unsigned 16-bit integer.
---@param address EEex_Pointer
---@return integer value
function EEex_ReadU16(address) end

--- Reads an unsigned 32-bit integer.
---@param address EEex_Pointer
---@return integer value
function EEex_ReadU32(address) end

--- Same result as `EEex_Read64` (upstream's unsigned 64-bit read also returns the signed value).
---@param address EEex_Pointer
---@return integer value
function EEex_ReadU64(address) end

--- Reads a pointer-sized value; same result as `EEex_Read64`.
---@param address EEex_Pointer
---@return EEex_Pointer value
function EEex_ReadPtr(address) end

--- Reads the NUL-terminated string at `address`.
---@param address EEex_Pointer
---@return string text
function EEex_ReadString(address) end

--- Writes a signed 8-bit integer; errors when `value` is outside -128..127.
---@param address EEex_Pointer
---@param value integer
function EEex_Write8(address, value) end

--- Writes a signed 32-bit integer; errors when `value` does not fit.
---@param address EEex_Pointer
---@param value integer
function EEex_Write32(address, value) end

--- Writes an unsigned 8-bit integer; errors when `value` is outside 0..255.
---@param address EEex_Pointer
---@param value integer
function EEex_WriteU8(address, value) end

--- Writes an unsigned 16-bit integer; errors when `value` is outside 0..65535.
---@param address EEex_Pointer
---@param value integer
function EEex_WriteU16(address, value) end

--- Writes an unsigned 32-bit integer; errors when `value` is outside 0..4294967295.
---@param address EEex_Pointer
---@param value integer
function EEex_WriteU32(address, value) end

--- Writes a pointer-sized value. A pointer obtained from these functions is stored as the real
--- address; any other number is stored as a 64-bit integer.
---@param address EEex_Pointer
---@param value EEex_Pointer|integer
function EEex_WritePtr(address, value) end

--- Writes `text` and its terminating NUL.
---@param address EEex_Pointer
---@param text string
function EEex_WriteString(address, text) end

--- Writes exactly `limit` bytes: the text (up to its first NUL), then NUL bytes up to `limit`.
--- No terminator is added when the text is at least `limit` bytes long.
---@param address EEex_Pointer
---@param text string
---@param limit integer Number of bytes to write.
function EEex_WriteLString(address, text, limit) end

--- Copies `text` and a terminating NUL into a new block; release it with `EEex_Free`.
---@param text string
---@return EEex_Pointer pointer
function EEex_WriteStringAuto(text) end

--- An engine structure as seen by Lua: a userdata that holds the structure's address. Fields are
--- read and written with `object.field`; see ADR-0014 for the full surface (`reference_<field>`,
--- `usertype_<field>`, `sizeof`, `[".offsetof"]`).
---@class CPtrList
---@field m_pNodeHead CPtrList.CNode? First node, nil for an empty list.
---@field m_pNodeTail CPtrList.CNode? Last node.
---@field m_nCount integer Number of nodes.
---@field m_pNodeFree CPtrList.CNode? Head of the free-node list.
---@field m_nBlockSize integer Nodes allocated per block.

--- A node of a `CPtrList` (the engine's `CPtrList::CNode`, registered under that exact name).
---@class CPtrList.CNode
---@field pNext CPtrList.CNode? The next node, nil at the end.
---@field pPrev CPtrList.CNode? The previous node.
---@field data userdata? The node's payload (type `UnmappedUserType`), nil when null.

--- Returns a userdata of the engine type `typeName` for the object at `address`, or nil when the
--- address is 0. The type must be registered (a Lua error otherwise: an unregistered type means its
--- layout is still pending, so no untyped value is returned). `address` must be a pointer that an
--- EEex pointer function returned (for example `EEex_Malloc` or `EEex_UDToPtr`).
---@param address integer An EEex pointer.
---@param typeName string The engine type, for example "CPtrList" or "CPtrList::CNode".
---@return userdata? object
function EEex_PtrToUD(address, typeName) end

--- Returns the address a userdata created by EEex refers to, as an EEex pointer number, or nil
--- when the argument is not a userdata.
---@param object userdata
---@return integer? address
function EEex_UDToPtr(object) end

--- Allocates a block of the size of the engine type `typeName` with `malloc` and returns a
--- userdata of that type for it; nil when the allocation fails. The memory is NOT cleared (call
--- the engine's constructor, or write every field, before use) and the caller owns it: release it
--- with `EEex_FreeUD`. A Lua error is raised for a type that is not registered on this build and
--- for one whose size is not established (for example `CPtrList`); upstream would index nil or
--- allocate 0 bytes there (ADR-0016).
---@param typeName string The engine type, for example "CPtrList::CNode".
---@return userdata? object
function EEex_NewUD(typeName) end

--- Returns a new userdata of the engine type `typeName` for the object that `object` (a userdata
--- created by EEex, or one of the engine's own objects such as the global `e`) refers to. nil when `object` is not a userdata (the type name is then not
--- looked at) or refers to a null address. A light userdata, or a full userdata that neither EEex
--- nor the engine created, raises a Lua error (upstream would read through it; ADR-0016).
---@param object userdata A userdata returned by EEex.
---@param typeName string The type to give it; it must be registered on this build.
---@return userdata? object
function EEex_CastUD(object, typeName) end

--- Releases with `free()` the memory that `object` (a userdata created by EEex or the engine) refers to. Does
--- nothing for a null address or an argument that is not a userdata. The userdata keeps the old
--- address afterwards: using it, or freeing it again, is a script error. A light userdata, or a
--- full userdata that neither EEex nor the engine created, raises a Lua error (ADR-0016).
---@param object userdata? A userdata returned by EEex, for example by `EEex_NewUD`.
function EEex_FreeUD(object) end

--- Attaches `func` to an engine object: when the LAST userdata that refers to the object (every
--- cast or `EEex_PtrToUD` of its address makes another one) is garbage-collected, `func` is called
--- with that last userdata. A second call replaces the function and nil removes it. An error raised
--- by `func` is reported through `EEex_Print` and never reaches the game. Userdata created before
--- the first call for this object are not counted (ADR-0023). A non-userdata, a userdata that is not
--- an engine object, or a `func` that is neither a function nor nil raises a Lua error.
---@param object userdata A userdata for the object, for example from `EEex_NewUD`.
---@param func? fun(object: userdata) Called with the last userdata when it is collected; nil clears it.
function EEex_SetUDGCFunc(object, func) end

--- Returns the address of a light userdata (a bare pointer value, as the engine's menu code
--- stores) as an EEex pointer number; nil for a null light userdata or a value that is not a
--- userdata. A full userdata raises a Lua error, and so does an address whose pointer tag the
--- memory natives have never seen (ADR-0016).
---@param lightUserdata lightuserdata A light userdata.
---@return integer? address An EEex pointer.
function EEex_LightUDToPtr(lightUserdata) end

-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_memory.lua - differential test of our memory natives (EEex_Read*/Write*/ReadString/
-- WriteString/WriteLString/WriteStringAuto/Memcpy/Memset/Malloc/Free/ReadPtr/WritePtr, in
-- src/lua_natives.cpp) against upstream's compiled functions, which tools/diff_memory.sh exposes as
-- up_Read8, up_Write32, ... Run it through diff_memory.sh.
--
-- HOW THE COMPARISON IS MADE
--   The harness owns one 4096-byte buffer (H_buf, H_load, H_dump). For every random call:
--     1. load a fixed random content, call the UPSTREAM function, record result/error and dump;
--     2. load the same content, call OUR function, record the same;
--     3. compare. Errors are compared by message text too.
--   Pointers returned by Malloc/WriteStringAuto differ between the two (different allocations),
--   so for those the CONTENT of the block is compared, not the address.
--   Offsets keep every access inside the buffer: the oracle does not check anything.

math.randomseed(tonumber(arg[1]) or 1)
local rnd = math.random
local SIZE = 4096

local edges = {
	0, 1, -1, 2, 126, 127, 128, 129, 255, 256, 257, 32767, 32768, 65535, 65536, -128, -129, -32768,
	-32769, 2^31 - 1, 2^31, -2^31, -2^31 - 1, 2^32 - 1, 2^32, 2^53, -2^53, 2^62, 2^63, -2^63,
	2^64, math.huge, -math.huge, 0 / 0, 1.5, -1.5, 0.99, "12", "0x10", "abc", {}, true,
}
local function value()
	local r = rnd(1, 10)
	if r <= 5 then return edges[rnd(1, #edges)] end
	if r <= 8 then return rnd(-300, 70000) end
	return rnd(0, 2^31) * rnd(1, 2^20)
end

local function randomBytes()
	local t = {}
	for i = 1, SIZE do t[i] = string.char(rnd(0, 255)) end
	for _ = 1, 400 do t[rnd(1, SIZE)] = "\0" end -- NULs, so ReadString stops early
	t[SIZE] = "\0"                                -- and always stops inside the buffer
	return table.concat(t)
end

local function randomText()
	local n = rnd(0, 40)
	local t = {}
	for i = 1, n do t[i] = string.char(rnd(0, 6) == 0 and 0 or rnd(1, 255)) end
	return table.concat(t)
end

local base = H_buf()
local function same(a, b) return a == b or (a ~= a and b ~= b) end
local mismatches, comparisons = 0, 0
local function report(what, ...)
	mismatches = mismatches + 1
	if mismatches <= 20 then print("MISMATCH", what, ...) end
end

-- Calls fn(...) after loading `content`; returns ok, result-or-error, buffer dump afterwards.
local function run(fn, content, ...)
	H_load(content)
	local ok, res = pcall(fn, ...)
	return ok, res, H_dump()
end

local function compare(what, content, upstream, ours, ...)
	local oa, ra, da = run(upstream, content, ...)
	local ob, rb, db = run(ours, content, ...)
	comparisons = comparisons + 1
	if oa ~= ob or not same(ra, rb) or da ~= db then
		report(what, "args:", tostring((select(1, ...))), tostring((select(2, ...))), tostring((select(3, ...))),
			"upstream:", oa, tostring(ra), "ours:", ob, tostring(rb), "dump equal:", da == db)
	end
end

-- ADR-0012 deviation, deliberately kept out of this comparison: a 64-bit value that looks like a
-- tagged pointer (non-zero top byte, empty bits 48-55) is returned as an encoded pointer, and a
-- number in [2^48, 2^53) whose index is a learned tag is stored as that pointer. Everywhere else
-- the results must be identical, so the generated data avoids exactly that domain.
local function plainContent(content, off)
	-- byte 6 of the 8-byte value (bits 48-55) non-zero => never pointer-shaped
	local at = off + 7
	return content:sub(1, at - 1) .. string.char(rnd(1, 255)) .. content:sub(at + 1)
end
local function plainValue()
	local v = value()
	if type(v) == "number" and math.abs(v) >= 2^48 and math.abs(v) < 2^53 then return rnd(0, 1000) end
	return v
end

local readers = { "Read8", "Read16", "Read32", "Read64", "ReadU8", "ReadU16", "ReadU32", "ReadU64" }
local writers = { "Write8", "Write32", "WriteU8", "WriteU16", "WriteU32" }
local function G(prefix, name) return _G[prefix .. name] end

-- Fixed 8-byte patterns for the 64-bit reads: ordinary integers and addresses (the common case,
-- which random bytes almost never produce because their upper bytes are rarely zero).
local fixed64 = {
	"\5\0\0\0\0\0\0\0", "\255\255\255\255\255\255\255\255", "\120\86\52\18\255\127\0\0",
	"\0\0\0\0\0\0\32\0", "\2\0\0\0\0\0\32\0", "\0\32\0\0\0\0\0\1",
	"\0\0\0\0\0\0\0\128", "\255\255\255\127\0\0\0\0",
}
for _, bytes in ipairs(fixed64) do
	for _, n in ipairs({ "Read64", "ReadU64" }) do
		local content = bytes .. string.rep("\0", SIZE - 8)
		compare(n .. "(fixed)", content, G("up_", n), G("EEex_", n), base)
	end
	compare("ReadPtr(fixed)", bytes .. string.rep("\0", SIZE - 8), up_ReadPointer, EEex_ReadPtr, base)
end

for _ = 1, 20000 do
	local content = randomBytes()
	local off = rnd(0, SIZE - 1024) -- room for the largest write (900 bytes)
	local what = rnd(1, 8)
	if what == 1 then
		local n = readers[rnd(1, #readers)]
		compare(n, plainContent(content, off), G("up_", n), G("EEex_", n), base + off)
	elseif what == 2 then
		local n = writers[rnd(1, #writers)]
		compare(n, content, G("up_", n), G("EEex_", n), base + off, value())
	elseif what == 3 then -- pointer-sized values: only "plain integer" patterns (see ADR-0012)
		compare("ReadPtr", plainContent(content, off), up_ReadPointer, EEex_ReadPtr, base + off)
		compare("WritePtr", content, up_WritePointer, EEex_WritePtr, base + off, plainValue())
	elseif what == 4 then
		compare("ReadString", content, up_ReadString, EEex_ReadString, base + off)
		local s = randomText()
		compare("WriteString", content, up_WriteString, EEex_WriteString, base + off, s)
	elseif what == 5 then
		local limit = rnd(0, 6) == 0 and edges[rnd(1, 12)] or rnd(0, 100)
		if type(limit) ~= "number" or limit < 0 or limit > 200 then limit = rnd(0, 100) end
		compare("WriteLString", content, up_WriteLString, EEex_WriteLString, base + off, randomText(), limit)
	elseif what == 6 then
		local dst, src = rnd(0, 1000), rnd(2000, 3000)
		compare("Memcpy", content, up_Memcpy, EEex_Memcpy, base + dst, base + src, rnd(0, 900))
	elseif what == 7 then
		local v = rnd(1, 4) == 1 and value() or rnd(0, 255)
		compare("Memset", content, up_Memset, EEex_Memset, base + off, v, rnd(0, 900))
	else -- allocation functions: compare block contents, not addresses
		local text = randomText()
		local pa, pb = up_WriteStringAuto(text), EEex_WriteStringAuto(text)
		local cut = text:find("\0", 1, true)
		local len = (cut and cut - 1 or #text) + 1 -- upstream copies up to the first NUL
		comparisons = comparisons + 1
		if H_peek(pa, len) ~= H_peek(pb, len) then report("WriteStringAuto", #text) end
		up_Free(pa) EEex_Free(pb)
		local size = rnd(1, 300)
		local ma, mb = up_Malloc(size), EEex_Malloc(size)
		comparisons = comparisons + 1
		if (ma == 0) ~= (mb == 0) then report("Malloc", size) end
		up_Free(ma) EEex_Free(mb)
		-- argument errors
		local bad = edges[rnd(1, #edges)]
		local oa, ra = pcall(up_Malloc, bad)
		local ob, rb = pcall(EEex_Malloc, bad)
		if type(bad) == "number" and bad >= 0 and bad < 2^40 then
			up_Free(oa and ra or 0) EEex_Free(ob and rb or 0)
		elseif type(bad) == "number" and bad >= 0 then
			-- allocation failure on both sides: 0
		end
		comparisons = comparisons + 1
		if oa ~= ob or (not oa and ra ~= rb) then report("Malloc args", tostring(bad), oa, tostring(ra), ob, tostring(rb)) end
	end
end

print(string.format("%d comparisons, %d mismatches", comparisons, mismatches))
if mismatches > 0 then os.exit(1) end

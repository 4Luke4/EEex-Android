-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_natives.lua - differential test of our native EEex_BAnd/BOr/BNot/LShift/RShift/ToDecStr/
-- SelectFromTables (src/lua_natives.cpp) against upstream's compiled functions, which
-- tools/lua/diff_natives.sh exposes as up_BAnd, up_BOr, ... Run it through the script.
--
-- Numbers include every edge that is undefined in C (NaN, infinities, +-2^63, 2^64) and shift
-- counts far outside 0..63, because that is exactly where a CPU-dependent cast would show up.

math.randomseed(tonumber(arg[1]) or 1)
local rnd = math.random

local edges = {
	0, 1, -1, 2, 0.5, -0.5, 3.99, -3.99, 255, 2^31 - 1, 2^31, -2^31, 2^32 - 1, 2^32, 2^53,
	2^53 + 2, -2^53, 2^62, -2^62, 2^63 - 2^10, 2^63, -2^63, -2^63 - 2^11, 2^64, -2^64, 2^70,
	math.huge, -math.huge, 0 / 0, 1e300, -1e300, 4294967295, 0xB40000755B9B9E00,
}
local function number()
	local r = rnd(1, 10)
	if r <= 4 then return edges[rnd(1, #edges)] end
	if r <= 6 then return rnd(-100, 300) end                   -- shift-count range
	if r <= 8 then return rnd(0, 2^31 - 1) * rnd(1, 2^20) end   -- up to ~2^51
	if r == 9 then return (rnd() - 0.5) * 2^rnd(1, 66) end      -- fractions across magnitudes
	return rnd(0, 0xFFFFFFFF)
end
local function operand() -- sometimes a non-number
	local r = rnd(1, 40)
	if r == 1 then return nil end
	if r == 2 then return "12" end
	if r == 3 then return {} end
	if r == 4 then return true end
	return number()
end

local function same(a, b) return a == b or (a ~= a and b ~= b) end
local mismatches, comparisons = 0, 0
local function report(what, ...)
	mismatches = mismatches + 1
	if mismatches <= 20 then print("MISMATCH", what, ...) end
end

local function compare_unary_binary(name, arity)
	local up, ours = _G["up_" .. name], _G["EEex_" .. name]
	for _ = 1, 20000 do
		local a, b = operand(), operand()
		local ra, ea = pcall(up, a, b)
		local rb, eb = pcall(ours, a, b)
		comparisons = comparisons + 1
		if ra ~= rb or not same(ea, eb) then report(name, tostring(a), tostring(b), ea, eb) end
	end
end
for _, name in ipairs({ "BAnd", "BOr", "BNot", "LShift", "RShift" }) do compare_unary_binary(name) end

-- ToDecStr (upstream: ToDecimalString)
for _ = 1, 20000 do
	local a = operand()
	local ra, ea = pcall(up_ToDecStr, a)
	local rb, eb = pcall(EEex_ToDecStr, a)
	comparisons = comparisons + 1
	if ra ~= rb or ea ~= eb then report("ToDecStr", tostring(a), ea, eb) end
end

-- SelectFromTables: results as a packed list; error text is not compared (ours differs on purpose,
-- ADR-0011), only whether it errors. Lengths below -1 and stack-exhausting sizes are excluded
-- because upstream is undefined there (that is the deliberate difference).
local function randomTable()
	local t = {}
	for i = 1, rnd(0, 8) do if rnd(1, 6) ~= 1 then t[i] = rnd(1, 99) end end
	return t
end
for _ = 1, 20000 do
	local args = {}
	local n = rnd(0, 3) * 3
	if rnd(1, 30) == 1 then n = n + rnd(1, 2) end -- not a multiple of 3
	for i = 1, n, 3 do
		args[i] = rnd(1, 25) == 1 and "x" or rnd(-2, 7)
		args[i + 1] = rnd(-1, 6)
		args[i + 2] = rnd(1, 25) == 1 and 5 or randomTable()
	end
	args.n = n
	local ra = table.pack(pcall(up_SelectFromTables, table.unpack(args, 1, n)))
	local rb = table.pack(pcall(EEex_SelectFromTables, table.unpack(args, 1, n)))
	comparisons = comparisons + 1
	local ok = ra[1] == rb[1] and (not ra[1] and true or ra.n == rb.n)
	if ok and ra[1] then for i = 2, ra.n do if not same(ra[i], rb[i]) then ok = false end end end
	if not ok then report("SelectFromTables", ra[1], rb[1], ra.n, rb.n) end
end

print(string.format("%d comparisons, %d mismatches", comparisons, mismatches))
if mismatches > 0 then os.exit(1) end

-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_cptrlist.lua - differential test of our EEex_Utility_IterateCPtrList against upstream EEex's
-- own EEex_Utility.lua, used as a read-only ORACLE (nothing of upstream is stored in this repo).
--
-- It builds random linked lists out of plain tables (m_pNodeHead, node.data, node.pNext; nil and
-- false data, empty lists), runs both implementations with callbacks that stop at a random node,
-- that rewrite the chain while it is walked, or that raise an error, and compares what each
-- callback saw, the order of every field read (a recording proxy logs reads of `m_pNodeHead`,
-- `data` and `pNext`) and the result or the error text.
--
-- USAGE (inside `nix develop`; Lua 5.2 comes from the dev shell)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   git -C /path/to/upstream-checkout checkout <commit from api/eeex_api.json>
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_cptrlist.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_Utility.lua lua/EEex_Utility.lua [seed]
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]
local function sandbox(path)
	local env = setmetatable({}, { __index = _G })
	assert(loadfile(path, "t", env))()
	return env
end
local U, O = sandbox(upstreamPath), sandbox(oursPath)
math.randomseed(tonumber(arg[3]) or 4242)
local rnd = math.random

-- A node whose reads are logged: the proxy has no fields of its own, so every access reaches
-- __index and is recorded in order.
local function recordingNode(real, log, id)
	return setmetatable({}, {
		__index = function(_, key)
			log[#log + 1] = id .. "." .. key
			local value = real[key]
			if key == "pNext" and value ~= nil and value ~= false then
				return value.proxy
			end
			return value
		end,
	})
end

local function build(spec, log)
	-- spec: { n = count, data = {...}, cut = {at, jumpTo} or nil } -> list proxy and real nodes
	local nodes = {}
	for i = 1, spec.n do
		nodes[i] = { data = spec.data[i] }
	end
	for i = 1, spec.n do
		nodes[i].pNext = nodes[i + 1] or (spec.endFalse and false or nil)
		nodes[i].proxy = recordingNode(nodes[i], log, "n" .. i)
	end
	local list = { m_pNodeHead = nodes[1] and nodes[1].proxy or (spec.headFalse and false or nil) }
	local proxy = setmetatable({}, {
		__index = function(_, key)
			log[#log + 1] = "list." .. key
			return list[key]
		end,
	})
	return proxy, nodes
end

local function randomSpec()
	local n = rnd(0, 6)
	local spec = { n = n, data = {}, endFalse = rnd(1, 6) == 1, headFalse = rnd(1, 6) == 1 }
	for i = 1, n do
		local r = rnd(1, 8)
		spec.data[i] = r == 1 and false or r == 2 and nil or r <= 5 and i or "s" .. i
	end
	spec.stopAt = rnd(0, n + 1)
	spec.stopValue = ({ true, 0, "x", {}, false, nil })[rnd(1, 6)]
	spec.mutateAt = rnd(0, n + 1)
	spec.failAt = rnd(1, 12) == 1 and rnd(1, math.max(n, 1)) or 0
	return spec
end

local function runOne(env, spec)
	local log = {}
	local list, nodes = build(spec, log)
	local seen = {}
	local calls = 0
	local ok, err = pcall(env.EEex_Utility_IterateCPtrList, list, function(data)
		calls = calls + 1
		seen[#seen + 1] = tostring(data)
		if spec.failAt == calls then error("boom", 0) end
		if spec.mutateAt == calls and nodes[calls] then
			nodes[calls].pNext = nodes[calls + 2]  -- splice out the next node
		end
		if spec.stopAt == calls then return spec.stopValue end
	end)
	return table.concat(seen, ",") .. "|" .. table.concat(log, ",") .. "|" .. tostring(ok) .. "|" .. tostring(err) .. "|" .. calls
end

local runs, mismatches = 0, 0
for _ = 1, 20000 do
	local spec = randomSpec()
	local a, b = runOne(U, spec), runOne(O, spec)
	runs = runs + 1
	if a ~= b then
		mismatches = mismatches + 1
		if mismatches <= 5 then
			print("MISMATCH\n  upstream: " .. a .. "\n  ours:     " .. b)
		end
	end
end
-- A missing list or callback raises in both (the message text differs only by file name).
for _, args in ipairs({ { nil, function() end }, { {}, nil } }) do
	local okU = pcall(U.EEex_Utility_IterateCPtrList, args[1], args[2])
	local okO = pcall(O.EEex_Utility_IterateCPtrList, args[1], args[2])
	runs = runs + 1
	if okU ~= okO then mismatches = mismatches + 1 print("MISMATCH on bad arguments") end
end
print(("runs=%d mismatches=%d"):format(runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)

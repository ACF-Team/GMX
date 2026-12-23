-- What a recipe's scripts get in place of ffi: lists of records that are all numbers. The files beside this add the steps
-- of each half: decide.lua, build.lua. Trusted, and with those the only ones that have ffi. A script never gets a
-- pointer, and every record it asks for is one that's there
local calls, compile, extend, scripts, side, sideCalls = ...

local ffi = require("ffi")
if compile then require("jit.opt").start("maxtrace=8000", "maxmcode=16384", "maxrecord=16000", "maxside=300", "sizemcode=256")
else require("jit").off() end

-- List is recipe/list.h's
ffi.cdef[[
typedef struct { double *data; uint32_t count, room, stride, pad; } List;
typedef uint32_t (*DoCall)(void *kit, int step, const double *numbers, List **lists);
typedef List *(*ListCall)(void *kit, uint32_t stride);
typedef int (*NeedCall)(void *kit, List *list, uint32_t count);
typedef int (*SortCall)(void *kit, List *list, const double *by);
typedef const char *(*ErrorCall)(void *kit);
typedef void (*DropCall)(void *kit, void *what);
typedef int (*SweepCall)(void *kit);
]]
calls = ffi.cast("void **", calls)
local kit = calls[0]
local doStep, newList, need = ffi.cast("DoCall", calls[1]), ffi.cast("ListCall", calls[2]), ffi.cast("NeedCall", calls[3])
local sortList, whyNot = ffi.cast("SortCall", calls[4]), ffi.cast("ErrorCall", calls[5])
local dropList, dropShape = ffi.cast("DropCall", calls[6]), ffi.cast("DropCall", calls[7])
local needsSweep = ffi.cast("SweepCall", calls[8])

local type, error, setmetatable, ipairs, collectgarbage = type, error, setmetatable, ipairs, collectgarbage
local gmatch, match, sub, format, concat = string.gmatch, string.match, string.sub, string.format, table.concat
local Failed = 4294967295

-- Keys only this file has: scripts can't get at what's under them, nor list a table's keys
local Handle, Kind = {}, {}
local function readOnly() error("read only", 2) end

-- names C or Lua has already
local taken = {}
for word in gmatch([[auto bool break case char complex const continue default do double else enum extern float for goto if
	inline int long register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while
	and end elseif false function in local nil not or repeat then true until]], "%S+") do taken[word] = true end

-- A kind of list for each set of fields: their names with spaces between. fixed: its records can't be written
local kinds = {}
local function kindOf(fields, fixed)
	local key = fixed and fields .. "!" or fields
	if kinds[key] then return kinds[key] end
	local places, names = {}, {}
	for name in gmatch(fields, "%S+") do
		if not match(name, "^%a%w*$") or places[name] or taken[name] or #names >= 32 then error("a field can't be called " .. name, 3) end
		places[name] = #names
		names[#names + 1] = name
	end
	if #names == 0 then error("a list with no fields", 3) end

	local kind = { fields = fields, stride = #names, fixed = fixed }
	local records = ffi.typeof("struct { " .. (fixed and "const " or "") .. "double " .. concat(names, ", ") .. "; } *")
	local methods = {}
	kind.meta = { __index = methods, __metatable = false, __newindex = readOnly }

	-- Each looks at whose it is: another kind's would go past the end of a smaller record.
	-- They're made of text for each kind: LuaJIT compiles one function for many kinds badly
	local function own(text)
		return loadstring("local kind, Kind, Handle, type, error, cast, records, need, kit = ... return " .. text, "=list")(kind, Kind, Handle, type, error, ffi.cast, records, need, kit)
	end
	methods.count = own [[function(self)
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		return self[Handle].count
	end]]
	-- the record, not a pointer to it. A part of a number goes, as C does it
	methods.get = own [[function(self, i)
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		local list = self[Handle]
		if type(i) ~= "number" or not (i >= 1 and i <= list.count) then error("no such record", 2) end
		return cast(records, list.data)[i - 1]
	end]]
	if fixed then kinds[key] = kind return kind end
	methods.clear = own [[function(self)
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		self[Handle].count = 0
	end]]
	local arguments, sets = {}, {}
	for i, name in ipairs(names) do
		arguments[i] = "a" .. i
		sets[i] = format("record.%s = a%d", name, i)
	end
	methods.add = own(format([[function(self, %s)
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		local list = self[Handle]
		local n = list.count
		if n >= list.room and need(kit, list, n + 1) == 0 then error("out of memory", 2) end
		local record = cast(records, list.data)[n]
		%s
		list.count = n + 1
		return n + 1
	end]], concat(arguments, ", "), concat(sets, "\n")))
	function methods:sort(a, b, c)
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		local by = ffi.new("double[3]", -1, -1, -1)
		for i, name in ipairs { a, b, c } do
			by[i - 1] = places[name] or error("no such field", 2)
		end
		if sortList(kit, self[Handle], by) == 0 then error(ffi.string(whyNot(kit)), 2) end
	end
	kinds[key] = kind
	return kind
end
-- Lua doesn't see how much lists and shapes hold: once that's a lot, those a script can't get at any more go
local function sweep() if needsSweep(kit) ~= 0 then collectgarbage() end end
local listGone = function(list) dropList(kit, list) end
local function wrap(list, kind) return setmetatable({ [Handle] = ffi.gc(list, listGone), [Kind] = kind }, kind.meta) end
local function List(fields)
	if type(fields) ~= "string" then error("a list's fields are their names with spaces between", 2) end
	local kind = kindOf(fields)
	sweep()
	local list = newList(kit, kind.stride)
	if list == nil then error("out of memory", 2) end
	return wrap(list, kind)
end

-- What steps take, and what they write to
local function listWith(list, fields)
	local kind = type(list) == "table" and list[Kind]
	if not kind or sub(kind.fields, 1, #fields) ~= fields then error("takes a list of " .. fields, 3) end
	return list[Handle]
end
local function outWith(list, fields)
	local kind = type(list) == "table" and list[Kind]
	if not kind or sub(kind.fields, 1, #fields) ~= fields then error("takes a list of " .. fields, 3) end
	if kind.fixed then error("a list that can't be written", 3) end
	return list[Handle]
end
-- level: whose line an error is on, as error's
local function step(level, which, a, b, l0, l1, l2, l3)
	local numbers = ffi.new("double[3]", a or 0, b or 0, 0)
	local lists = ffi.new("List *[4]")
	if l0 then lists[0] = l0 end
	if l1 then lists[1] = l1 end
	if l2 then lists[2] = l2 end
	if l3 then lists[3] = l3 end
	local made = doStep(kit, which, numbers, lists)
	if made == Failed then error(ffi.string(whyNot(kit)), level) end
	return made
end

-- names in the order of the enum they're in C++
local function numbered(names)
	local out = {}
	for i, name in ipairs(names) do out[name] = i - 1 end
	return out
end
local function fixed(values) return setmetatable({}, { __index = values, __metatable = false, __newindex = readOnly }) end

-- The same on every machine: from sums, not the system's sines
local maths = {}
for _, name in ipairs { "floor", "ceil", "sqrt", "abs", "max", "min", "pi", "huge" } do maths[name] = math[name] end
local floor, sqrt, abs, max, min, pi = math.floor, math.sqrt, math.abs, math.max, math.min, math.pi
function maths.sincos(angle)
	local quarter = floor(angle / (pi / 2) + 0.5)
	local x = angle - quarter * (pi / 2)
	local x2 = x * x
	local s = x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110 * (1 - x2 / 156))))))
	local c = 1 - x2 / 2 * (1 - x2 / 12 * (1 - x2 / 30 * (1 - x2 / 56 * (1 - x2 / 90 * (1 - x2 / 132)))))
	quarter = quarter % 4
	if quarter == 0 then return s, c elseif quarter == 1 then return c, -s elseif quarter == 2 then return -s, -c end
	return -c, s
end
function maths.atan2(y, x)
	local ax, ay = abs(x), abs(y)
	if ax + ay == 0 then return 0 end
	-- a quarter of the angle, small enough for few terms
	local t = min(ax, ay) / max(ax, ay)
	t = t / (1 + sqrt(1 + t * t))
	t = t / (1 + sqrt(1 + t * t))
	local t2, sum = t * t, 0
	for k = 25, 1, -2 do sum = 1 / k - t2 * sum end
	local angle = 4 * t * sum
	if ay > ax then angle = pi / 2 - angle end
	if x < 0 then angle = pi - angle end
	return y < 0 and -angle or angle
end

-- text has no functions of its own in a recipe
debug.setmetatable("", nil)
local chunks = {}
for i, script in ipairs(scripts) do
	-- "t": never bytecode, which LuaJIT trusts
	local chunk, why = load(script[2], "=" .. script[1], "t", {})
	if not chunk then error(why, 0) end
	chunks[i] = chunk
end
return assert(loadstring(side, "=side"))({
	ffi = ffi, kit = kit, calls = sideCalls, chunks = chunks, extend = assert(loadstring(extend, "=extend")), dropShape = dropShape,
	Handle = Handle, Kind = Kind, readOnly = readOnly, kindOf = kindOf, sweep = sweep, wrap = wrap, listWith = listWith, outWith = outWith, step = step,
	numbered = numbered, fixed = fixed, List = List, math = fixed(maths),
})

-- What a recipe's scripts get in place of ffi: lists of records that are all numbers, shapes, roads and steps. Trusted, and
-- the only part that has ffi. A script never gets a pointer, and every record it asks for is one that's there
local calls, compile, extend, scripts, functions = ...

local ffi = require("ffi")
if compile then require("jit.opt").start("maxtrace=8000", "maxmcode=16384", "maxrecord=16000", "maxside=300", "sizemcode=256")
else require("jit").off() end

-- List is recipe/list.h's
ffi.cdef[[
typedef struct { double *data; uint32_t count, room, stride, pad; } List;
typedef uint32_t (*DoCall)(void *run, int step, const double *numbers, List **lists);
typedef List *(*ListCall)(void *run, uint32_t stride);
typedef int (*NeedCall)(void *run, List *list, uint32_t count);
typedef void (*RowCall)(void *run, uint32_t road, double distance, double *out);
typedef const char *(*ErrorCall)(void *run);
typedef void (*DropCall)(void *run, void *what);
typedef int (*SweepCall)(void *run);
typedef struct { double x, y, z, rx, ry, rz, ux, uy, uz, tx, ty, tz, scale; } Row;
]]
calls = ffi.cast("void **", calls)
local run = calls[0]
local doStep, newList, need = ffi.cast("DoCall", calls[1]), ffi.cast("ListCall", calls[2]), ffi.cast("NeedCall", calls[3])
local rowAt, whyNot = ffi.cast("RowCall", calls[4]), ffi.cast("ErrorCall", calls[5])
local roadList = ffi.cast("List *", calls[6])
local dropShape, dropList = ffi.cast("DropCall", calls[7]), ffi.cast("DropCall", calls[8])
local needsSweep = ffi.cast("SweepCall", calls[9])

local type, error, setmetatable, ipairs, collectgarbage = type, error, setmetatable, ipairs, collectgarbage
local gmatch, match, sub, format, concat = string.gmatch, string.match, string.sub, string.format, table.concat
local Failed = 4294967295

-- recipe/steps.h's Step, in its order
local Step = {}
for i, name in ipairs {
	"Strips", "Rings", "Join", "Cut", "Common", "Round", "Simple", "Corners", "Edges", "Outside", "Inside", "Triangles",
	"Meets", "Near", "Along", "Rows", "Lengths", "Middles", "Profile",
	"Heights", "Pairs", "Sort",
	"Surfaces", "Cuts", "Gaps", "Ends",
} do Step[name] = i - 1 end

-- Keys only this file has: scripts can't get at what's under them, nor list a table's keys
local Handle, Kind, Shape, Held = {}, {}, {}, {}
local function readOnly() error("read only", 2) end

-- names C or Lua has already
local taken = {}
for word in gmatch([[auto bool break case char complex const continue default do double else enum extern float for goto if
	inline int long register restrict return short signed sizeof static struct switch typedef union unsigned void volatile while
	and end elseif false function in local nil not or repeat then true until]], "%S+") do taken[word] = true end

-- A kind of list for each set of fields: their names with spaces between
local kinds = {}
local function kindOf(fields)
	if kinds[fields] then return kinds[fields] end
	local places, names = {}, {}
	for name in gmatch(fields, "%S+") do
		if not match(name, "^%a%w*$") or places[name] or taken[name] or #names >= 32 then error("a field can't be called " .. name, 3) end
		places[name] = #names
		names[#names + 1] = name
	end
	if #names == 0 then error("a list with no fields", 3) end

	local kind = { fields = fields, stride = #names }
	local records = ffi.typeof("struct { double " .. concat(names, ", ") .. "; } *")
	local methods = {}
	kind.meta = { __index = methods, __metatable = false, __newindex = readOnly }

	-- each looks at whose it is: another kind's would go past the end of a smaller record
	function methods:count()
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		return self[Handle].count
	end
	function methods:clear()
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		self[Handle].count = 0
	end
	function methods:get(i)
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		local list = self[Handle]
		if type(i) ~= "number" or not (i >= 1 and i <= list.count) then error("no such record", 2) end
		-- the record, not a pointer to it
		return ffi.cast(records, list.data)[i - i % 1 - 1]
	end
	local arguments, sets = {}, {}
	for i, name in ipairs(names) do
		arguments[i] = "a" .. i
		sets[i] = format("record.%s = a%d", name, i)
	end
	methods.add = loadstring(format([[
		local kind, Kind, Handle, cast, records, need, run, error = ...
		return function(self, %s)
			if self[Kind] ~= kind then error("not this kind of list", 2) end
			local list = self[Handle]
			local n = list.count
			if n >= list.room and need(run, list, n + 1) == 0 then error("out of memory", 2) end
			local record = cast(records, list.data)[n]
			%s
			list.count = n + 1
			return n + 1
		end]], concat(arguments, ", "), concat(sets, "\n")), "=add")(kind, Kind, Handle, ffi.cast, records, need, run, error)
	function methods:sort(a, b, c)
		if self[Kind] ~= kind then error("not this kind of list", 2) end
		local numbers = ffi.new("double[3]", -1, -1, -1)
		for i, name in ipairs { a, b, c } do
			numbers[i - 1] = places[name] or error("no such field", 2)
		end
		if doStep(run, Step.Sort, numbers, ffi.new("List *[4]", self[Handle])) == Failed then error(ffi.string(whyNot(run)), 2) end
	end
	kinds[fields] = kind
	return kind
end
-- Lua doesn't see how much lists and shapes hold: once that's a lot, those a script can't get at any more go
local function sweep() if needsSweep(run) ~= 0 then collectgarbage() end end
local listGone = function(list) dropList(run, list) end
local function List(fields)
	if type(fields) ~= "string" then error("a list's fields are their names with spaces between", 2) end
	local kind = kindOf(fields)
	sweep()
	local list = newList(run, kind.stride)
	if list == nil then error("out of memory", 2) end
	return setmetatable({ [Handle] = ffi.gc(list, listGone), [Kind] = kind }, kind.meta)
end

-- What steps take
local function listWith(list, fields)
	local kind = type(list) == "table" and list[Kind]
	if not kind or sub(kind.fields, 1, #fields) ~= fields then error("takes a list of " .. fields, 3) end
	return list[Handle]
end
local function listOfFive(list)
	local kind = type(list) == "table" and list[Kind]
	if not kind or kind.stride ~= 5 then error("takes a list of whose, from, to, low and high", 3) end
	return list[Handle]
end
local function numberOf(shape)
	local number = type(shape) == "table" and shape[Shape]
	if not number then error("takes a shape", 3) end
	return number
end
-- level: whose line an error is on, as error's
local function step(level, which, a, b, l0, l1, l2, l3)
	local numbers = ffi.new("double[3]", a or 0, b or 0, 0)
	local lists = ffi.new("List *[4]")
	if l0 then lists[0] = l0 end
	if l1 then lists[1] = l1 end
	if l2 then lists[2] = l2 end
	if l3 then lists[3] = l3 end
	local made = doStep(run, which, numbers, lists)
	if made == Failed then error(ffi.string(whyNot(run)), level) end
	return made
end
local shapeMeta = { __metatable = false, __newindex = readOnly }
local shapeGone = function(shape) dropShape(run, shape) end
local function shape(...)
	sweep()
	local made = step(3, ...)
	return setmetatable({ [Shape] = made, [Held] = ffi.gc(ffi.cast("void *", made + 1), shapeGone) }, shapeMeta)
end

local steps = {}
-- shapes
function steps.strips(list, rounded) return shape(Step.Strips, rounded and 1 or 0, 0, listWith(list, "group road from to low high")) end
function steps.rings(list) return shape(Step.Rings, 0, 0, listWith(list, "group ring x y")) end
function steps.join(a, b) return shape(Step.Join, numberOf(a), numberOf(b)) end
function steps.cut(a, b) return shape(Step.Cut, numberOf(a), numberOf(b)) end
function steps.common(a, b) return shape(Step.Common, numberOf(a), numberOf(b)) end
function steps.round(a, radius)
	if type(radius) == "number" then return shape(Step.Round, numberOf(a), radius) end
	return shape(Step.Round, numberOf(a), 0, listWith(radius, "radius"))
end
function steps.simple(a, off) return shape(Step.Simple, numberOf(a), off) end
function steps.corners(a, out) return step(2, Step.Corners, numberOf(a), 0, listWith(out, "group ring x y")) end
function steps.edges(a, longest, out, lines)
	return step(2, Step.Edges, numberOf(a), longest, listWith(out, "group ax ay bx by"), lines and listWith(lines, "group ax ay az bx by bz half"))
end
function steps.outside(lines, a, off, out) return step(2, Step.Outside, numberOf(a), off, listWith(lines, "group ax ay bx by"), listWith(out, "group ax ay bx by")) end
function steps.inside(lines, a, off, out) return step(2, Step.Inside, numberOf(a), off, listWith(lines, "group ax ay bx by"), listWith(out, "group ax ay bx by")) end
function steps.triangles(a, longest, points, triangles, lines, inner)
	return step(2, Step.Triangles, numberOf(a), longest, listWith(points, "group x y z u v"), listWith(triangles, "a b c surface"),
		lines and listWith(lines, "group ax ay az bx by bz half"), inner and listWith(inner, "group x y"))
end
-- roads
function steps.meets(out, apart) return step(2, Step.Meets, apart, 0, listWith(out, "node road d x y z")) end
function steps.near(a, reach, out) return step(2, Step.Near, numberOf(a), reach, listWith(out, "group road from to")) end
function steps.along(list) return step(2, Step.Along, 0, 0, listWith(list, "road x y d across z")) end
function steps.rows(list) return step(2, Step.Rows, 0, 0, listWith(list, "road d x y z wx wy")) end
function steps.lengths(a, list, out) return step(2, Step.Lengths, numberOf(a), 0, listWith(list, "group road from to"), listOfFive(out)) end
function steps.middles(strips, out) return step(2, Step.Middles, 0, 0, listWith(strips, "group road from to low high"), listWith(out, "group ax ay az bx by bz half")) end
function steps.profile(out) return step(2, Step.Profile, 0, 0, listWith(out, "road section closed plain x0 y0 x1 y1 u0 u1")) end
-- lists
function steps.heights(points, lines) return step(2, Step.Heights, 0, 0, listWith(points, "group x y z u v"), listWith(lines, "group ax ay az bx by bz half")) end
function steps.pairs(points, reach, out) return step(2, Step.Pairs, reach, 0, listWith(points, "x y"), listWith(out, "a b")) end
-- what comes of it
function steps.surfaces(points, triangles, faces) return step(2, Step.Surfaces, 0, 0, listWith(points, "group x y z u v"), listWith(triangles, "a b c surface"), listWith(faces, "road material top raised")) end
function steps.cuts(list) return step(2, Step.Cuts, 0, 0, listWith(list, "road from to")) end
function steps.gaps(list) return step(2, Step.Gaps, 0, 0, listWith(list, "road from to side")) end
function steps.ends(list) return step(2, Step.Ends, 0, 0, listWith(list, "road last tx ty tz ux uy uz mx my")) end

local roads = List("deck0 deck1 decky wide0 wide1 high down from to")
roads[Handle].data, roads[Handle].count, roads[Handle].room = roadList.data, roadList.count, roadList.count
-- how many there are, whatever a script does to its list of them
local roadCount = roadList.count
function steps.row(road, distance)
	if type(road) ~= "number" or not (road >= 1 and road <= roadCount) then error("no such road", 2) end
	local row = ffi.new("Row")
	rowAt(run, road - 1, distance, ffi.cast("double *", row))
	return row
end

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
local env = { math = maths, List = List, steps = setmetatable({}, { __index = steps, __metatable = false, __newindex = readOnly }), roads = roads,
	type = type, error = error }
assert(loadstring(extend, "=extend"))(env, Handle, Shape)
for _, script in ipairs(scripts) do
	-- "t": never bytecode, which LuaJIT trusts
	local chunk, why = load(script[2], "=" .. script[1], "t", env)
	if not chunk then error(why, 0) end
	chunk()
end
for _, name in ipairs(functions) do env[name]() end

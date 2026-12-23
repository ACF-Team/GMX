-- The half of a recipe that looks at what's there and decides: shapes, roads and what comes of them
local api = ...
local ffi, kit, listWith, step, sweep, Handle, readOnly = api.ffi, api.kit, api.listWith, api.step, api.sweep, api.Handle, api.readOnly
local type, error, setmetatable, ipairs = type, error, setmetatable, ipairs
ffi.cdef[[
typedef void (*RowCall)(void *kit, uint32_t road, double distance, double *out);
typedef struct { double x, y, z, rx, ry, rz, ux, uy, uz, tx, ty, tz, scale; } Row;
]]
local calls = ffi.cast("void **", api.calls)
local rowAt, roadList = ffi.cast("RowCall", calls[0]), ffi.cast("List *", calls[1])

-- recipe/steps.h's Step, in its order
local Step = api.numbered {
	"Strips", "Rings", "Join", "Cut", "Common", "Round", "Simple", "Corners", "Edges", "Outside", "Inside", "Triangles",
	"Meets", "Near", "Along", "Rows", "Lengths", "Middles", "Profile",
	"Heights", "Pairs",
	"Surfaces", "Cuts", "Gaps", "Ends",
}

local Kind, Shape, Held = api.Kind, {}, {}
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
local shapeMeta = { __metatable = false, __newindex = readOnly }
local shapeGone = function(shape) api.dropShape(kit, shape) end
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

local roads = api.List("deck0 deck1 decky wide0 wide1 high down from to")
roads[Handle].data, roads[Handle].count, roads[Handle].room = roadList.data, roadList.count, roadList.count
-- how many there are, whatever a script does to its list of them
local roadCount = roadList.count
function steps.row(road, distance)
	if type(road) ~= "number" or not (road >= 1 and road <= roadCount) then error("no such road", 2) end
	local row = ffi.new("Row")
	rowAt(kit, road - 1, distance, ffi.cast("double *", row))
	return row
end

local env = { math = api.math, List = api.List, steps = api.fixed(steps), roads = roads, type = type, error = error }
api.extend(env, Handle, Shape)
-- functions: their names, called in order
return function(functions)
	for _, chunk in ipairs(api.chunks) do setfenv(chunk, env)() end
	for _, name in ipairs(functions) do env[name]() end
end

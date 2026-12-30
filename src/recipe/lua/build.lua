-- The half of a recipe that builds: outlines and triangles, from the lists a square of the map has
local api = ...
local ffi, kit, listWith, outWith, step, List = api.ffi, api.kit, api.listWith, api.outWith, api.step, api.List
local type, error, setmetatable, ipairs = type, error, setmetatable, ipairs
local bit = require("bit")
local band, bor, bxor, rshift, lshift, tobit = bit.band, bit.bor, bit.bxor, bit.rshift, bit.lshift, bit.tobit
local floor = math.floor

-- recipe/build_kit.h's Step, in its order
local Step = api.numbered { "Edges", "Offset", "Rectangles", "Lowest", "Under", "Faces", "Smooth", "Mesh", "LiquidAreas", "LiquidSurface", "LiquidDrops" }

local steps = {}
function steps.edges(corners, out) return step(2, Step.Edges, 0, 0, listWith(corners, "group x y"), outWith(out, "group ax ay bx by nx ny length index")) end
function steps.offset(corners, by, out) return step(2, Step.Offset, 0, 0, listWith(corners, "group x y"), listWith(by, "by"), outWith(out, "group x y")) end
function steps.rectangles(corners, out) return step(2, Step.Rectangles, 0, 0, listWith(corners, "group x y"), outWith(out, "group x y ax ay halflong halfshort area")) end
function steps.lowest(corners, planes, out) return step(2, Step.Lowest, 0, 0, listWith(corners, "group x y"), listWith(planes, "group x y c"), outWith(out, "group x y height px py last")) end
function steps.under(corners, beside, planes, out)
	return step(2, Step.Under, 0, 0, listWith(corners, "group x y"), listWith(beside, "group x y"), listWith(planes, "group x y c"), outWith(out, "group ax ay ah bx by bh cx cy ch dx dy dh nx ny"))
end
function steps.faces(faces, corners) return step(2, Step.Faces, 0, 0, listWith(faces, "material solid nx ny nz count"), listWith(corners, "x y z u v colour")) end
function steps.smooth(vertices, triangles) return step(2, Step.Smooth, 0, 0, outWith(vertices, "x y z nx ny nz u v colour place group smooth"), listWith(triangles, "a b c material solid")) end
function steps.liquidareas(bodies, rings, corners)
	return step(2, Step.LiquidAreas, 0, 0, listWith(bodies, "material under contents sea height depth low high flow blend model"), listWith(rings, "body count"), listWith(corners, "x y"))
end
function steps.liquidsurface(corners, triangles) return step(2, Step.LiquidSurface, 0, 0, listWith(corners, "x y z depth flowx flowy share otherheight"), listWith(triangles, "a b c body other way")) end
function steps.liquiddrops(drops, points) return step(2, Step.LiquidDrops, 0, 0, listWith(drops, "body count"), listWith(points, "x y z wayx wayy width depth speed")) end
function steps.mesh(vertices, triangles) return step(2, Step.Mesh, 0, 0, listWith(vertices, "x y z nx ny nz u v colour"), listWith(triangles, "a b c material solid")) end

-- whole numbers to 2^32 by one another, and what's left of it over 2^32: in halves, a double holds those
local function times(a, b) return tobit(band(a, 0xFFFF) * b % 4294967296 + band(rshift(a, 16) * b % 4294967296, 0xFFFF) * 65536) end
-- a whole number under 2^32 picked by two others
local function random(seed, n)
	if type(seed) ~= "number" or type(n) ~= "number" then error("takes two numbers", 2) end
	local a = bxor(tobit(seed % 4294967296), times(n % 4294967296, 0x9E3779B9))
	a = bxor(a, rshift(a, 16)) % 4294967296
	a = times(a, 0x85EBCA6B)
	return bxor(a, rshift(a, 13)) % 4294967296
end
-- a colour, 0xAARRGGBB, less bright or by another
local function shade(colour, by)
	return bor(0xFF000000, lshift(floor(band(rshift(colour, 16), 255) * by), 16), lshift(floor(band(rshift(colour, 8), 255) * by), 8), floor(band(colour, 255) * by)) % 4294967296
end
local function tint(a, b)
	local out = 0xFF000000
	for shift = 0, 16, 8 do out = bor(out, lshift(floor(band(rshift(a, shift), 255) * band(rshift(b, shift), 255) / 255), shift)) end
	return out % 4294967296
end

-- lists: the names and fields of the shared lists, then of a square's. lists its own have more than it writes to
ffi.cdef[[ typedef struct { List *shared[32], *given[32]; uint32_t shared_count, given_count; } Lists; ]]
local lists = ffi.cast("Lists *", ffi.cast("void **", api.calls)[0])
local stepTable, shared = api.fixed(steps), nil
local function named(from, count, names)
	local out = {}
	for i = 1, count do
		local list = from[i - 1]
		out[names[i][1]] = api.wrap(list, api.kindOf(names[i][2], true))
	end
	return out
end
-- shared once, a square's each time. detail -1: what's made once for the whole map. Everything runs from the start for each square: nothing it did before can matter
return function(sharedNames, givenNames, detail, finest)
	if not shared then shared = api.fixed(named(lists.shared, lists.shared_count, sharedNames)) end
	local env = { math = api.math, List = List, steps = stepTable, random = random, shade = shade, tint = tint, type = type, error = error }
	api.extend(env, api.Handle)
	for _, chunk in ipairs(api.chunks) do setfenv(chunk, env)() end
	if detail < 0 then
		if env.Whole then env.Whole(shared) end
		return
	end
	env.Build(named(lists.given, lists.given_count, givenNames), shared, detail, finest)
end

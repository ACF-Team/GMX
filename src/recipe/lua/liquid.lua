-- Liquids: lakes and seas by their outlines, rivers by lines across them
-- shared.bodies, shared.rings with their corners in turn, shared.rivers. given.stretches with their rows in turn: a stretch ends
-- with the row the next one starts with
local sincos, pi = math.sincos, math.pi

-- once for the whole map
function Whole(shared) steps.liquidareas(shared.bodies, shared.rings, shared.corners) end

-- it falls from one row to the next where that's steeper than 45 degrees and this far
local Fall = 47.9
local function falls(a, b)
	local x, y, z = b.x - a.x, b.y - a.y, a.z - b.z
	return z >= Fall and z * z >= 0.98 * (x * x + y * y)
end

-- detail: 2 is far off
function Build(given, shared, detail)
	local rows = given.rows
	if rows:count() == 0 then return end
	local corners, triangles = List "x y z depth flowx flowy share otherheight", List "a b c body other way"
	local drops, points = List "body count", List "x y z wayx wayy width depth speed"
	local sides = detail == 2 and 1 or 2
	local first = 0
	for s = 1, given.stretches:count() do
		local stretch = given.stretches:get(s)
		local body = shared.rivers:get(stretch.river).body
		local flow = shared.bodies:get(body).flow
		-- the first corner of the row before, 0 where there's nothing to go on from
		local before, falling = 0, 0
		for i = first + 1, first + stretch.count do
			local row = rows:get(i)
			local y, x = sincos(row.turn * pi / 32768)
			local speed = flow * row.speed
			local at = corners:count() + 1
			for side = -sides, sides do
				local across = side / sides
				local out = across * row.width * 0.5
				-- slower by the banks
				local fast = speed * (1 - 0.75 * across * across)
				corners:add(row.x + y * out, row.y - x * out, row.z, row.depth, x * fast, y * fast, 0, 0)
			end
			if before > 0 then
				for k = 0, 2 * sides - 1 do
					triangles:add(before + k, at + k, at + k + 1, body, 0, 0)
					triangles:add(before + k, at + k + 1, before + k + 1, body, 0, 0)
				end
			end
			before = at
			local drop = i < first + stretch.count and falls(row, rows:get(i + 1))
			if drop or falling > 0 then
				if falling == 0 then drops:add(body, 0) end
				falling = falling + 1
				points:add(row.x, row.y, row.z, x, y, row.width, row.depth, speed)
				drops:get(drops:count()).count = falling
				if drop then before = 0 else falling = 0 end
			end
		end
		first = first + stretch.count
	end
	steps.liquidsurface(corners, triangles)
	steps.liquiddrops(drops, points)
end

-- Surfaces as they were worked out: flat pieces in fans, walls down from an edge, and what's neither
-- shared.materials, given.points, given.mappings, given.pieces with their fans, walls and loose corners in turn
local Flat, Wall, Loose = 0, 1, 2
local White = 4294967295
local Facing = 0.866		-- walls within 30 degrees of each other are shaded as one
local Upwards = 0.7
local sqrt = math.sqrt

-- detail: 2 is far off, what faces up is all there is then
function Build(given, shared, detail)
	local points, pieces, fans, corners, walls, loose, mappings = given.points, given.pieces, given.fans, given.corners, given.walls, given.loose, given.mappings
	local materials, far = shared.materials, detail == 2
	local vertices, triangles = List "x y z nx ny nz u v colour place group smooth", List "a b c material solid"
	-- what faces up is shaded as one and apart from the rest: a point is another place for that
	local apart = points:count()
	local function vertex(point, u, v, place, group, smooth)
		local p = points:get(point)
		return vertices:add(p.x, p.y, p.z, 0, 0, 1, u, v, White, place, group, smooth)
	end
	-- a point's vertex in the piece being made
	local made = List "at piece"
	for i = 1, points:count() do made:add(0, 0) end

	local group, fan, corner, wall, one = 0, 0, 0, 0, 0
	for i = 1, pieces:count() do
		local piece = pieces:get(i)
		if piece.fresh == 1 then group = group + 1 end
		local material, m = materials:get(piece.material).material, mappings:get(piece.mapping)
		if piece.kind == Flat then
			for f = fan + 1, fan + piece.count do
				local count, a, b = fans:get(f).count, 0, 0
				for k = 1, count do
					local point = corners:get(corner + k).point
					local had = made:get(point)
					if had.piece ~= i then
						local p = points:get(point)
						had.at, had.piece = vertex(point, m.ux * p.x + m.uy * p.y + piece.u, m.vx * p.x + m.vy * p.y + piece.v, point, group, 0), i
					end
					if k == 1 then a = had.at
					else
						if k > 2 then triangles:add(a, b, had.at, material, piece.solid) end
						b = had.at
					end
				end
				corner = corner + count
			end
			fan = fan + piece.count
		elseif piece.kind == Wall then
			for k = wall + 1, far and wall or wall + piece.count do
				local w = walls:get(k)
				local a, b = points:get(w.a), points:get(w.b)
				local long = sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y))
				local rise, u0, u1 = b.z - a.z, piece.u, piece.u + long * m.ux
				-- one too short to see has no say in how the others are shaded
				local smooth = long > 0.5 and Facing or 2
				local A = vertex(w.a, u0, piece.v, w.a + apart, group, smooth)
				local B = vertex(w.b, u1, piece.v + rise * m.vx, w.b + apart, group, smooth)
				local C = vertices:add(b.x, b.y, b.z - w.down - w.more, 0, 0, 1, u1, piece.v + (rise - w.down - w.more) * m.vx, White, w.b + apart, group, smooth)
				local D = vertices:add(a.x, a.y, a.z - w.down, 0, 0, 1, u0, piece.v - w.down * m.vx, White, w.a + apart, group, smooth)
				if w.turned == 1 then
					triangles:add(A, C, B, material, piece.solid)
					triangles:add(A, D, C, material, piece.solid)
				else
					triangles:add(A, B, C, material, piece.solid)
					triangles:add(A, C, D, material, piece.solid)
				end
			end
			wall = wall + piece.count
		else
			for k = one + 1, one + piece.count - 2, 3 do
				local p, q, r = loose:get(k), loose:get(k + 1), loose:get(k + 2)
				local a, b, c = points:get(p.point), points:get(q.point), points:get(r.point)
				local ex, ey, ez, fx, fy, fz = c.x - a.x, c.y - a.y, c.z - a.z, b.x - a.x, b.y - a.y, b.z - a.z
				local nx, ny, nz = ey * fz - ez * fy, ez * fx - ex * fz, ex * fy - ey * fx
				local up = nz > Upwards * sqrt(nx * nx + ny * ny + nz * nz)
				if up or not far then
					local off, smooth = up and 0 or apart, up and 0 or Facing
					triangles:add(vertex(p.point, p.u, p.v, p.point + off, group, smooth), vertex(q.point, q.u, q.v, q.point + off, group, smooth),
						vertex(r.point, r.u, r.v, r.point + off, group, smooth), material, piece.solid)
				end
			end
			one = one + piece.count
		end
	end
	steps.smooth(vertices, triangles)
	steps.mesh(vertices, triangles)
end

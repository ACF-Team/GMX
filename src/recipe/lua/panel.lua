-- Flat things with pictures on them, as a sign and its letters: rectangles on planes
-- shared.materials, given.planes with their quads in turn: from the plane's own place along its right and up
local White = 4294967295

local faces, at = List "material solid nx ny nz count", List "x y z u v colour"
local function corner(p, x, y, u, v) at:add(p.x + p.rx * x + p.ux * y, p.y + p.ry * x + p.uy * y, p.z + p.rz * x + p.uz * y, u, v, White) end

function Build(given, shared)
	local planes, quads, materials, first = given.planes, given.quads, shared.materials, 0
	for i = 1, planes:count() do
		local p = planes:get(i)
		local material = materials:get(p.material).material
		local nx, ny, nz = p.ry * p.uz - p.rz * p.uy, p.rz * p.ux - p.rx * p.uz, p.rx * p.uy - p.ry * p.ux
		for k = first + 1, first + p.count do
			local q = quads:get(k)
			faces:add(material, 0, nx, ny, nz, 4)
			corner(p, q.left, q.top, q.u0, q.v0)
			corner(p, q.right, q.top, q.u1, q.v0)
			corner(p, q.right, q.bottom, q.u1, q.v1)
			corner(p, q.left, q.bottom, q.u0, q.v1)
		end
		first = first + p.count
	end
	steps.faces(faces, at)
end

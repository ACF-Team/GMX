-- Buildings from their outlines: walls with their style's windows fitted to them, and a flat roof with a parapet or a
-- pitched one, the hip or gable over the smallest rectangle round the outline, cut to it
-- shared.styles, shared.tints, given.buildings with their corners in given.corners, given.boxes for far off
local Flat, Gabled, Hipped = 0, 1, 2
local White = 4294967295
local Plain = 2				-- texels in from a wall texture's top left corner, which has no window
local Big, Tall = 12, 25		-- half as long as this many of the finest there or as tall it keeps its outline where the rest are boxes
local floor, max, min, sqrt = math.floor, math.max, math.min, math.sqrt

-- a colour with another alpha, 0 to 255. A window's lit or dark by its texture's glow mask, and by its wall's number there
local function numbered(colour, number) return colour % 16777216 + number * 16777216 end

local faces, at = List "material solid nx ny nz count", List "x y z u v colour"

local function wall(material, e, bottom, top, u0, u1, v0, v1, low, high)
	if top - bottom < 0.5 then return end
	faces:add(material, 1, e.nx, e.ny, 0, 4)
	at:add(e.ax, e.ay, top, u0, v0, high)
	at:add(e.bx, e.by, top, u1, v0, high)
	at:add(e.bx, e.by, bottom, u1, v1, low)
	at:add(e.ax, e.ay, bottom, u0, v1, low)
end

-- a wall's windows, the ground floor's its own
local function windows(b, s, e, colour)
	local high = max(b.eave - b.floor, 16)
	local storeys = max(1, floor(high / max(s.storeyheight, 16) + 0.5))
	local bay = max(s.baywidth, 16)
	local bays = max(1, floor(e.length / bay + 0.5))
	if e.length < bay * 0.6 then bays = 0 end
	local pick, some, from, dark = random(b.seed, e.index), bays > 0 and 1 or 0, b.floor, shade(colour, 0.72)
	local low, number = storeys > 3 and colour or dark, floor(pick / 16777216)
	if s.shop >= 0 then
		local u = pick % s.shoptiles * s.shopu * some + Plain * (1 - some)
		wall(s.shop, e, from, from + high / storeys, u, u + bays * s.shopu, Plain - Plain * some, s.shopv * some + Plain * (1 - some), numbered(dark, number), numbered(colour, number))
		from, storeys, low = from + high / storeys, storeys - 1, colour
	end
	local u = pick % s.walltiles * s.wallu * some + Plain * (1 - some)
	wall(s.wall, e, from, b.eave, u, u + bays * s.wallu, Plain - Plain * some, storeys * s.wallv * some + Plain * (1 - some), numbered(low, number), numbered(colour, number))
end

local function colourOf(b, s, tints)
	if s.tintcount == 0 then return White end
	return tints:get(s.tintfirst + b.seed % s.tintcount).colour
end

-- full: as it is near, else without its eaves and its parapet's inside. wanted: which of them, all without it
local function outlined(given, shared, full, wanted)
	local buildings, styles, tints = given.buildings, shared.styles, shared.tints
	local corners, colours, first = List "group x y", List "colour", 0
	for i = 1, buildings:count() do
		local b = buildings:get(i)
		local use = not wanted or wanted:get(i).yes == 1
		for k = 1, b.count do
			local c = given.corners:get(first + k)
			if use then corners:add(i, c.x, c.y) end
		end
		first = first + b.count
		colours:add(colourOf(b, styles:get(b.style), tints))
	end

	-- the roofs' planes: how far in from each side of the rectangle, and no higher than the style's roofs rise
	local boxes, planes, out, inward = List "group x y ax ay halflong halfshort area", List "group x y c", List "by", List "by"
	steps.rectangles(corners, boxes)
	for i = 1, buildings:count() do out:add(0) inward:add(0) end
	for k = 1, boxes:count() do
		local r = boxes:get(k)
		local i = r.group
		local b = buildings:get(i)
		local s = styles:get(b.style)
		if b.roof ~= Flat then
			local across = r.x * -r.ay + r.y * r.ax
			planes:add(i, r.ay, -r.ax, r.halfshort + across)
			planes:add(i, -r.ay, r.ax, r.halfshort - across)
			if b.roof == Hipped then
				local along = r.x * r.ax + r.y * r.ay
				planes:add(i, -r.ax, -r.ay, r.halflong + along)
				planes:add(i, r.ax, r.ay, r.halflong - along)
			end
			planes:add(i, 0, 0, s.roofrise / max(s.pitch, 0.01))
			if full then out:get(i).by = s.overhang end
		elseif full and s.parapet >= 1 then
			inward:get(i).by = -s.parapetwidth
		end
	end

	-- walls, down to the ground where it slopes away and up round a flat roof
	local edges = List "group ax ay bx by nx ny length index"
	steps.edges(corners, edges)
	for k = 1, edges:count() do
		local e = edges:get(k)
		if e.length >= 0.5 then
			local b, colour = buildings:get(e.group), colours:get(e.group).colour
			windows(b, styles:get(b.style), e, colour)
		end
	end
	for k = 1, edges:count() do
		local e = edges:get(k)
		if e.length >= 0.5 then
			local b, colour = buildings:get(e.group), colours:get(e.group).colour
			local s, dark = styles:get(b.style), shade(colour, 0.72)
			wall(s.wall, e, b.ground, b.floor, Plain, Plain, Plain, Plain, dark, dark)
			if b.roof == Flat then wall(s.wall, e, b.eave, b.eave + s.parapet, Plain, Plain, Plain, Plain, colour, colour) end
		end
	end

	-- roofs
	local wider, pieces = List "group x y", List "group x y height px py last"
	steps.offset(corners, out, wider)
	steps.lowest(wider, planes, pieces)
	local count = 0
	for k = 1, pieces:count() do
		local c = pieces:get(k)
		local b = buildings:get(c.group)
		local s = styles:get(b.style)
		local colour, scale = shade(White, 0.8 + 0.2 * (random(b.seed, 77) % 256) / 255), 1 / max(s.roofscale, 0.01)
		count = count + 1
		if b.roof == Flat then
			at:add(c.x, c.y, full and b.eave or b.eave + s.parapet, c.x * scale, -c.y * scale, colour)
			if c.last == 1 then faces:add(s.roofflat, 1, 0, 0, 1, count) count = 0 end
		else
			local pitch = max(s.pitch, 0.01)
			local slant = sqrt(1 + pitch * pitch)
			local u, v, nz = c.y * c.px - c.x * c.py, -c.height * slant, 1 / slant
			if c.px == 0 and c.py == 0 then u, v, nz = c.x, -c.y, 1 end
			at:add(c.x, c.y, b.eave + c.height * pitch, u * scale, v * scale, colour)
			if c.last == 1 then faces:add(s.roofpitched, 1, -pitch * c.px / slant, -pitch * c.py / slant, nz, count) count = 0 end
		end
	end

	-- the walls on up to a pitched roof, and its underside past them
	local under = List "group ax ay ah bx by bh cx cy ch dx dy dh nx ny"
	steps.under(corners, wider, planes, under)
	for k = 1, under:count() do
		local e = under:get(k)
		local b, colour = buildings:get(e.group), colours:get(e.group).colour
		local s = styles:get(b.style)
		local pitch, eave = max(s.pitch, 0.01), b.eave
		local za, zb = max(e.ah * pitch, 0), max(e.bh * pitch, 0)
		if za > 0.5 or zb > 0.5 then
			faces:add(s.wall, 1, e.nx, e.ny, 0, (za > 0.5 and zb > 0.5) and 4 or 3)
			if za > 0.5 then at:add(e.ax, e.ay, eave + za, Plain, Plain, colour) end
			if zb > 0.5 then at:add(e.bx, e.by, eave + zb, Plain, Plain, colour) end
			at:add(e.bx, e.by, eave, Plain, Plain, colour)
			at:add(e.ax, e.ay, eave, Plain, Plain, colour)
		end
		if full and s.overhang > 0 then
			local dim = shade(White, 0.7)
			faces:add(s.wall, 0, 0, 0, -1, 4)
			at:add(e.ax, e.ay, eave + za, Plain, Plain, dim)
			at:add(e.bx, e.by, eave + zb, Plain, Plain, dim)
			at:add(e.cx, e.cy, eave + e.ch * pitch, Plain, Plain, dim)
			at:add(e.dx, e.dy, eave + e.dh * pitch, Plain, Plain, dim)
		end
	end
	if not full then return end

	-- a parapet's top and its inside
	local inner, insides = List "group x y", List "group ax ay bx by nx ny length index"
	steps.offset(corners, inward, inner)
	steps.edges(inner, insides)
	for k = 1, insides:count() do
		local e, o = insides:get(k), edges:get(k)
		local b, colour = buildings:get(o.group), colours:get(o.group).colour
		local s = styles:get(b.style)
		if b.roof == Flat and s.parapet >= 1 then
			local top, dark = b.eave + s.parapet, shade(colour, 0.72)
			faces:add(s.wall, 0, 0, 0, 1, 4)
			at:add(o.ax, o.ay, top, Plain, Plain, colour)
			at:add(o.bx, o.by, top, Plain, Plain, colour)
			at:add(e.bx, e.by, top, Plain, Plain, colour)
			at:add(e.ax, e.ay, top, Plain, Plain, colour)
			faces:add(s.wall, 1, -o.nx, -o.ny, 0, 4)
			at:add(e.ax, e.ay, top, Plain, Plain, colour)
			at:add(e.bx, e.by, top, Plain, Plain, colour)
			at:add(e.bx, e.by, b.eave, Plain, Plain, dark)
			at:add(e.ax, e.ay, b.eave, Plain, Plain, dark)
		end
	end
end

-- how many eighths of a doubling that many times is
local function eighths(times)
	local count = 0
	while times > 1.0443 do count, times = count + 1, times / 1.0905077 end
	return count
end

-- What a box's wall glows like from far off, in place of its texels: whose windows it has, how much of it is those, and in
-- its colour's alpha how much of them the ground floor's. above: how much brighter it is seen from above, where the walls it
-- stands for besides its own would show
local function glow(s, long, high, share, above, colour)
	if long < max(s.baywidth, 16) * 0.6 or s.wall > 4094 or s.shop > 4094 then return 0, 0, colour end
	local ground = s.shop >= 0 and 1 / max(1, floor(high / max(s.storeyheight, 16) + 0.5)) or 0
	return s.wall + 1 + (s.shop + 1) * 4096, share + 2 * above, numbered(colour, floor(ground * 255 + 0.5))
end

-- a box: its middle, the way it goes, half its sides and its heights
local function put(x, y, ax, ay, x0, y0, z, colour) at:add(x + ax * x0 - ay * y0, y + ay * x0 + ax * y0, z, 0, 0, colour) end
local function side(material, x, y, ax, ay, nx, ny, x0, y0, x1, y1, low, high, u, v, colour)
	faces:add(material, 0, nx, ny, 0, 4)
	at:add(x + ax * x0 - ay * y0, y + ay * x0 + ax * y0, high, u, v, colour)
	at:add(x + ax * x1 - ay * y1, y + ay * x1 + ax * y1, high, u, v, colour)
	at:add(x + ax * x1 - ay * y1, y + ay * x1 + ax * y1, low, u, v, colour)
	at:add(x + ax * x0 - ay * y0, y + ay * x0 + ax * y0, low, u, v, colour)
end
local function box(s, x, y, ax, ay, long, short, low, floors, high, rise, above, colour, roof)
	local material, share = s.flat, (high - floors) / max(high - low, 1)
	local u, v, own = glow(s, long * 2, high - floors, share, above, colour)
	side(material, x, y, ax, ay, ay, -ax, -long, -short, long, -short, low, high, u, v, own)
	side(material, x, y, ax, ay, -ay, ax, long, short, -long, short, low, high, u, v, own)
	u, v, own = glow(s, short * 2, high - floors, share, above, colour)
	side(material, x, y, ax, ay, ax, ay, long, -short, long, short, low, high, u, v, own)
	side(material, x, y, ax, ay, -ax, -ay, -long, short, -long, -short, low, high, u, v, own)
	if rise <= 0 then
		faces:add(material, 0, 0, 0, 1, 4)
		put(x, y, ax, ay, -long, short, high, roof)
		put(x, y, ax, ay, long, short, high, roof)
		put(x, y, ax, ay, long, -short, high, roof)
		put(x, y, ax, ay, -long, -short, high, roof)
		return
	end
	-- two slopes to a ridge along it, their ends in with it
	local ridge, slant, top = max(long - short, 0), sqrt(short * short + rise * rise), high + rise
	local up, out = short / slant, rise / slant
	faces:add(material, 0, ay * out, -ax * out, up, 4)
	put(x, y, ax, ay, -ridge, 0, top, roof)
	put(x, y, ax, ay, ridge, 0, top, roof)
	put(x, y, ax, ay, long, -short, high, roof)
	put(x, y, ax, ay, -long, -short, high, roof)
	faces:add(material, 0, -ay * out, ax * out, up, 4)
	put(x, y, ax, ay, ridge, 0, top, roof)
	put(x, y, ax, ay, -ridge, 0, top, roof)
	put(x, y, ax, ay, -long, short, high, roof)
	put(x, y, ax, ay, long, short, high, roof)
	faces:add(material, 0, ax * out, ay * out, up, 3)
	put(x, y, ax, ay, ridge, 0, top, roof)
	put(x, y, ax, ay, long, short, high, roof)
	put(x, y, ax, ay, long, -short, high, roof)
	faces:add(material, 0, -ax * out, -ay * out, up, 3)
	put(x, y, ax, ay, -ridge, 0, top, roof)
	put(x, y, ax, ay, -long, -short, high, roof)
	put(x, y, ax, ay, -long, short, high, roof)
end

-- the big ones' walls and roofs, the rest as boxes that cover as much ground
local function boxed(given, shared, finest)
	local buildings, styles, tints = given.buildings, shared.styles, shared.tints
	local corners, boxes, big, around, some, first = List "group x y", List "group x y ax ay halflong halfshort area", List "yes", List "length", false, 0
	for i = 1, buildings:count() do
		local b = buildings:get(i)
		local last, length = given.corners:get(first + b.count), 0
		local x, y = last.x, last.y
		for k = 1, b.count do
			local c = given.corners:get(first + k)
			length = length + sqrt((c.x - x) * (c.x - x) + (c.y - y) * (c.y - y))
			x, y = c.x, c.y
			corners:add(i, x, y)
		end
		first = first + b.count
		big:add(0)
		around:add(length)
	end
	steps.rectangles(corners, boxes)
	for k = 1, boxes:count() do
		local r = boxes:get(k)
		local b = buildings:get(r.group)
		local s = styles:get(b.style)
		if r.halflong > max(finest, 59) * Big or b.eave - b.ground > max(finest, 59) * Tall then big:get(r.group).yes, some = 1, true
		else
			local by = sqrt(min(max(r.area / max(r.halflong * r.halfshort * 4, 1), 0.1), 1))
			local long, short = r.halflong * by, r.halfshort * by
			local pitched = b.roof ~= Flat
			box(s, r.x, r.y, r.ax, r.ay, long, short, b.ground, b.floor, b.eave, pitched and min(short * s.pitch, s.roofrise) or 0,
				eighths(around:get(r.group).length / max((long + short) * 4, 1)), tint(s.wallcolour, colourOf(b, s, tints)),
				pitched and s.pitchedcolour or s.flatcolour)
		end
	end
	if some then outlined(given, shared, false, big) end
end

-- where one's a pixel or two: its walls share their corners, which face outwards, under a flat roof
local function tiny(boxes, styles, tints, finest)
	local vertices, triangles = List "x y z nx ny nz u v colour", List "a b c material solid"
	local material = styles:get(1).flat
	-- a square has only their colour, which says whose they are
	local whose = {}
	for i = 1, styles:count() do
		local s = styles:get(i)
		for t = 0, max(s.tintcount, 1) - 1 do whose[tint(s.wallcolour, s.tintcount == 0 and White or tints:get(s.tintfirst + t).colour)] = i end
	end
	-- gmxbsp makes the small ones this many times as wide and leaves out as many as that covers the ground of
	local times = max(finest * 0.006, sqrt(2))
	local above = eighths(times * times)
	for i = 1, boxes:count() do
		local b = boxes:get(i)
		local u, v, wall = 0, 0, b.wall
		if whose[wall] then
			local small = b.halflong <= 1000 * times and b.height < 2100 * times
			u, v, wall = glow(styles:get(whose[wall]), b.halflong * 2, b.height, 1, small and above or 0, wall)
		end
		local ay, ax = math.sincos(b.turn * math.pi / 256)
		local low, top = b.bottom, b.bottom + b.height + b.rise * 0.5
		local first = vertices:count()
		for ring = 0, 2 do
			for k = 0, 3 do
				local sx, sy = (k == 1 or k == 2) and 1 or -1, k >= 2 and 1 or -1
				local x, y = sx * b.halflong, sy * b.halfshort
				local nx, ny, nz = (ax * sx - ay * sy) * 0.7071068, (ay * sx + ax * sy) * 0.7071068, 0
				if ring == 2 then nx, ny, nz = 0, 0, 1 end
				vertices:add(b.x + ax * x - ay * y, b.y + ay * x + ax * y, ring == 0 and low or top, nx, ny, nz, ring == 2 and 0 or u, ring == 2 and 0 or v, ring == 2 and b.roof or wall)
			end
		end
		for k = 1, 4 do
			local after = k % 4 + 1
			triangles:add(first + 4 + k, first + 4 + after, first + after, material, 0)
			triangles:add(first + 4 + k, first + after, first + k, material, 0)
		end
		triangles:add(first + 12, first + 11, first + 10, material, 0)
		triangles:add(first + 12, first + 10, first + 9, material, 0)
	end
	steps.mesh(vertices, triangles)
end

-- detail: 0 near, 1 a little way off, 2 further. finest: how small a thing can be and be seen there
function Build(given, shared, detail, finest)
	if given.boxes:count() > 0 then tiny(given.boxes, shared.styles, shared.tints, finest) end
	if given.buildings:count() == 0 then return end
	if detail == 2 then boxed(given, shared, finest) else outlined(given, shared, detail == 0) end
	steps.faces(faces, at)
end

-- Where roads meet they stop at a pad: their decks as one shape with its corners rounded, and sidewalks along what's left
-- of theirs. A small road without sidewalks joins the side of a bigger one, whose sidewalk comes down to it
local Nearly = 0.5			-- how far off an edge can be for fewer points
-- a corner's radius, the widest road's there
Setting("corner", 96, 0, 1024)
-- and where there are no sidewalks
local Square = 12
Setting("barecorner", Square, 0, 1024)
-- how long a sidewalk takes to come down to a driveway
Setting("slope", 72, 0, 1024)
local PadEnd, PadRoom = 8, 96	-- how far a pad goes on past what it's for, and how near two are to be one
local Longest = 4096
local floor, max, min, abs, sqrt, pi = math.floor, math.max, math.min, math.abs, math.sqrt, math.pi

-- a stretch in pieces from one multiple of size to the next: the same wherever it starts, as the next square of the map
-- can see it start somewhere else
function InPieces(from, to, size, fn)
	while to > from do
		local on = min((floor(from / size + 1e-6) + 1) * size, to)
		if on <= from or to - on < size * 0.01 then on = to end
		fn(from, on)
		from = on
	end
end

local function walk(r, side) if r.high >= 24 then return 0 end return side < 0 and r.wide0 or r.wide1 end
local function walked(r) return walk(r, -1) > 0 or walk(r, 1) > 0 end
local function cornerOf(r) return walked(r) and r.corner or max(r.corner, r.barecorner) end
local function half(r) return (r.deck1 - r.deck0) * 0.5 end
local function unit(x, y) local l = sqrt(x * x + y * y) if l < 1e-6 then return 1, 0 end return x / l, y / l end

local meets, arms, nodes
-- a node's arms, a way out along a road each
local function findArms()
	meets = List "node road d x y z"
	local count = steps.meets(meets, 64)
	arms = List "node road way d limit wx wy half out side reached"
	nodes = List "first last x y z kind a b group corner barecorner"
	for n = 1, count do nodes:add(0, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0) end
	for i = 1, meets:count() do
		local m = meets:get(i)
		local r, n = roads:get(m.road), nodes:get(m.node)
		if n.first == 0 then n.first, n.x, n.y, n.z = arms:count() + 1, m.x, m.y, steps.row(m.road, m.d).z end
		for way = -1, 1, 2 do
			local limit = way < 0 and m.d - r.from or r.to - m.d
			if limit > 1 then
				local a, b = steps.row(m.road, m.d), steps.row(m.road, m.d + way * min(300, limit))
				local wx, wy = unit(b.x - a.x, b.y - a.y)
				arms:add(m.node, m.road, way, m.d, limit, wx, wy, half(r), 0, 0, 0)
			end
		end
		n.last = arms:count()
	end
	for i = 1, count do
		local n, widest = nodes:get(i), 0
		for j = n.first, n.last do
			local p = arms:get(j)
			if p.half > widest then
				local r = roads:get(p.road)
				n.corner, n.barecorner, widest = r.corner, r.barecorner, p.half
			end
		end
	end
end

-- one road's end on another's, straight on and as wide: they meet edge to edge, in one frame
local ends = List "road last tx ty tz ux uy uz mx my"
local function straight(n, make)
	if n.last - n.first ~= 1 then return false end
	local p, q = arms:get(n.first), arms:get(n.last)
	if p.road == q.road or p.d + p.way * p.limit == p.d then return false end
	local a, b = roads:get(p.road), roads:get(q.road)
	local b0, b1 = b.deck0, b.deck1
	if p.way == q.way then b0, b1 = -b.deck1, -b.deck0 end
	if abs(a.deck0 - b0) > 1 or abs(a.deck1 - b1) > 1 then return false end
	local u, v = steps.row(p.road, p.d), steps.row(q.road, q.d)
	if abs(u.z - v.z) > 1 then return false end
	local ux, uy = unit(u.tx * p.way, u.ty * p.way)
	local vx, vy = unit(v.tx * q.way, v.ty * q.way)
	if ux * vx + uy * vy > -0.9 then return false end
	if not make then return true end
	local tx, ty = unit(vx - ux, vy - uy)
	-- across is level, up is the middle of theirs
	local rx, ry = ty, -tx
	local x, y, z = u.ux + v.ux, u.uy + v.uy, u.uz + v.uz
	local off = x * rx + y * ry
	x, y = x - rx * off, y - ry * off
	local l = sqrt(x * x + y * y + z * z)
	x, y, z = x / l, y / l, z / l
	-- along: up crossed with across
	local ax, ay, az = y * 0 - z * ry, z * rx - x * 0, x * ry - y * rx
	local move = (x * tx + y * ty) * (a.decky - b.decky)
	ends:add(p.road, p.way < 0 and 1 or 0, -ax * p.way, -ay * p.way, -az * p.way, x, y, z, 0, 0)
	ends:add(q.road, q.way < 0 and 1 or 0, ax * q.way, ay * q.way, az * q.way, x, y, z, tx * move, ty * move)
	return true
end

-- straight on into one of another width with no sidewalks: left to taper
local function tapers(n)
	if n.last - n.first ~= 1 then return false end
	local p, q = arms:get(n.first), arms:get(n.last)
	if p.road == q.road or walked(roads:get(p.road)) or walked(roads:get(q.road)) then return false end
	local u, v = steps.row(p.road, p.d), steps.row(q.road, q.d)
	local ux, uy = unit(u.tx * p.way, u.ty * p.way)
	local vx, vy = unit(v.tx * q.way, v.ty * q.way)
	return ux * vx + uy * vy < -0.96 and abs(u.z - v.z) < 1
end

local Nothing, Pad, Side, Straight = 0, 1, 2, 3
-- a small road joining the side of a bigger one: the bigger one's two arms go in a and b
local function joinsSide(n)
	local best, a, b = 0, 0, 0
	for i = n.first, n.last do
		local p = arms:get(i)
		for j = i + 1, n.last do
			local q = arms:get(j)
			local both = p.half + q.half + ((walked(roads:get(p.road)) and walked(roads:get(q.road))) and 1e6 or 0)
			if both > best and p.wx * q.wx + p.wy * q.wy < -0.94 then best, a, b = both, i, j end
		end
	end
	if a == 0 then return false end
	local p, q = arms:get(a), arms:get(b)
	local r, s = roads:get(p.road), roads:get(q.road)
	local bare = not walked(r)
	-- there's no room for round corners at a side
	if bare and n.barecorner > Square then return false end
	if walked(s) == bare or p.road == q.road and p.d ~= q.d then return false end
	-- as wide on both sides of it, or without sidewalks: that tapers
	if not bare and (abs(p.half - q.half) > 1 or p.road ~= q.road and p.way == q.way) then return false end
	local least = min(p.half, q.half)
	for i = n.first, n.last do
		if i ~= a and i ~= b then
			local o = arms:get(i)
			if walked(roads:get(o.road)) or (bare and o.half > least - 1) or o.half > least + 1 then return false end
			-- one at a slant can't cross a sidewalk
			if not bare and abs(o.wx * p.wx + o.wy * p.wy) > 0.85 then return false end
		end
	end
	n.a, n.b = a, b
	return true
end

-- how far each arm goes until it's clear of the others, which are beside(road, side, node) wider than their decks
local function reach(wanted, against, beside, set)
	local mine, theirs = List "group road from to low high", List "group road from to low high"
	for i = 1, arms:count() do
		local p = arms:get(i)
		local n = nodes:get(p.node)
		if wanted(n, i) then
			-- one that comes back here goes half way round
			local most = Longest
			for k = n.first, n.last do
				local q = arms:get(k)
				if q.road == p.road and q.d ~= p.d then most = min(most, abs(q.d - p.d) * 0.5) end
			end
			local r, to = roads:get(p.road), p.d + p.way * min(p.limit, most)
			mine:add(i, p.road, min(p.d, to), max(p.d, to), r.deck0 - beside(r, -1, n), r.deck1 + beside(r, 1, n))
			for j = n.first, n.last do
				local q = arms:get(j)
				-- its own other half as well where it turns back
				if j ~= i and (q.road ~= p.road or q.d ~= p.d or p.wx * q.wx + p.wy * q.wy > -0.5) and against(n, j) then
					local s, far = roads:get(q.road), q.d + q.way * min(q.limit, q.road == p.road and most or Longest)
					theirs:add(i, q.road, min(q.d, far), max(q.d, far), s.deck0 - beside(s, -1, n), s.deck1 + beside(s, 1, n))
				end
			end
		end
	end
	local parts = List "arm from to low high"
	steps.lengths(steps.common(steps.strips(mine), steps.strips(theirs)), mine, parts)
	for i = 1, parts:count() do
		local q = parts:get(i)
		local p = arms:get(q.arm)
		local u, v = (q.from - p.d) * p.way, (q.to - p.d) * p.way
		q.from, q.to = min(u, v), max(u, v)
	end
	parts:sort("arm", "from")
	local last, arm = 0, 0
	for i = 1, parts:count() do
		local q = parts:get(i)
		if q.arm ~= arm then arm, last = q.arm, 0 end
		if q.from < last + 384 then last = max(last, q.to) set(arms:get(arm), last) end
	end
end

local function widen(n)
	-- to slope to a wider one that ends there, and from one's height to another's
	local widest = 0
	for i = n.first, n.last do widest = max(widest, arms:get(i).half) end
	for i = n.first, n.last do
		local p = arms:get(i)
		p.out = min(max(p.out + PadEnd, min((widest - p.half) * 2, 600) + 16), p.limit)
	end
	for i = n.first, n.last do
		local p = arms:get(i)
		local off, z = 0, steps.row(p.road, p.d + p.way * p.out).z
		for j = n.first, n.last do
			local q = arms:get(j)
			if j ~= i and p.wx * q.wx + p.wy * q.wy > -0.9 then off = max(off, abs(steps.row(q.road, q.d + q.way * q.out).z - z)) end
		end
		p.reached = off
	end
	for i = n.first, n.last do
		local p = arms:get(i)
		if p.reached > 2 then p.out = min(p.out + min(p.reached * 8, 160), p.limit) end
	end
end

-- a shape as triangles, as high as the lines say and raised more
local points, tris, faces = List "group x y z u v", List "a b c surface", List "road material top raised"
local inner = List "group x y"
local function lay(shape, lines, longest, owner, material, raised, lift)
	points:clear() tris:clear() faces:clear()
	steps.triangles(shape, longest, points, tris, lines, lines and inner)
	if lift then lift(points) end
	local group = 0
	for i = 1, tris:count() do
		local t = tris:get(i)
		local p = points:get(t.a)
		if p.group ~= group then
			group = p.group
			local o = owner(group)
			faces:add(o.road, material, 1, raised and o.high or 0)
		end
		t.surface = faces:count()
	end
	if raised then
		for i = 1, points:count() do
			local p = points:get(i)
			p.z = p.z + owner(p.group).high
		end
	end
	steps.surfaces(points, tris, faces)
end

-- walls down from edges: they face away from what the edges go round
local function skirt(edges, lines, owner, material, raised, lift)
	points:clear() tris:clear() faces:clear()
	for i = 1, edges:count() do
		local e = edges:get(i)
		points:add(e.group, e.ax, e.ay, 0, 0, 0)
		points:add(e.group, e.bx, e.by, 0, 0, 0)
	end
	if lines then steps.heights(points, lines) end
	if lift then lift(points) end
	local count, group = points:count(), 0
	for i = 1, count, 2 do
		local a, b = points:get(i), points:get(i + 1)
		local o = owner(a.group)
		if a.group ~= group then group = a.group faces:add(o.road, material, 0, 0) end
		local l, up = sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y)), raised and o.high or 0
		local za, zb = a.z, b.z
		a.z, b.z = za + up, zb + up
		b.u, b.v = l, zb - za
		local c = points:add(a.group, b.x, b.y, zb + o.down, l, zb - za + o.down - up)
		local d = points:add(a.group, a.x, a.y, za + o.down, 0, o.down - up)
		-- clockwise seen from outside, which is on their right
		tris:add(i, c, i + 1, faces:count())
		tris:add(i, d, c, faces:count())
	end
	steps.surfaces(points, tris, faces)
end

-- a shape with its inner corners rounded, by each group's radius: what rounding adds, near them. A narrow strip between two
-- parts stays
local function roundCorners(shape, radii)
	local corners, discs = List "group ring x y", List "group ring x y"
	steps.corners(shape, corners)
	local first, count = 1, 0
	for i = 1, corners:count() do
		local b = corners:get(i)
		local last = i == corners:count() or corners:get(i + 1).group ~= b.group or corners:get(i + 1).ring ~= b.ring
		if i == first then
			-- the ring's last one is before its first
			count = i
			while count < corners:count() and corners:get(count + 1).group == b.group and corners:get(count + 1).ring == b.ring do count = count + 1 end
		end
		local a, c = corners:get(i == first and count or i - 1), corners:get(last and first or i + 1)
		if last then first = i + 1 end
		local ux, uy = unit(b.x - a.x, b.y - a.y)
		local vx, vy = unit(c.x - b.x, c.y - b.y)
		local cross, dot = ux * vy - uy * vx, ux * vx + uy * vy
		if cross < -0.1 then
			-- how far off its rounding starts
			local radius = radii:get(b.group).radius
			local far = min(radius * (1 - dot) / -cross, radius * 5)
			for k = 0, 7 do
				local s, c = math.sincos(k * pi / 4)
				discs:add(b.group, i, b.x + s * (far + 4) * 1.09, b.y + c * (far + 4) * 1.09)
			end
		end
	end
	return steps.join(shape, steps.common(steps.cut(steps.round(shape, radii), shape), steps.rings(discs)))
end

Cut = List "road from to"
Met = List "road last"

function Make()
	findArms()
	for i = 1, nodes:count() do
		local n = nodes:get(i)
		if n.last <= n.first or tapers(n) then n.kind = Nothing
		elseif straight(n, false) then n.kind = Straight
		elseif joinsSide(n) then n.kind = Side
		else n.kind = Pad end
	end
	-- room for the corners' rounding where there's no sidewalk
	reach(function(n) return n.kind ~= Nothing end, function() return true end, function(r, side, n) local w = walk(r, side) return w > 0 and max(w, n.corner) or n.barecorner end, function(p, d) p.out = d end)
	reach(function(n, i) return n.kind == Side and i ~= n.a and i ~= n.b end, function(n, j) return j == n.a or j == n.b end, walk, function(p, d) p.side = min(d + PadEnd, p.limit) end)
	for i = 1, nodes:count() do
		local n = nodes:get(i)
		if n.kind ~= Nothing then widen(n) end
	end

	-- driveways: where along the bigger road each is
	local drives = List "arm node main other low high sideOf flat0 flat1"
	local corners, places = List "group ring x y", List "road x y d across z drive arm"
	local mine, over = List "group road from to low high", List "group road from to low high"
	for i = 1, nodes:count() do
		local n = nodes:get(i)
		if n.kind == Side then
			for j = n.first, n.last do
				if j ~= n.a and j ~= n.b then
					local p = arms:get(j)
					local a, b = arms:get(n.a), arms:get(n.b)
					local r = roads:get(p.road)
					local slant = abs(p.wx * a.wx + p.wy * a.wy)
					-- and where it's clear of it
					local e = steps.row(p.road, p.d + p.way * p.side)
					local ex, ey = unit(e.tx, e.ty)
					local m = steps.row(a.road, a.d + a.way * min(p.side, a.limit))
					local o = steps.row(b.road, b.d + b.way * min(p.side, b.limit))
					local mx, my = unit(m.tx, m.ty)
					local ox, oy = unit(o.tx, o.ty)
					slant = min(slant, max(abs(ex * mx + ey * my), abs(ex * ox + ey * oy)))
					-- one beside it gives way to it further on
					if slant <= 0.9 or walked(roads:get(a.road)) then
						local g = drives:add(j, i, n.a, n.b, 1e9, -1e9, 0, 0, 0)
						mine:add(g, p.road, min(p.d, p.d + p.way * p.side), max(p.d, p.d + p.way * p.side), r.deck0, r.deck1)
						for k = 1, 2 do
							local m = k == 1 and a or b
							local s, to = roads:get(m.road), m.d + m.way * min(m.limit, Longest)
							over:add(g, m.road, min(m.d, to), max(m.d, to), s.deck0, s.deck1)
						end
					end
				end
			end
		end
	end
	local apron = steps.cut(steps.strips(mine), steps.strips(over))
	steps.corners(apron, corners)
	for i = 1, corners:count() do
		local c = corners:get(i)
		local d = drives:get(c.group)
		for k = 1, 2 do
			local m = arms:get(k == 1 and d.main or d.other)
			local to = m.d + m.way * min(m.limit, Longest)
			places:add(m.road, c.x, c.y, min(m.d, to), max(m.d, to), 0, c.group, k)
		end
	end
	steps.along(places)
	for i = 1, places:count(), 2 do
		local p, q = places:get(i), places:get(i + 1)
		local d = drives:get(p.drive)
		local a, b = arms:get(d.main), arms:get(d.other)
		-- back along the one, on along the other
		local back, on = (p.d - a.d) * a.way, (q.d - b.d) * b.way
		local t = back > 0.01 and -back or on
		d.low, d.high = min(d.low, t), max(d.high, t)
		d.sideOf = (back > 0.01 and p.across * -a.way or q.across * b.way) > 0 and 1 or -1
	end
	for i = 1, drives:count() do
		local d = drives:get(i)
		local n, a, b = nodes:get(d.node), arms:get(d.main), arms:get(d.other)
		d.flat0, d.flat1 = d.low, d.high
		local r = roads:get(a.road)
		if walked(r) then d.low, d.high = d.low - r.slope, d.high + r.slope end
		if d.low < -a.limit + 32 or d.high > b.limit - 32 or arms:get(d.arm).side > arms:get(d.arm).limit - 8 or d.high < d.low then n.kind = Pad end
		a.side, b.side = max(a.side, -d.low), max(b.side, d.high)
	end

	-- along each road what's in its way. Driveways with no room are pads, pads that touch are one
	local list = List "road d node back on"
	for i = 1, nodes:count() do
		local n = nodes:get(i)
		if n.kind ~= Nothing then
			for j = n.first, n.last do
				local p = arms:get(j)
				local other = j > n.first and arms:get(j - 1) or nil
				if other and other.road == p.road and other.d == p.d then
					local e = list:get(list:count())
					e.on = j
				else
					list:add(p.road, p.d, i, p.way < 0 and j or 0, p.way > 0 and j or 0)
				end
			end
		end
	end
	list:sort("road", "d")
	local function far(e, on)
		local j = on and e.on or e.back
		if j == 0 then return 0 end
		if nodes:get(e.node).kind == Straight then return 0 end
		return nodes:get(e.node).kind == Side and arms:get(j).side or arms:get(j).out
	end
	local again = true
	while again do
		again = false
		for i = 2, list:count() do
			local a, b = list:get(i - 1), list:get(i)
			if a.road == b.road then
				local p, q = nodes:get(a.node), nodes:get(b.node)
				-- two roads end to end right by a pad are in it
				local with = p.kind == Side or q.kind == Side or p.kind ~= q.kind
				if with and b.d - a.d <= far(a, true) + far(b, false) + 48 then p.kind, q.kind, again = Pad, Pad, true end
			end
		end
	end
	local function root(i)
		local n = nodes:get(i)
		while n.group ~= 0 do i = n.group n = nodes:get(i) end
		return i
	end
	local lastPad = 0
	for i = 1, list:count() do
		local b = list:get(i)
		if nodes:get(b.node).kind == Pad then
			local a = lastPad > 0 and list:get(lastPad)
			if a and a.road == b.road and b.d - a.d <= far(a, true) + far(b, false) + PadRoom then
				local p, q = root(a.node), root(b.node)
				if p ~= q then nodes:get(max(p, q)).group = min(p, q) end
			end
			lastPad = i
		end
	end

	-- each pad's stretches of road, those that touch as one
	local stretches, found = List "group road from to", List "group road from to"
	for i = 1, list:count() do
		local e = list:get(i)
		if nodes:get(e.node).kind == Pad then
			local r = roads:get(e.road)
			local from, to = max(e.d - far(e, false), r.from), min(e.d + far(e, true), r.to)
			if from - r.from < 48 then from = r.from end
			if r.to - to < 48 then to = r.to end
			found:add(root(e.node), e.road, from, to)
		end
	end
	found:sort("group", "road", "from")
	for i = 1, found:count() do
		local s = found:get(i)
		local last = stretches:count() > 0 and stretches:get(stretches:count())
		if last and last.group == s.group and last.road == s.road and s.from <= last.to + max(PadRoom, cornerOf(roads:get(s.road)) * 2 + 8) then last.to = max(last.to, s.to)
		else stretches:add(s.group, s.road, s.from, s.to) end
	end

	-- shapes and heights
	local decks, wholes, lines, stops = List "group road from to low high", List "group road from to low high", List "group ax ay az bx by bz half", List "group road from to low high"
	local walks, wide = List "group ax ay az bx by bz half", List "group road from to low high"
	local owners = List "road half high down x y z"
	-- its sidewalks are the widest walked road's
	local walkOwners = List "road half high down"
	for i = 1, nodes:count() do owners:add(0, 0, 0, 0, 0, 0, 0) walkOwners:add(0, 0, 0, 0) end
	local cuts = List "road from to"
	for i = 1, stretches:count() do
		local s = stretches:get(i)
		local r = roads:get(s.road)
		local o, n = owners:get(s.group), nodes:get(s.group)
		o.x, o.y, o.z = n.x, n.y, n.z
		if o.road == 0 or half(r) > o.half + 1 then o.road, o.half = s.road, half(r) end
		o.down = min(o.down, r.down)
		local w = walkOwners:get(s.group)
		if walked(r) then
			w.high = max(w.high, r.high)
			if half(r) > w.half + 1 then w.road, w.half = s.road, half(r) end
		end
		if s.to - s.from >= 1 then
			cuts:add(s.road, s.from, s.to)
			decks:add(s.group, s.road, s.from, s.to, r.deck0, r.deck1)
			wholes:add(s.group, s.road, s.from, s.to, r.deck0 - walk(r, -1), r.deck1 + walk(r, 1))
			for k = 1, 2 do
				local d = k == 1 and s.from or s.to
				if d > r.from + 1 and d < r.to - 1 then stops:add(s.group, s.road, d - 0.1, d + 0.1, r.deck0 - walk(r, -1) - 1, r.deck1 + walk(r, 1) + 1) end
			end
			local w, mid = half(r) + max(walk(r, -1), walk(r, 1)), (r.deck0 + r.deck1) * 0.5
			wide:add(s.group, s.road, s.from, s.to, mid - w, mid + w)
			-- places its surface can bend at
			local count = max(1, math.ceil((s.to - s.from) / 160))
			for k = 0, count do
				local p = steps.row(s.road, s.from + (s.to - s.from) * k / count)
				for across = -1, 1 do
					local x = mid + across * half(r) * 0.75
					inner:add(s.group, p.x + p.rx * x, p.y + p.ry * x)
				end
			end
		end
	end
	steps.middles(decks, lines)
	steps.middles(wide, walks)
	for i = 1, cuts:count() do local c = cuts:get(i) Cut:add(c.road, c.from, c.to) end
	steps.cuts(cuts)

	-- round the outside of a bend, and from a wide road's end to a narrower one's
	local rings, outer = List "group ring x y", List "group ring x y"
	local ring = 0
	local function corner(p, side, out, past)
		-- side 1 is the right, looking out
		local r, q = roads:get(p.road), steps.row(p.road, p.d + p.way * out)
		local right = side * p.way > 0
		local x = right and r.deck1 + (past and walk(r, 1) or 0) or r.deck0 - (past and walk(r, -1) or 0)
		return q.x + q.rx * x, q.y + q.ry * x
	end
	for i = 1, nodes:count() do
		local n = nodes:get(i)
		if n.kind == Pad then
			local group = root(i)
			for j = n.first, n.last do
				local p = arms:get(j)
				local through = false
				for k = n.first, n.last do
					local q = arms:get(k)
					through = through or (k ~= j and q.road == p.road and q.d == p.d)
				end
				for side = 1, through and -1 or -1, -2 do
					if through then break end
					-- the next road round on this side
					local nearest, next = 10, 0
					for k = n.first, n.last do
						if k ~= j then
							local q = arms:get(k)
							local angle = math.atan2(p.wx * q.wy - p.wy * q.wx, p.wx * q.wx + p.wy * q.wy) * -side
							if angle < 0 then angle = angle + pi * 2 end
							if angle < nearest then nearest, next = angle, k end
						end
					end
					local q = arms:get(next)
					local narrower = p.half - q.half
					if nearest >= pi * 0.8 and narrower >= -0.5 and not (narrower < 0.5 and side > 0) then
						local lx, ly = corner(p, -1, 0, false)
						local rx, ry = corner(p, 1, 0, false)
						local mx, my = (lx + rx) * 0.5, (ly + ry) * 0.5
						local cx, cy = side > 0 and rx or lx, side > 0 and ry or ly
						local ox, oy = corner(p, side, 0, true)
						local wide = sqrt((ox - cx) * (ox - cx) + (oy - cy) * (oy - cy))
						local tx, ty = corner(q, -side, min(max(narrower * 2, 0), min(q.limit, 600)), false)
						local sx, sy = corner(q, -side, min(max(narrower * 2, 0), min(q.limit, 600)), true)
						local both = wide > 1 and (sx - tx) * (sx - tx) + (sy - ty) * (sy - ty) > 1
						ring = ring + 1
						rings:add(group, ring, mx, my) outer:add(group, ring, mx, my)
						rings:add(group, ring, cx, cy) outer:add(group, ring, both and ox or cx, both and oy or cy)
						local turn = max(nearest - pi, 0)
						local count, grown = math.ceil(turn / 0.3), both and (p.half + wide) / p.half or 1
						for k = 1, count do
							local s, c = math.sincos(turn * k / count * -side)
							local x, y = (cx - mx) * c - (cy - my) * s, (cx - mx) * s + (cy - my) * c
							rings:add(group, ring, mx + x, my + y)
							outer:add(group, ring, mx + x * grown, my + y * grown)
						end
						if narrower > 2 then
							rings:add(group, ring, tx, ty)
							outer:add(group, ring, both and sx or tx, both and sy or ty)
						end
					end
				end
			end
		end
	end
	local radii = List "radius"
	for i = 1, nodes:count() do
		local o = owners:get(i).road
		radii:add(o > 0 and cornerOf(roads:get(o)) or 0)
	end
	local deck = roundCorners(steps.join(steps.strips(decks, true), steps.rings(rings)), radii)
	local whole = steps.join(steps.join(steps.strips(wholes, true), steps.rings(outer)), deck)

	-- roads that only pass by have their own surface
	local near, passing, level = List "group road from to", List "group road from to low high", List "group road from to low high"
	steps.near(whole, 16, near)
	-- a piece at a time, against how high the pad is there
	local pieces, heights = List "group road from to", List "group x y z u v"
	for i = 1, near:count() do
		local q = near:get(i)
		local r = roads:get(q.road)
		local mid = (r.deck0 + r.deck1) * 0.5
		InPieces(q.from, q.to, 256, function(from, to)
			local p = steps.row(q.road, (from + to) * 0.5)
			pieces:add(q.group, q.road, from, to)
			heights:add(q.group, p.x + p.rx * mid, p.y + p.ry * mid, 0, p.z, 0)
		end)
	end
	steps.heights(heights, lines)
	near = pieces
	local s = 1
	-- one with an end in it isn't passing by
	local tips, inside, joined = List "group ax ay bx by of", List "group ax ay bx by line", List "yes"
	for i = 1, near:count() do
		local q = near:get(i)
		local r = roads:get(q.road)
		joined:add(0)
		for k = 1, 2 do
			local d = k == 1 and r.from or r.to
			if d >= q.from - 1 and d <= q.to + 1 then
				local e = steps.row(q.road, d)
				tips:add(q.group, e.x - 32, e.y, e.x + 32, e.y, i)
				tips:add(q.group, e.x, e.y - 32, e.x, e.y + 32, i)
			end
		end
	end
	steps.inside(tips, deck, 0, inside)
	local byRoad, firstCut = List "road from to", List "at"
	for i = 1, stretches:count() do local c = stretches:get(i) byRoad:add(c.road, c.from, c.to) end
	byRoad:sort("road", "from")
	for i = 1, roads:count() do firstCut:add(0) end
	for i = byRoad:count(), 1, -1 do firstCut:get(byRoad:get(i).road).at = i end
	for i = 1, inside:count() do joined:get(tips:get(inside:get(i).line).of).yes = 1 end
	for i = 1, near:count() do
		local q, h = near:get(i), heights:get(i)
		local r, off = roads:get(q.road), abs(h.u - h.z)
		while s <= stretches:count() and (stretches:get(s).group < q.group or stretches:get(s).group == q.group and stretches:get(s).road < q.road) do s = s + 1 end
		local own = s <= stretches:count() and stretches:get(s).group == q.group and stretches:get(s).road == q.road
		if off < 64 then
			passing:add(q.group, q.road, q.from, q.to, r.deck0, r.deck1)
			if not own and off < 12 and joined:get(i).yes == 0 then
				-- what other pads leave of it
				local from, k = q.from, firstCut:get(q.road).at
				while k > 0 and k <= byRoad:count() and byRoad:get(k).road == q.road do
					local c = byRoad:get(k)
					if c.from > from and from < q.to then level:add(q.group, q.road, from, min(c.from, q.to), r.deck0, r.deck1) end
					from, k = max(from, c.to), k + 1
				end
				if from < q.to then level:add(q.group, q.road, from, q.to, r.deck0, r.deck1) end
			end
		end
	end
	local road = steps.simple(steps.cut(deck, steps.strips(level)), Nearly)
	local side = steps.simple(steps.cut(steps.cut(whole, deck), steps.strips(passing)), Nearly)
	-- done with, and big on a big map
	deck, whole, decks, wholes, wide, rings, outer, near, passing, level, pieces, heights = nil

	for i = 1, nodes:count() do
		local w, o = walkOwners:get(i), owners:get(i)
		w.down = o.down
		if w.road == 0 then w.road = o.road end
	end
	local owner, walkOwner = function(group) return owners:get(group) end, function(group) return walkOwners:get(group) end
	lay(road, lines, 256, owner, 0, false)
	lay(side, walks, 256, walkOwner, 1, true)
	local edges, left, open = List "group ax ay bx by", List "group ax ay bx by", List "group ax ay bx by"
	local gates = steps.strips(stops)
	steps.edges(side, 256, edges, walks)
	steps.outside(edges, gates, 0, left)
	skirt(left, walks, walkOwner, 1, true)
	steps.edges(road, 256, edges, lines)
	steps.outside(edges, gates, 0, left)
	steps.outside(left, side, 1, open)
	skirt(open, lines, owner, 0, false)

	-- driveways: the road on to the bigger one's edge, and its sidewalk down to that
	local gaps, sides, keep = List "road from to side", List "group road from to low high", List "group road from to low high"
	local driveOwners = List "road half high down x y z"
	local ours = List "group road from to low high"
	cuts:clear()
	stops:clear()
	for i = 1, drives:count() do
		local d = drives:get(i)
		local p, a, b = arms:get(d.arm), arms:get(d.main), arms:get(d.other)
		local r = roads:get(a.road)
		driveOwners:add(a.road, half(r), walked(r) and r.high or 0, min(r.down, roads:get(p.road).down), 0, 0, 0)
		if nodes:get(d.node).kind == Side then
			cuts:add(p.road, min(p.d, p.d + p.way * p.side), max(p.d, p.d + p.way * p.side))
			local w = roads:get(p.road)
			ours:add(i, p.road, min(p.d, p.d + p.way * p.side), max(p.d, p.d + p.way * p.side), w.deck0, w.deck1)
			stops:add(i, p.road, p.d + p.way * p.side - 0.1, p.d + p.way * p.side + 0.1, w.deck0 - 1, w.deck1 + 1)
			for k = 1, 2 do
				local m = k == 1 and a or b
				local q = roads:get(m.road)
				local t0, t1 = k == 1 and max(-d.high, 0) or max(d.low, 0), k == 1 and -d.low or d.high
				local from, to = min(m.d + m.way * t0, m.d + m.way * t1), max(m.d + m.way * t0, m.d + m.way * t1)
				local on = d.sideOf * (k == 1 and -m.way or m.way)
				if t1 > t0 and walk(q, on) > 0 then
					gaps:add(m.road, from, to, on)
					sides:add(i, m.road, from, to, on > 0 and q.deck1 or q.deck0 - walk(q, -1), on > 0 and q.deck1 + walk(q, 1) or q.deck0)
					local e = k == 1 and m.d + m.way * -d.low or m.d + m.way * d.high
					stops:add(i, m.road, e - 0.1, e + 0.1, q.deck0 - walk(q, -1) - 1, q.deck1 + walk(q, 1) + 1)
				end
			end
		end
	end
	for i = 1, cuts:count() do local c = cuts:get(i) Cut:add(c.road, c.from, c.to) end
	steps.cuts(cuts)
	steps.gaps(gaps)
	for i = 1, nodes:count() do
		if nodes:get(i).kind == Straight then straight(nodes:get(i), true) end
	end
	for i = 1, ends:count() do Met:add(ends:get(i).road, ends:get(i).last) end
	steps.ends(ends)
	local flat = steps.common(apron, steps.strips(ours))
	local rest = steps.cut(steps.strips(sides), flat)
	local driveOwner = function(group) return driveOwners:get(group) end
	-- as high as the bigger road at its edge, the small one where that starts, and up to the sidewalk at the ends
	local function onSide(up)
		return function(list)
			local spots = List "road x y d across z"
			for i = 1, list:count() do
				local p = list:get(i)
				local d = drives:get(p.group)
				for k = 1, 3 do
					local m = arms:get(k == 1 and d.main or k == 2 and d.other or d.arm)
					local to = m.d + m.way * min(m.limit, Longest)
					spots:add(m.road, p.x, p.y, min(m.d, to), max(m.d, to), 0)
				end
			end
			steps.along(spots)
			for i = 1, list:count() do
				local p = list:get(i)
				local d, a, b, c = drives:get(p.group), spots:get(i * 3 - 2), spots:get(i * 3 - 1), spots:get(i * 3)
				local m, o = arms:get(d.main), arms:get(d.other)
				local back, on = (a.d - m.d) * m.way, (b.d - o.d) * o.way
				local t, near = on, b
				if back > 0.01 then t, near = -back, a end
				local r = roads:get(near.road)
				local edge = near.across > 0 and r.deck1 or -r.deck0
				local w = max(walk(r, near.across), 48)
				local f = min(max((abs(near.across) - edge) / w, 0), 1)
				p.z = near.z + (c.z - near.z) * f * (up and 0 or 1)
				if up then
					if t < d.low + 1 or t > d.high - 1 then p.z = near.z + r.high else p.z = near.z + (c.z - near.z) * f end
				end
			end
		end
	end
	lay(flat, nil, 1e6, driveOwner, 1, false, onSide(false))
	lay(rest, nil, 1e6, driveOwner, 1, false, onSide(true))
	gates = steps.strips(stops)
	steps.edges(rest, 1e6, edges)
	steps.outside(edges, gates, 0, left)
	steps.outside(left, flat, 1, open)
	skirt(open, nil, driveOwner, 1, false, onSide(true))
end

-- Where roads run into each other side by side, as a ramp leaves a freeway: the narrower gives way, its lanes painted up to
-- the other's edge. Ends that lie across one another's meet edge to edge, and what's left of the wider one's tapers off
local Level = 24			-- roads no further apart in height than this are on each other
local Beside = 0.9		-- and go the same way when their ways' product is over this
local Overlap = 3		-- what they have to overlap by
local Under = 1			-- how far the one that gives way goes on under the other
local Stub = 33			-- shorter stretches of a road aren't left between two
local Piece = 4096		-- where it gives way for long it's in pieces
local Near = 1024		-- and only what's this near one matters to it
-- a taper's length for its width, and at most
Setting("taper", 12, 1, 200)
Setting("longesttaper", 6000, 16, 12000)
local floor, ceil, max, min, abs, sqrt = math.floor, math.ceil, math.max, math.min, math.abs, math.sqrt
local function unit(x, y) local l = sqrt(x * x + y * y) if l < 1e-6 then return 1, 0 end return x / l, y / l end
local function half(r) return (r.deck1 - r.deck0) * 0.5 end

local points, tris, faces = List "group x y z u v", List "a b c surface", List "road material top raised"
local function start() points:clear() tris:clear() faces:clear() end
local function done() if tris:count() > 0 then steps.surfaces(points, tris, faces) end end

-- each road's cuts in order, from firstCut
local cuts, firstCut
local function left(road, from, to, fn)
	local k = firstCut:get(road).at
	while k > 0 and k <= cuts:count() and cuts:get(k).road == road do
		local c = cuts:get(k)
		if c.from > from + 0.01 and from < to then fn(from, min(c.from, to)) end
		from, k = max(from, c.to), k + 1
	end
	if to > from + 0.01 then fn(from, to) end
end

-- the narrower of two, or the later
local function wins(a, b)
	local more = half(roads:get(a)) - half(roads:get(b))
	if abs(more) > 1 then return more > 0 end
	return a < b
end

local profile, firstSide
local function sidesOf(road, fn)
	local k = firstSide:get(road).at
	while k > 0 and k <= profile:count() and profile:get(k).road == road do fn(profile:get(k)) k = k + 1 end
end

-- others' decks beside places on a road: strips of them that go its way at its height, for each group, and where along it
-- they are. wanted(road, other)
local function besides(spans, wanted, into, inset)
	-- spans: group road from to
	local own, near = List "group road from to low high", List "group road from to"
	for i = 1, spans:count() do
		local s = spans:get(i)
		local r = roads:get(s.road)
		own:add(s.group, s.road, s.from, s.to, r.deck0, r.deck1)
	end
	steps.near(steps.strips(own), 0, near)
	-- in pieces, each against where it's nearest
	local pieces, spots, theirs, ours = List "group road from to", List "road x y d across z", List "road d x y z wx wy", List "road d x y z wx wy"
	for i = 1, near:count() do
		local n = near:get(i)
		local s = spans:get(n.group)
		if n.road ~= s.road and wanted(s.road, n.road) then
			left(n.road, n.from, n.to, function(from, to)
				InPieces(from, to, 256, function(a, b)
					pieces:add(n.group, n.road, a, b)
					theirs:add(n.road, (a + b) * 0.5, 0, 0, 0, 0, 0)
				end)
			end)
		end
	end
	steps.rows(theirs)
	for i = 1, pieces:count() do
		local s, t = spans:get(pieces:get(i).group), theirs:get(i)
		spots:add(s.road, t.x, t.y, s.from, s.to, 0)
	end
	steps.along(spots)
	for i = 1, pieces:count() do ours:add(spots:get(i).road, spots:get(i).d, 0, 0, 0, 0, 0) end
	steps.rows(ours)
	for i = 1, pieces:count() do
		local p, a, b = pieces:get(i), theirs:get(i), ours:get(i)
		if abs(a.wx * b.wx + a.wy * b.wy) >= Beside and abs(a.z - spots:get(i).z) <= Level then
			local r = roads:get(p.road)
			into:add(p.group, p.road, p.from, p.to, r.deck0 + inset, r.deck1 - inset, spots:get(i).d)
		end
	end
end

-- as high as the road a corner is on the edge of
local function settle(list, others, firstOther)
	local spots, whose = List "road x y d across z", List "point"
	for i = 1, list:count() do
		local p = list:get(i)
		local k = p.group <= firstOther:count() and firstOther:get(p.group).at or 0
		while k > 0 and k <= others:count() and others:get(k).group == p.group do
			local o = others:get(k)
			spots:add(o.road, p.x, p.y, o.from, o.to, 0)
			whose:add(i)
			k = k + 1
		end
	end
	steps.along(spots)
	local set = List "z near"
	for i = 1, list:count() do set:add(0, 1e9) end
	for i = 1, spots:count() do
		local q, s = spots:get(i), set:get(whose:get(i).point)
		local r = roads:get(q.road)
		local past = max(r.deck0 - q.across, q.across - r.deck1)
		local e = steps.row(q.road, q.d)
		-- square with it, not off its end
		local p = list:get(whose:get(i).point)
		local along = abs((p.x - e.x) * e.tx + (p.y - e.y) * e.ty)
		if past < 0.5 and along < 2 and past < s.near then s.near, s.z = past, q.z end
	end
	for i = 1, list:count() do
		local s = set:get(i)
		if s.near < 1e9 then list:get(i).z = s.z end
	end
end
local function firsts(list)
	local out, most = List "at", 0
	for i = 1, list:count() do most = max(most, list:get(i).group) end
	for i = 1, most do out:add(0) end
	for i = list:count(), 1, -1 do out:get(list:get(i).group).at = i end
	return out
end

-- a road's own strips where it gives way
local function giveWay()
	local spans, others = List "group road from to", List "group road from to low high at"
	for r = 1, roads:count() do spans:add(r, r, roads:get(r).from, roads:get(r).to) end
	besides(spans, function(road, other) return wins(other, road) end, others, Under)
	if others:count() == 0 then return end
	others:sort("group", "road", "from")
	-- what they share, and where along the road that is
	local own = List "group road from to low high"
	for r = 1, roads:count() do left(r, roads:get(r).from, roads:get(r).to, function(from, to) own:add(r, r, from, to, roads:get(r).deck0, roads:get(r).deck1) end) end
	local found = List "road from to low high"
	steps.lengths(steps.common(steps.strips(own), steps.strips(others)), spans, found)
	local stretches = List "road from to"
	for i = 1, found:count() do
		local f = found:get(i)
		if f.high - f.low >= Overlap then
			local s = stretches:count() > 0 and stretches:get(stretches:count())
			if s and s.road == f.road and f.from <= s.to + Stub then s.to = max(s.to, f.to) else stretches:add(f.road, f.from, f.to) end
		end
	end
	-- not a stub left at its end or by a junction
	for i = 1, stretches:count() do
		local s = stretches:get(i)
		left(s.road, roads:get(s.road).from, roads:get(s.road).to, function(from, to)
			if s.from >= from - 0.1 and s.from <= to then s.from = s.from - from < Stub and from or s.from end
			if s.to >= from and s.to <= to + 0.1 then s.to = to - s.to < Stub and to or s.to end
		end)
	end

	local lays, lines, gaps = List "group road from to low high", List "road from to x y x1 y1 section u", List "road from to side"
	local info, near = List "road section x0 u0 from", List "group road from to low high"
	local firstOther = firsts(others)
	for i = 1, stretches:count() do
		local s = stretches:get(i)
		left(s.road, s.from, s.to, function(from, to) InPieces(from, to, Piece, function(from, to)
			local last = -1
			sidesOf(s.road, function(q)
				if q.closed == 0 then
					local top = abs(q.y0) < 1e-6 and abs(q.y1) < 1e-6
					-- an underside goes on
					if top or q.plain == 1 or abs(q.x1 - q.x0) < 8 then
						if q.section ~= last and top then gaps:add(s.road, from, to, q.section + 2) last = q.section end
						if top and abs(q.x1 - q.x0) > 1e-3 then
							local g = info:add(s.road, q.section, q.x0, q.u0, from)
							lays:add(g, s.road, from, to, min(q.x0, q.x1), max(q.x0, q.x1))
							local k = firstOther:get(s.road).at
							while k > 0 and k <= others:count() and others:get(k).group == s.road do
								local o = others:get(k)
								if o.at > from - Near and o.at < to + Near then near:add(g, o.road, o.from, o.to, o.low, o.high) end
								k = k + 1
							end
						elseif not top then lines:add(s.road, from, to, q.x0, q.y0, q.x1, q.y1, q.section, q.u0) end
					end
				end
			end)
		end) end)
	end
	steps.gaps(gaps)
	start()
	steps.triangles(steps.cut(steps.strips(lays), steps.strips(near)), 256, points, tris)
	local spots = List "road x y d across z"
	for i = 1, points:count() do
		local p = points:get(i)
		local g = info:get(p.group)
		spots:add(g.road, p.x, p.y, roads:get(g.road).from, roads:get(g.road).to, 0)
	end
	steps.along(spots)
	for i = 1, points:count() do
		local p, q = points:get(i), spots:get(i)
		local g = info:get(p.group)
		p.z, p.u, p.v = q.z, g.u0 + abs(q.across - g.x0), q.d
	end
	settle(points, near, firsts(near))
	local group = 0
	for i = 1, tris:count() do
		local t = tris:get(i)
		local g = points:get(t.a).group
		if g ~= group then group = g faces:add(info:get(g).road, info:get(g).section + 2, 1, 0) end
		t.surface = faces:count()
	end
	done()

	-- the sides down, but where another's deck is
	local edges, open = List "group ax ay bx by from line", List "group ax ay bx by of"
	for i = 1, lines:count() do
		local q = lines:get(i)
		local count = max(1, ceil((q.to - q.from) / 256))
		-- from bend to bend would do: short enough that it follows them
		local a = steps.row(q.road, q.from)
		for k = 1, count do
			local d = q.from + (q.to - q.from) * k / count
			local b = steps.row(q.road, d)
			edges:add(q.road, a.x + a.rx * q.x, a.y + a.ry * q.x, b.x + b.rx * q.x, b.y + b.ry * q.x, q.from + (q.to - q.from) * (k - 1) / count, i)
			a = b
		end
	end
	steps.outside(edges, steps.strips(others), 0, open)
	start()
	local group = 0
	for i = 1, open:count() do
		local o = open:get(i)
		local e = edges:get(o.of)
		local q = lines:get(e.line)
		if e.line ~= group then group = e.line faces:add(q.road, q.section + 2, 0, 0) end
		local d0 = e.from + sqrt((o.ax - e.ax) * (o.ax - e.ax) + (o.ay - e.ay) * (o.ay - e.ay))
		local d1 = d0 + sqrt((o.bx - o.ax) * (o.bx - o.ax) + (o.by - o.ay) * (o.by - o.ay))
		local a, b = steps.row(q.road, d0), steps.row(q.road, d1)
		local wide = sqrt((q.x1 - q.x) * (q.x1 - q.x) + (q.y1 - q.y) * (q.y1 - q.y))
		local function at(r, x, y, u, v) return points:add(1, r.x + r.rx * x + r.ux * y, r.y + r.ry * x + r.uy * y, r.z + r.rz * x + r.uz * y, u, v) end
		local p, s, t, w = at(a, q.x, q.y, q.u, d0), at(a, q.x1, q.y1, q.u + wide, d0), at(b, q.x1, q.y1, q.u + wide, d1), at(b, q.x, q.y, q.u, d1)
		tris:add(p, s, t, faces:count())
		tris:add(p, t, w, faces:count())
	end
	done()
end

-- ends that lie across each other
local function meet()
	local ends, pairs = List "x y z road last wx wy half", List "a b"
	local met = List "first last"
	for r = 1, roads:count() do met:add(0, 0) end
	for i = 1, Met:count() do local m = met:get(Met:get(i).road) if Met:get(i).last == 1 then m.last = 1 else m.first = 1 end end
	local widest = 0
	for r = 1, roads:count() do
		local one = roads:get(r)
		for last = 0, 1 do
			local d = last == 1 and one.to or one.from
			local free = (last == 1 and met:get(r).last or met:get(r).first) == 0
			local k = firstCut:get(r).at
			while free and k > 0 and k <= cuts:count() and cuts:get(k).road == r do
				free = not (cuts:get(k).from <= d + 1 and cuts:get(k).to >= d - 1)
				k = k + 1
			end
			if free then
				local e = steps.row(r, d)
				local wx, wy = unit(e.tx, e.ty)
				if last == 0 then wx, wy = -wx, -wy end
				local mid = 0
				ends:add(e.x + e.rx * mid, e.y + e.ry * mid, e.z, r, last, wx, wy, half(one))
				widest = max(widest, half(one))
			end
		end
	end
	if ends:count() == 0 then return end
	steps.pairs(ends, max(1, min(widest * 2, 4096)), pairs)
	local function wider(a, b)
		local more = ends:get(a).half - ends:get(b).half
		if abs(more) > 1 then return more > 0 end
		return a < b
	end
	-- an end with those across it, the widest of them all
	local across = List "a b"
	for i = 1, pairs:count() do
		local q = pairs:get(i)
		local a, b = ends:get(q.a), ends:get(q.b)
		local x, y = b.x - a.x, b.y - a.y
		if a.road ~= b.road and a.wx * b.wx + a.wy * b.wy < -0.95 and abs(b.z - a.z) < 8 and abs(x * a.wx + y * a.wy) < 8 and abs(x * a.wy - y * a.wx) < a.half + b.half - 8 then across:add(q.a, q.b) end
	end
	local frames = List "road last tx ty tz ux uy uz mx my"
	local tapers = List "wide with x0 x1 past"
	local function frame(n, x, y, lx, ly)
		local e = ends:get(n)
		local one = roads:get(e.road)
		local r = steps.row(e.road, e.last == 1 and one.to or one.from)
		local sign = e.last == 1 and 1 or -1
		local level = sqrt(r.tx * r.tx + r.ty * r.ty)
		local tx, ty, tz = x * sign * level, y * sign * level, r.tz
		local l = sqrt(tx * tx + ty * ty + tz * tz)
		tx, ty, tz = tx / l, ty / l, tz / l
		local ux, uy, uz = -tx * tz, -ty * tz, 1 - tz * tz
		l = sqrt(ux * ux + uy * uy + uz * uz)
		ux, uy, uz = ux / l, uy / l, uz / l
		-- its deck's edge on the line the other's is on
		local px, py = r.x - r.ux * one.decky + ux * one.decky, r.y - r.uy * one.decky + uy * one.decky
		local off = lx and (lx - px) * x + (ly - py) * y or 0
		frames:add(e.road, e.last, tx, ty, tz, ux, uy, uz, x * off, y * off)
		return px, py
	end
	local i = 1
	while i <= across:count() do
		local n, last = across:get(i).a, i
		while last < across:count() and across:get(last + 1).a == n do last = last + 1 end
		local most = true
		for k = i, last do most = most and not wider(across:get(k).b, n) end
		if most then
			local e, x, y = ends:get(n), ends:get(n).wx, ends:get(n).wy
			for k = i, last do local o = ends:get(across:get(k).b) x, y = x - o.wx / (last - i + 1), y - o.wy / (last - i + 1) end
			x, y = unit(x, y)
			local lx, ly = frame(n, x, y)
			for k = i, last do frame(across:get(k).b, -x, -y, lx, ly) end
			-- what of its end nothing goes on from. Across is to its own right
			local one = roads:get(e.road)
			local sign = e.last == 1 and 1 or -1
			local rx, ry = y * sign, -x * sign
			local covers = List "x0 x1 with"
			for k = i, last do
				local o = ends:get(across:get(k).b)
				local r = roads:get(o.road)
				local turned = o.last == 1 and 1 or -1
				-- the other's right, in the same frame
				local qx, qy = -y * turned, x * turned
				local at, same = (o.x - e.x) * rx + (o.y - e.y) * ry, qx * rx + qy * ry
				local a, b = at + r.deck0 * same, at + r.deck1 * same
				covers:add(min(a, b), max(a, b), across:get(k).b)
			end
			covers:sort("x0")
			local from = one.deck0
			for k = 1, covers:count() + 1 do
				local to = k <= covers:count() and covers:get(k).x0 or one.deck1
				if to - from > 2 then
					-- beside the wider of those it's between
					local before, after = k > 1 and covers:get(k - 1), k <= covers:count() and covers:get(k)
					local past = before and (not after or before.x1 - before.x0 >= after.x1 - after.x0)
					local with = past and before or after
					tapers:add(n, with.with, from, to, past and 1 or 0)
				end
				if k <= covers:count() then from = max(from, covers:get(k).x1) end
			end
		end
		i = last + 1
	end
	steps.ends(frames)
	if tapers:count() == 0 then return end

	-- what's left of a wide end goes along the narrower road, less and less
	local rings, spans, info = List "group ring x y", List "group road from to", List "road last high wide length d0 dir outside"
	local gaps = List "road from to side"
	for t = 1, tapers:count() do
		local q = tapers:get(t)
		local w, e = ends:get(q.wide), ends:get(q.with)
		local r, one = roads:get(e.road), roads:get(w.road)
		local start, dir = e.last == 1 and r.to or r.from, e.last == 1 and -1 or 1
		-- which of its sides: the wide one's right is its own, or its left
		local x, y = w.wx, w.wy
		local a, b = steps.row(w.road, w.last == 1 and one.to or one.from), steps.row(e.road, start)
		local high = (a.rx * b.rx + a.ry * b.ry > 0) == (q.past == 1)
		local wide = q.x1 - q.x0
		local long = min(wide * one.taper, (r.to - r.from) * 0.9, one.longesttaper)
		local outside = abs(q.x0 - one.deck0) < 1 or abs(q.x1 - one.deck1) < 1
		info:add(e.road, e.last, high and 1 or 0, wide, long, start, dir, outside and 1 or 0)
		spans:add(t, e.road, min(start, start + dir * long), max(start, start + dir * long))
		local count = max(1, ceil(long / 256))
		local function edge(k, out)
			local d = long * k / count
			local p = steps.row(e.road, start + dir * d)
			local o = out and wide * (1 - d / long) or -Under * 0.5
			local x = high and r.deck1 + o or r.deck0 - o
			rings:add(t, 1, p.x + p.rx * x, p.y + p.ry * x)
		end
		for k = 0, count do edge(k, false) end
		for k = count, 0, -1 do edge(k, true) end
	end
	local others = List "group road from to low high at"
	besides(spans, function() return true end, others, Under)
	others:sort("group", "road", "from")
	local shape = steps.cut(steps.rings(rings), steps.strips(others))
	start()
	steps.triangles(shape, 256, points, tris)
	local spots = List "road x y d across z"
	for i = 1, points:count() do
		local p = points:get(i)
		spots:add(info:get(p.group).road, p.x, p.y, spans:get(p.group).from, spans:get(p.group).to, 0)
	end
	steps.along(spots)
	for i = 1, points:count() do points:get(i).z = spots:get(i).z end
	settle(points, others, firsts(others))
	local group = 0
	for i = 1, tris:count() do
		local q = tris:get(i)
		local g = points:get(q.a).group
		if g ~= group then group = g faces:add(info:get(g).road, 0, 1, 0) end
		q.surface = faces:count()
	end
	done()

	-- its side, or the wall there moved out along it, and a bridge's underside
	start()
	for t = 1, info:count() do
		local q = info:get(t)
		local r = roads:get(q.road)
		local side, under = -1, nil
		sidesOf(q.road, function(s)
			if s.closed == 1 and s.plain == 0 and q.outside == 1 then
				local low, high = min(s.x0, s.x1), max(s.x0, s.x1)
				if q.high == 1 and high > r.deck1 + 1 or q.high == 0 and low < r.deck0 - 1 then side = s.section end
			elseif s.closed == 0 and s.plain == 0 and abs(s.y0 - s.y1) < 1e-6 and s.y0 < -8 and abs(s.x1 - s.x0) > r.deck1 - r.deck0 - 1 then under = s end
		end)
		if side >= 0 then gaps:add(q.road, min(q.d0, q.d0 + q.dir * q.length), max(q.d0, q.d0 + q.dir * q.length), side + 2) end
		local count = max(1, ceil(q.length / 256))
		local function place(k) local d = q.length * k / count return steps.row(q.road, q.d0 + q.dir * d), q.wide * (1 - d / q.length) * (q.high == 1 and 1 or -1), q.d0 + q.dir * d end
		local function quad(material, ax, ay, bx, by, u0, u1)
			faces:add(q.road, material, 0, 0)
			for k = 1, count do
				local a, oa, da = place(q.dir > 0 and k - 1 or k)
				local b, ob, db = place(q.dir > 0 and k or k - 1)
				local function at(r, x, y, u, v) return points:add(1, r.x + r.rx * x + r.ux * y, r.y + r.ry * x + r.uy * y, r.z + r.rz * x + r.uz * y, u, v) end
				local c, d, e, f = at(a, ax + oa, ay, u0, da), at(a, bx + oa, by, u1, da), at(b, bx + ob, by, u1, db), at(b, ax + ob, ay, u0, db)
				tris:add(c, d, e, faces:count())
				tris:add(c, e, f, faces:count())
			end
		end
		if side >= 0 then
			sidesOf(q.road, function(s) if s.section == side then quad(s.section + 2, s.x0, s.y0, s.x1, s.y1, s.u0, s.u1) end end)
		else
			local x = q.high == 1 and r.deck1 or r.deck0
			if q.high == 1 then quad(0, x, 0, x, r.down, 0, -r.down) else quad(0, x, r.down, x, 0, -r.down, 0) end
		end
		if under then
			-- from the road's own edge on out
			faces:add(q.road, under.section + 2, 0, 0)
			local x = q.high == 1 and r.deck1 or r.deck0
			for k = 1, count do
				local a, oa, da = place(k - 1)
				local b, ob, db = place(k)
				local function at(r, x, u, v) return points:add(1, r.x + r.rx * x + r.ux * under.y0, r.y + r.ry * x + r.uy * under.y0, r.z + r.uz * under.y0, u, v) end
				local c, d, e, f = at(a, x, 0, da), at(a, x + oa, oa, da), at(b, x + ob, ob, db), at(b, x, 0, db)
				if (q.high == 1) == (q.dir > 0) then
					tris:add(c, d, e, faces:count())
					tris:add(c, e, f, faces:count())
				else
					tris:add(c, e, d, faces:count())
					tris:add(c, f, e, faces:count())
				end
			end
		end
	end
	done()
	steps.gaps(gaps)
end

function Merge()
	cuts, firstCut = List "road from to", List "at"
	for i = 1, Cut:count() do local c = Cut:get(i) cuts:add(c.road, c.from, c.to) end
	cuts:sort("road", "from")
	for i = 1, roads:count() do firstCut:add(0) end
	for i = cuts:count(), 1, -1 do firstCut:get(cuts:get(i).road).at = i end
	profile, firstSide = List "road section closed plain x0 y0 x1 y1 u0 u1", List "at"
	steps.profile(profile)
	for i = 1, roads:count() do firstSide:add(0) end
	for i = profile:count(), 1, -1 do firstSide:get(profile:get(i).road).at = i end
	meet()
	giveWay()
end

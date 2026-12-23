-- Where roads cross without meeting, one's sidewalks stop at the other's deck, and of two sidewalks on one spot the first
-- road's stays
local PassOver = 64		-- roads further apart in height than this pass over each other
local Bend = 768		-- how far round a bend between two roads that go on from each other doesn't count
local abs = math.abs
local function walk(r, side) return side < 0 and r.wide0 or r.wide1 end

function Cross()
	-- who meets whom, and the ends that go on from each other
	local meets, byNode = List "node road d x y z", 0
	steps.meets(meets, PassOver)
	local links, ons = List "road other", List "road other d far"
	local i = 1
	while i <= meets:count() do
		local last = i
		while last < meets:count() and meets:get(last + 1).node == meets:get(i).node do last = last + 1 end
		for a = i, last do
			for b = i, last do
				local p, q = meets:get(a), meets:get(b)
				if p.road ~= q.road then
					links:add(p.road, q.road)
					if last - i == 1 then ons:add(p.road, q.road, p.d, q.d) end
				end
			end
		end
		i = last + 1
	end
	local function firsts(list)
		list:sort("road", "other")
		local out = List "at"
		for r = 1, roads:count() do out:add(0) end
		for k = list:count(), 1, -1 do out:get(list:get(k).road).at = k end
		return out
	end
	local firstLink, firstOn = firsts(links), firsts(ons)
	local function linked(road, other)
		local k = firstLink:get(road).at
		while k > 0 and k <= links:count() and links:get(k).road == road do
			if links:get(k).other == other then return true end
			k = k + 1
		end
		return false
	end
	local function goesOn(road, other, d, far)
		local k = firstOn:get(road).at
		while k > 0 and k <= ons:count() and ons:get(k).road == road do
			local o = ons:get(k)
			if o.other == other and abs(o.d - d) < Bend and abs(o.far - far) < Bend then return true end
			k = k + 1
		end
		return false
	end

	-- each sidewalk, and the decks near it
	local walks, sides, near = List "group road from to low high", List "road side", List "group road from to"
	for r = 1, roads:count() do
		local one = roads:get(r)
		for side = -1, 1, 2 do
			if walk(one, side) > 0 then
				local g = sides:add(r, side)
				-- a unit in from its edges
				if side > 0 then walks:add(g, r, one.from, one.to, one.deck1 + 1, one.deck1 + one.wide1 - 1)
				else walks:add(g, r, one.from, one.to, one.deck0 - one.wide0 + 1, one.deck0 - 1) end
			end
		end
	end
	if walks:count() == 0 then return end
	local strips = steps.strips(walks)
	steps.near(strips, 0, near)
	local pieces, spots, theirs = List "group road from to", List "road x y d across z", List "road d x y z wx wy"
	for k = 1, near:count() do
		local n = near:get(k)
		if n.road ~= sides:get(n.group).road then
			InPieces(n.from, n.to, 256, function(a, b)
				pieces:add(n.group, n.road, a, b)
				theirs:add(n.road, (a + b) * 0.5, 0, 0, 0, 0, 0)
			end)
		end
	end
	steps.rows(theirs)
	for k = 1, pieces:count() do
		local s, t = walks:get(pieces:get(k).group), theirs:get(k)
		spots:add(s.road, t.x, t.y, s.from, s.to, 0)
	end
	steps.along(spots)
	local over = List "group road from to low high"
	for k = 1, pieces:count() do
		local p, q = pieces:get(k), spots:get(k)
		local s = sides:get(p.group)
		local d = (p.from + p.to) * 0.5
		if abs(theirs:get(k).z - q.z) <= PassOver and not goesOn(s.road, p.road, q.d, d) then
			local r = roads:get(p.road)
			-- both stay where they meet
			local whole = p.road < s.road and not linked(s.road, p.road)
			local last = over:count() > 0 and over:get(over:count())
			if last and last.group == p.group and last.road == p.road and last.to == p.from then last.to = p.to
			else over:add(p.group, p.road, p.from, p.to, r.deck0 - (whole and r.wide0 or 0), r.deck1 + (whole and r.wide1 or 0)) end
		end
	end
	local found = List "group from to low high"
	steps.lengths(steps.common(strips, steps.strips(over)), walks, found)
	local gaps = List "road from to side"
	for k = 1, found:count() do
		local f = found:get(k)
		local s = sides:get(f.group)
		gaps:add(s.road, f.from, f.to, s.side)
	end
	steps.gaps(gaps)
end

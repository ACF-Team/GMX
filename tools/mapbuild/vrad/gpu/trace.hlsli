// The scene's BVH and its triangles, as gmx_gpu.cpp builds them, and rays through it. Triangles count from both sides.
// A ray starts in a cell, at a float from the cell's corner, and meets a triangle in their cells' difference plus
// their floats' difference (gmx_gpu.h). The heightmap chunks have a BVH of their own, and a ray walks a chunk's cells
// in its own space: x and y in cells, heights along its up

static const float CellSize = 1024.0;

struct Node
{
	// From the world's origin, grown to take in float error. lo.w: a leaf's first triangle or an inner node's first
	// child (the second follows it); hi.w: a leaf's triangle count, 0 for an inner node
	float4 lo;
	float4 hi;
};

struct Tri
{
	// a from its cell's corner, then the edges to b and c. a.w, e1.w, e2.w: the cell
	float4 a;
	float4 e1;
	float4 e2;
};

struct GroundChunk
{
	// point (0, 0) at height 0 from the corner of cell. w: cells a side
	float4 origin;
	// w: its first height
	int4 cell;
	// a cell's step along x, then along y. w: its first block, its first hole word (NoHit for no holes)
	float4 x;
	float4 y;
	// w: its lowest height
	float4 up;
	// its highest height, its lookup triangle, cells on a block's side, blocks a side
	float4 more;
};

[[vk::binding(0)]] StructuredBuffer<Node> nodes;
[[vk::binding(1)]] StructuredBuffer<Tri> tris;
[[vk::binding(17)]] StructuredBuffer<GroundChunk> groundChunks;
[[vk::binding(18)]] StructuredBuffer<Node> groundNodes;
// by chunk, (cells + 1)^2 heights from its origin along its up, rows from y 0
[[vk::binding(19)]] StructuredBuffer<float> heights;
// by chunk, its blocks' lowest and highest point
[[vk::binding(20)]] StructuredBuffer<float2> blocks;
// by chunk with holes, a bit a cell
[[vk::binding(21)]] StructuredBuffer<uint> holes;

static const uint NoHit = 0xFFFFFFFFu;
// Nodes a ray visits at most. A ray takes hundreds: this only ends one that would hold the GPU past what Windows allows
static const uint MostSteps = 1u << 20;
// blocks and cells a ray walks through the heightmaps at most, for the same reason
static const uint MostGroundSteps = 1u << 18;
// slack on the heights a ray is checked against, for float error in its height
static const float HeightSlack = 0.05;

float3 Inverse(float3 d)
{
	float3 inv;
	inv.x = abs(d.x) > 1e-12 ? 1.0 / d.x : (d.x >= 0.0 ? 1e30 : -1e30);
	inv.y = abs(d.y) > 1e-12 ? 1.0 / d.y : (d.y >= 0.0 ? 1e30 : -1e30);
	inv.z = abs(d.z) > 1e-12 ? 1.0 / d.z : (d.z >= 0.0 ? 1e30 : -1e30);
	return inv;
}

// Where the ray meets a triangle short of tMax, Moller-Trumbore
bool Meets(Tri tri, int3 cell, float3 local, float3 d, float tMax, out float t, out float2 uv)
{
	t = 0.0;
	uv = float2(0, 0);
	float3 p = cross(d, tri.e2.xyz);
	float det = dot(tri.e1.xyz, p);
	if (abs(det) < 1e-12)
		return false;
	float invDet = 1.0 / det;
	int3 triCell = int3(asint(tri.a.w), asint(tri.e1.w), asint(tri.e2.w));
	float3 s = float3(cell - triCell) * CellSize + (local - tri.a.xyz);
	float u = dot(s, p) * invDet;
	if (u < 0.0 || u > 1.0)
		return false;
	float3 q = cross(s, tri.e1.xyz);
	float v = dot(d, q) * invDet;
	if (v < 0.0 || u + v > 1.0)
		return false;
	t = dot(tri.e2.xyz, q) * invDet;
	uv = float2(u, v);
	return t > 0.0 && t < tMax;
}

// Moller-Trumbore on three points, in whatever space the ray is
bool MeetsPoints(float3 p0, float3 p1, float3 p2, float3 o, float3 d, float tMax, out float t)
{
	t = 0.0;
	float3 e1 = p1 - p0;
	float3 e2 = p2 - p0;
	float3 p = cross(d, e2);
	float det = dot(e1, p);
	if (abs(det) < 1e-12)
		return false;
	float invDet = 1.0 / det;
	float3 s = o - p0;
	float u = dot(s, p) * invDet;
	if (u < 0.0 || u > 1.0)
		return false;
	float3 q = cross(s, e1);
	float v = dot(d, q) * invDet;
	if (v < 0.0 || u + v > 1.0)
		return false;
	t = dot(e2, q) * invDet;
	return t > 0.0 && t < tMax;
}

bool Overlaps(float a, float b, float lo, float hi)
{
	return max(a, b) >= lo - HeightSlack && min(a, b) <= hi + HeightSlack;
}

// Where a ray first meets chunk c short of tMax: how far, the point in its cells, and the way its surface faces there,
// up its side. It walks the chunk's blocks the ray passes through, and the cells of those whose heights it crosses
bool MeetsChunk(uint c, int3 cell, float3 local, float3 d, float tMax, inout uint steps, out float tHit, out float2 at, out float3 normal)
{
	tHit = tMax;
	at = float2(0, 0);
	normal = float3(0, 0, 1);
	GroundChunk g = groundChunks[c];
	int cells = (int)asuint(g.origin.w);
	if (cells == 0)
		return false;
	uint points = (uint)cells + 1;
	uint heightFirst = (uint)g.cell.w;
	uint blockFirst = asuint(g.x.w);
	uint holeFirst = asuint(g.y.w);
	int side = (int)asuint(g.more.z);
	int count = (int)asuint(g.more.w);

	// the ray in the chunk's space
	float3 rel = float3(cell - g.cell.xyz) * CellSize + (local - g.origin.xyz);
	float3 ix = g.x.xyz / dot(g.x.xyz, g.x.xyz);
	float3 iy = g.y.xyz / dot(g.y.xyz, g.y.xyz);
	float3 o = float3(dot(rel, ix), dot(rel, iy), dot(rel, g.up.xyz));
	float3 v = float3(dot(d, ix), dot(d, iy), dot(d, g.up.xyz));
	float3 inv = Inverse(v);
	float3 t0 = (float3(0.0, 0.0, g.up.w - HeightSlack) - o) * inv;
	float3 t1 = (float3(cells, cells, g.more.x + HeightSlack) - o) * inv;
	float enter = max(max(min(t0.x, t1.x), min(t0.y, t1.y)), max(min(t0.z, t1.z), 0.0));
	float leave = min(min(max(t0.x, t1.x), max(t0.y, t1.y)), min(max(t0.z, t1.z), tMax));
	if (enter > leave)
		return false;
	int stepX = v.x >= 0.0 ? 1 : -1;
	int stepY = v.y >= 0.0 ? 1 : -1;

	float2 first = o.xy + v.xy * enter;
	int bx = clamp((int)floor(first.x / side), 0, count - 1);
	int by = clamp((int)floor(first.y / side), 0, count - 1);
	float tb = enter;
	while (tb <= leave && ++steps < MostGroundSteps)
	{
		float blockX = ((bx + (stepX > 0 ? 1 : 0)) * side - o.x) * inv.x;
		float blockY = ((by + (stepY > 0 ? 1 : 0)) * side - o.y) * inv.y;
		float blockEnd = min(min(blockX, blockY), leave);
		float2 range = blocks[blockFirst + (uint)(by * count + bx)];
		if (Overlaps(o.z + v.z * tb, o.z + v.z * blockEnd, range.x, range.y))
		{
			float2 p = o.xy + v.xy * tb;
			int cx = clamp((int)floor(p.x), bx * side, bx * side + side - 1);
			int cy = clamp((int)floor(p.y), by * side, by * side + side - 1);
			float tc = tb;
			while (tc <= blockEnd && ++steps < MostGroundSteps)
			{
				float cellX = ((cx + (stepX > 0 ? 1 : 0)) - o.x) * inv.x;
				float cellY = ((cy + (stepY > 0 ? 1 : 0)) - o.y) * inv.y;
				float cellEnd = min(min(cellX, cellY), blockEnd);
				uint bit = (uint)(cy * cells + cx);
				bool hole = holeFirst != NoHit && ((holes[holeFirst + bit / 32] >> (bit % 32)) & 1) != 0;
				if (!hole)
				{
					uint at00 = heightFirst + (uint)cy * points + (uint)cx;
					float h00 = heights[at00];
					float h10 = heights[at00 + 1];
					float h01 = heights[at00 + points];
					float h11 = heights[at00 + points + 1];
					float lo = min(min(h00, h10), min(h01, h11));
					float hi = max(max(h00, h10), max(h01, h11));
					if (Overlaps(o.z + v.z * tc, o.z + v.z * cellEnd, lo, hi))
					{
						float3 p00 = float3(cx, cy, h00);
						float3 p10 = float3(cx + 1, cy, h10);
						float3 p11 = float3(cx + 1, cy + 1, h11);
						float3 p01 = float3(cx, cy + 1, h01);
						// cut from (0, 0) to (1, 1): the x side's triangle, then the y side's
						int which = 0;
						float t;
						if (MeetsPoints(p00, p10, p11, o, v, tHit, t))
						{
							tHit = t;
							which = 1;
						}
						if (MeetsPoints(p00, p11, p01, o, v, tHit, t))
						{
							tHit = t;
							which = 2;
						}
						if (which != 0)
						{
							at = o.xy + v.xy * tHit;
							float3 diagonal = g.x.xyz + g.y.xyz + g.up.xyz * (h11 - h00);
							if (which == 1)
								normal = cross(g.x.xyz + g.up.xyz * (h10 - h00), diagonal);
							else
								normal = cross(diagonal, g.y.xyz + g.up.xyz * (h01 - h00));
							normal = normalize(normal);
							if (dot(normal, g.up.xyz) < 0.0)
								normal = -normal;
							return true;
						}
					}
				}
				if (cellX < cellY)
				{
					cx += stepX;
					tc = cellX;
					if (cx < bx * side || cx >= bx * side + side)
						break;
				}
				else
				{
					cy += stepY;
					tc = cellY;
					if (cy < by * side || cy >= by * side + side)
						break;
				}
			}
		}
		if (blockX < blockY)
		{
			bx += stepX;
			tb = blockX;
			if (bx < 0 || bx >= count)
				break;
		}
		else
		{
			by += stepY;
			tb = blockY;
			if (by < 0 || by >= count)
				break;
		}
	}
	return false;
}

// The nearest heightmap chunk a ray meets short of tMax, or with any the first it finds: its index in groundChunks,
// how far, the point in its cells and the way it faces there
bool ClosestGround(int3 cell, float3 local, float3 d, float tMax, bool any, out float tHit, out uint chunk, out float2 at, out float3 normal)
{
	float3 o = float3(cell) * CellSize + local;
	float3 inv = Inverse(d);
	tHit = tMax;
	chunk = NoHit;
	at = float2(0, 0);
	normal = float3(0, 0, 1);
	uint stack[64];
	int depth = 0;
	stack[depth++] = 0;
	uint steps = 0;
	uint walked = 0;
	while (depth > 0 && ++steps < MostSteps)
	{
		Node node = groundNodes[stack[--depth]];
		float3 t0 = (node.lo.xyz - o) * inv;
		float3 t1 = (node.hi.xyz - o) * inv;
		float3 near = min(t0, t1);
		float3 far = max(t0, t1);
		float enter = max(max(near.x, near.y), max(near.z, 0.0));
		float leave = min(min(far.x, far.y), min(far.z, tHit));
		if (enter > leave)
			continue;
		uint first = asuint(node.lo.w);
		uint count = asuint(node.hi.w);
		if (count == 0)
		{
			if (depth < 62)
			{
				stack[depth++] = first + 1;
				stack[depth++] = first;
			}
			continue;
		}
		for (uint i = first; i < first + count; ++i)
		{
			float t;
			float2 place;
			float3 facing;
			if (MeetsChunk(i, cell, local, d, tHit, walked, t, place, facing))
			{
				tHit = t;
				chunk = i;
				at = place;
				normal = facing;
				if (any)
					return true;
			}
		}
	}
	return chunk != NoHit;
}

// The closest triangle a ray hits short of tMax: its index in tris and its barycentrics
bool Closest(int3 cell, float3 local, float3 d, float tMax, out float tHit, out uint hit, out float2 uv)
{
	float3 o = float3(cell) * CellSize + local;
	float3 inv = Inverse(d);
	tHit = tMax;
	hit = NoHit;
	uv = float2(0, 0);
	uint stack[64];
	int depth = 0;
	stack[depth++] = 0;
	uint steps = 0;
	while (depth > 0 && ++steps < MostSteps)
	{
		Node node = nodes[stack[--depth]];
		float3 t0 = (node.lo.xyz - o) * inv;
		float3 t1 = (node.hi.xyz - o) * inv;
		float3 near = min(t0, t1);
		float3 far = max(t0, t1);
		float enter = max(max(near.x, near.y), max(near.z, 0.0));
		float leave = min(min(far.x, far.y), min(far.z, tHit));
		if (enter > leave)
			continue;
		uint first = asuint(node.lo.w);
		uint count = asuint(node.hi.w);
		if (count == 0)
		{
			if (depth < 62)
			{
				stack[depth++] = first + 1;
				stack[depth++] = first;
			}
			continue;
		}
		for (uint i = first; i < first + count; ++i)
		{
			float t;
			float2 bary;
			if (Meets(tris[i], cell, local, d, tHit, t, bary))
			{
				tHit = t;
				hit = i;
				uv = bary;
			}
		}
	}
	return hit != NoHit;
}

// Whether a ray hits anything short of tMax, a triangle or a heightmap
bool Occluded(int3 cell, float3 local, float3 d, float tMax)
{
	float3 o = float3(cell) * CellSize + local;
	float3 inv = Inverse(d);
	uint stack[64];
	int depth = 0;
	stack[depth++] = 0;
	uint steps = 0;
	while (depth > 0 && ++steps < MostSteps)
	{
		Node node = nodes[stack[--depth]];
		float3 t0 = (node.lo.xyz - o) * inv;
		float3 t1 = (node.hi.xyz - o) * inv;
		float3 near = min(t0, t1);
		float3 far = max(t0, t1);
		float enter = max(max(near.x, near.y), max(near.z, 0.0));
		float leave = min(min(far.x, far.y), min(far.z, tMax));
		if (enter > leave)
			continue;
		uint first = asuint(node.lo.w);
		uint count = asuint(node.hi.w);
		if (count == 0)
		{
			if (depth < 62)
			{
				stack[depth++] = first + 1;
				stack[depth++] = first;
			}
			continue;
		}
		for (uint i = first; i < first + count; ++i)
		{
			float t;
			float2 bary;
			if (Meets(tris[i], cell, local, d, tMax, t, bary))
				return true;
		}
	}
	float t;
	uint chunk;
	float2 at;
	float3 normal;
	return ClosestGround(cell, local, d, tMax, true, t, chunk, at, normal);
}

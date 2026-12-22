#pragma once

// A GMX map's sweeps (gmxmap.h) made into meshes, a cell at a time: what the game draws, traces and collides with, and
// what the compiler checks against the editor's geometry.
// A section's faces are between each of its points and the next along each step of the path, facing the way the path's
// direction crossed with the points' direction faces. Their normals are the section's own, turned by each row: points
// where the section bends less than SmoothAngle are shaded smooth across it, the rest have a vertex each side.
// Header only

#include "gmxbuilding.h"
#include "gmxmap.h"

#include <zstd.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace gmxsweep
{
	/// The sweep lumps' records
	struct Data
	{
		std::vector<gmxmap::SweepProfile> profiles;
		std::vector<gmxmap::SweepSection> sections;
		std::vector<gmxmap::SweepPoint> points;
		std::vector<gmxmap::SweepCell> cells;
		std::vector<gmxmap::Sweep> sweeps;
		std::vector<gmxmap::SweepRow> rows;
		std::vector<gmxmap::SweepShape> shapes;
		std::vector<std::uint32_t> quadMaterials;
		std::vector<gmxmap::BuildingStyle> buildingStyles;
		std::vector<gmxmap::BuildingFar> buildingFar;
		/// SWEEP_SHAPE_DATA whole, when it's held
		std::vector<std::uint8_t> shapeData;
		/// A stretch of SWEEP_SHAPE_DATA from where it's kept, when it isn't held. False when it can't be read
		std::function<bool(std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out)> readShapeData;

		bool Empty() const { return cells.empty(); }
	};

	/// A cell's block of SWEEP_SHAPE_DATA unpacked
	struct CellShapes
	{
		std::vector<gmxmap::SweepShapeVertex> vertices;
		std::vector<std::uint16_t> indices;
		std::vector<gmxmap::SweepQuadSet> quadSets;
		std::vector<gmxmap::SweepQuad> quads;
		std::vector<gmxmap::Building> buildings;
		std::vector<gmxmap::BuildingPoint> buildingPoints;
	};

	/// A stretch of SWEEP_SHAPE_DATA unpacked, full bytes of it. False when it can't be read
	inline bool Unpack(const Data& data, std::uint64_t offset, std::uint32_t length, std::size_t full, std::vector<std::uint8_t>& block)
	{
		std::vector<std::uint8_t> read;
		const std::uint8_t* packed = nullptr;
		if (data.readShapeData)
		{
			if (!data.readShapeData(offset, length, read) || read.size() != length)
				return false;
			packed = read.data();
		}
		else if (offset + length <= data.shapeData.size())
			packed = data.shapeData.data() + offset;
		else
			return false;
		block.resize(full);
		auto made = ZSTD_decompress(block.data(), block.size(), packed, length);
		return !ZSTD_isError(made) && made == block.size();
	}

	/// A cell's shapes' vertices and indices. False when its block can't be read or isn't what its shapes take it to be:
	/// the cell is made without its shapes then
	inline bool UnpackShapes(const Data& data, const gmxmap::SweepCell& cell, CellShapes& out)
	{
		out.vertices.clear();
		out.indices.clear();
		out.quadSets.clear();
		out.quads.clear();
		out.buildings.clear();
		out.buildingPoints.clear();
		if (cell.shapeDataLength == 0)
			return cell.shapeCount == 0;
		if (cell.shapeDataFull < sizeof(gmxmap::SweepShapeBlock))
			return false;
		std::vector<std::uint8_t> block;
		if (!Unpack(data, cell.shapeData, cell.shapeDataLength, cell.shapeDataFull, block))
			return false;
		gmxmap::SweepShapeBlock header;
		std::memcpy(&header, block.data(), sizeof(header));
		const std::uint64_t vertexBytes = std::uint64_t{header.vertexCount} * sizeof(gmxmap::SweepShapeVertex);
		const std::uint64_t indexBytes = std::uint64_t{header.indexCount} * sizeof(std::uint16_t);
		const std::uint64_t setBytes = std::uint64_t{header.quadSetCount} * sizeof(gmxmap::SweepQuadSet);
		const std::uint64_t quadBytes = std::uint64_t{header.quadCount} * sizeof(gmxmap::SweepQuad);
		const std::uint64_t buildingBytes = std::uint64_t{header.buildingCount} * sizeof(gmxmap::Building);
		const std::uint64_t pointBytes = std::uint64_t{header.buildingPointCount} * sizeof(gmxmap::BuildingPoint);
		if (sizeof(header) + vertexBytes + indexBytes + setBytes + quadBytes + buildingBytes + pointBytes != block.size())
			return false;
		out.vertices.resize(header.vertexCount);
		out.indices.resize(header.indexCount);
		out.quadSets.resize(header.quadSetCount);
		out.quads.resize(header.quadCount);
		out.buildings.resize(header.buildingCount);
		out.buildingPoints.resize(header.buildingPointCount);
		const std::uint8_t* at = block.data() + sizeof(header);
		if (vertexBytes)
			std::memcpy(out.vertices.data(), at, vertexBytes);
		at += vertexBytes;
		if (indexBytes)
			std::memcpy(out.indices.data(), at, indexBytes);
		at += indexBytes;
		if (setBytes)
			std::memcpy(out.quadSets.data(), at, setBytes);
		at += setBytes;
		if (quadBytes)
			std::memcpy(out.quads.data(), at, quadBytes);
		at += quadBytes;
		if (buildingBytes)
			std::memcpy(out.buildings.data(), at, buildingBytes);
		at += buildingBytes;
		if (pointBytes)
			std::memcpy(out.buildingPoints.data(), at, pointBytes);
		for (const auto& set : out.quadSets)
		{
			if (std::uint64_t{set.quadFirst} + set.quadCount > header.quadCount)
				return false;
		}
		for (std::uint32_t s = cell.shapeFirst; s < cell.shapeFirst + cell.shapeCount; ++s)
		{
			const auto& shape = data.shapes[s];
			if (std::uint64_t{shape.vertexFirst} + shape.vertexCount > header.vertexCount || std::uint64_t{shape.indexFirst} + shape.indexCount > header.indexCount)
				return false;
			for (std::uint32_t i = 0; i < shape.indexCount; ++i)
			{
				if (out.indices[shape.indexFirst + i] >= shape.vertexCount)
					return false;
			}
		}
		return true;
	}

	/// Whether every record's ranges are inside the lumps, as Build takes them to be. False with why. The cells' blocks
	/// of shape data are looked at as they're unpacked
	inline bool Valid(const Data& data, std::size_t materialCount, std::string* error = nullptr)
	{
		auto fail = [&](const char* what) {
			if (error)
				*error = what;
			return false;
		};
		auto inside = [](std::uint64_t first, std::uint64_t count, std::size_t size) { return first + count <= size; };
		for (const auto& profile : data.profiles)
		{
			if (!inside(profile.sectionFirst, profile.sectionCount, data.sections.size()))
				return fail("a sweep profile's sections are past SWEEP_SECTIONS");
		}
		for (const auto& section : data.sections)
		{
			if (section.pointCount < 2 || !inside(section.pointFirst, section.pointCount, data.points.size()))
				return fail("a sweep section's points are past SWEEP_POINTS");
			if (section.material != gmxmap::NoIndex && section.material >= materialCount)
				return fail("a sweep section's material is past MATERIALS");
		}
		for (const auto& cell : data.cells)
		{
			if (!inside(cell.sweepFirst, cell.sweepCount, data.sweeps.size()) || !inside(cell.shapeFirst, cell.shapeCount, data.shapes.size()))
				return fail("a sweep cell's records are past SWEEPS or SWEEP_SHAPES");
		}
		for (const auto& sweep : data.sweeps)
		{
			if (sweep.profile >= data.profiles.size() || sweep.material >= materialCount)
				return fail("a sweep's profile or material is past its lump");
			if (sweep.rowCount < 2 || !inside(sweep.rowFirst, sweep.rowCount, data.rows.size()))
				return fail("a sweep's rows are past SWEEP_ROWS");
		}
		for (const auto& shape : data.shapes)
		{
			if (shape.material >= materialCount || shape.vertexCount > 65536 || shape.indexCount % 3 != 0)
				return fail("a sweep shape's material is past MATERIALS, or its counts are wrong");
		}
		for (const auto& style : data.buildingStyles)
		{
			for (auto material : {style.wall, style.ground, style.roofFlat, style.roofPitched, style.flat})
			{
				if (material != gmxmap::NoIndex && material >= materialCount)
					return fail("a building style's material is past MATERIALS");
			}
		}
		for (const auto& square : data.buildingFar)
		{
			if (square.level > 24 || square.count > 1u << 22)
				return fail("a far square of buildings has too many");
		}
		for (auto material : data.quadMaterials)
		{
			if (material >= materialCount)
				return fail("a sweep quad material is past MATERIALS");
		}
		return true;
	}

	/// From its cell's corner at its base
	struct Vertex
	{
		float position[3];
		/// gmxmap::PackNormal
		std::uint32_t normal;
		/// In texels
		float uv[2];
		/// 0xAARRGGBB
		std::uint32_t colour = 0xFFFFFFFFu;
	};

	/// A cell's triangles of one material, colliding or not
	struct Part
	{
		/// MATERIALS
		std::uint32_t material = 0;
		bool collides = false;
		/// Triangle lists into the cell's vertices
		std::vector<std::uint32_t> indices;
	};

	struct Cell
	{
		std::vector<Vertex> vertices;
		std::vector<Part> parts;
	};

	/// A section's adjoining faces within this of each other share their vertices and are shaded smooth: its cosine
	inline constexpr float SmoothAngle = 0.9f;

	namespace detail
	{
		inline Part& PartOf(Cell& cell, std::uint32_t material, bool collides)
		{
			for (auto& part : cell.parts)
			{
				if (part.material == material && part.collides == collides)
					return part;
			}
			cell.parts.push_back({material, collides, {}});
			return cell.parts.back();
		}

		/// A vertex's place in a section: its point, the normal there in the section's plane and how far across it is
		struct Column
		{
			std::uint32_t point;
			float normal[2];
			float across;
		};
	}

	/// A sweep's faces of one section, added to a cell
	inline void AddSection(const Data& data, const gmxmap::Sweep& sweep, const gmxmap::SweepSection& section, Cell& cell)
	{
		const auto* points = data.points.data() + section.pointFirst;
		const auto* rows = data.rows.data() + sweep.rowFirst;
		const std::uint32_t pointCount = section.pointCount;
		const bool closed = (section.flags & gmxmap::SectionClosed) != 0;
		const std::uint32_t faceCount = closed ? pointCount : pointCount - 1;

		// each face's normal in the section's plane, and how far across each point is
		std::vector<float> normals(static_cast<std::size_t>(faceCount) * 2), across(pointCount + 1, 0.0f);
		for (std::uint32_t f = 0; f < faceCount; ++f)
		{
			const auto& p = points[f];
			const auto& q = points[(f + 1) % pointCount];
			float dx = q.x - p.x, dy = q.y - p.y;
			float length = std::sqrt(dx * dx + dy * dy);
			across[f + 1] = across[f] + length;
			normals[f * 2] = length > 0.0f ? dy / length : 0.0f;
			normals[f * 2 + 1] = length > 0.0f ? -dx / length : 1.0f;
		}
		// a face's first and last vertex in a row: shared with the face before where the two are near enough to flat
		std::vector<detail::Column> columns;
		std::vector<std::uint32_t> first(faceCount), last(faceCount);
		for (std::uint32_t f = 0; f < faceCount; ++f)
		{
			bool shared = f > 0 && normals[f * 2] * normals[(f - 1) * 2] + normals[f * 2 + 1] * normals[(f - 1) * 2 + 1] > SmoothAngle;
			if (shared)
			{
				first[f] = last[f - 1];
				auto& column = columns[first[f]];
				float x = column.normal[0] + normals[f * 2], y = column.normal[1] + normals[f * 2 + 1];
				float length = std::sqrt(x * x + y * y);
				column.normal[0] = x / length;
				column.normal[1] = y / length;
			}
			else
			{
				first[f] = static_cast<std::uint32_t>(columns.size());
				columns.push_back({f, {normals[f * 2], normals[f * 2 + 1]}, across[f]});
			}
			last[f] = static_cast<std::uint32_t>(columns.size());
			columns.push_back({(f + 1) % pointCount, {normals[f * 2], normals[f * 2 + 1]}, across[f + 1]});
		}

		const float scaleU = sweep.scale[0] != 0.0f ? sweep.scale[0] : 1.0f, scaleV = sweep.scale[1] != 0.0f ? sweep.scale[1] : 1.0f;
		const auto base = static_cast<std::uint32_t>(cell.vertices.size());
		const auto columnCount = static_cast<std::uint32_t>(columns.size());
		cell.vertices.reserve(cell.vertices.size() + static_cast<std::size_t>(sweep.rowCount) * columnCount);
		for (std::uint32_t r = 0; r < sweep.rowCount; ++r)
		{
			const auto& row = rows[r];
			float right[3], up[3];
			for (int axis = 0; axis < 3; ++axis)
			{
				right[axis] = static_cast<float>(row.right[axis]) / 32767.0f;
				up[axis] = static_cast<float>(row.up[axis]) / 32767.0f;
			}
			float v = row.along / scaleV + sweep.shift[1];
			for (const auto& column : columns)
			{
				const auto& point = points[column.point];
				Vertex vertex;
				float normal[3];
				for (int axis = 0; axis < 3; ++axis)
				{
					vertex.position[axis] = row.position[axis] + (right[axis] * point.x + up[axis] * point.y) * row.radius;
					normal[axis] = right[axis] * column.normal[0] + up[axis] * column.normal[1];
				}
				vertex.normal = gmxmap::PackNormal(normal[0], normal[1], normal[2]);
				vertex.uv[0] = column.across * row.radius / scaleU + sweep.shift[0];
				vertex.uv[1] = v;
				cell.vertices.push_back(vertex);
			}
		}
		auto& part = detail::PartOf(cell, section.material != gmxmap::NoIndex ? section.material : sweep.material,
			(sweep.flags & gmxmap::SweepCollides) != 0);
		part.indices.reserve(part.indices.size() + static_cast<std::size_t>(sweep.rowCount - 1) * faceCount * 6);
		for (std::uint32_t r = 0; r + 1 < sweep.rowCount; ++r)
		{
			std::uint32_t here = base + r * columnCount, next = here + columnCount;
			for (std::uint32_t f = 0; f < faceCount; ++f)
			{
				std::uint32_t a = here + first[f], b = here + last[f], c = next + last[f], d = next + first[f];
				for (auto index : {a, b, c, a, c, d})
					part.indices.push_back(index);
			}
		}
	}

	inline void AddBuildings(const Data& data, const CellShapes& shapes, bool full, Cell& out);

	/// A cell's sweeps, shapes, quads and buildings as triangles. data is Valid. Quads of a material past materialCount are
	/// left out
	inline void Build(const Data& data, std::uint32_t cellIndex, Cell& out, std::size_t materialCount = ~std::size_t{0}, bool buildings = true)
	{
		out.vertices.clear();
		out.parts.clear();
		const auto& cell = data.cells[cellIndex];
		for (std::uint32_t s = cell.sweepFirst; s < cell.sweepFirst + cell.sweepCount; ++s)
		{
			const auto& sweep = data.sweeps[s];
			const auto& profile = data.profiles[sweep.profile];
			for (std::uint32_t k = profile.sectionFirst; k < profile.sectionFirst + profile.sectionCount; ++k)
				AddSection(data, sweep, data.sections[k], out);
		}
		CellShapes shapes;
		if (!UnpackShapes(data, cell, shapes))
			return;
		for (std::uint32_t s = cell.shapeFirst; s < cell.shapeFirst + cell.shapeCount; ++s)
		{
			const auto& shape = data.shapes[s];
			const auto base = static_cast<std::uint32_t>(out.vertices.size());
			for (std::uint32_t v = 0; v < shape.vertexCount; ++v)
			{
				const auto& in = shapes.vertices[shape.vertexFirst + v];
				out.vertices.push_back({{in.position[0], in.position[1], in.position[2]}, in.normal, {in.uv[0], in.uv[1]}});
			}
			auto& part = detail::PartOf(out, shape.material, (shape.flags & gmxmap::SweepCollides) != 0);
			for (std::uint32_t i = 0; i < shape.indexCount; ++i)
				part.indices.push_back(base + shapes.indices[shape.indexFirst + i]);
		}
		for (const auto& set : shapes.quadSets)
		{
			if (set.material >= materialCount)
				continue;
			const float front[3] = {set.right[1] * set.up[2] - set.right[2] * set.up[1], set.right[2] * set.up[0] - set.right[0] * set.up[2],
				set.right[0] * set.up[1] - set.right[1] * set.up[0]};
			const auto normal = gmxmap::PackNormal(front[0], front[1], front[2]);
			auto& part = detail::PartOf(out, set.material, false);
			for (std::uint32_t q = set.quadFirst; q < set.quadFirst + set.quadCount; ++q)
			{
				const auto& quad = shapes.quads[q];
				const auto base = static_cast<std::uint32_t>(out.vertices.size());
				// left top, right top, right bottom, left bottom: clockwise seen from the front
				const std::int16_t across[4] = {quad.left, quad.right, quad.right, quad.left}, high[4] = {quad.top, quad.top, quad.bottom, quad.bottom};
				const std::uint16_t us[4] = {quad.u0, quad.u1, quad.u1, quad.u0}, vs[4] = {quad.v0, quad.v0, quad.v1, quad.v1};
				for (int k = 0; k < 4; ++k)
				{
					const float x = across[k] * gmxmap::SweepQuadStep, y = high[k] * gmxmap::SweepQuadStep;
					out.vertices.push_back({{set.origin[0] + set.right[0] * x + set.up[0] * y, set.origin[1] + set.right[1] * x + set.up[1] * y,
												set.origin[2] + set.right[2] * x + set.up[2] * y},
						normal, {us[k] / 16.0f, vs[k] / 16.0f}});
				}
				for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
					part.indices.push_back(base + i);
			}
		}
		if (buildings)
			AddBuildings(data, shapes, true, out);
	}

	/// A cell's buildings, added to out
	inline void AddBuildings(const Data& data, const CellShapes& shapes, bool full, Cell& out)
	{
		for (const auto& building : shapes.buildings)
		{
			if (building.style >= data.buildingStyles.size() || std::uint64_t{building.pointFirst} + building.pointCount > shapes.buildingPoints.size())
				continue;
			gmxbuilding::Make(building, shapes.buildingPoints.data() + building.pointFirst, data.buildingStyles[building.style], full,
				[&](std::uint32_t material, const gmxbuilding::Vertex* vertices, int count, bool collides) {
					const auto base = static_cast<std::uint32_t>(out.vertices.size());
					for (int k = 0; k < count; ++k)
					{
						const auto& in = vertices[k];
						out.vertices.push_back({{in.position[0], in.position[1], in.position[2]}, gmxmap::PackNormal(in.normal[0], in.normal[1], in.normal[2]),
							{in.uv[0], in.uv[1]}, in.colour});
					}
					auto& part = detail::PartOf(out, material, collides);
					for (std::uint32_t k = 2; k < static_cast<std::uint32_t>(count); ++k)
					{
						for (auto i : {0u, k - 1, k})
							part.indices.push_back(base + i);
					}
				});
		}
	}

	/// A building as a box from low to high, l by s to each side of its middle, its long side going along ax ay, in two
	/// colours. rise: a pitched roof's
	struct Box
	{
		float cx, cy, ax, ay, low, high, l, s, rise;
		std::uint32_t wall, roof;
	};

	inline void AddBox(const Box& box, std::uint32_t material, Cell& out)
	{
		auto& part = detail::PartOf(out, material, false);
		const auto [cx, cy, ax, ay, low, high, l, s, rise, wall, roof] = box;
		auto face = [&](const float (&at)[4][3], float nx, float ny, float nz, std::uint32_t colour) {
			const auto base = static_cast<std::uint32_t>(out.vertices.size());
			const auto normal = gmxmap::PackNormal(nx, ny, nz);
			for (const auto& p : at)
				out.vertices.push_back({{cx + ax * p[0] - ay * p[1], cy + ay * p[0] + ax * p[1], p[2]}, normal, {0, 0}, colour});
			for (auto i : {0u, 1u, 2u, 0u, 2u, 3u})
				part.indices.push_back(base + i);
		};
		// clockwise seen from outside
		face({{-l, -s, high}, {l, -s, high}, {l, -s, low}, {-l, -s, low}}, ay, -ax, 0, wall);
		face({{l, s, high}, {-l, s, high}, {-l, s, low}, {l, s, low}}, -ay, ax, 0, wall);
		face({{l, -s, high}, {l, s, high}, {l, s, low}, {l, -s, low}}, ax, ay, 0, wall);
		face({{-l, s, high}, {-l, -s, high}, {-l, -s, low}, {-l, s, low}}, -ax, -ay, 0, wall);
		if (rise <= 0.0f)
		{
			face({{-l, s, high}, {l, s, high}, {l, -s, high}, {-l, -s, high}}, 0, 0, 1, roof);
			return;
		}
		// two slopes to a ridge along it, their ends in with it
		const float ridge = l > s ? l - s : 0.0f, slant = std::sqrt(s * s + rise * rise), up = s / slant, out1 = rise / slant;
		face({{-ridge, 0, high + rise}, {ridge, 0, high + rise}, {l, -s, high}, {-l, -s, high}}, ay * out1, -ax * out1, up, roof);
		face({{ridge, 0, high + rise}, {-ridge, 0, high + rise}, {-l, s, high}, {l, s, high}}, -ay * out1, ax * out1, up, roof);
		face({{ridge, 0, high + rise}, {ridge, 0, high + rise}, {l, s, high}, {l, -s, high}}, ax * out1, ay * out1, up, roof);
		face({{-ridge, 0, high + rise}, {-ridge, 0, high + rise}, {-l, -s, high}, {-l, s, high}}, -ax * out1, -ay * out1, up, roof);
	}

	/// The box for where it's a pixel or two: its walls share their corners, which face outwards, under a flat roof
	inline void AddTinyBox(const Box& box, std::uint32_t material, Cell& out)
	{
		auto& part = detail::PartOf(out, material, false);
		const auto base = static_cast<std::uint32_t>(out.vertices.size());
		const float top = box.high + box.rise * 0.5f;
		// anticlockwise from above
		const float xs[4] = {-1, 1, 1, -1}, ys[4] = {-1, -1, 1, 1};
		const auto up = gmxmap::PackNormal(0, 0, 1);
		for (int ring = 0; ring < 3; ++ring)
		{
			for (int k = 0; k < 4; ++k)
			{
				const float x = xs[k] * box.l, y = ys[k] * box.s, nx = xs[k] * 0.7071068f, ny = ys[k] * 0.7071068f;
				out.vertices.push_back({{box.cx + box.ax * x - box.ay * y, box.cy + box.ay * x + box.ax * y, ring == 0 ? box.low : top},
					ring == 2 ? up : gmxmap::PackNormal(box.ax * nx - box.ay * ny, box.ay * nx + box.ax * ny, 0), {0, 0}, ring == 2 ? box.roof : box.wall});
			}
		}
		for (std::uint32_t k = 0; k < 4; ++k)
		{
			const std::uint32_t next = (k + 1) % 4;
			for (auto i : {4 + k, 4 + next, next, 4 + k, next, k})
				part.indices.push_back(base + i);
		}
		for (auto i : {11u, 10u, 9u, 11u, 9u, 8u})
			part.indices.push_back(base + i);
	}

	/// A far square's boxes, from its corner at its base. False when they can't be read
	inline bool BuildFarBuildings(const Data& data, const gmxmap::BuildingFar& square, std::uint32_t material, Cell& out)
	{
		std::vector<std::uint8_t> block;
		if (!square.count || !Unpack(data, square.data, square.dataLength, std::size_t{square.count} * sizeof(gmxmap::BuildingBox), block))
			return square.count == 0;
		const float step = static_cast<float>(gmxmap::SweepCellSize * gmxmap::BuildingFarCells * static_cast<double>(1u << square.level) / 65536.0);
		out.vertices.reserve(out.vertices.size() + std::size_t{square.count} * 12);
		detail::PartOf(out, material, false).indices.reserve(std::size_t{square.count} * 30);
		for (std::uint32_t b = 0; b < square.count; ++b)
		{
			gmxmap::BuildingBox box;
			std::memcpy(&box, block.data() + std::size_t{b} * sizeof(box), sizeof(box));
			const float angle = static_cast<float>(box.turn) * 3.14159265f / 256.0f, low = box.bottom;
			AddTinyBox({static_cast<float>(box.x) * step, static_cast<float>(box.y) * step, std::cos(angle), std::sin(angle), low, low + static_cast<float>(box.height),
				static_cast<float>(box.halfLong), static_cast<float>(box.halfShort), static_cast<float>(box.rise) * 4.0f, box.wall, box.roof}, material, out);
		}
		return true;
	}

	/// A cell's buildings for a little way off: the big ones' walls and roofs alone, the rest boxes
	inline void AddPlainBuildings(const Data& data, const CellShapes& shapes, Cell& out)
	{
		CellShapes big;
		std::vector<gmxbuilding::Point> outline;
		for (const auto& building : shapes.buildings)
		{
			if (building.style >= data.buildingStyles.size() || std::uint64_t{building.pointFirst} + building.pointCount > shapes.buildingPoints.size())
				continue;
			const auto& style = data.buildingStyles[building.style];
			outline.clear();
			for (std::uint32_t p = 0; p < building.pointCount; ++p)
				outline.push_back({static_cast<float>(shapes.buildingPoints[building.pointFirst + p].x), static_cast<float>(shapes.buildingPoints[building.pointFirst + p].y)});
			gmxbuilding::Point middle{}, along{1, 0};
			Box box{};
			if (outline.size() >= 3)
				gmxbuilding::Rectangle(outline, middle, along, box.l, box.s);
			if (box.l > 700.0f || building.eave - building.ground > 1500.0f)
			{
				big.buildings.push_back(building);
				continue;
			}
			// as much ground as the outline covers
			float area = 0.0f;
			for (std::size_t p = 0; p < outline.size(); ++p)
			{
				const auto &a = outline[p], &b = outline[(p + 1) % outline.size()];
				area += ((a.x - middle.x) * (b.y - middle.y) - (b.x - middle.x) * (a.y - middle.y)) * 0.5f;
			}
			const float share = area / (box.l * box.s * 4.0f > 1.0f ? box.l * box.s * 4.0f : 1.0f);
			const float by = std::sqrt(share < 0.1f ? 0.1f : share > 1.0f ? 1.0f : share);
			const bool pitched = building.roof != gmxmap::RoofFlat;
			box.cx = middle.x, box.cy = middle.y, box.ax = along.x, box.ay = along.y;
			box.l *= by, box.s *= by;
			box.low = building.ground, box.high = building.eave;
			box.rise = pitched ? std::min(box.s * style.pitch, gmxmap::BuildingMostRoof) : 0.0f;
			const auto tint = style.tintCount ? style.tints[building.seed % std::min(style.tintCount, gmxmap::BuildingTints)] : 0xFFFFFFFFu;
			box.wall = 0xFF000000u;
			for (int shift = 0; shift < 24; shift += 8)
				box.wall |= (((style.wallColour >> shift) & 255u) * ((tint >> shift) & 255u) / 255u) << shift;
			box.roof = pitched ? style.pitchedColour : style.flatColour;
			AddBox(box, style.flat, out);
		}
		if (big.buildings.empty())
			return;
		big.buildingPoints = shapes.buildingPoints;
		AddBuildings(data, big, false, out);
	}

	/// How much of a cell is left for drawing it far off
	struct FarDetail
	{
		/// How far a path's strip may be from the path. It's that much wider each side, to cover what the path does
		float tolerance = 16.0f;
		/// The longest a strip goes without a row
		float longest = 4096.0f;
		/// Sections narrower than this are left out
		float narrowest = 0.0f;
		/// Shapes that face up are kept
		bool shapes = true;
		/// Buildings are kept, big ones' walls and roofs alone and the rest as boxes
		bool buildings = false;
	};

	namespace detail
	{
		/// The rows of a path kept so that it stays within tolerance of every row, between first and last
		inline void KeepRows(const gmxmap::SweepRow* rows, std::uint32_t first, std::uint32_t last, float tolerance, std::vector<bool>& kept)
		{
			if (last <= first + 1)
				return;
			const auto& a = rows[first].position;
			const auto& b = rows[last].position;
			float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			float lengthSquared = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
			float worst = -1.0f;
			std::uint32_t at = first;
			for (std::uint32_t r = first + 1; r < last; ++r)
			{
				const auto& p = rows[r].position;
				float e[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
				float t = lengthSquared > 0.0f ? (e[0] * d[0] + e[1] * d[1] + e[2] * d[2]) / lengthSquared : 0.0f;
				t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
				float off = 0.0f;
				for (int axis = 0; axis < 3; ++axis)
				{
					float o = e[axis] - d[axis] * t;
					off += o * o;
				}
				if (off > worst)
				{
					worst = off;
					at = r;
				}
			}
			if (worst <= tolerance * tolerance)
				return;
			kept[at] = true;
			KeepRows(rows, first, at, tolerance, kept);
			KeepRows(rows, at, last, tolerance, kept);
		}
	}

	/// A cell for drawing far off, added to out: each section that faces up as a flat strip between its outermost points,
	/// along fewer of the path's rows, and the shapes that face up. Nothing in it collides. data is Valid
	inline void BuildFar(const Data& data, std::uint32_t cellIndex, const FarDetail& level, Cell& out)
	{
		const auto& cell = data.cells[cellIndex];
		std::vector<bool> kept;
		std::vector<std::uint32_t> rowsKept;
		for (std::uint32_t s = cell.sweepFirst; s < cell.sweepFirst + cell.sweepCount; ++s)
		{
			const auto& sweep = data.sweeps[s];
			if (sweep.width < level.narrowest)
				continue;
			const auto* rows = data.rows.data() + sweep.rowFirst;
			kept.assign(sweep.rowCount, false);
			kept.front() = kept.back() = true;
			detail::KeepRows(rows, 0, sweep.rowCount - 1, level.tolerance, kept);
			rowsKept.clear();
			float widest = 0.0f;
			for (std::uint32_t r = 0; r < sweep.rowCount; ++r)
			{
				widest = rows[r].radius > widest ? rows[r].radius : widest;
				if (!kept[r] && !rowsKept.empty())
				{
					const auto& p = rows[r + 1].position;
					const auto& q = rows[rowsKept.back()].position;
					float dx = p[0] - q[0], dy = p[1] - q[1], dz = p[2] - q[2];
					kept[r] = dx * dx + dy * dy + dz * dz > level.longest * level.longest;
				}
				if (kept[r])
					rowsKept.push_back(r);
			}
			const float scaleU = sweep.scale[0] != 0.0f ? sweep.scale[0] : 1.0f, scaleV = sweep.scale[1] != 0.0f ? sweep.scale[1] : 1.0f;
			const auto& profile = data.profiles[sweep.profile];
			for (std::uint32_t k = profile.sectionFirst; k < profile.sectionFirst + profile.sectionCount; ++k)
			{
				const auto& section = data.sections[k];
				const auto* points = data.points.data() + section.pointFirst;
				const bool closed = (section.flags & gmxmap::SectionClosed) != 0;
				// its points furthest to each side, how far across they are, and its top
				std::uint32_t right = 0, left = 0;
				float top = points[0].y, area = 0.0f;
				std::vector<float> across(section.pointCount, 0.0f);
				for (std::uint32_t p = 0; p < section.pointCount; ++p)
				{
					if (points[p].x > points[right].x)
						right = p;
					if (points[p].x < points[left].x)
						left = p;
					top = points[p].y > top ? points[p].y : top;
					const auto& next = points[(p + 1) % section.pointCount];
					area += points[p].x * next.y - next.x * points[p].y;
					if (p > 0)
					{
						float dx = points[p].x - points[p - 1].x, dy = points[p].y - points[p - 1].y;
						across[p] = across[p - 1] + std::sqrt(dx * dx + dy * dy);
					}
				}
				// an open section faces up going from its right to its left, a closed one's outside going round that way
				if (closed ? area <= 0.0f : right >= left)
					continue;
				if ((points[right].x - points[left].x) * widest < level.narrowest)
					continue;
				float rightY = closed ? top : points[right].y, leftY = closed ? top : points[left].y;
				float leftAcross = closed ? across[right] + (points[right].x - points[left].x) : across[left];
				const auto base = static_cast<std::uint32_t>(out.vertices.size());
				for (auto r : rowsKept)
				{
					const auto& row = rows[r];
					float rightAxis[3], up[3];
					for (int axis = 0; axis < 3; ++axis)
					{
						rightAxis[axis] = static_cast<float>(row.right[axis]) / 32767.0f;
						up[axis] = static_cast<float>(row.up[axis]) / 32767.0f;
					}
					auto normal = gmxmap::PackNormal(up[0], up[1], up[2]);
					float v = row.along / scaleV + sweep.shift[1];
					float wider = row.radius > 0.0f ? level.tolerance / row.radius : 0.0f;
					for (int side = 0; side < 2; ++side)
					{
						float x = side ? points[left].x - wider : points[right].x + wider, y = side ? leftY : rightY;
						Vertex vertex;
						for (int axis = 0; axis < 3; ++axis)
							vertex.position[axis] = row.position[axis] + (rightAxis[axis] * x + up[axis] * y) * row.radius;
						vertex.normal = normal;
						vertex.uv[0] = (side ? leftAcross + wider : across[right] - wider) * row.radius / scaleU + sweep.shift[0];
						vertex.uv[1] = v;
						out.vertices.push_back(vertex);
					}
				}
				auto& part = detail::PartOf(out, section.material != gmxmap::NoIndex ? section.material : sweep.material, false);
				for (std::uint32_t r = 0; r + 1 < rowsKept.size(); ++r)
				{
					std::uint32_t a = base + r * 2, b = a + 1, c = a + 3, d = a + 2;
					for (auto index : {a, b, c, a, c, d})
						part.indices.push_back(index);
				}
			}
		}
		if (!level.shapes && !level.buildings)
			return;
		CellShapes shapes;
		if (!UnpackShapes(data, cell, shapes))
			return;
		if (level.buildings)
			AddPlainBuildings(data, shapes, out);
		if (!level.shapes)
			return;
		for (std::uint32_t s = cell.shapeFirst; s < cell.shapeFirst + cell.shapeCount; ++s)
		{
			const auto& shape = data.shapes[s];
			if (shape.vertexCount == 0)
				continue;
			float x, y, z;
			gmxmap::UnpackNormal(shapes.vertices[shape.vertexFirst].normal, x, y, z);
			if (z < 0.7f)
				continue;
			const auto base = static_cast<std::uint32_t>(out.vertices.size());
			for (std::uint32_t v = 0; v < shape.vertexCount; ++v)
			{
				const auto& in = shapes.vertices[shape.vertexFirst + v];
				out.vertices.push_back({{in.position[0], in.position[1], in.position[2]}, in.normal, {in.uv[0], in.uv[1]}});
			}
			auto& part = detail::PartOf(out, shape.material, false);
			for (std::uint32_t i = 0; i < shape.indexCount; ++i)
				part.indices.push_back(base + shapes.indices[shape.indexFirst + i]);
		}
	}
}

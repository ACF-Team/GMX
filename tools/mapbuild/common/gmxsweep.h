#pragma once

// A GMX map's sweeps (gmxmap.h) made into meshes, a cell at a time: what the game draws, traces and collides with, and
// what the compiler checks against the editor's geometry.
// A section's faces are between each of its points and the next along each step of the path, facing the way the path's
// direction crossed with the points' direction faces. Their normals are the section's own, turned by each row: points
// where the section bends less than SmoothAngle are shaded smooth across it, the rest have a vertex each side.
// Header only

#include "gmxmap.h"

#include <cmath>
#include <cstdint>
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
		std::vector<gmxmap::SweepShapeVertex> shapeVertices;
		std::vector<std::uint16_t> shapeIndices;

		bool Empty() const { return cells.empty(); }
	};

	/// Whether every record's ranges are inside the lumps, as Build takes them to be. False with why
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
			if (shape.material >= materialCount || shape.vertexCount > 65536 || shape.indexCount % 3 != 0 ||
				!inside(shape.vertexFirst, shape.vertexCount, data.shapeVertices.size()) ||
				!inside(shape.indexFirst, shape.indexCount, data.shapeIndices.size()))
				return fail("a sweep shape's records are past its lumps");
			for (std::uint32_t i = 0; i < shape.indexCount; ++i)
			{
				if (data.shapeIndices[shape.indexFirst + i] >= shape.vertexCount)
					return fail("a sweep shape's index is past its vertices");
			}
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

	/// A cell's sweeps and shapes as triangles. data is Valid
	inline void Build(const Data& data, std::uint32_t cellIndex, Cell& out)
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
		for (std::uint32_t s = cell.shapeFirst; s < cell.shapeFirst + cell.shapeCount; ++s)
		{
			const auto& shape = data.shapes[s];
			const auto base = static_cast<std::uint32_t>(out.vertices.size());
			for (std::uint32_t v = 0; v < shape.vertexCount; ++v)
			{
				const auto& in = data.shapeVertices[shape.vertexFirst + v];
				out.vertices.push_back({{in.position[0], in.position[1], in.position[2]}, in.normal, {in.uv[0], in.uv[1]}});
			}
			auto& part = detail::PartOf(out, shape.material, (shape.flags & gmxmap::SweepCollides) != 0);
			for (std::uint32_t i = 0; i < shape.indexCount; ++i)
				part.indices.push_back(base + data.shapeIndices[shape.indexFirst + i]);
		}
	}
}

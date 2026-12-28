#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// Boxes around a mesh's triangles, a few at a time in the order they come, for traces to pass over the ones out of reach

namespace gmx::level
{
	struct TriangleBox
	{
		float min[3];
		float max[3];
	};

	/// Triangles in a run, and in each of its parts
	constexpr std::uint32_t TrianglesPerRun = 32;
	constexpr std::uint32_t TrianglesPerPart = 8;
	constexpr std::uint32_t PartsPerRun = TrianglesPerRun / TrianglesPerPart;

	/// Adds a run's box to runs, and those of its parts to parts, for every run of the triangles. position(i) is where the i-th
	/// index's vertex is. PartsPerRun parts for each run: the last one's can be past the triangles, min past max
	template <class PositionAt>
	void AddTriangleBoxes(std::uint32_t triangles, PositionAt&& position, std::vector<TriangleBox>& runs, std::vector<TriangleBox>& parts)
	{
		constexpr TriangleBox nothing{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
		for (std::uint32_t first = 0; first < triangles; first += TrianglesPerRun)
		{
			auto run = nothing;
			for (std::uint32_t p = 0; p < PartsPerRun; ++p)
			{
				auto part = nothing;
				const auto from = first + p * TrianglesPerPart, to = std::min(triangles, from + TrianglesPerPart);
				for (auto i = from * 3; i < to * 3; ++i)
				{
					const auto& at = position(i);
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						part.min[axis] = std::min(part.min[axis], at[axis]);
						part.max[axis] = std::max(part.max[axis], at[axis]);
					}
				}
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					run.min[axis] = std::min(run.min[axis], part.min[axis]);
					run.max[axis] = std::max(run.max[axis], part.max[axis]);
				}
				parts.push_back(part);
			}
			runs.push_back(run);
		}
	}
}

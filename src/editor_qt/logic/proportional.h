#pragma once

#include "editor/mesh_parts.h"
#include "gmx/math/matrix.h"

#include <array>
#include <cstdint>
#include <vector>

namespace gmx::editor
{
	/// Moves what's around the selected vertices along with them, less the farther away it is
	struct Proportional
	{
		enum class Falloff
		{
			Smooth,
			Sphere,
			Root,
			InverseSquare,
			Sharp,
			Linear,
			Constant,
			Random,
		};
		static constexpr std::array<const char*, 8> Names{"Smooth", "Sphere", "Root", "Inverse Square", "Sharp", "Linear", "Constant", "Random"};
		static constexpr double Least = 0.01;
		static constexpr double Most = 1.0e7;

		bool on = false;
		/// Only along the mesh, not across gaps
		bool connected = false;
		Falloff falloff = Falloff::Smooth;
		double size = 128.0;

		/// From 1 at the selected vertices to 0 at the size. vertex is for the random one
		double Part(double distance, std::uint32_t vertex) const;

		bool operator==(const Proportional&) const = default;
	};

	struct Reach
	{
		/// From the nearest selected vertex, in the world
		float distance = 0.0f;
		std::uint32_t vertex = 0;
		/// The selected one
		std::uint32_t nearest = 0;
	};
	/// The vertices that aren't selected or hidden, those near ones first. With connected only those that are joined
	std::vector<Reach> ReachFrom(const hammermesh::MeshData& mesh, const MeshParts& parts, const math::Matrix3x4d& matrix, bool connected);
}

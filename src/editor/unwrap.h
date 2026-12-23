#pragma once

#include "editor/edit_mesh.h"
#include "editor/mapping.h"
#include "editor/region.h"

#include <cstdint>
#include <functional>
#include <span>

// Uvs made from a mesh's shape. The faces come to have a mapping by uvs, in texels

namespace gmx::editor
{
	struct UnwrapHow
	{
		/// Edges sharper than this come apart, in radians
		double angle = 1.1519;
		/// Between the pieces, as a part of the texture
		double margin = 0.01;
		/// Units to a texel, over as many of the texture as that takes. 0 for all of it once
		double scale = 0.0;
	};
	/// Flat pieces that keep angles as well as they can, beside each other in the texture, each material's in its own. Apart
	/// at sharp and open edges, other materials and faces that aren't in it
	void Unwrap(EditMesh& mesh, std::span<const std::uint32_t> faces, const UnwrapHow& how, const TextureSizes& sizes);

	/// From the side of the world each face looks to most. size is how many units the texture is across
	void ProjectCube(EditMesh& mesh, std::span<const std::uint32_t> faces, const math::Matrix3x4d& matrix, double size, const TextureSizes& sizes);

	/// seen gives where a place of the mesh is in the view, x to the right and y down
	using Seen = std::function<math::Vector3d(const math::Vector3d& point)>;
	/// fill: all of them as big as the texture, else the view, width by height around 0 0, is
	void ProjectView(EditMesh& mesh, std::span<const std::uint32_t> faces, const Seen& seen, double width, double height, bool fill, const TextureSizes& sizes);

	/// Each face the whole texture
	void ResetUvs(EditMesh& mesh, std::span<const std::uint32_t> faces, const TextureSizes& sizes);
}

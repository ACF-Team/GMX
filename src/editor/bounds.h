#pragma once

#include "editor/object.h"
#include "editor/region.h"

#include "gmx/math/matrix.h"

#include <functional>
#include <utility>

namespace gmx::editor
{
	/// What the map doesn't say, around the object's own origin: an entity's box when it has no shape, or for CopiesPtr its
	/// model's. Called from several threads at once. An empty box is 16 units across
	using SizeOf = std::function<Box(const Object&)>;

	/// From an object's own space to the world: scaled, then turned, then moved
	math::Matrix3x4d MatrixOf(const Placement& placement);
	/// The other way. What's scaled to nothing comes out a millionth its size
	math::Matrix3x4d InverseOf(const Placement& placement);
	/// Sine and cosine of degrees, exact for right angles
	std::pair<double, double> SinCos(double degrees);
	/// Pitch, yaw and roll of a matrix that only turns
	math::Vector3d AnglesOf(const math::Matrix3x4d& turned);

	Box SizeFor(const Object& object, const SizeOf& sizeOf);

	/// A curve's points and handles, buildings up to their roofs, plants a quarter as wide to each side as they're high.
	/// Empty for a folder
	Box OwnBoundsOf(const Object& object, const SizeOf& sizeOf = {});
	/// In the world
	Box BoundsOf(const Object& object, const SizeOf& sizeOf = {});
	/// The same for a shape with few points. A turned one with many gets the box around its turned own box
	Box QuickBoundsOf(const Object& object, const SizeOf& sizeOf = {});

	/// A plant's box in its object's space
	Box PlantBox(const hammermesh::MeshFoliage& plants, const hammermesh::FoliagePoint& plant);
	/// From a copy's model to its object's space
	math::Matrix3x4d MatrixOf(const hammermesh::MeshInstance& copy);
}

#pragma once

#include "editor/region.h"
#include "gmx/math/matrix.h"

#include "hammer/hammermesh.h"

#include <string>

namespace gmx::editor
{
	enum class ShapeKind
	{
		Plane,
		Box,
		Wedge,
		Cylinder,
		Spike,
		Sphere,
		Arch,
		Torus,
		Stairs,
	};
	inline constexpr int ShapeKinds = 9;

	const char* NameOf(ShapeKind kind);
	const char* IconOf(ShapeKind kind);

	/// Only some of them count for each shape
	struct ShapeSettings
	{
		/// Around it
		int sides = 8;
		/// Around a torus's tube
		int sectionSides = 8;
		double wallWidth = 32.0;
		/// Degrees
		double arc = 180.0;
		double startAngle = 0.0;
		/// How much higher each side of an arch or torus is than the one before
		double addHeight = 0.0;
		double stepHeight = 8.0;
		/// X, Y or Z: what a cylinder stands along, an arch is seen along and a wedge or stairs are as wide along
		int axis = 2;
		/// A wedge or stairs rise the other way, a plane faces down
		bool back = false;

		static constexpr int MostSides = 256;
		static ShapeSettings Of(ShapeKind kind);

		bool operator==(const ShapeSettings&) const = default;
	};

	/// A closed mesh, but for a plane, that fills a box. Its places are from origin
	hammermesh::MeshData MakeShape(ShapeKind kind, const Box& box, const ShapeSettings& settings, const std::string& material, const math::Vector3d& origin);

	/// As Hammer aligns a new brush's face to the world, 0.25 units a texel. normal is in the mesh's own space, and matrix
	/// goes from there to the world
	hammermesh::FaceMapping WorldMapping(const math::Vector3d& normal, const math::Matrix3x4d& matrix);
}

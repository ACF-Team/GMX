#include "editor/import_shape.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	void Middle::Pick()
	{
		for (int axis = 0; axis < 3; ++axis)
		{
			const double size = high_[axis] - low_[axis];
			if (!std::isfinite(size) || size < 0.0)
				origin_[axis] = 0.0;
			else if (size == 0.0)
				origin_[axis] = low_[axis];
			else
			{
				// whole units, finer for small things
				const double step = std::exp2(std::clamp(std::floor(std::log2(size / 8.0)), -10.0, 0.0));
				origin_[axis] = std::nearbyint((low_[axis] + size * 0.5) / step) * step;
			}
			// no -0
			origin_[axis] += 0.0;
		}
	}

	float MovedShift(const double axis[3], double shift, double scale, const math::Vector3d& origin)
	{
		shift += (axis[0] * origin.x + axis[1] * origin.y + axis[2] * origin.z) / (scale != 0.0 ? scale : 1.0);
		if (std::abs(shift) >= MostTexels)
			shift = std::fmod(shift, MostTexels);
		return static_cast<float>(shift);
	}

	namespace
	{
		void MoveMapping(hammermesh::FaceMapping& mapping, const math::Vector3d& origin)
		{
			if (mapping.mapping != hammermesh::BrushMapping)
				return;
			for (int side = 0; side < 2; ++side)
			{
				auto& axis = side ? mapping.vAxis : mapping.uAxis;
				const double direction[3] = {axis[0], axis[1], axis[2]};
				axis[3] = MovedShift(direction, axis[3], mapping.scale[side], origin);
			}
		}
	}

	void MoveTo(hammermesh::MeshData& mesh, const math::Vector3d& origin)
	{
		for (std::size_t i = 0; i < mesh.positions.size(); ++i)
		{
			auto& position = mesh.positions.Write(i);
			position = {position.x - origin.x, position.y - origin.y, position.z - origin.z};
		}
		MoveMapping(mesh.defaultMapping, origin);
		for (std::size_t i = 0; i < mesh.faceMappings.size(); ++i)
			MoveMapping(mesh.faceMappings.Write(i), origin);
	}

	math::Vector3d MiddleOf(const hammermesh::MeshData& mesh)
	{
		Middle middle;
		for (std::size_t i = 0; i < mesh.positions.size(); ++i)
			middle.Box(mesh.positions[i].x, mesh.positions[i].y, mesh.positions[i].z);
		middle.Pick();
		for (std::size_t i = 0; i < mesh.positions.size(); ++i)
			middle.Check(mesh.positions[i].x, mesh.positions[i].y, mesh.positions[i].z);
		return middle.Origin();
	}

	math::Vector3d MiddleOf(const hammermesh::CurveData& curve)
	{
		Middle middle;
		for (const auto& point : curve.points)
			middle.Box(point.position[0], point.position[1], point.position[2]);
		middle.Pick();
		for (const auto& point : curve.points)
		{
			for (const auto* at : {point.position, point.handles[0], point.handles[1]})
				middle.Check(at[0], at[1], at[2]);
		}
		return middle.Origin();
	}

	math::Vector3d MiddleOf(const hammermesh::MeshInstancing& copies)
	{
		Middle middle;
		for (const auto& copy : copies.instances)
			middle.Box(copy.origin[0], copy.origin[1], copy.origin[2]);
		middle.Pick();
		for (const auto& copy : copies.instances)
			middle.Check(copy.origin[0], copy.origin[1], copy.origin[2]);
		return middle.Origin();
	}
}

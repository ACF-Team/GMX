#include "editor/bounds.h"

#include "editor/heights.h"
#include "editor/kept.h"
#include "editor/mesh_tree.h"

#include "gmx/math/transform.h"

#include <algorithm>
#include <type_traits>

namespace gmx::editor
{
	namespace
	{
		using math::Matrix3x4d;
		using math::Vector3d;

		// more points than this and QuickBoundsOf doesn't go over them all
		constexpr std::size_t FewPoints = 256;

		Matrix3x4d Turned(const Vector3d& angles)
		{
			const auto [sp, cp] = SinCos(angles.x);
			const auto [sy, cy] = SinCos(angles.y);
			const auto [sr, cr] = SinCos(angles.z);
			Matrix3x4d m;
			// as math::AngleMatrix, whose angles are float
			m.SetColumn(0, {cp * cy, cp * sy, -sp});
			m.SetColumn(1, {sp * sr * cy - cr * sy, sp * sr * sy + cr * cy, sr * cp});
			m.SetColumn(2, {sp * cr * cy + sr * sy, sp * cr * sy - sr * cy, cr * cp});
			return m;
		}

		void AddTurned(Box& box, const Box& own, const Matrix3x4d& matrix)
		{
			for (int i = 0; i < 8 && !own.Empty(); ++i)
				box.Add(math::VectorTransform(own.Corner(i), matrix));
		}

		std::size_t PointsIn(const Shape& shape)
		{
			return std::visit(
				[]<class T>(const T& data) -> std::size_t {
					if constexpr (std::is_same_v<T, std::monostate>)
						return 0;
					else if (!data)
						return 0;
					else if constexpr (std::is_same_v<T, MeshPtr>)
						return data->positions.size();
					else if constexpr (std::is_same_v<T, CurvePtr>)
						return 3 * data->points.size();
					else if constexpr (std::is_same_v<T, HeightmapPtr>)
						return std::size_t(data->grid.pointsX) * data->grid.pointsY;
					else if constexpr (std::is_same_v<T, BuildingsPtr>)
						return 2 * data->outlines.cornerVerts.size();
					else if constexpr (std::is_same_v<T, PlantsPtr>)
						return 8 * data->points.size();
					else
						return 8 * data->instances.size();
				},
				shape);
		}

		void AddMesh(Box& box, const hammermesh::MeshData& mesh, const Matrix3x4d* matrix)
		{
			if (!matrix)
			{
				if (auto tree = MadeTreeOf(mesh))
				{
					box.Add(tree->Bounds());
					return;
				}
			}
			for (std::size_t page = 0; page < mesh.positions.PageCount(); ++page)
			{
				std::size_t count = 0;
				const auto* points = mesh.positions.Page(page, count);
				for (std::size_t i = 0; i < count; ++i)
				{
					const Vector3d point{points[i].x, points[i].y, points[i].z};
					box.Add(matrix ? math::VectorTransform(point, *matrix) : point);
				}
			}
		}

		// every point of a shape, turned by a matrix when there's one
		Box Around(const Object& object, const SizeOf& sizeOf, const Matrix3x4d* matrix)
		{
			Box box;
			auto add = [&](const Vector3d& point) { box.Add(matrix ? math::VectorTransform(point, *matrix) : point); };
			auto addBox = [&](const Box& own) {
				if (matrix)
					AddTurned(box, own, *matrix);
				else
					box.Add(own);
			};
			std::visit(
				[&]<class T>(const T& data) {
					if constexpr (std::is_same_v<T, std::monostate>)
					{
						if (object.entity)
							addBox(SizeFor(object, sizeOf));
					}
					else if (!data)
						return;
					else if constexpr (std::is_same_v<T, MeshPtr>)
						AddMesh(box, *data, matrix);
					else if constexpr (std::is_same_v<T, CurvePtr>)
					{
						for (const auto& spline : data->splines)
						{
							for (std::uint32_t i = 0; i < spline.pointCount; ++i)
							{
								const auto point = data->points[spline.pointFirst + i];
								add({point.position[0], point.position[1], point.position[2]});
								for (int side = 0; side < 2 && spline.type == hammermesh::BezierSpline; ++side)
									add({point.handles[side][0], point.handles[side][1], point.handles[side][2]});
							}
						}
					}
					else if constexpr (std::is_same_v<T, HeightmapPtr>)
						addBox(HeightsOf(object, data)->Bounds());
					else if constexpr (std::is_same_v<T, BuildingsPtr>)
					{
						const auto& mesh = data->outlines;
						for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
						{
							const auto first = mesh.FaceStart(f), count = mesh.FaceSize(f);
							double top = -Box::Infinity;
							for (std::uint32_t c = first; c < first + count; ++c)
								top = std::max(top, mesh.positions[mesh.cornerVerts[c]].z);
							top += f < data->values.faces.size() ? data->values.faces[f].height : 0.0f;
							for (std::uint32_t c = first; c < first + count; ++c)
							{
								const auto& point = mesh.positions[mesh.cornerVerts[c]];
								add({point.x, point.y, point.z});
								add({point.x, point.y, top});
							}
						}
					}
					else if constexpr (std::is_same_v<T, PlantsPtr>)
					{
						for (const auto& plant : data->points)
							addBox(PlantBox(*data, plant));
					}
					else
					{
						const auto model = SizeFor(object, sizeOf);
						for (const auto& copy : data->instances)
							AddTurned(box, model, matrix ? math::ConcatTransforms(*matrix, MatrixOf(copy)) : MatrixOf(copy));
					}
				},
				object.shape);
			return box;
		}
	}

	std::pair<double, double> SinCos(double degrees)
	{
		const double turns = std::round(degrees / 90.0);
		const double rest = math::DegToRad(degrees - turns * 90.0);
		const double sine = std::sin(rest), cosine = std::cos(rest);
		switch (static_cast<int>(std::fmod(turns, 4.0) + 4.0) % 4)
		{
		case 1:
			return {cosine, -sine};
		case 2:
			return {-sine, -cosine};
		case 3:
			return {-cosine, sine};
		default:
			return {sine, cosine};
		}
	}

	Vector3d AnglesOf(const Matrix3x4d& turned)
	{
		const auto& m = turned.m;
		const double flat = std::hypot(m[0][0], m[1][0]);
		Vector3d angles{std::atan2(-m[2][0], flat), 0.0, 0.0};
		if (flat > 1e-7)
		{
			angles.y = std::atan2(m[1][0], m[0][0]);
			angles.z = std::atan2(m[2][1], m[2][2]);
		}
		else
			// straight up or down, where yaw and roll are the same
			angles.y = std::atan2(-m[0][1], m[1][1]);
		for (std::size_t i = 0; i < 3; ++i)
		{
			angles[i] = math::RadToDeg(angles[i]);
			// 90, not 89.99999999999999
			if (const double near = std::round(angles[i] * 1e6) / 1e6; std::abs(near - angles[i]) < 1e-9)
				angles[i] = near + 0.0;
		}
		return angles;
	}

	Matrix3x4d MatrixOf(const Placement& placement)
	{
		auto matrix = Turned(placement.angles);
		for (int i = 0; i < 3; ++i)
			matrix.SetColumn(i, matrix.Column(i) * placement.scale[i]);
		matrix.SetOrigin(placement.origin);
		return matrix;
	}

	Matrix3x4d InverseOf(const Placement& placement)
	{
		constexpr double Least = 1e-6;
		const auto turned = Turned(placement.angles);
		Matrix3x4d inverse;
		for (int row = 0; row < 3; ++row)
		{
			const double scale = placement.scale[row];
			const auto axis = turned.Column(row) / (std::abs(scale) >= Least ? scale : std::copysign(Least, scale));
			for (int i = 0; i < 3; ++i)
				inverse.m[row][i] = axis[i];
			inverse.m[row][3] = -math::Dot(axis, placement.origin);
		}
		return inverse;
	}

	Matrix3x4d MatrixOf(const hammermesh::MeshInstance& copy)
	{
		const double scale = copy.scale;
		return MatrixOf(Placement{{copy.origin[0], copy.origin[1], copy.origin[2]}, {copy.angles[0], copy.angles[1], copy.angles[2]}, {scale, scale, scale}});
	}

	Box SizeFor(const Object& object, const SizeOf& sizeOf)
	{
		Box box;
		if (sizeOf)
			box = sizeOf(object);
		return box.Finite() ? box : Box{{-8, -8, -8}, {8, 8, 8}};
	}

	Box PlantBox(const hammermesh::MeshFoliage& plants, const hammermesh::FoliagePoint& plant)
	{
		const Vector3d at{plants.origin[0] + plant.position[0], plants.origin[1] + plant.position[1], plants.origin[2] + plant.position[2]};
		const double side = plant.height * 0.25;
		return {{at.x - side, at.y - side, at.z}, {at.x + side, at.y + side, at.z + plant.height}};
	}

	Box OwnBoundsOf(const Object& object, const SizeOf& sizeOf)
	{
		return Around(object, sizeOf, nullptr);
	}

	Box BoundsOf(const Object& object, const SizeOf& sizeOf)
	{
		const auto matrix = MatrixOf(object.placement);
		return Around(object, sizeOf, &matrix);
	}

	Box QuickBoundsOf(const Object& object, const SizeOf& sizeOf)
	{
		if (PointsIn(object.shape) <= FewPoints)
			return BoundsOf(object, sizeOf);
		// a mesh's own box is asked for again whenever it's moved
		static Kept<hammermesh::MeshData, Box> meshes;
		const auto* mesh = std::get_if<MeshPtr>(&object.shape);
		Box box;
		AddTurned(box, mesh ? *meshes.Of(*mesh, [&] { return OwnBoundsOf(object, sizeOf); }) : OwnBoundsOf(object, sizeOf), MatrixOf(object.placement));
		return box;
	}
}

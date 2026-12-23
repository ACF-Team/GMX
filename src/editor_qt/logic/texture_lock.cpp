#include "editor_qt/logic/texture_lock.h"

#include "editor/bounds.h"
#include "editor/mesh_surface.h"
#include "editor/runs.h"
#include "editor_qt/logic/motion.h"
#include "editor_qt/logic/each_in.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace gmx::editor
{
	using hammermesh::FaceMapping;
	using hammermesh::MeshData;
	using math::Matrix3x4d;
	using math::Vector3d;

	namespace
	{
		/// Past which a float hasn't a part of a texel left. A whole number of any texture's sizes
		constexpr double MostTexels = 262144.0;

		struct Texture
		{
			Vector3d axes[2];
			double scale[2];
			double shift[2];
		};

		Texture TextureOf(const FaceMapping& mapping)
		{
			Texture texture;
			for (int side = 0; side < 2; ++side)
			{
				const auto& axis = side ? mapping.vAxis : mapping.uAxis;
				texture.axes[side] = {axis[0], axis[1], axis[2]};
				texture.shift[side] = axis[3];
				texture.scale[side] = mapping.scale[side] ? mapping.scale[side] : 1.0f;
			}
			return texture;
		}

		void Put(FaceMapping& mapping, const Texture& texture)
		{
			for (int side = 0; side < 2; ++side)
			{
				auto& axis = side ? mapping.vAxis : mapping.uAxis;
				for (std::size_t i = 0; i < 3; ++i)
					axis[i] = static_cast<float>(texture.axes[side][i]) + 0.0f;
				const double shift = texture.shift[side];
				axis[3] = static_cast<float>(std::abs(shift) >= MostTexels ? std::fmod(shift, MostTexels) : shift);
				mapping.scale[side] = static_cast<float>(texture.scale[side]);
			}
		}

		bool Through(Texture& texture, const Matrix3x4d& to)
		{
			for (int side = 0; side < 2; ++side)
			{
				auto& axis = texture.axes[side];
				texture.shift[side] += Dot(axis, to.Origin()) / texture.scale[side];
				const double was = Length(axis);
				axis = math::VectorIRotate(axis, to);
				const double length = Length(axis);
				if (!(length > 1e-9) || !(was > 0.0))
					return false;
				// as long as it was, the scale takes the rest
				axis = axis * (was / length);
				texture.scale[side] *= was / length;
			}
			return true;
		}

		/// A brush face's own axes, by the side of the world it faces most
		void FaceWorld(Texture& texture, const Vector3d& normal)
		{
			const Vector3d size{std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
			const bool flat = size.z >= size.x && size.z >= size.y;
			texture.axes[0] = !flat && size.x > size.y ? Vector3d{0, 1, 0} : Vector3d{1, 0, 0};
			texture.axes[1] = flat ? Vector3d{0, -1, 0} : Vector3d{0, 0, -1};
		}

		/// The mapping in the world of a face that was turned from one normal to another
		void Face(Texture& texture, const Vector3d& from, const Vector3d& to)
		{
			auto own = texture;
			FaceWorld(own, from);
			const bool aligned = Distance(own.axes[0], texture.axes[0]) + Distance(own.axes[1], texture.axes[1]) < 1e-4;
			const auto out = math::Normalized(Cross(texture.axes[0], texture.axes[1]));
			if (aligned || std::abs(Dot(out, to)) < 0.1)
				FaceWorld(texture, to);
		}

		Vector3d NormalIn(const MeshData& mesh, std::uint32_t face, const Matrix3x4d& inverse)
		{
			return math::Normalized(math::VectorIRotate(FaceNormal(mesh, face), inverse));
		}

		/// fn( face, mapping ) for the brush faces among some
		template <class Fn>
		void EachMapping(MeshData& mesh, std::span<const std::uint32_t> faces, Fn&& fn)
		{
			if (mesh.faceMappings.empty())
			{
				if (mesh.defaultMapping.mapping != hammermesh::BrushMapping)
					return;
				mesh.faceMappings.resize(mesh.FaceCount(), mesh.defaultMapping);
			}
			EachIn(mesh.faceMappings, faces, [&](std::size_t i, FaceMapping& mapping) {
				if (mapping.mapping == hammermesh::BrushMapping)
					fn(faces[i], mapping);
			});
		}
	}

	bool MapThrough(FaceMapping& mapping, const Matrix3x4d& to)
	{
		auto texture = TextureOf(mapping);
		if (!Through(texture, to))
			return false;
		Put(mapping, texture);
		return true;
	}

	bool HasBrushFaces(const Object& object)
	{
		const auto* mesh = std::get_if<MeshPtr>(&object.shape);
		if (!mesh || !*mesh)
			return false;
		const auto& data = **mesh;
		if (data.faceMappings.empty())
			return data.FaceCount() && data.defaultMapping.mapping == hammermesh::BrushMapping;
		for (std::uint32_t face = 0; face < data.FaceCount(); ++face)
		{
			if (data.faceMappings[face].mapping == hammermesh::BrushMapping)
				return true;
		}
		return false;
	}

	void LeaveTexture(Object& object, const Placement& was)
	{
		Matrix3x4d from, inverse;
		const auto before = MatrixOf(was), to = MatrixOf(object.placement);
		if (was == object.placement || !HasBrushFaces(object) || !math::InvertAffine(before, from) || !math::InvertAffine(to, inverse))
			return;
		auto mesh = *std::get<MeshPtr>(object.shape);
		std::vector<std::uint32_t> faces(mesh.FaceCount());
		for (std::uint32_t face = 0; face < faces.size(); ++face)
			faces[face] = face;
		const bool turned = was.angles != object.placement.angles;
		// by what moved only, far from the middle the rest would be lost in rounding
		auto between = math::ConcatTransforms(from, to);
		between.SetOrigin(VectorRotate(object.placement.origin - was.origin, from));
		EachMapping(mesh, faces, [&](std::uint32_t face, FaceMapping& mapping) {
			auto texture = TextureOf(mapping);
			if (!turned)
			{
				if (Through(texture, between))
					Put(mapping, texture);
				return;
			}
			if (!Through(texture, from))
				return;
			Face(texture, NormalIn(mesh, face, from), NormalIn(mesh, face, inverse));
			if (Through(texture, to))
				Put(mapping, texture);
		});
		object.shape = std::make_shared<const MeshData>(std::move(mesh));
	}

	void MoveTexture(MeshData& mesh, const MeshData& before, std::span<const std::uint32_t> faces, const Matrix3x4d& moved, const Matrix3x4d& world, bool lock)
	{
		Matrix3x4d back;
		if (faces.empty())
			return;
		if (lock)
		{
			if (math::InvertAffine(moved, back))
				EachMapping(mesh, faces, [&](std::uint32_t, FaceMapping& mapping) { MapThrough(mapping, back); });
			return;
		}
		auto turn = moved;
		turn.SetOrigin({});
		if (turn == Matrix3x4d::Identity() || !math::InvertAffine(world, back))
			return;
		EachMapping(mesh, faces, [&](std::uint32_t face, FaceMapping& mapping) {
			const auto from = NormalIn(before, face, back), to = NormalIn(mesh, face, back);
			if (Distance(from, to) < 1e-6)
				return;
			auto texture = TextureOf(mapping);
			if (!Through(texture, back))
				return;
			Face(texture, from, to);
			if (Through(texture, world))
				Put(mapping, texture);
		});
	}

	void TurnRound(MeshData& mesh, std::span<const std::uint32_t> faces)
	{
		std::vector<std::uint32_t> vertices, edges;
		std::vector<hammermesh::Float2> uvs;
		for (const auto face : faces)
		{
			const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
			vertices.clear();
			edges.clear();
			uvs.clear();
			for (std::uint32_t i = 0; i < count; ++i)
			{
				vertices.push_back(mesh.cornerVerts[first + i]);
				edges.push_back(mesh.cornerEdges[first + i]);
				uvs.push_back(mesh.Uv(first + i));
			}
			for (std::uint32_t i = 0; i < count; ++i)
			{
				const auto from = count - 1 - i;
				mesh.cornerVerts.Set(first + i, vertices[from]);
				mesh.cornerEdges.Set(first + i, edges[(from + count - 1) % count]);
				if (!mesh.uvs.empty())
					mesh.uvs.Set(first + i, uvs[from]);
			}
		}
		if (!faces.empty())
			mesh.lookups.reset();
	}
}

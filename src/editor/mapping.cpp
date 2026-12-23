#include "editor/mapping.h"

#include "editor/mesh_surface.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>

namespace gmx::editor
{
	using hammermesh::FaceMapping;
	using hammermesh::MeshData;
	using math::Matrix3x4d;
	using math::Vector3d;

	namespace
	{
		Vector3d At(const MeshData& mesh, std::uint32_t v)
		{
			const auto& p = mesh.positions[v];
			return {p.x, p.y, p.z};
		}

		/// The turning and scaling of a matrix, and back
		struct Linear
		{
			explicit Linear(const Matrix3x4d& matrix)
			{
				for (int column = 0; column < 3; ++column)
					to[column] = matrix.Column(column);
				const double size = math::Dot(to[0], math::Cross(to[1], to[2]));
				// what's scaled to nothing stays as it is
				if (!(std::abs(size) > 1e-30))
				{
					to = back = {Vector3d(1, 0, 0), Vector3d(0, 1, 0), Vector3d(0, 0, 1)};
					return;
				}
				back = {math::Cross(to[1], to[2]) / size, math::Cross(to[2], to[0]) / size, math::Cross(to[0], to[1]) / size};
			}

			/// Of what a texture goes up by for each unit
			Vector3d Slope(const Vector3d& own) const { return back[0] * own.x + back[1] * own.y + back[2] * own.z; }
			Vector3d OwnSlope(const Vector3d& world) const { return {math::Dot(to[0], world), math::Dot(to[1], world), math::Dot(to[2], world)}; }
			/// Out of the front in the world, a mirrored one's too
			Vector3d Normal(const Vector3d& own) const { return math::Normalized(Slope(own)); }

			std::array<Vector3d, 3> to, back;
		};

		double Used(double scale) { return scale != 0.0 ? scale : 1.0; }

		/// In the world, out of the front
		Vector3d FrontOf(const MeshData& mesh, std::uint32_t face, const Linear& linear)
		{
			const auto normal = FaceNormal(mesh, face);
			return normal == Vector3d() ? Vector3d(0, 0, 1) : linear.Normal(math::Normalized(normal));
		}

		/// Its uvs as a mapping, which is the same when they're even
		FaceMapping FitUvs(const MeshData& mesh, std::uint32_t face)
		{
			const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
			const auto normal = math::Normalized(FaceNormal(mesh, face));
			auto mapping = mesh.Mapping(face);
			mapping.mapping = hammermesh::BrushMapping;
			const auto axes = AxesFor(normal == Vector3d() ? Vector3d(0, 0, 1) : normal, Alignment::Face);
			Vector3d middle;
			double middleU = 0.0, middleV = 0.0;
			for (auto c = first; c < first + count; ++c)
			{
				middle += At(mesh, mesh.cornerVerts[c]) / count;
				middleU += double(mesh.Uv(c).u) / count;
				middleV += double(mesh.Uv(c).v) / count;
			}
			double xx = 0.0, xy = 0.0, yy = 0.0, xu = 0.0, yu = 0.0, xv = 0.0, yv = 0.0;
			for (auto c = first; c < first + count; ++c)
			{
				const auto by = At(mesh, mesh.cornerVerts[c]) - middle;
				const double x = math::Dot(by, axes[0]), y = math::Dot(by, axes[1]), u = mesh.Uv(c).u - middleU, v = mesh.Uv(c).v - middleV;
				xx += x * x;
				xy += x * y;
				yy += y * y;
				xu += x * u;
				yu += y * u;
				xv += x * v;
				yv += y * v;
			}
			const double size = xx * yy - xy * xy;
			std::array<Vector3d, 2> slopes{axes[0] * 4.0, axes[1] * 4.0};
			if (size > (xx + yy) * (xx + yy) * 1e-18)
			{
				const auto u = axes[0] * ((xu * yy - yu * xy) / size) + axes[1] * ((yu * xx - xu * xy) / size);
				const auto v = axes[0] * ((xv * yy - yv * xy) / size) + axes[1] * ((yv * xx - xv * xy) / size);
				if (math::Length(u) > 1e-9)
					slopes[0] = u;
				if (math::Length(v) > 1e-9)
					slopes[1] = v;
			}
			for (int side = 0; side < 2; ++side)
			{
				const double slope = math::Length(slopes[side]);
				const auto axis = slopes[side] / slope;
				auto& to = side ? mapping.vAxis : mapping.uAxis;
				for (int i = 0; i < 3; ++i)
					to[i] = static_cast<float>(axis[i]);
				mapping.scale[side] = static_cast<float>(1.0 / slope);
				to[3] = static_cast<float>((side ? middleV : middleU) - math::Dot(middle, slopes[side]));
			}
			mapping.rotation = static_cast<float>(std::atan2(math::Dot(slopes[0], axes[1]), math::Dot(slopes[0], axes[0])) * 180.0 / std::numbers::pi);
			return mapping;
		}

		void ToUvs(MeshData& mesh, std::uint32_t face)
		{
			auto mapping = mesh.Mapping(face);
			if (mapping.mapping != hammermesh::BrushMapping)
				return;
			for (auto c = mesh.FaceStart(face), end = c + mesh.FaceSize(face); c < end; ++c)
			{
				double u, v;
				hammermesh::BrushTexel(mapping, &mesh.positions[mesh.cornerVerts[c]].x, u, v);
				mesh.SetUv(c, {static_cast<float>(u), static_cast<float>(v)});
			}
			mapping.mapping = hammermesh::UvMapping;
			mesh.SetMapping(face, mapping);
		}

		struct Extent
		{
			double low = 1e300;
			double high = -1e300;

			void Add(double value)
			{
				low = std::min(low, value);
				high = std::max(high, value);
			}
			void Add(const Extent& other)
			{
				low = std::min(low, other.low);
				high = std::max(high, other.high);
			}
		};
		using Extents = std::array<Extent, 2>;

		/// What an extent is moved by and scaled by, each side by itself
		struct Fitting
		{
			std::array<double, 2> scale{1.0, 1.0};
			std::array<double, 2> move{};
		};
		Fitting FittingFor(const Extents& extents, Justify how, const TextureSize& size)
		{
			Fitting fitting;
			const std::array<double, 2> whole{size.width, size.height};
			auto put = [&](int side, double low) { fitting.move[side] = low - extents[side].low * fitting.scale[side]; };
			auto wide = [&](int side) { return extents[side].high - extents[side].low; };
			switch (how)
			{
			case Justify::Left:
				put(0, 0.0);
				break;
			case Justify::Right:
				put(0, whole[0] - wide(0));
				break;
			case Justify::Top:
				put(1, 0.0);
				break;
			case Justify::Bottom:
				put(1, whole[1] - wide(1));
				break;
			case Justify::Center:
				put(0, (whole[0] - wide(0)) * 0.5);
				put(1, (whole[1] - wide(1)) * 0.5);
				break;
			case Justify::Fit:
				for (int side = 0; side < 2; ++side)
				{
					if (wide(side) > 1e-9)
						fitting.scale[side] = whole[side] / wide(side);
					put(side, 0.0);
				}
				break;
			}
			return fitting;
		}
	}

	TextureSize SizeFor(const MeshData& mesh, std::uint32_t face, const TextureSizes& sizes)
	{
		const auto material = mesh.Material(face);
		const auto size = sizes && material < mesh.materials.size() ? sizes(mesh.materials[material]) : TextureSize();
		return size.width > 0.0 && size.height > 0.0 ? size : TextureSize();
	}

	void FaceTexture::Turn(double degrees)
	{
		const double by = (degrees - rotation) * std::numbers::pi / 180.0, c = std::cos(by), s = std::sin(by);
		axes = {axes[0] * c + axes[1] * s, axes[1] * c - axes[0] * s};
		rotation = degrees;
	}

	std::array<double, 2> FaceTexture::At(const Vector3d& point) const
	{
		return {math::Dot(point, axes[0]) / Used(scale[0]) + shift[0], math::Dot(point, axes[1]) / Used(scale[1]) + shift[1]};
	}

	FaceTexture TextureOf(const FaceMapping& mapping, const Matrix3x4d& matrix, const TextureSize& size)
	{
		const Linear linear(matrix);
		FaceTexture texture;
		texture.rotation = mapping.rotation;
		for (int side = 0; side < 2; ++side)
		{
			const auto& from = side ? mapping.vAxis : mapping.uAxis;
			const Vector3d own(from[0], from[1], from[2]);
			const double length = math::Length(own), scale = Used(mapping.scale[side]);
			const auto slope = linear.Slope(own / scale);
			const double steep = math::Length(slope);
			if (steep > 0.0)
			{
				texture.scale[side] = std::copysign(length / steep, scale);
				texture.axes[side] = slope * texture.scale[side];
			}
			// moved by whole textures it looks the same
			texture.shift[side] = from[3] - std::fmod(math::Dot(matrix.Origin(), slope), side ? size.height : size.width);
		}
		return texture;
	}

	FaceMapping MappingOf(const FaceTexture& texture, const Matrix3x4d& matrix, const TextureSize& size)
	{
		const Linear linear(matrix);
		FaceMapping mapping{};
		mapping.mapping = hammermesh::BrushMapping;
		mapping.rotation = static_cast<float>(texture.rotation);
		for (int side = 0; side < 2; ++side)
		{
			const double scale = Used(texture.scale[side]);
			const auto slope = texture.axes[side] / scale, own = linear.OwnSlope(slope);
			const double steep = math::Length(own), length = math::Length(texture.axes[side]);
			auto& to = side ? mapping.vAxis : mapping.uAxis;
			const double ownScale = steep > 0.0 ? std::copysign(length / steep, scale) : scale;
			for (int i = 0; i < 3; ++i)
				to[i] = static_cast<float>(own[i] * ownScale);
			mapping.scale[side] = static_cast<float>(ownScale);
			to[3] = static_cast<float>(texture.shift[side] + std::fmod(math::Dot(matrix.Origin(), slope), side ? size.height : size.width));
		}
		return mapping;
	}

	std::array<Vector3d, 2> AxesFor(const Vector3d& normal, Alignment alignment)
	{
		struct Way
		{
			Vector3d out, right, down;
		};
		// a slope of 45 degrees counts as a floor
		static constexpr Way ways[] = {{{0, 0, 1}, {1, 0, 0}, {0, -1, 0}}, {{0, 0, -1}, {1, 0, 0}, {0, -1, 0}}, {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
			{{0, -1, 0}, {1, 0, 0}, {0, 0, -1}}, {{1, 0, 0}, {0, 1, 0}, {0, 0, -1}}, {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}}};
		const auto* best = &ways[0];
		for (const auto& way : ways)
		{
			if (math::Dot(normal, way.out) > math::Dot(normal, best->out) + 1e-6)
				best = &way;
		}
		if (alignment != Alignment::Face)
			return {best->right, best->down};
		const auto right = math::Normalized(math::Cross(normal, best->down));
		return {right, math::Cross(right, normal)};
	}

	Alignment AlignmentOf(const MeshData& mesh, std::uint32_t face, const Matrix3x4d& matrix)
	{
		const auto& mapping = mesh.Mapping(face);
		if (mapping.mapping != hammermesh::BrushMapping)
			return Alignment::Uv;
		const Linear linear(matrix);
		const auto texture = TextureOf(mapping, matrix, {});
		const auto through = math::Normalized(math::Cross(texture.axes[0], texture.axes[1]));
		auto along = [&](const Vector3d& way) { return std::abs(math::Dot(through, way)) > 1.0 - 1e-6; };
		if (along({1, 0, 0}) || along({0, 1, 0}) || along({0, 0, 1}))
			return Alignment::World;
		return along(FrontOf(mesh, face, linear)) ? Alignment::Face : Alignment::None;
	}

	bool FacesItself(const MeshData& mesh, std::uint32_t face, const Matrix3x4d& matrix)
	{
		const auto& mapping = mesh.Mapping(face);
		if (mapping.mapping != hammermesh::BrushMapping)
			return false;
		const auto texture = TextureOf(mapping, matrix, {});
		const auto through = math::Normalized(math::Cross(texture.axes[0], texture.axes[1]));
		return std::abs(math::Dot(through, FrontOf(mesh, face, Linear(matrix)))) > 1.0 - 1e-6;
	}

	void AlignTextures(const MappedFaces& on, Alignment to, const TextureSizes& sizes)
	{
		auto& mesh = on.mesh;
		const Linear linear(on.matrix);
		for (const auto face : on.faces)
		{
			if (to == Alignment::Uv)
			{
				ToUvs(mesh, face);
				continue;
			}
			const auto size = SizeFor(mesh, face, sizes);
			const bool uvs = mesh.Mapping(face).mapping != hammermesh::BrushMapping;
			auto texture = TextureOf(uvs ? FitUvs(mesh, face) : mesh.Mapping(face), on.matrix, size);
			if (!uvs || to == Alignment::World)
			{
				const double turned = uvs ? 0.0 : texture.rotation;
				texture.axes = AxesFor(FrontOf(mesh, face, linear), to);
				texture.rotation = 0.0;
				texture.Turn(turned);
				if (uvs)
					texture.shift = {};
			}
			mesh.SetMapping(face, MappingOf(texture, on.matrix, size));
		}
	}

	void ChangeTextures(const MappedFaces& on, const TextureSizes& sizes, const std::function<void(FaceTexture&)>& fn)
	{
		for (const auto face : on.faces)
		{
			const auto& mapping = on.mesh.Mapping(face);
			if (mapping.mapping != hammermesh::BrushMapping)
				continue;
			const auto size = SizeFor(on.mesh, face, sizes);
			auto texture = TextureOf(mapping, on.matrix, size);
			const auto was = texture;
			fn(texture);
			if (!(texture == was))
				on.mesh.SetMapping(face, MappingOf(texture, on.matrix, size));
		}
	}

	void JustifyTextures(std::span<const MappedFaces> on, Justify how, bool asOne, const TextureSizes& sizes)
	{
		// with the same axes and scale the extents are the same but for the shift
		using Look = std::array<double, 8>;
		std::map<Look, Extents> together;
		auto lookOf = [](const FaceTexture& texture) {
			Look look;
			for (int i = 0; i < 6; ++i)
				look[i] = texture.axes[i / 3][i % 3];
			look[6] = texture.scale[0];
			look[7] = texture.scale[1];
			return look;
		};
		Extents uvs;
		std::vector<Vector3d> points;
		if (asOne)
		{
			for (const auto& [mesh, faces, matrix] : on)
			{
				std::vector<std::uint32_t> vertices;
				for (const auto face : faces)
				{
					const bool brush = mesh.Mapping(face).mapping == hammermesh::BrushMapping;
					if (brush)
						together[lookOf(TextureOf(mesh.Mapping(face), matrix, SizeFor(mesh, face, sizes)))];
					for (auto c = mesh.FaceStart(face), end = c + mesh.FaceSize(face); c < end; ++c)
					{
						if (!brush)
						{
							uvs[0].Add(mesh.Uv(c).u);
							uvs[1].Add(mesh.Uv(c).v);
							continue;
						}
						vertices.push_back(mesh.cornerVerts[c]);
					}
				}
				std::ranges::sort(vertices);
				vertices.erase(std::ranges::unique(vertices).begin(), vertices.end());
				for (const auto v : vertices)
					points.push_back(math::VectorTransform(At(mesh, v), matrix));
			}
			for (auto& [look, extents] : together)
			{
				const FaceTexture texture{{Vector3d(look[0], look[1], look[2]), Vector3d(look[3], look[4], look[5])}, {}, {look[6], look[7]}, 0.0};
				for (const auto& point : points)
				{
					const auto at = texture.At(point);
					extents[0].Add(at[0]);
					extents[1].Add(at[1]);
				}
			}
		}
		for (const auto& [mesh, faces, matrix] : on)
		{
			for (const auto face : faces)
			{
				const auto size = SizeFor(mesh, face, sizes);
				const auto first = mesh.FaceStart(face), end = first + mesh.FaceSize(face);
				if (mesh.Mapping(face).mapping != hammermesh::BrushMapping)
				{
					auto extents = uvs;
					if (!asOne)
					{
						extents = {};
						for (auto c = first; c < end; ++c)
						{
							extents[0].Add(mesh.Uv(c).u);
							extents[1].Add(mesh.Uv(c).v);
						}
					}
					const auto fitting = FittingFor(extents, how, size);
					for (auto c = first; c < end; ++c)
					{
						const auto uv = mesh.Uv(c);
						mesh.SetUv(c, {static_cast<float>(uv.u * fitting.scale[0] + fitting.move[0]), static_cast<float>(uv.v * fitting.scale[1] + fitting.move[1])});
					}
					continue;
				}
				auto texture = TextureOf(mesh.Mapping(face), matrix, size);
				Extents extents;
				if (asOne)
					extents = together.at(lookOf(texture));
				else
				{
					const auto shift = std::exchange(texture.shift, {});
					for (auto c = first; c < end; ++c)
					{
						const auto at = texture.At(math::VectorTransform(At(mesh, mesh.cornerVerts[c]), matrix));
						extents[0].Add(at[0]);
						extents[1].Add(at[1]);
					}
					texture.shift = shift;
				}
				const auto fitting = FittingFor(extents, how, size);
				for (int side = 0; side < 2; ++side)
				{
					const bool moves = how == Justify::Fit || how == Justify::Center || (side ? how == Justify::Top || how == Justify::Bottom : how == Justify::Left || how == Justify::Right);
					if (!moves)
						continue;
					texture.scale[side] /= fitting.scale[side];
					texture.shift[side] = std::fmod(fitting.move[side], side ? size.height : size.width);
				}
				mesh.SetMapping(face, MappingOf(texture, matrix, size));
			}
		}
	}
}

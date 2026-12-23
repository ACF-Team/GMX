#include "gmxc_convex.h"

#include "gmx/math/transform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <set>
#include <tuple>
#include <unordered_map>

namespace gmxc
{
	using gmx::math::Matrix3x4d;
	using gmx::math::Vector3d;
	using hammermesh::MeshData;

	namespace
	{
		/// How far a point can be off its face's plane, or over another's
		constexpr double Flat = 0.05;
		/// Faces this near to one plane are one side
		constexpr double SameNormal = 1.0 - 1e-9, SameDist = 0.02;
		/// Windings hold 64 points, and a side gets one from each other side
		constexpr std::size_t MostSides = 60;
		constexpr double SameTexel = 0.02;

		Vector3d PointOf(const MeshData& mesh, std::uint32_t vertex)
		{
			const auto& at = mesh.positions[vertex];
			return {at.x, at.y, at.z};
		}

		/// Clockwise seen from the front, as long as twice its area
		Vector3d NormalOf(std::span<const Vector3d> points)
		{
			Vector3d normal;
			for (std::size_t i = 1; i + 1 < points.size(); ++i)
				normal += Cross(points[i + 1] - points[0], points[i] - points[0]);
			return normal;
		}

		/// Three of a face's points, far apart and in their order
		std::array<std::size_t, 3> Corners(std::span<const Vector3d> points)
		{
			std::array<std::size_t, 3> corners{0, 1, 2};
			double best = 0.0;
			for (std::size_t i = 1; i < points.size(); ++i)
			{
				if (const double distance = LengthSqr(points[i] - points[0]); distance > best)
					best = distance, corners[1] = i;
			}
			best = -1.0;
			for (std::size_t i = 1; i < points.size(); ++i)
			{
				if (const double area = LengthSqr(Cross(points[corners[1]] - points[0], points[i] - points[0])); i != corners[1] && area > best)
					best = area, corners[2] = i;
			}
			std::ranges::sort(corners);
			return corners;
		}

		struct Texture
		{
			double axes[2][4] = {};
			float scale[2] = {1.0f, 1.0f};
		};

		/// Where a face's texture is in the world. Nothing for one no brush can have. points are turned but not moved
		std::optional<Texture> TextureOf(const MeshData& mesh, std::uint32_t face, const Matrix3x4d& matrix, std::span<const Vector3d> points)
		{
			const auto& mapping = mesh.Mapping(face);
			Texture texture;
			if (mapping.mapping == hammermesh::BrushMapping)
			{
				for (int k = 0; k < 2; ++k)
				{
					const auto* from = k ? mapping.vAxis : mapping.uAxis;
					const double scale = mapping.scale[k] != 0.0f ? mapping.scale[k] : 1.0;
					Vector3d axis;
					bool stretched = false;
					for (int column = 0; column < 3; ++column)
					{
						const auto to = matrix.Column(column);
						const double size = LengthSqr(to);
						if (!(size > 1e-12))
							return std::nullopt;
						stretched |= std::abs(size - 1.0) > 1e-9;
						axis += to * (from[column] / (stretched ? size : 1.0));
					}
					const double length = stretched ? Length(axis) : 1.0;
					if (!(length > 1e-9))
						return std::nullopt;
					axis /= length;
					texture.scale[k] = static_cast<float>(scale / length);
					for (int i = 0; i < 3; ++i)
						texture.axes[k][i] = axis[i];
					texture.axes[k][3] = from[3] - Dot(axis, matrix.Origin()) * length / scale;
				}
				return texture;
			}
			// the axes its corners' texels are along, if there are any
			const auto corners = Corners(points);
			const auto along = points[corners[1]] - points[corners[0]], across = points[corners[2]] - points[corners[0]];
			const double aa = Dot(along, along), ab = Dot(along, across), bb = Dot(across, across), size = aa * bb - ab * ab;
			if (!(size > 1e-12))
				return std::nullopt;
			const auto first = mesh.FaceStart(face);
			for (int k = 0; k < 2; ++k)
			{
				const auto texel = [&](std::size_t corner) {
					const auto uv = mesh.Uv(first + static_cast<std::uint32_t>(corner));
					return static_cast<double>(k ? uv.v : uv.u);
				};
				const double a = texel(corners[1]) - texel(corners[0]), b = texel(corners[2]) - texel(corners[0]);
				auto axis = along * ((a * bb - b * ab) / size) + across * ((b * aa - a * ab) / size);
				const double shift = texel(corners[0]) - Dot(axis, points[corners[0]]);
				for (std::size_t i = 0; i < points.size(); ++i)
				{
					if (std::abs(Dot(axis, points[i]) + shift - texel(i)) > SameTexel)
						return std::nullopt;
				}
				const double length = Length(axis);
				if (!(length > 1e-6))
					return std::nullopt;
				axis /= length;
				texture.scale[k] = static_cast<float>(1.0 / length);
				for (int i = 0; i < 3; ++i)
					texture.axes[k][i] = axis[i];
				texture.axes[k][3] = shift - Dot(axis, matrix.Origin()) * length;
			}
			return texture;
		}

		bool SameLook(const MeshData& mesh, std::uint32_t a, std::uint32_t b)
		{
			return mesh.Material(a) == mesh.Material(b) && mesh.LightmapScale(a) == mesh.LightmapScale(b) &&
				mesh.Mapping(a).mapping == hammermesh::BrushMapping && mesh.Mapping(a) == mesh.Mapping(b);
		}
	}

	std::vector<FaceList> PartsOf(const MeshData& mesh)
	{
		std::vector<std::uint32_t> parent(mesh.VertexCount());
		std::iota(parent.begin(), parent.end(), 0u);
		const auto root = [&](std::uint32_t v) {
			while (parent[v] != v)
				v = parent[v] = parent[parent[v]];
			return v;
		};
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			const auto first = mesh.FaceStart(f);
			for (std::uint32_t c = 1; c < mesh.FaceSize(f); ++c)
				parent[root(mesh.cornerVerts[first + c])] = root(mesh.cornerVerts[first]);
		}
		std::vector<FaceList> parts;
		std::unordered_map<std::uint32_t, std::size_t> partOf;
		for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
		{
			if (!mesh.FaceSize(f))
				continue;
			const auto [place, added] = partOf.try_emplace(root(mesh.cornerVerts[mesh.FaceStart(f)]), parts.size());
			if (added)
				parts.emplace_back();
			parts[place->second].push_back(f);
		}
		return parts;
	}

	std::optional<MapBrush> BrushOf(const MeshData& mesh, std::span<const std::uint32_t> faces, const Matrix3x4d& matrix, FaceList& sideFaces)
	{
		sideFaces.clear();
		if (faces.size() < 4 || faces.size() > 4096)
			return std::nullopt;

		// every edge has a face on both sides
		std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
		std::set<std::uint32_t> vertices;
		for (auto f : faces)
		{
			const auto first = mesh.FaceStart(f), size = mesh.FaceSize(f);
			if (size < 3)
				return std::nullopt;
			for (std::uint32_t c = 0; c < size; ++c)
			{
				const auto from = mesh.cornerVerts[first + c];
				if (!edges.emplace(from, mesh.cornerVerts[first + (c + 1) % size]).second)
					return std::nullopt;
				vertices.insert(from);
			}
		}
		for (const auto& [a, b] : edges)
		{
			if (!edges.contains({b, a}))
				return std::nullopt;
		}

		auto turned = matrix;
		turned.SetOrigin({});
		std::map<std::uint32_t, Vector3d> places;
		bool plain = true;
		for (auto v : vertices)
		{
			places[v] = VectorTransform(PointOf(mesh, v), turned);
			const auto colour = mesh.Colour(v), blend = mesh.Blend(v);
			plain &= std::ranges::all_of(colour.v, [](auto value) { return value == 255; }) && std::ranges::all_of(blend.v, [](auto value) { return value == 0; });
		}
		const bool mirrored = Dot(Cross(matrix.Column(0), matrix.Column(1)), matrix.Column(2)) < 0.0;

		struct Plane
		{
			Vector3d normal;
			double dist = 0.0;
		};
		std::vector<Plane> planes;
		std::vector<Vector3d> points;
		MapBrush brush;
		brush.drawn = plain;
		for (auto f : faces)
		{
			const auto first = mesh.FaceStart(f);
			points.clear();
			for (std::uint32_t c = 0; c < mesh.FaceSize(f); ++c)
				points.push_back(places[mesh.cornerVerts[first + c]]);
			auto normal = NormalOf(points) * (mirrored ? -1.0 : 1.0);
			const double length = Length(normal);
			if (!(length > 1e-6))
				return std::nullopt;
			normal /= length;
			Plane plane{normal, 0.0};
			for (const auto& point : points)
				plane.dist += Dot(normal, point) / static_cast<double>(points.size());
			if (std::ranges::any_of(points, [&](const Vector3d& point) { return std::abs(Dot(normal, point) - plane.dist) > Flat; }))
				return std::nullopt;
			double deepest = 0.0;
			for (const auto& [v, point] : places)
			{
				const double over = Dot(normal, point) - plane.dist;
				if (over > Flat)
					return std::nullopt;
				deepest = std::min(deepest, over);
			}
			if (deepest > -Flat)
				return std::nullopt;

			const auto had = std::ranges::find_if(planes, [&](const Plane& other) { return Dot(other.normal, normal) > SameNormal && std::abs(other.dist - plane.dist) < SameDist; });
			if (had != planes.end())
			{
				brush.drawn &= SameLook(mesh, sideFaces[static_cast<std::size_t>(had - planes.begin())], f);
				continue;
			}
			if (planes.size() == MostSides)
				return std::nullopt;
			planes.push_back(plane);
			sideFaces.push_back(f);

			auto& side = brush.sides.emplace_back();
			auto corners = Corners(points);
			if (mirrored)
				std::swap(corners[0], corners[2]);
			for (std::size_t k = 0; k < 3; ++k)
			{
				const auto at = points[corners[k]] + matrix.Origin();
				side.plane[k] = {at.x, at.y, at.z};
			}
			const auto material = mesh.Material(f);
			side.material = material < mesh.materials.size() ? mesh.materials[material] : "tools/toolsnodraw";
			side.lightmapScale = mesh.LightmapScale(f) > 0 ? mesh.LightmapScale(f) : hammermesh::DefaultLightmapScale;
			side.smoothing = mesh.Smoothing(f);
			auto texture = TextureOf(mesh, f, matrix, points);
			if (!texture)
			{
				brush.drawn = false;
				texture.emplace();
				const int major = std::abs(normal.z) > 0.7 ? 2 : std::abs(normal.x) > std::abs(normal.y) ? 0 : 1;
				texture->axes[0][major == 0 ? 1 : 0] = 1.0;
				texture->axes[1][major == 2 ? 1 : 2] = -1.0;
			}
			for (int k = 0; k < 2; ++k)
			{
				std::copy_n(texture->axes[k], 4, side.axes[k]);
				side.scale[k] = texture->scale[k];
			}
		}
		if (planes.size() < 4)
			return std::nullopt;
		return brush;
	}

	MeshData FacesOf(const MeshData& mesh, std::span<const std::uint32_t> faces)
	{
		MeshData out;
		out.materials = mesh.materials;
		out.defaultMapping = mesh.defaultMapping;
		std::unordered_map<std::uint32_t, std::uint32_t> placeOf;
		for (auto f : faces)
		{
			const auto face = out.FaceCount();
			out.faceFirst.push_back(out.CornerCount());
			out.faceSize.push_back(mesh.FaceSize(f));
			for (std::uint32_t c = mesh.FaceStart(f); c < mesh.FaceStart(f) + mesh.FaceSize(f); ++c)
			{
				const auto from = mesh.cornerVerts[c];
				const auto [place, added] = placeOf.try_emplace(from, out.VertexCount());
				if (added)
				{
					out.positions.push_back(mesh.positions[from]);
					out.SetColour(place->second, mesh.Colour(from));
					out.SetBlend(place->second, mesh.Blend(from));
				}
				out.cornerVerts.push_back(place->second);
				out.SetUv(out.CornerCount() - 1, mesh.Uv(c));
			}
			out.SetMaterial(face, mesh.Material(f));
			out.SetMapping(face, mesh.Mapping(f));
			out.SetLightmapScale(face, mesh.LightmapScale(f));
			out.SetSmoothing(face, mesh.Smoothing(f));
		}
		return out;
	}

	MeshData HullOf(const MeshData& mesh)
	{
		std::vector<Vector3d> points;
		for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
			points.push_back(PointOf(mesh, v));
		std::ranges::sort(points, [](const Vector3d& a, const Vector3d& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
		points.erase(std::unique(points.begin(), points.end()), points.end());
		MeshData hull;
		if (points.size() < 4)
			return hull;

		struct Face
		{
			std::array<std::uint32_t, 3> corners;
			Vector3d normal;
			double dist;
		};
		const auto faceOf = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
			Face face{{a, b, c}, Cross(points[c] - points[a], points[b] - points[a]), 0.0};
			if (const double length = Length(face.normal); length > 0.0)
				face.normal /= length;
			face.dist = Dot(face.normal, points[a]);
			return face;
		};
		const double size = Length(points.back() - points.front());
		const double over = std::max(size * 1e-9, 1e-6);
		// four far apart to start from
		const auto farthest = [&](auto&& distance) {
			std::uint32_t best = 0;
			for (std::uint32_t i = 1; i < points.size(); ++i)
			{
				if (distance(points[i]) > distance(points[best]))
					best = i;
			}
			return best;
		};
		const std::uint32_t a = 0, b = farthest([&](const Vector3d& p) { return LengthSqr(p - points[0]); });
		const auto c = farthest([&](const Vector3d& p) { return LengthSqr(Cross(points[b] - points[a], p - points[a])); });
		const auto base = faceOf(a, b, c);
		const auto d = farthest([&](const Vector3d& p) { return std::abs(Dot(base.normal, p) - base.dist); });
		if (!(std::abs(Dot(base.normal, points[d]) - base.dist) > over * 10.0))
			return hull;
		std::vector<Face> faces;
		const auto middle = (points[a] + points[b] + points[c] + points[d]) * 0.25;
		for (const auto& corners : {std::array{a, b, c}, std::array{a, b, d}, std::array{a, c, d}, std::array{b, c, d}})
		{
			auto face = faceOf(corners[0], corners[1], corners[2]);
			if (Dot(face.normal, middle) > face.dist)
				face = faceOf(corners[0], corners[2], corners[1]);
			faces.push_back(face);
		}
		for (std::uint32_t p = 0; p < points.size(); ++p)
		{
			// the faces it's in front of go, and it's joined to the edges round them
			std::set<std::pair<std::uint32_t, std::uint32_t>> open;
			const auto seen = std::erase_if(faces, [&](const Face& face) {
				if (Dot(face.normal, points[p]) - face.dist <= over)
					return false;
				for (std::size_t k = 0; k < 3; ++k)
				{
					const std::pair edge{face.corners[k], face.corners[(k + 1) % 3]};
					if (!open.erase({edge.second, edge.first}))
						open.insert(edge);
				}
				return true;
			});
			if (!seen)
				continue;
			for (const auto& [from, to] : open)
				faces.push_back(faceOf(from, to, p));
		}
		std::map<std::uint32_t, std::uint32_t> placeOf;
		hull.materials = {"tools/toolsnodraw"};
		for (const auto& face : faces)
		{
			hull.faceFirst.push_back(hull.CornerCount());
			hull.faceSize.push_back(3);
			for (auto corner : face.corners)
			{
				const auto [place, added] = placeOf.try_emplace(corner, hull.VertexCount());
				if (added)
					hull.positions.push_back({points[corner].x, points[corner].y, points[corner].z});
				hull.cornerVerts.push_back(place->second);
			}
		}
		return hull;
	}
}

#include "editor/mesh_surface.h"

#include "gmx/math/transform.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <map>
#include <optional>
#include <ranges>
#include <utility>

namespace gmx::editor
{
	using hammermesh::MeshData;
	using math::Vector3d;

	namespace
	{
		/// The compiler's: about 25 degrees
		constexpr double SmoothDot = 0.9;

		Vector3d At(const MeshData& mesh, std::uint32_t vertex)
		{
			const auto& at = mesh.positions[vertex];
			return {at.x, at.y, at.z};
		}

		/// fn(i) for each value that isn't the same in both. False when they aren't as long. An empty one has all fallback
		template <class T, class Fn>
		bool Different(const hammermesh::Array<T>& before, const hammermesh::Array<T>& after, Fn&& fn, const std::optional<T>& fallback = std::nullopt)
		{
			if (fallback && before.empty() != after.empty())
			{
				const auto& has = before.empty() ? after : before;
				for (std::size_t page = 0; page < has.PageCount(); ++page)
				{
					std::size_t count = 0;
					const auto* values = has.Page(page, count);
					for (std::size_t i = 0; i < count; ++i)
					{
						if (std::memcmp(values + i, &*fallback, sizeof(T)) != 0)
							fn(static_cast<std::uint32_t>((page << hammermesh::Array<T>::PageBits) + i));
					}
				}
				return true;
			}
			if (before.size() != after.size())
				return false;
			for (std::size_t page = 0; page < after.PageCount(); ++page)
			{
				if (after.SharesPage(before, page))
					continue;
				std::size_t count = 0;
				const auto* a = before.Page(page, count);
				const auto* b = after.Page(page, count);
				constexpr std::size_t some = 64;
				for (std::size_t run = 0; run < count; run += some)
				{
					const auto end = std::min(count, run + some);
					if (std::memcmp(a + run, b + run, (end - run) * sizeof(T)) == 0)
						continue;
					for (std::size_t i = run; i < end; ++i)
					{
						if (std::memcmp(a + i, b + i, sizeof(T)) != 0)
							fn(static_cast<std::uint32_t>((page << hammermesh::Array<T>::PageBits) + i));
					}
				}
			}
			return true;
		}

		/// The vertices a part has so far, for corners that look the same to share one
		class Shared
		{
		public:
			explicit Shared(std::size_t corners) : places_(std::bit_ceil(corners * 2 + 16), {None, 0, 0}) {}

			std::uint32_t Of(std::uint32_t part, std::uint32_t vertex, const SurfaceVertex& looks, std::vector<SurfaceVertex>& vertices)
			{
				const std::size_t mask = places_.size() - 1;
				for (std::size_t at = vertex * std::size_t(0x9E3779B1) & mask;; at = (at + 1) & mask)
				{
					auto& place = places_[at];
					if (place.vertex == None)
					{
						place = {vertex, part, static_cast<std::uint32_t>(vertices.size())};
						vertices.push_back(looks);
						return place.index;
					}
					if (place.vertex == vertex && place.part == part && std::memcmp(&vertices[place.index], &looks, sizeof(looks)) == 0)
						return place.index;
				}
			}

		private:
			static constexpr std::uint32_t None = ~0u;
			struct Place
			{
				std::uint32_t vertex, part, index;
			};
			std::vector<Place> places_;
		};
	}

	MeshLinks::MeshLinks(const MeshData& mesh, Threads)
		: faceFirst_(mesh.faceFirst), faceSize_(mesh.faceSize), cornerVerts_(mesh.cornerVerts), cornerEdges_(mesh.cornerEdges), first_(mesh.VertexCount() + 1),
		  corners_(mesh.CornerCount()), faces_(mesh.CornerCount(), None), edges_(mesh.EdgeCount(), None)
	{
		for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
		{
			const auto first = mesh.FaceStart(face);
			for (auto corner = first; corner < first + mesh.FaceSize(face); ++corner)
			{
				faces_[corner] = face;
				++first_[mesh.cornerVerts[corner] + 1];
				if (corner < mesh.cornerEdges.size() && edges_[mesh.cornerEdges[corner]] == None)
					edges_[mesh.cornerEdges[corner]] = corner;
			}
		}
		for (std::size_t v = 1; v < first_.size(); ++v)
			first_[v] += first_[v - 1];
		auto next = first_;
		for (std::uint32_t corner = 0; corner < faces_.size(); ++corner)
		{
			if (faces_[corner] != None)
				corners_[next[mesh.cornerVerts[corner]]++] = corner;
		}
	}

	bool MeshLinks::Fits(const MeshData& mesh) const
	{
		return mesh.VertexCount() + 1 == first_.size() && mesh.EdgeCount() == edges_.size() && mesh.faceFirst == faceFirst_ && mesh.faceSize == faceSize_ &&
			mesh.cornerVerts == cornerVerts_ && mesh.cornerEdges == cornerEdges_;
	}

	MeshLinksPtr LinksOf(const MeshData& mesh, const MeshLinksPtr& before)
	{
		return before && before->Fits(mesh) ? before : std::make_shared<const MeshLinks>(mesh);
	}

	Vector3d FaceNormal(const MeshData& mesh, std::uint32_t face)
	{
		const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
		const auto start = At(mesh, mesh.cornerVerts[first]);
		Vector3d normal, last;
		for (std::uint32_t k = 1; k < count; ++k)
		{
			const auto next = At(mesh, mesh.cornerVerts[first + k]) - start;
			// clockwise
			normal += Cross(next, last);
			last = next;
		}
		return normal;
	}

	std::vector<SurfacePart> SurfaceOf(const MeshData& mesh, const MeshLinks& links, std::span<const std::uint32_t> faces, const Vector3d& corner, const math::Matrix3x4d* matrix,
		std::span<const math::Vector3f> normals)
	{
		std::vector<SurfacePart> parts;
		std::map<std::uint32_t, std::size_t> byMaterial;
		// a normal goes the other way than the axes scale
		math::Matrix3x4d turned;
		bool mirrored = false;
		if (matrix)
		{
			const auto x = matrix->Column(0), y = matrix->Column(1), z = matrix->Column(2);
			mirrored = Dot(Cross(x, y), z) < 0.0;
			const double sign = mirrored ? -1.0 : 1.0;
			turned.SetColumn(0, Cross(y, z) * sign);
			turned.SetColumn(1, Cross(z, x) * sign);
			turned.SetColumn(2, Cross(x, y) * sign);
		}
		std::vector<std::uint32_t> triangles, places;
		std::size_t corners = 0;
		for (const auto face : faces)
			corners += mesh.FaceSize(face);
		Shared shared(corners);
		const auto normalOf = [&](std::uint32_t face) { return normals.empty() ? FaceNormal(mesh, face) : Vector3d(normals[face]); };
		for (const auto face : faces)
		{
			if (mesh.FaceHidden(face))
				continue;
			const auto material = mesh.Material(face);
			auto [place, fresh] = byMaterial.try_emplace(material, parts.size());
			if (fresh)
				parts.push_back({material, {}, {}});
			auto& part = parts[place->second];
			const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
			places.resize(count);
			const auto own = normalOf(face);
			const double length = Length(own);
			const auto front = length > 0.0 ? own / length : Vector3d{0.0, 0.0, 1.0};
			const auto groups = mesh.Smoothing(face);
			const auto& mapping = mesh.Mapping(face);
			for (auto c = first; c < first + count; ++c)
			{
				const auto vertex = mesh.cornerVerts[c];
				// in the same order for every face there
				Vector3d normal;
				bool has = false;
				for (const auto other : links.CornersOf(vertex))
				{
					const auto beside = links.FaceOf(other);
					if (beside == face)
					{
						if (!std::exchange(has, true))
							normal += own;
						continue;
					}
					const auto its = normalOf(beside);
					const auto theirs = mesh.Smoothing(beside);
					if (groups | theirs ? (groups & theirs) != 0 : Dot(its, front) > SmoothDot * Length(its))
						normal += its;
				}
				SurfaceVertex out;
				const auto& position = mesh.positions[vertex];
				auto at = At(mesh, vertex);
				if (matrix)
				{
					at = VectorTransform(at, *matrix);
					normal = VectorRotate(normal, turned);
				}
				out.place = (at - corner).ToFloat();
				const double long_ = Length(normal);
				out.normal = (long_ > 0.0 ? normal / long_ : front).ToFloat();
				const auto uv = mesh.Uv(c);
				double u = uv.u, v = uv.v;
				if (mapping.mapping == hammermesh::BrushMapping)
					hammermesh::BrushTexel(mapping, &position.x, u, v);
				out.texel[0] = static_cast<float>(u);
				out.texel[1] = static_cast<float>(v);
				const auto color = mesh.Colour(vertex), blend = mesh.Blend(vertex);
				out.color = std::uint32_t(color.v[3]) << 24 | std::uint32_t(color.v[0]) << 16 | std::uint32_t(color.v[1]) << 8 | color.v[2];
				out.blend = std::uint32_t(blend.v[2]) << 24 | std::uint32_t(blend.v[0]) << 8 | blend.v[1];
				places[c - first] = shared.Of(static_cast<std::uint32_t>(place->second), vertex, out, part.vertices);
			}
			hammermesh::Triangulate(mesh, face, triangles);
			for (std::size_t k = 0; k + 2 < triangles.size(); k += 3)
			{
				for (std::size_t i = 0; i < 3; ++i)
					part.indices.push_back(places[triangles[k + (mirrored ? 2 - i : i)] - first]);
			}
		}
		return parts;
	}

	std::vector<std::uint32_t> ChangedFaces(const MeshData& before, const MeshData& after, const MeshLinks& links)
	{
		std::vector<std::uint8_t> changed(after.FaceCount());
		auto face = [&](std::uint32_t f) { changed[f] = 1; };
		auto vertex = [&](std::uint32_t v) {
			for (const auto corner : links.CornersOf(v))
				changed[links.FaceOf(corner)] = 1;
		};
		std::vector<std::uint32_t> moves;
		auto moved = [&](std::uint32_t v) { moves.push_back(v); };
		auto corner = [&](std::uint32_t c) {
			if (links.FaceOf(c) != MeshLinks::None)
				changed[links.FaceOf(c)] = 1;
		};
		auto smooth = [&](std::uint32_t f) {
			const auto first = after.FaceStart(f);
			for (auto c = first; c < first + after.FaceSize(f); ++c)
				vertex(after.cornerVerts[c]);
		};
		// more of them at the end change nothing
		const bool sameMaterials = std::ranges::equal(before.materials | std::views::take(after.materials.size()), after.materials | std::views::take(before.materials.size()));
		if (!sameMaterials || std::memcmp(&before.defaultMapping, &after.defaultMapping, sizeof(after.defaultMapping)) != 0 ||
			!Different(before.positions, after.positions, moved) || !Different(before.colours, after.colours, vertex, std::optional(hammermesh::DefaultColour)) || !Different(before.blends, after.blends, vertex, std::optional(hammermesh::Byte4{})) ||
			!Different(before.faceMaterials, after.faceMaterials, face, std::optional(0u)) || !Different(before.faceMappings, after.faceMappings, face, std::optional(after.defaultMapping)) || !Different(before.hiddenFaces, after.hiddenFaces, face, std::optional(std::uint8_t(0))) ||
			!Different(before.hiddenVertices, after.hiddenVertices, vertex, std::optional(std::uint8_t(0))) || !Different(before.smoothingGroups, after.smoothingGroups, smooth, std::optional(0u)) || !Different(before.uvs, after.uvs, corner))
			std::ranges::fill(changed, std::uint8_t(1));
		else if (!moves.empty())
		{
			// the light on what's next to a moved face changes too
			std::vector<std::uint8_t> marked(after.FaceCount()), around(after.VertexCount());
			const auto beside = Collected(moves.size(), [&](std::size_t i, std::vector<std::uint32_t>& found) {
				for (const auto c : links.CornersOf(moves[i]))
				{
					if (First(marked[links.FaceOf(c)]))
						found.push_back(links.FaceOf(c));
				}
			});
			const auto vertices = Collected(beside.size(), [&](std::size_t i, std::vector<std::uint32_t>& found) {
				const auto first = after.FaceStart(beside[i]);
				for (auto c = first; c < first + after.FaceSize(beside[i]); ++c)
				{
					if (First(around[after.cornerVerts[c]]))
						found.push_back(after.cornerVerts[c]);
				}
			});
			ForEach(vertices.size(), 1024, ThreadsFor(vertices.size()), [&](std::size_t i) {
				for (const auto c : links.CornersOf(vertices[i]))
					First(changed[links.FaceOf(c)]);
			});
		}
		std::vector<std::uint32_t> faces;
		for (std::size_t f = 0; f < changed.size();)
		{
			// most aren't
			std::uint64_t eight = 1;
			if (f + 8 <= changed.size())
				std::memcpy(&eight, changed.data() + f, 8);
			if (!eight)
			{
				f += 8;
				continue;
			}
			for (const auto end = std::min(changed.size(), f + 8); f < end; ++f)
			{
				if (changed[f])
					faces.push_back(static_cast<std::uint32_t>(f));
			}
		}
		return faces;
	}
}

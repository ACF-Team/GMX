#include "editor/subdivide.h"

#include "gmx/math/vector.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace gmx::editor
{
	using hammermesh::MeshData;
	using math::Vector3d;

	namespace
	{
		constexpr std::uint32_t None = ~0u;

		/// A place in a face, or on one of its edges: how much of each corner it has
		struct Share
		{
			std::uint32_t corner;
			double part;
		};

		Vector3d At(const MeshData& mesh, std::uint32_t vertex)
		{
			const auto& at = mesh.positions[vertex];
			return {at.x, at.y, at.z};
		}

		/// Four corners that a square's cuts stay inside of
		bool Convex(const MeshData& mesh, std::uint32_t first)
		{
			Vector3d corners[4];
			for (std::uint32_t i = 0; i < 4; ++i)
				corners[i] = At(mesh, mesh.cornerVerts[first + i]);
			const auto normal = Cross(corners[2] - corners[0], corners[3] - corners[1]);
			for (std::size_t i = 0; i < 4; ++i)
			{
				if (!(Dot(Cross(corners[(i + 1) % 4] - corners[i], corners[(i + 2) % 4] - corners[(i + 1) % 4]), normal) >= 0.0))
					return false;
			}
			return true;
		}

		class Subdivision
		{
		public:
			Subdivision(const MeshData& mesh, int cuts)
				: from_(mesh), cuts_(static_cast<std::uint32_t>(cuts)), parts_(cuts_ + 1), positions_(mesh.positions.ToVector()), firstOn_(mesh.EdgeCount(), None)
			{
				for (const auto edge : Used())
				{
					firstOn_[edge] = static_cast<std::uint32_t>(positions_.size());
					for (std::uint32_t i = 1; i <= cuts_; ++i)
					{
						const double t = double(i) / parts_;
						AddVertex(std::array{Share{mesh.edges[edge].a, 1.0 - t}, Share{mesh.edges[edge].b, t}});
						hidden_.push_back(mesh.VertexHidden(mesh.edges[edge].a) || mesh.VertexHidden(mesh.edges[edge].b));
					}
				}
				std::vector<std::uint32_t> triangles;
				for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
				{
					const auto first = mesh.FaceStart(f), size = mesh.FaceSize(f);
					if (size < 3)
						AddFace(f);
					else if (size == 4 && Convex(mesh, first))
						AddSquare(f, first);
					else
					{
						hammermesh::Triangulate(mesh, f, triangles);
						inside_.clear();
						for (std::size_t t = 0; t + 2 < triangles.size(); t += 3)
							AddTriangle(f, {triangles[t], triangles[t + 1], triangles[t + 2]});
					}
				}
			}

			MeshPtr Take()
			{
				const auto was = from_.VertexCount();
				auto to = std::make_shared<MeshData>();
				to->materials = from_.materials;
				to->defaultMapping = from_.defaultMapping;
				to->positions.assign(positions_);
				to->faceFirst.assign(faceFirst_);
				to->faceSize.assign(faceSize_);
				to->cornerVerts.assign(cornerVerts_);
				if (!from_.uvs.empty())
					to->uvs.assign(uvs_);

				const auto faces = [&](const auto& values, auto& out) {
					if (values.empty())
						return;
					std::vector<std::remove_cvref_t<decltype(values[0])>> all;
					all.reserve(faceOf_.size());
					for (const auto face : faceOf_)
						all.push_back(values[face]);
					out.assign(all);
				};
				faces(from_.faceMaterials, to->faceMaterials);
				faces(from_.faceMappings, to->faceMappings);
				faces(from_.lightmapScales, to->lightmapScales);
				faces(from_.smoothingGroups, to->smoothingGroups);
				faces(from_.hiddenFaces, to->hiddenFaces);

				const auto mixed = [&](std::size_t i, auto&& value) {
					double sum = 0.0;
					for (auto s = firstShare_[i]; s < (i + 1 < firstShare_.size() ? firstShare_[i + 1] : shares_.size()); ++s)
						sum += value(shares_[s].corner) * shares_[s].part;
					return sum;
				};
				const auto bytes = [&](const auto& values, auto& out) {
					if (values.empty())
						return;
					auto all = values.ToVector();
					all.resize(positions_.size());
					for (std::size_t i = 0; i < firstShare_.size(); ++i)
					{
						for (int k = 0; k < 4; ++k)
							all[was + i].v[k] = static_cast<std::uint8_t>(std::clamp(std::lround(mixed(i, [&](std::uint32_t v) { return double(values[v].v[k]); })), 0l, 255l));
					}
					out.assign(all);
				};
				bytes(from_.colours, to->colours);
				bytes(from_.blends, to->blends);
				for (const auto& group : from_.groups)
				{
					auto& out = to->groups.emplace_back();
					out.name = group.name;
					if (group.weights.empty())
						continue;
					auto all = group.weights.ToVector();
					all.resize(positions_.size());
					for (std::size_t i = 0; i < firstShare_.size(); ++i)
						all[was + i] = static_cast<float>(mixed(i, [&](std::uint32_t v) { return double(group.weights[v]); }));
					out.weights.assign(all);
				}
				if (!from_.hiddenVertices.empty() || !from_.hiddenFaces.empty())
				{
					std::vector<std::uint8_t> all(was);
					for (std::uint32_t v = 0; v < was; ++v)
						all[v] = from_.VertexHidden(v);
					all.insert(all.end(), hidden_.begin(), hidden_.end());
					to->hiddenVertices.assign(all);
				}
				hammermesh::RebuildEdges(*to);
				for (std::uint32_t e = 0; e < from_.EdgeCount(); ++e)
				{
					if (firstOn_[e] == None)
						to->edges.push_back(from_.edges[e]);
				}
				return to;
			}

		private:
			/// Edges with a face, each once
			std::vector<std::uint32_t> Used() const
			{
				std::vector<std::uint8_t> used(from_.EdgeCount());
				std::vector<std::uint32_t> edges;
				for (std::uint32_t f = 0; f < from_.FaceCount(); ++f)
				{
					for (auto c = from_.FaceStart(f); c < from_.FaceStart(f) + from_.FaceSize(f); ++c)
					{
						if (from_.FaceSize(f) > 2 && !std::exchange(used[from_.cornerEdges[c]], std::uint8_t(1)))
							edges.push_back(from_.cornerEdges[c]);
					}
				}
				return edges;
			}

			/// Shares are of vertices
			std::uint32_t AddVertex(std::span<const Share> shares)
			{
				// from the first one, as far out sums lose too much
				const auto start = At(from_, shares.front().corner);
				auto at = start;
				for (const auto& share : shares)
					at += (At(from_, share.corner) - start) * share.part;
				firstShare_.push_back(shares_.size());
				shares_.insert(shares_.end(), shares.begin(), shares.end());
				positions_.push_back({at.x, at.y, at.z});
				return static_cast<std::uint32_t>(positions_.size() - 1);
			}

			/// The vertex so many parts along the edge at a corner, from its own vertex or towards it
			std::uint32_t OnEdge(std::uint32_t corner, std::uint32_t part, bool back) const
			{
				const auto edge = from_.cornerEdges[corner];
				const bool turned = (from_.edges[edge].a != from_.cornerVerts[corner]) != back;
				return firstOn_[edge] + (turned ? cuts_ - part : part - 1);
			}

			void Corner(std::uint32_t vertex, std::span<const Share> corners)
			{
				cornerVerts_.push_back(vertex);
				if (from_.uvs.empty())
					return;
				double u = 0.0, v = 0.0;
				for (const auto& [corner, part] : corners)
				{
					u += from_.uvs[corner].u * part;
					v += from_.uvs[corner].v * part;
				}
				uvs_.push_back({static_cast<float>(u), static_cast<float>(v)});
			}

			void StartFace(std::uint32_t from, std::uint32_t size)
			{
				faceOf_.push_back(from);
				faceFirst_.push_back(static_cast<std::uint32_t>(cornerVerts_.size()));
				faceSize_.push_back(size);
			}

			/// As it is
			void AddFace(std::uint32_t face)
			{
				const auto first = from_.FaceStart(face), size = from_.FaceSize(face);
				StartFace(face, size);
				for (auto c = first; c < first + size; ++c)
					Corner(from_.cornerVerts[c], std::array{Share{c, 1.0}});
			}

			void AddSquare(std::uint32_t face, std::uint32_t first)
			{
				const auto shares = [&](std::uint32_t i, std::uint32_t j) {
					const double x = double(i) / parts_, y = double(j) / parts_;
					return std::array{Share{first, (1.0 - x) * (1.0 - y)}, Share{first + 1, x * (1.0 - y)}, Share{first + 2, x * y}, Share{first + 3, (1.0 - x) * y}};
				};
				const auto inner = static_cast<std::uint32_t>(positions_.size());
				for (std::uint32_t j = 1; j < parts_; ++j)
				{
					for (std::uint32_t i = 1; i < parts_; ++i)
					{
						auto all = shares(i, j);
						for (auto& share : all)
							share.corner = from_.cornerVerts[share.corner];
						AddVertex(all);
						hidden_.push_back(from_.FaceHidden(face));
					}
				}
				const auto vertex = [&](std::uint32_t i, std::uint32_t j) {
					const bool left = i == 0, right = i == parts_, near = j == 0, far = j == parts_;
					if ((left || right) && (near || far))
						return from_.cornerVerts[first + (near ? (left ? 0 : 1) : (right ? 2 : 3))];
					if (near)
						return OnEdge(first, i, false);
					if (right)
						return OnEdge(first + 1, j, false);
					if (far)
						return OnEdge(first + 2, i, true);
					if (left)
						return OnEdge(first + 3, j, true);
					return inner + (j - 1) * cuts_ + i - 1;
				};
				for (std::uint32_t j = 0; j < parts_; ++j)
				{
					for (std::uint32_t i = 0; i < parts_; ++i)
					{
						StartFace(face, 4);
						for (const auto& [x, y] : {std::pair{i, j}, std::pair{i + 1, j}, std::pair{i + 1, j + 1}, std::pair{i, j + 1}})
							Corner(vertex(x, y), shares(x, y));
					}
				}
			}

			/// A side of a triangle in a polygon, from one corner to another
			struct Side
			{
				std::uint32_t corner = None;
				bool back = false;
				/// Not one of the polygon's
				std::uint32_t inside = None;
			};

			Side SideOf(std::uint32_t face, std::uint32_t a, std::uint32_t b)
			{
				const auto first = from_.FaceStart(face), size = from_.FaceSize(face);
				const auto next = [&](std::uint32_t corner) { return corner + 1 < first + size ? corner + 1 : first; };
				if (next(a) == b)
					return {a, false, None};
				if (next(b) == a)
					return {b, true, None};
				const std::pair key{std::min(a, b), std::max(a, b)};
				for (const auto& [corners, start] : inside_)
				{
					if (corners == key)
						return {None, a > b, start};
				}
				const auto start = static_cast<std::uint32_t>(positions_.size());
				for (std::uint32_t i = 1; i <= cuts_; ++i)
				{
					const double t = double(i) / parts_;
					AddVertex(std::array{Share{from_.cornerVerts[key.first], 1.0 - t}, Share{from_.cornerVerts[key.second], t}});
					hidden_.push_back(from_.FaceHidden(face));
				}
				inside_.emplace_back(key, start);
				return {None, a > b, start};
			}

			std::uint32_t On(const Side& side, std::uint32_t part) const
			{
				return side.corner != None ? OnEdge(side.corner, part, side.back) : side.inside + (side.back ? cuts_ - part : part - 1);
			}

			void AddTriangle(std::uint32_t face, const std::array<std::uint32_t, 3>& corners)
			{
				const Side ab = SideOf(face, corners[0], corners[1]), ac = SideOf(face, corners[0], corners[2]), bc = SideOf(face, corners[1], corners[2]);
				const auto shares = [&](std::uint32_t i, std::uint32_t j) {
					return std::array{Share{corners[0], double(parts_ - i - j) / parts_}, Share{corners[1], double(i) / parts_}, Share{corners[2], double(j) / parts_}};
				};
				std::vector<std::uint32_t> rows(parts_ + 1);
				for (std::uint32_t j = 1; j + 1 < parts_; ++j)
				{
					rows[j] = static_cast<std::uint32_t>(positions_.size());
					for (std::uint32_t i = 1; i + j < parts_; ++i)
					{
						auto all = shares(i, j);
						for (auto& share : all)
							share.corner = from_.cornerVerts[share.corner];
						AddVertex(all);
						hidden_.push_back(from_.FaceHidden(face));
					}
				}
				const auto vertex = [&](std::uint32_t i, std::uint32_t j) {
					if (i == parts_ || j == parts_ || i + j == 0)
						return from_.cornerVerts[corners[i ? 1 : j ? 2 : 0]];
					if (j == 0)
						return On(ab, i);
					if (i == 0)
						return On(ac, j);
					if (i + j == parts_)
						return On(bc, j);
					return rows[j] + i - 1;
				};
				const auto add = [&](std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> places) {
					StartFace(face, 3);
					for (const auto& [i, j] : places)
						Corner(vertex(i, j), shares(i, j));
				};
				for (std::uint32_t j = 0; j < parts_; ++j)
				{
					for (std::uint32_t i = 0; i + j < parts_; ++i)
					{
						add({{i, j}, {i + 1, j}, {i, j + 1}});
						if (i + j + 1 < parts_)
							add({{i + 1, j}, {i + 1, j + 1}, {i, j + 1}});
					}
				}
			}

			const MeshData& from_;
			std::uint32_t cuts_, parts_;
			std::vector<hammermesh::Double3> positions_;
			/// Of the new vertices
			std::vector<std::size_t> firstShare_;
			std::vector<Share> shares_;
			std::vector<std::uint8_t> hidden_;
			/// The first new vertex on each edge
			std::vector<std::uint32_t> firstOn_;
			std::vector<std::uint32_t> faceFirst_, faceSize_, cornerVerts_, faceOf_;
			std::vector<hammermesh::Float2> uvs_;
			/// Of the polygon being cut
			std::vector<std::pair<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t>> inside_;
		};
	}

	MeshPtr Subdivided(const MeshData& mesh, int cuts)
	{
		if (cuts < 1 || mesh.cornerEdges.size() != mesh.cornerVerts.size())
			return std::make_shared<MeshData>(mesh);
		return Subdivision(mesh, cuts).Take();
	}
}

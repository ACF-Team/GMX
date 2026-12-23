#include "editor/mesh_fill.h"

#include "editor/face_tools.h"
#include "editor/mesh_offsets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <unordered_map>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr std::uint32_t None = EditMesh::None;

		bool IsOpen(const EditMesh& mesh, std::uint32_t e) { return mesh.EdgeFaceCount(e, 2) < 2; }

		std::vector<std::uint32_t> SelectedEdges(const EditMesh& mesh, bool open)
		{
			std::vector<std::uint32_t> edges;
			for (const auto e : mesh.Edges())
			{
				if (mesh.EdgeSelected(e) && !mesh.EdgeHidden(e) && (!open || IsOpen(mesh, e)))
					edges.push_back(e);
			}
			return edges;
		}

		/// Twice its area, out of the side it's counterclockwise from
		Vector3d AreaOf(const EditMesh& mesh, std::span<const std::uint32_t> vertices)
		{
			Vector3d sum;
			const auto origin = mesh.Position(vertices[0]);
			for (std::size_t i = 1; i + 1 < vertices.size(); ++i)
				sum += Cross(mesh.Position(vertices[i]) - origin, mesh.Position(vertices[i + 1]) - origin);
			return sum;
		}

		Vector3d MiddleOf(const EditMesh& mesh, std::span<const std::uint32_t> vertices)
		{
			Vector3d sum;
			const auto origin = mesh.Position(vertices[0]);
			for (const auto v : vertices)
				sum += (mesh.Position(v) - origin) / static_cast<double>(vertices.size());
			return origin + sum;
		}

		/// Above 0 when a face with these vertices agrees with those round it, below when it should be the other way round
		int Agrees(const EditMesh& mesh, std::span<const std::uint32_t> vertices)
		{
			int votes = 0;
			for (std::size_t i = 0; i < vertices.size(); ++i)
			{
				const auto a = vertices[i], b = vertices[(i + 1) % vertices.size()];
				const auto e = mesh.FindEdge(a, b);
				if (e == None)
					continue;
				for (const auto l : mesh.EdgeLoops(e))
					votes += mesh.LoopVertex(l) == a ? -1 : 1;
			}
			return votes;
		}

		/// The way round for its front to agree with what's there, or be towards facing
		void Turn(const EditMesh& mesh, std::vector<std::uint32_t>& vertices, const Vector3d& facing)
		{
			const int votes = Agrees(mesh, vertices);
			// clockwise from the front
			if (votes < 0 || (votes == 0 && Dot(AreaOf(mesh, vertices), facing) > 0.0))
				std::ranges::reverse(vertices);
		}

		/// The face next to these that's most like them, with the edge it's at
		struct Beside
		{
			std::uint32_t loop = None;
			double facing = -2.0;
		};
		Beside BestBeside(const EditMesh& mesh, std::span<const std::uint32_t> made, const Vector3d& normal)
		{
			Beside best;
			for (const auto f : made)
			{
				for (const auto l : mesh.FaceLoops(f))
				{
					for (const auto other : mesh.EdgeLoops(mesh.LoopEdge(l)))
					{
						const auto g = mesh.LoopFace(other);
						if (std::ranges::find(made, g) != made.end())
							continue;
						if (const double facing = Dot(mesh.FaceNormal(g), normal); facing > best.facing + 1.0e-6)
							best = {other, facing};
					}
				}
			}
			return best;
		}

		/// Texture and material from what's beside them, as one picture
		void DressFlat(EditMesh& mesh, std::span<const std::uint32_t> made)
		{
			Vector3d normal;
			for (const auto f : made)
				normal += mesh.FaceNormal(f) * mesh.FaceArea(f);
			Normalize(normal);
			// all of many would take long
			const auto beside = BestBeside(mesh, made.first(std::min<std::size_t>(made.size(), 512)), normal);
			if (beside.loop == None)
			{
				for (const auto f : made)
					PutWorldTexture(mesh, f);
				return;
			}
			const auto copy = FaceCopy::Of(mesh, mesh.LoopFace(beside.loop));
			const auto texture = copy.Turned(mesh.Position(mesh.LoopVertex(beside.loop)), normal == Vector3d() ? copy.normal : normal);
			for (const auto f : made)
			{
				texture.Put(mesh, f);
				mesh.SetSmoothing(f, copy.smoothing & SmoothGroup);
			}
		}

		/// Two directions a plane's points are flat along, for clockwise from the front to come out counterclockwise
		struct Plane
		{
			Vector3d origin, x, y;

			Plane(const Vector3d& origin, const Vector3d& normal)
				: origin(origin), x(Normalized(Cross(normal, std::abs(normal.z) < 0.7 ? Vector3d{0, 0, 1} : Vector3d{1, 0, 0}))), y(Cross(x, normal))
			{
			}
			std::array<double, 2> operator()(const Vector3d& at) const { return {Dot(at - origin, x), Dot(at - origin, y)}; }
		};
		using Flat = std::array<double, 2>;
		double Side(const Flat& a, const Flat& b, const Flat& c) { return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]); }
	}

	std::vector<EdgeChain> ChainsOf(const EditMesh& mesh, std::span<const std::uint32_t> edges)
	{
		std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> at;
		for (const auto e : edges)
		{
			at[mesh.EdgeVertex(e, 0)].push_back(e);
			at[mesh.EdgeVertex(e, 1)].push_back(e);
		}
		std::unordered_map<std::uint32_t, bool> used;
		std::vector<EdgeChain> chains;
		auto walk = [&](std::uint32_t e, std::uint32_t from) {
			EdgeChain chain{{from}, false};
			auto v = from;
			while (true)
			{
				used[e] = true;
				v = mesh.OtherVertex(e, v);
				if (v == from)
				{
					chain.closed = true;
					break;
				}
				chain.vertices.push_back(v);
				const auto& there = at[v];
				if (there.size() != 2)
					break;
				const auto next = there[there[0] == e];
				if (used.contains(next))
					break;
				e = next;
			}
			chains.push_back(std::move(chain));
		};
		// from the ends first
		for (const auto e : edges)
		{
			for (const auto v : {mesh.EdgeVertex(e, 0), mesh.EdgeVertex(e, 1)})
			{
				if (!used.contains(e) && at[v].size() != 2)
					walk(e, v);
			}
		}
		for (const auto e : edges)
		{
			if (!used.contains(e))
				walk(e, mesh.EdgeVertex(e, 0));
		}
		return chains;
	}

	bool MakeEdgeFace(EditMesh& mesh, const Vector3d& facing)
	{
		std::vector<std::uint32_t> vertices;
		for (const auto v : mesh.Vertices())
		{
			if (mesh.VertexSelected(v) && !mesh.VertexHidden(v))
				vertices.push_back(v);
		}
		const auto open = SelectedEdges(mesh, true);
		auto select = [&](std::span<const std::uint32_t> ends) {
			mesh.SelectNone();
			for (const auto v : ends)
				mesh.SelectVertex(v, true);
			if (const auto e = mesh.FindEdge(ends[0], ends[1]); e != None)
				mesh.SelectEdge(e, true);
		};
		auto add = [&](std::vector<std::uint32_t> corners) {
			if (corners.size() < 3 || mesh.FindFace(corners) != None)
				return None;
			Turn(mesh, corners, facing);
			const auto face = mesh.AddFace(corners);
			if (face != None)
				DressFlat(mesh, std::span(&face, 1));
			return face;
		};
		if (vertices.size() < 2)
			return false;
		if (vertices.size() == 2)
		{
			const auto e = mesh.FindEdge(vertices[0], vertices[1]);
			if (e == None)
			{
				mesh.AddEdge(vertices[0], vertices[1]);
				select(vertices);
				return true;
			}
			if (!IsOpen(mesh, e))
				return false;
			// on along the hole's border
			std::array<std::uint32_t, 2> next{None, None};
			for (const int end : {0, 1})
			{
				int count = 0;
				for (const auto other : mesh.VertexEdges(vertices[static_cast<std::size_t>(end)]))
				{
					if (other == e || !IsOpen(mesh, other) || mesh.EdgeHidden(other))
						continue;
					next[static_cast<std::size_t>(end)] = mesh.OtherVertex(other, vertices[static_cast<std::size_t>(end)]);
					++count;
				}
				if (count > 1)
					next[static_cast<std::size_t>(end)] = None;
			}
			std::vector<std::uint32_t> corners{vertices[0], vertices[1]};
			if (next[1] != None)
				corners.push_back(next[1]);
			if (next[0] != None && next[0] != next[1])
				corners.push_back(next[0]);
			if (add(corners) == None)
				return false;
			if (corners.size() == 4)
				select(std::array{corners[2], corners[3]});
			else if (next[0] != next[1])
				select(std::array{corners[2], vertices[next[1] != None ? 0 : 1]});
			return true;
		}

		const auto chains = ChainsOf(mesh, open);
		std::vector<std::uint32_t> made;
		std::vector<const EdgeChain*> loose;
		for (const auto& chain : chains)
		{
			if (!chain.closed)
				loose.push_back(&chain);
			else if (const auto face = add(chain.vertices); face != None)
				made.push_back(face);
		}
		std::vector<std::uint32_t> alone;
		for (const auto v : vertices)
		{
			if (std::ranges::none_of(chains, [&](const EdgeChain& chain) { return std::ranges::find(chain.vertices, v) != chain.vertices.end(); }))
				alone.push_back(v);
		}
		if (made.empty() && SelectedFaces(mesh).empty())
		{
			std::vector<std::uint32_t> corners;
			if (loose.size() == 1 && alone.size() < 2)
			{
				corners = loose[0]->vertices;
				corners.insert(corners.end(), alone.begin(), alone.end());
			}
			else if (loose.size() == 2 && alone.empty())
			{
				corners = loose[0]->vertices;
				auto other = loose[1]->vertices;
				auto far = [&](std::uint32_t a, std::uint32_t b) { return Distance(mesh.Position(a), mesh.Position(b)); };
				if (far(corners.back(), other.front()) + far(corners.front(), other.back()) > far(corners.back(), other.back()) + far(corners.front(), other.front()))
					std::ranges::reverse(other);
				corners.insert(corners.end(), other.begin(), other.end());
			}
			if (const auto face = add(corners); face != None)
				made.push_back(face);
		}
		if (made.empty())
		{
			const auto faces = SelectedFaces(mesh);
			if (faces.size() > 1)
			{
				const auto before = mesh.FaceCount();
				const auto joined = mesh.DissolveFaces(faces);
				if (mesh.FaceCount() == before)
					return false;
				SelectFaces(mesh, joined);
				return true;
			}
			if (!faces.empty())
				return false;
			// round their middle
			const auto middle = MiddleOf(mesh, vertices);
			Vector3d normal, first;
			for (const auto v : vertices)
			{
				if (const auto arm = mesh.Position(v) - middle; LengthSqr(arm) > LengthSqr(first))
					first = arm;
			}
			for (const auto v : vertices)
			{
				if (const auto across = Cross(first, mesh.Position(v) - middle); LengthSqr(across) > LengthSqr(normal))
					normal = across;
			}
			if (!(Length(normal) > LengthSqr(first) * 1.0e-6))
				return false;
			const Plane plane(middle, Normalized(normal));
			std::ranges::stable_sort(vertices, {}, [&](std::uint32_t v) {
				const auto at = plane(mesh.Position(v));
				return std::atan2(at[1], at[0]);
			});
			if (const auto face = add(vertices); face != None)
				made.push_back(face);
		}
		if (made.empty())
			return false;
		SelectFaces(mesh, made);
		return true;
	}

	namespace
	{
		/// Triangles of a polygon that may touch itself, as its corners
		std::vector<std::array<std::uint32_t, 3>> CutEars(std::span<const Flat> points)
		{
			std::vector<std::array<std::uint32_t, 3>> triangles;
			std::vector<std::uint32_t> left(points.size());
			std::iota(left.begin(), left.end(), 0u);
			std::size_t start = 0;
			while (left.size() > 3)
			{
				bool cut = false;
				for (std::size_t step = 0; step < left.size() && !cut; ++step)
				{
					const auto i = (start + step) % left.size();
					const auto a = left[(i + left.size() - 1) % left.size()], b = left[i], c = left[(i + 1) % left.size()];
					if (!(Side(points[a], points[b], points[c]) > 0.0))
						continue;
					const bool blocked = std::ranges::any_of(left, [&](std::uint32_t p) {
						const auto& at = points[p];
						return at != points[a] && at != points[b] && at != points[c] && Side(points[a], points[b], at) >= 0.0 && Side(points[b], points[c], at) >= 0.0 && Side(points[c], points[a], at) >= 0.0;
					});
					if (blocked)
						continue;
					triangles.push_back({a, b, c});
					left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
					start = i ? i - 1 : 0;
					cut = true;
				}
				if (cut)
					continue;
				// nothing but corners in line is left
				triangles.push_back({left[left.size() - 1], left[0], left[1]});
				left.erase(left.begin());
			}
			if (left.size() == 3)
				triangles.push_back({left[0], left[1], left[2]});
			return triangles;
		}

		bool Crossing(const Flat& a, const Flat& b, const Flat& c, const Flat& d)
		{
			if (a == c || a == d || b == c || b == d)
				return false;
			const double abc = Side(a, b, c), abd = Side(a, b, d), cda = Side(c, d, a), cdb = Side(c, d, b);
			return (abc >= 0.0) != (abd >= 0.0) && (cda >= 0.0) != (cdb >= 0.0);
		}

		bool Contains(std::span<const Flat> ring, const Flat& at)
		{
			bool inside = false;
			for (std::size_t i = 0; i < ring.size(); ++i)
			{
				const auto &a = ring[i], &b = ring[(i + 1) % ring.size()];
				if ((a[1] > at[1]) != (b[1] > at[1]) && at[0] < (b[0] - a[0]) * (at[1] - a[1]) / (b[1] - a[1]) + a[0])
					inside = !inside;
			}
			return inside;
		}
	}

	bool FillEdges(EditMesh& mesh, bool beauty, const Vector3d& facing)
	{
		auto edges = SelectedEdges(mesh, true);
		auto chains = ChainsOf(mesh, edges);
		std::erase_if(chains, [](const EdgeChain& chain) { return !chain.closed || chain.vertices.size() < 3; });
		if (chains.empty())
			return false;
		// all on the biggest one's plane
		std::ranges::stable_sort(chains, std::greater(), [&](const EdgeChain& chain) { return LengthSqr(AreaOf(mesh, chain.vertices)); });
		const auto normal = Normalized(AreaOf(mesh, chains[0].vertices));
		if (normal == Vector3d())
			return false;
		const Plane plane(mesh.Position(chains[0].vertices[0]), -normal);
		struct Ring
		{
			std::vector<std::uint32_t> vertices;
			std::vector<Flat> points;
			std::vector<std::size_t> holes;
			std::size_t depth = 0;
		};
		std::vector<Ring> rings;
		for (auto& chain : chains)
		{
			Ring ring{std::move(chain.vertices), {}, {}, 0};
			double area = 0.0;
			auto place = [&] {
				ring.points.clear();
				for (const auto v : ring.vertices)
					ring.points.push_back(plane(mesh.Position(v)));
			};
			place();
			for (std::size_t i = 1; i + 1 < ring.points.size(); ++i)
				area += Side(ring.points[0], ring.points[i], ring.points[i + 1]);
			if (area < 0.0)
			{
				std::ranges::reverse(ring.vertices);
				place();
			}
			rings.push_back(std::move(ring));
		}
		// bigger ones come first, so the last one round it is the nearest
		for (std::size_t i = 0; i < rings.size(); ++i)
		{
			std::optional<std::size_t> in;
			for (std::size_t j = 0; j < i; ++j)
			{
				if (Contains(rings[j].points, rings[i].points[0]))
				{
					++rings[i].depth;
					in = j;
				}
			}
			if (in && rings[i].depth % 2)
				rings[*in].holes.push_back(i);
		}

		std::vector<std::uint32_t> made;
		for (const auto& ring : rings)
		{
			if (ring.depth % 2)
				continue;
			auto vertices = ring.vertices;
			auto points = ring.points;
			std::vector<const Ring*> holes;
			for (const auto i : ring.holes)
				holes.push_back(&rings[i]);
			while (!holes.empty())
			{
				// a hole's corner and one round it that see each other, the nearest there are
				struct Join
				{
					double far;
					std::size_t hole, inner, outer;
				};
				std::vector<Join> joins;
				for (std::size_t h = 0; h < holes.size(); ++h)
				{
					for (std::size_t i = 0; i < holes[h]->points.size(); ++i)
					{
						for (std::size_t o = 0; o < points.size(); ++o)
							joins.push_back({std::hypot(holes[h]->points[i][0] - points[o][0], holes[h]->points[i][1] - points[o][1]), h, i, o});
					}
				}
				std::ranges::sort(joins, {}, &Join::far);
				auto sees = [&](const Join& join) {
					const auto &a = holes[join.hole]->points[join.inner], &b = points[join.outer];
					auto crossed = [&](std::span<const Flat> round) {
						for (std::size_t i = 0; i < round.size(); ++i)
						{
							if (Crossing(a, b, round[i], round[(i + 1) % round.size()]))
								return true;
						}
						return false;
					};
					// into the polygon at a corner that's there twice
					const auto count = points.size();
					const auto &before = points[(join.outer + count - 1) % count], &after = points[(join.outer + 1) % count];
					const bool wide = Side(before, b, after) < 0.0;
					const bool left = Side(before, b, a) >= 0.0, right = Side(b, after, a) >= 0.0;
					if (wide ? !(left || right) : !(left && right))
						return false;
					return !crossed(points) && std::ranges::none_of(holes, [&](const Ring* hole) { return crossed(hole->points); });
				};
				const auto found = std::ranges::find_if(joins, sees);
				const auto join = found == joins.end() ? joins.front() : *found;
				const auto& hole = *holes[join.hole];
				std::vector<std::uint32_t> between;
				std::vector<Flat> betweenPoints;
				const auto count = hole.vertices.size();
				// the other way round, and back
				for (std::size_t i = 0; i <= count; ++i)
				{
					const auto at = (join.inner + count - i % count) % count;
					between.push_back(hole.vertices[at]);
					betweenPoints.push_back(hole.points[at]);
				}
				between.push_back(vertices[join.outer]);
				betweenPoints.push_back(points[join.outer]);
				vertices.insert(vertices.begin() + static_cast<std::ptrdiff_t>(join.outer) + 1, between.begin(), between.end());
				points.insert(points.begin() + static_cast<std::ptrdiff_t>(join.outer) + 1, betweenPoints.begin(), betweenPoints.end());
				holes.erase(holes.begin() + static_cast<std::ptrdiff_t>(join.hole));
			}
			auto triangles = CutEars(points);
			if (triangles.empty())
				continue;
			// by where each vertex was first
			std::unordered_map<std::uint32_t, std::uint32_t> first;
			for (std::uint32_t i = 0; i < vertices.size(); ++i)
				first.insert({vertices[i], i});
			for (auto& triangle : triangles)
			{
				for (auto& corner : triangle)
					corner = first.at(vertices[corner]);
			}
			// counterclockwise there is clockwise from the front
			if (beauty)
			{
				std::vector<Vector3d> places;
				for (const auto v : vertices)
					places.push_back(mesh.Position(v));
				Beautify(places, -normal, triangles, [&](std::uint32_t a, std::uint32_t b) { return mesh.FindEdge(vertices[a], vertices[b]) != None; });
			}
			int votes = Agrees(mesh, ring.vertices);
			for (const auto i : ring.holes)
				votes -= Agrees(mesh, rings[i].vertices);
			const bool turned = votes < 0 || (votes == 0 && Dot(-normal, facing) < 0.0);
			std::vector<std::uint32_t> group;
			for (const auto& [a, b, c] : triangles)
			{
				const auto face = mesh.AddFace(turned ? std::array{vertices[c], vertices[b], vertices[a]} : std::array{vertices[a], vertices[b], vertices[c]});
				if (face != None)
					group.push_back(face);
			}
			DressFlat(mesh, group);
			made.insert(made.end(), group.begin(), group.end());
		}
		if (made.empty())
			return false;
		SelectFaces(mesh, made);
		return true;
	}

	// Grids

	namespace
	{
		std::optional<EdgeChain> GridRing(const EditMesh& mesh)
		{
			for (auto& chain : ChainsOf(mesh, SelectedEdges(mesh, true)))
			{
				if (chain.closed && chain.vertices.size() >= 4 && chain.vertices.size() % 2 == 0)
					return std::move(chain);
			}
			return std::nullopt;
		}
	}

	GridShape GridFor(const EditMesh& mesh)
	{
		const auto ring = GridRing(mesh);
		if (!ring)
			return {0, 0};
		const int count = static_cast<int>(ring->vertices.size());
		std::vector<double> sharp;
		for (int i = 0; i < count; ++i)
		{
			auto at = [&](int k) { return mesh.Position(ring->vertices[static_cast<std::size_t>((k + count) % count)]); };
			const auto before = Normalized(at(i) - at(i - 1)), after = Normalized(at(i + 1) - at(i));
			sharp.push_back(std::atan2(Length(Cross(before, after)), Dot(before, after)));
		}
		GridShape best{count / 4, 0};
		double most = -1.0;
		// as square as it can be when nothing else decides
		std::vector<int> spans;
		for (int span = 1; span < count / 2; ++span)
			spans.push_back(span);
		std::ranges::stable_sort(spans, {}, [&](int span) { return std::abs(span * 4 - count); });
		for (const int span : spans)
		{
			for (int offset = 0; offset < count; ++offset)
			{
				double sum = 0.0;
				for (const int corner : {0, span, count / 2, count / 2 + span})
					sum += sharp[static_cast<std::size_t>((offset + corner) % count)];
				if (sum > most + 0.01)
				{
					most = sum;
					best = {span, offset};
				}
			}
		}
		return best;
	}

	bool FillGrid(EditMesh& mesh, const GridShape& shape, const Vector3d& facing)
	{
		auto ring = GridRing(mesh);
		if (!ring)
			return false;
		const int count = static_cast<int>(ring->vertices.size());
		const int width = std::clamp(shape.span, 1, count / 2 - 1), height = count / 2 - width;
		auto turned = ring->vertices;
		Turn(mesh, turned, facing);
		// the same corners when it goes the other way round
		const int start = turned == ring->vertices ? shape.offset : count - 1 - shape.offset - width;
		std::ranges::rotate(turned, turned.begin() + ((start % count) + count) % count);
		std::vector<std::uint32_t> grid(static_cast<std::size_t>((width + 1) * (height + 1)), None);
		auto at = [&](int x, int y) -> std::uint32_t& { return grid[static_cast<std::size_t>(y * (width + 1) + x)]; };
		const auto& round = turned;
		for (int i = 0; i < width; ++i)
		{
			at(i, 0) = round[static_cast<std::size_t>(i)];
			at(width - i, height) = round[static_cast<std::size_t>(width + height + i)];
		}
		for (int i = 0; i < height; ++i)
		{
			at(width, i) = round[static_cast<std::size_t>(width + i)];
			at(0, height - i) = round[static_cast<std::size_t>(width * 2 + height + i)];
		}
		auto place = [&](int x, int y) { return mesh.Position(at(x, y)); };
		for (int y = 1; y < height; ++y)
		{
			for (int x = 1; x < width; ++x)
			{
				// evenly from all four sides
				const double u = static_cast<double>(x) / width, v = static_cast<double>(y) / height;
				const auto across = Lerp(place(0, y), place(width, y), u), along = Lerp(place(x, 0), place(x, height), v);
				const auto corners = Lerp(Lerp(place(0, 0), place(width, 0), u), Lerp(place(0, height), place(width, height), u), v);
				const std::array from{EditMesh::Weighted{at(0, y), (1.0 - u) * 0.5}, EditMesh::Weighted{at(width, y), u * 0.5}, EditMesh::Weighted{at(x, 0), (1.0 - v) * 0.5}, EditMesh::Weighted{at(x, height), v * 0.5}};
				const auto vertex = mesh.AddVertex(across + along - corners, at(0, 0));
				mesh.MixVertex(vertex, from);
				at(x, y) = vertex;
			}
		}
		std::vector<std::uint32_t> made;
		for (int y = 0; y < height; ++y)
		{
			for (int x = 0; x < width; ++x)
			{
				if (const auto face = mesh.AddFace(std::array{at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)}); face != None)
					made.push_back(face);
			}
		}
		if (made.empty())
			return false;
		DressFlat(mesh, made);
		SelectFaces(mesh, made);
		return true;
	}

	// Bridges

	namespace
	{
		std::size_t EdgesIn(const EdgeChain& chain) { return chain.closed ? chain.vertices.size() : chain.vertices.size() - 1; }

		/// Above 0 when the faces beside it go along it the way it does, below when they go the other way
		int Runs(const EditMesh& mesh, const EdgeChain& chain)
		{
			int sum = 0;
			for (std::size_t i = 0; i < EdgesIn(chain); ++i)
			{
				const auto v = chain.vertices[i];
				const auto e = mesh.FindEdge(v, chain.vertices[(i + 1) % chain.vertices.size()]);
				for (const auto l : mesh.EdgeLoops(e))
					sum += mesh.LoopVertex(l) == v ? 1 : -1;
			}
			return sum;
		}

		/// The second one turned and shifted for its vertices to be opposite the first one's
		void Align(const EditMesh& mesh, EdgeChain& a, EdgeChain& b)
		{
			auto far = [&](std::size_t i, std::size_t j) { return LengthSqr(mesh.Position(a.vertices[i % a.vertices.size()]) - mesh.Position(b.vertices[j % b.vertices.size()])); };
			if (!a.closed)
			{
				if (far(0, 0) + far(a.vertices.size() - 1, b.vertices.size() - 1) > far(0, b.vertices.size() - 1) + far(a.vertices.size() - 1, 0))
					std::ranges::reverse(b.vertices);
				return;
			}
			const std::size_t count = a.vertices.size(), other = b.vertices.size();
			auto shift = [&](std::size_t& best) {
				double least = std::numeric_limits<double>::infinity();
				for (std::size_t start = 0; start < other; ++start)
				{
					double sum = 0.0;
					// not all of very many
					const auto step = std::max<std::size_t>(1, count / 64);
					for (std::size_t i = 0; i < count; i += step)
						sum += far(i, start + i * other / count);
					if (sum < least - 1.0e-9)
					{
						least = sum;
						best = start;
					}
				}
				return least;
			};
			// the same way round seen along the way from one to the other
			const auto way = MiddleOf(mesh, b.vertices) - MiddleOf(mesh, a.vertices);
			const auto one = Normalized(AreaOf(mesh, a.vertices)), two = Normalized(AreaOf(mesh, b.vertices));
			const double sideways = Dot(one, Normalized(way)), across = Dot(two, Normalized(way));
			const int runs = Runs(mesh, a), others = Runs(mesh, b);
			std::size_t start = 0;
			if (runs && others)
			{
				// fronts stay fronts
				if ((runs > 0) == (others > 0))
					std::ranges::reverse(b.vertices);
				shift(start);
			}
			else if (std::abs(sideways) > 0.1 && std::abs(across) > 0.1)
			{
				if ((sideways > 0.0) != (across > 0.0))
					std::ranges::reverse(b.vertices);
				shift(start);
			}
			else
			{
				const double before = shift(start);
				std::size_t turned = 0;
				std::ranges::reverse(b.vertices);
				if (shift(turned) < before - 1.0e-9)
					start = turned;
				else
					std::ranges::reverse(b.vertices);
			}
			std::ranges::rotate(b.vertices, b.vertices.begin() + static_cast<std::ptrdiff_t>(start));
		}

		/// Out of a row of edges, for a bridge to begin: on from the faces it's the border of, or square to its plane
		Vector3d OutOf(const EditMesh& mesh, const EdgeChain& chain, const Vector3d& way)
		{
			Vector3d sum;
			for (std::size_t i = 0; i < EdgesIn(chain); ++i)
			{
				const auto e = mesh.FindEdge(chain.vertices[i], chain.vertices[(i + 1) % chain.vertices.size()]);
				if (e != None && mesh.IsBoundary(e))
					sum -= Inward(mesh, mesh.EdgeLoop(e));
			}
			if (Length(sum) < 0.1 && chain.closed)
				sum = AreaOf(mesh, chain.vertices);
			if (Normalize(sum) < 1.0e-9)
				return Normalized(way);
			return Dot(sum, way) < 0.0 && chain.closed ? -sum : sum;
		}
	}

	bool Bridge(EditMesh& mesh, const BridgeShape& shape)
	{
		// the borders of selected faces
		const auto faces = SelectedFaces(mesh);
		std::vector<std::uint32_t> edges;
		if (faces.empty())
			edges = SelectedEdges(mesh, false);
		else
		{
			for (const auto f : faces)
			{
				for (const auto e : mesh.FaceEdges(f))
				{
					int count = 0;
					for (const auto other : mesh.EdgeFaces(e))
						count += mesh.FaceSelected(other) && !mesh.FaceHidden(other);
					if (count == 1)
						edges.push_back(e);
				}
			}
		}
		auto chains = ChainsOf(mesh, edges);
		if (chains.size() < 2)
			return false;
		if (std::ranges::any_of(chains, [&](const EdgeChain& chain) { return chain.closed != chains[0].closed; }))
			return false;
		for (const auto f : faces)
			mesh.RemoveFace(f);
		if (!faces.empty())
		{
			// what was only inside them
			std::vector<std::uint8_t> kept(mesh.EdgeEnd());
			for (const auto e : edges)
				kept[e] = 1;
			std::vector<std::uint32_t> inside;
			for (const auto e : mesh.Edges())
			{
				if (mesh.EdgeSelected(e) && mesh.IsWire(e) && !kept[e])
					inside.push_back(e);
			}
			mesh.Remove({{}, inside, {}}, EditMesh::Removal::Edges);
		}

		// each one next to the nearest
		if (chains.size() > 2)
		{
			for (std::size_t i = 0; i + 2 < chains.size(); ++i)
			{
				const auto here = MiddleOf(mesh, chains[i].vertices);
				const auto next = std::ranges::min_element(chains.begin() + static_cast<std::ptrdiff_t>(i) + 1, chains.end(), {}, [&](const EdgeChain& chain) { return Distance(here, MiddleOf(mesh, chain.vertices)); });
				std::iter_swap(chains.begin() + static_cast<std::ptrdiff_t>(i) + 1, next);
			}
		}
		std::vector<std::pair<std::size_t, std::size_t>> pairs;
		for (std::size_t i = 0; i + 1 < chains.size(); i += shape.connect == BridgeShape::Connect::Pairs ? 2 : 1)
			pairs.push_back({i, i + 1});
		if (shape.connect == BridgeShape::Connect::Closed && chains.size() > 2)
			pairs.push_back({chains.size() - 1, 0});

		std::vector<std::uint32_t> made;
		std::vector<std::pair<std::uint32_t, std::uint32_t>> welds;
		for (const auto& [from, to] : pairs)
		{
			auto a = chains[from], b = chains[to];
			Align(mesh, a, b);
			const bool closed = a.closed;
			if (closed && shape.twist)
			{
				const auto count = static_cast<int>(b.vertices.size());
				std::ranges::rotate(b.vertices, b.vertices.begin() + (shape.twist % count + count) % count);
			}
			if (shape.merge)
			{
				if (a.vertices.size() != b.vertices.size())
					continue;
				for (std::size_t i = 0; i < a.vertices.size(); ++i)
				{
					if (a.vertices[i] == b.vertices[i])
						continue;
					mesh.SetPosition(a.vertices[i], Lerp(mesh.Position(a.vertices[i]), mesh.Position(b.vertices[i]), shape.mergeAt));
					welds.push_back({b.vertices[i], a.vertices[i]});
				}
				continue;
			}

			// rows in between, with as many as the longer one
			std::vector<std::vector<std::uint32_t>> rows{a.vertices};
			const auto &longer = a.vertices.size() >= b.vertices.size() ? a.vertices : b.vertices;
			const auto way = MiddleOf(mesh, b.vertices) - MiddleOf(mesh, a.vertices);
			const double far = Length(way) * shape.smoothness;
			const auto out = OutOf(mesh, a, way) * far, in = OutOf(mesh, b, -way) * -far;
			// where part of the way along a row is
			auto along = [&](const std::vector<std::uint32_t>& row, double part) {
				const double at = part * static_cast<double>(closed ? row.size() : row.size() - 1);
				const auto i = std::min(static_cast<std::size_t>(at), row.size() - 1);
				const auto next = closed ? (i + 1) % row.size() : std::min(i + 1, row.size() - 1);
				return std::array{EditMesh::Weighted{row[i], 1.0 - (at - static_cast<double>(i))}, EditMesh::Weighted{row[next], at - static_cast<double>(i)}};
			};
			auto place = [&](const std::array<EditMesh::Weighted, 2>& at) { return Lerp(mesh.Position(at[0].index), mesh.Position(at[1].index), at[1].weight); };
			for (int cut = 1; cut <= shape.cuts; ++cut)
			{
				const double t = static_cast<double>(cut) / (shape.cuts + 1);
				std::vector<std::uint32_t> row;
				for (std::size_t i = 0; i < longer.size(); ++i)
				{
					const double part = static_cast<double>(i) / static_cast<double>(closed ? longer.size() : longer.size() - 1);
					const auto first = along(a.vertices, part), second = along(b.vertices, part);
					const auto p = place(first), q = place(second);
					// a cubic from one end's way out to the other's
					const double s = 1.0 - t;
					const auto at = shape.smoothness > 0.0 ? p * (s * s * (1.0 + 2.0 * t)) + q * (t * t * (1.0 + 2.0 * s)) + out * (s * s * t) - in * (t * t * s) : Lerp(p, q, t);
					const auto vertex = mesh.AddVertex(at, a.vertices[0]);
					mesh.MixVertex(vertex, std::array{EditMesh::Weighted{first[0].index, first[0].weight * s}, EditMesh::Weighted{first[1].index, first[1].weight * s}, EditMesh::Weighted{second[0].index, second[0].weight * t}, EditMesh::Weighted{second[1].index, second[1].weight * t}});
					row.push_back(vertex);
				}
				rows.push_back(std::move(row));
			}
			rows.push_back(b.vertices);

			// the way round by what's at the ends, or out of the tube
			const int votes = Runs(mesh, a) - Runs(mesh, b);
			double outside = 0.0;
			const auto count = [&](const std::vector<std::uint32_t>& row) { return closed ? row.size() : row.size() - 1; };
			const auto middle = MiddleOf(mesh, a.vertices);
			for (std::size_t i = 0; i < count(a.vertices); ++i)
			{
				const auto p = mesh.Position(a.vertices[i]), q = mesh.Position(a.vertices[(i + 1) % a.vertices.size()]);
				// as the faces come out when they aren't turned: from the second to the first, then on to the other row
				outside += Dot(Cross(way, p - q), (p + q) * 0.5 - middle);
			}
			const bool turned = votes < 0 || (votes == 0 && outside < 0.0);

			// each face's texture goes on from the one before it
			auto textureAt = [&](std::uint32_t v, std::uint32_t w, std::uint32_t except) -> std::optional<EdgeTexture> {
				const auto e = mesh.FindEdge(v, w);
				if (e == None)
					return std::nullopt;
				for (const auto l : mesh.EdgeLoops(e))
				{
					if (mesh.LoopFace(l) == except)
						continue;
					const auto copy = FaceCopy::Of(mesh, mesh.LoopFace(l));
					return copy.Along(mesh.Position(mesh.LoopVertex(l)), mesh.Position(mesh.LoopVertex(mesh.NextLoop(l))));
				}
				return std::nullopt;
			};
			for (std::size_t r = 0; r + 1 < rows.size(); ++r)
			{
				const auto &one = rows[r], &two = rows[r + 1];
				const auto n = count(one), m = count(two);
				std::size_t i = 0, j = 0;
				while (i < n || j < m)
				{
					// the one that's behind goes on, both when they're level
					const auto left = (i + 1) * m, right = (j + 1) * n;
					const bool first = i < n && (j >= m || left <= right), second = j < m && (i >= n || right <= left);
					std::vector<std::uint32_t> corners;
					if (first)
						corners.push_back(one[(i + 1) % one.size()]);
					corners.push_back(one[i % one.size()]);
					corners.push_back(two[j % two.size()]);
					if (second)
						corners.push_back(two[(j + 1) % two.size()]);
					const auto v = first ? one[i % one.size()] : two[j % two.size()], w = first ? one[(i + 1) % one.size()] : two[(j + 1) % two.size()];
					if (turned)
						std::ranges::reverse(corners);
					i += first;
					j += second;
					const auto face = mesh.AddFace(corners);
					if (face == None)
						continue;
					made.push_back(face);
					const auto texture = textureAt(v, w, face);
					if (texture)
					{
						texture->Put(mesh, face);
						mesh.SetSmoothing(face, texture->smoothing & SmoothGroup);
					}
					else
						PutWorldTexture(mesh, face);
				}
			}
		}
		if (!welds.empty())
		{
			mesh.Weld(welds);
			mesh.SelectNone();
			for (const auto& [gone, stays] : welds)
			{
				if (mesh.HasVertex(stays))
					mesh.SelectVertex(stays, true);
			}
			for (const auto& [gone, stays] : welds)
			{
				if (!mesh.HasVertex(stays))
					continue;
				for (const auto e : mesh.VertexEdges(stays))
				{
					if (mesh.VertexSelected(mesh.OtherVertex(e, stays)))
						mesh.SelectEdge(e, true);
				}
			}
			return true;
		}
		if (made.empty())
			return !faces.empty();
		SelectFaces(mesh, made);
		return true;
	}
}

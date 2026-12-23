#include "editor_qt/logic/select_parts.h"

#include "editor/mesh_tree.h"
#include "editor/runs.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <numbers>
#include <queue>
#include <random>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace gmx::editor
{
	using hammermesh::MeshData;
	using math::Vector3d;

	namespace
	{
		constexpr double Degree = std::numbers::pi / 180.0;

		bool Is(double value, double to, Compare compare, double loose = 0.0)
		{
			switch (compare)
			{
			case Compare::Equal:
				return std::abs(value - to) <= loose;
			case Compare::Greater:
				return value > to;
			case Compare::Less:
				return value < to;
			case Compare::Different:
				return std::abs(value - to) > loose;
			}
			return false;
		}
	}

	// ---- One by one ----

	bool PartsSelector::EdgeShown(std::uint32_t edge) const
	{
		if (links_.EdgeHidden(edge))
			return false;
		return links_.IsWire(edge) || std::ranges::any_of(links_.EdgeFaces(edge), [&](std::uint32_t face) { return !links_.FaceHidden(face); });
	}

	bool PartsSelector::Hidden(PartKind kind, std::uint32_t index) const
	{
		return kind == PartKind::Vertices ? links_.VertexHidden(index) : kind == PartKind::Edges ? !EdgeShown(index) : !links_.HasFace(index) || links_.FaceHidden(index);
	}

	MeshParts PartsSelector::Finish()
	{
		// a few in a big mesh are quicker one by one
		if (touched_.size() < parts_.Own().size() / 64)
			FollowTouched();
		else
			parts_.Follow(mesh_);
		return std::move(parts_);
	}

	void PartsSelector::FollowTouched()
	{
		const auto edges = CountOf(PartKind::Edges);
		const auto put = [](std::uint8_t& flag, bool on) { flag = std::uint8_t(on); };
		const auto wholeFace = [&](std::uint32_t face) {
			put(parts_.faces[face], !links_.FaceHidden(face) && (parts_.kind == PartKind::Vertices ?
				std::ranges::all_of(links_.FaceVertices(face), [&](std::uint32_t each) { return parts_.vertices[each] != 0; }) :
				std::ranges::all_of(links_.FaceEdges(face), [&](std::uint32_t each) { return each < edges && parts_.edges[each]; })));
		};
		for (const auto each : touched_)
		{
			if (Hidden(parts_.kind, each))
				parts_.Own()[each] = 0;
		}
		for (const auto each : touched_)
		{
			if (parts_.kind == PartKind::Vertices)
			{
				for (const auto edge : links_.VertexEdges(each))
				{
					if (edge < edges)
						put(parts_.edges[edge], parts_.vertices[links_.EdgeVertex(edge, 0)] && parts_.vertices[links_.EdgeVertex(edge, 1)] && EdgeShown(edge));
				}
				std::ranges::for_each(links_.VertexFaces(each), wholeFace);
			}
			else if (parts_.kind == PartKind::Edges)
			{
				for (const int end : {0, 1})
				{
					const auto vertex = links_.EdgeVertex(each, end);
					put(parts_.vertices[vertex], std::ranges::any_of(links_.VertexEdges(vertex), [&](std::uint32_t edge) { return edge < edges && parts_.edges[edge]; }));
				}
				std::ranges::for_each(links_.EdgeFaces(each), wholeFace);
			}
			else if (links_.HasFace(each))
			{
				const auto selected = [&](std::uint32_t face) { return parts_.faces[face] != 0; };
				for (const auto edge : links_.FaceEdges(each))
				{
					if (edge < edges)
						put(parts_.edges[edge], std::ranges::any_of(links_.EdgeFaces(edge), selected));
				}
				for (const auto vertex : links_.FaceVertices(each))
					put(parts_.vertices[vertex], std::ranges::any_of(links_.VertexFaces(vertex), selected));
			}
		}
		for (const auto kind : {PartKind::Vertices, PartKind::Edges, PartKind::Faces})
		{
			if (const auto last = parts_.Active(kind); last != None && (!parts_.Picks(kind) || last >= CountOf(kind) || !parts_.All(kind)[last]))
				parts_.SetActive(kind, None);
		}
	}

	void PartsSelector::Clear()
	{
		for (const auto kind : {PartKind::Vertices, PartKind::Edges, PartKind::Faces})
			std::ranges::fill(parts_.All(kind), std::uint8_t(0));
		parts_.active = parts_.otherActive = None;
		touched_.clear();
	}

	void PartsSelector::Put(PartKind kind, std::uint32_t index, bool on)
	{
		if (index >= CountOf(kind))
			return;
		const auto set = [&](std::uint32_t own, bool to) {
			parts_.Own()[own] = std::uint8_t(to);
			touched_.push_back(own);
		};
		if (kind == parts_.kind)
			set(index, on);
		else if (kind == PartKind::Edges && parts_.kind == PartKind::Vertices)
		{
			set(mesh_.edges[index].a, on);
			set(mesh_.edges[index].b, on);
		}
		else if (kind == PartKind::Faces && links_.HasFace(index))
		{
			parts_.faces[index] = std::uint8_t(on);
			if (parts_.kind == PartKind::Vertices)
			{
				for (const auto vertex : links_.FaceVertices(index))
					set(vertex, on);
				return;
			}
			for (const auto edge : links_.FaceEdges(index))
			{
				// one another selected face has stays
				if (edge < parts_.edges.size())
					set(edge, on || (parts_.edges[edge] && std::ranges::any_of(links_.EdgeFaces(edge), [&](std::uint32_t face) { return parts_.faces[face] != 0; })));
			}
		}
	}

	void PartsSelector::Put(PartKind kind, std::span<const std::uint32_t> all, bool on)
	{
		for (const auto index : all)
			Put(kind, index, on);
	}

	// ---- Loops ----

	void PartsSelector::Loop(std::uint32_t edge, bool ring, bool toggle)
	{
		if (edge >= parts_.edges.size())
			return;
		const bool facesOnly = parts_.kind == PartKind::Faces;
		std::vector<std::uint32_t> all;
		const auto kind = facesOnly ? PartKind::Faces : PartKind::Edges;
		if (facesOnly)
		{
			links_.WalkEdgeRing(edge, &all);
			if (all.empty())
				std::ranges::copy(links_.EdgeFaces(edge), std::back_inserter(all));
		}
		else
			all = ring ? links_.WalkEdgeRing(edge) : links_.WalkEdgeLoop(edge);
		const auto& flags = parts_.All(kind);
		const auto whole = [&](std::span<const std::uint32_t> some) { return std::ranges::all_of(some, [&](std::uint32_t each) { return each < flags.size() && flags[each]; }); };
		const bool selected = facesOnly ? whole(all) : flags[edge] != 0;
		if (!facesOnly && !ring && links_.IsBoundary(edge) && !(toggle && selected))
		{
			// round a face with many sides it goes where only that one is
			const auto isSingle = [&](std::uint32_t at) {
				const auto loop = links_.EdgeLoop(at);
				return links_.IsBoundary(at) && links_.FaceSize(links_.LoopFace(loop)) > 4 &&
					(links_.IsBoundary(links_.LoopEdge(links_.NextLoop(loop))) || links_.IsBoundary(links_.LoopEdge(links_.PreviousLoop(loop))));
			};
			const bool single = isSingle(edge);
			const auto start = static_cast<std::size_t>(std::ranges::find(all, edge) - all.begin());
			std::vector<std::uint32_t> part{edge};
			std::vector<std::uint8_t> used(all.size());
			used[start] = 1;
			for (const bool forward : {true, false})
			{
				auto at = start;
				for (std::size_t i = 1; i < all.size(); ++i)
				{
					const auto next = forward ? (at + 1) % all.size() : (at + all.size() - 1) % all.size();
					const auto a = mesh_.edges[all[at]], b = mesh_.edges[all[next]];
					// a round one has two edges that both meet at either end
					const auto shared = a.a == b.a || a.a == b.b ? a.a : a.b == b.a || a.b == b.b ? a.b : None;
					if (shared == None)
						break;
					const auto sides = std::ranges::count_if(links_.VertexEdges(shared), [&](std::uint32_t each) { return !links_.IsWire(each); });
					if (single ? sides != 2 : sides <= 2 || isSingle(all[next]))
						break;
					if (std::exchange(used[next], std::uint8_t(1)))
						break;
					part.push_back(all[next]);
					at = next;
				}
			}
			if (!whole(part) || whole(all))
				all = std::move(part);
		}
		if (!toggle)
			Clear();
		const bool on = !toggle || !selected;
		Put(kind, all, on);
	}

	void PartsSelector::Loops(bool ring)
	{
		std::vector<std::uint8_t> done(parts_.edges.size());
		std::vector<std::uint32_t> all;
		for (const auto edge : parts_.Edges())
		{
			if (done[edge])
				continue;
			for (const auto each : ring ? links_.WalkEdgeRing(edge) : links_.WalkEdgeLoop(edge))
			{
				if (each < done.size() && !done[each])
				{
					done[each] = 1;
					all.push_back(each);
				}
			}
		}
		if (parts_.kind == PartKind::Faces)
			return;
		Put(PartKind::Edges, all, true);
	}

	void PartsSelector::BoundaryLoop()
	{
		std::vector<std::uint32_t> all;
		for (std::uint32_t edge = 0; edge < parts_.edges.size(); ++edge)
		{
			std::size_t in = 0, out = 0;
			for (const auto face : links_.EdgeFaces(edge))
				(parts_.faces[face] ? in : out) += 1;
			if (in && (out || in == 1) && EdgeShown(edge))
				all.push_back(edge);
		}
		Clear();
		// only edges can show it
		if (parts_.kind == PartKind::Faces || parts_.also)
		{
			parts_.kind = PartKind::Edges;
			parts_.also = 0;
			touched_.clear();
		}
		Put(PartKind::Edges, all, true);
	}

	// ---- Linked ----

	bool PartsSelector::Stops(std::uint32_t edge, const Delimit& delimit) const
	{
		if (links_.IsWire(edge))
			return false;
		if (delimit.normal && !links_.IsContinuous(edge))
			return true;
		const auto first = links_.EdgeLoop(edge);
		for (const auto loop : links_.EdgeLoops(edge))
		{
			if (loop == first)
				continue;
			if (delimit.material && links_.Material(links_.LoopFace(loop)) != links_.Material(links_.LoopFace(first)))
				return true;
			if (delimit.uv)
			{
				const auto same = [&](std::uint32_t a, std::uint32_t b) {
					const auto one = links_.Uv(a), two = links_.Uv(b);
					return std::abs(one.u - two.u) < 1.0e-3f && std::abs(one.v - two.v) < 1.0e-3f;
				};
				const bool along = links_.LoopVertex(loop) == links_.LoopVertex(first);
				const auto start = along ? loop : links_.NextLoop(loop), end = along ? links_.NextLoop(loop) : loop;
				if (!same(first, start) || !same(links_.NextLoop(first), end))
					return true;
			}
		}
		return false;
	}

	void PartsSelector::Spread(PartKind kind, std::vector<std::uint32_t> from, bool on, const Delimit& delimit)
	{
		if (kind == PartKind::Faces || delimit.Any())
		{
			// over edges from face to face
			std::vector<std::uint8_t> seen(links_.FaceEnd());
			std::vector<std::uint32_t> faces, wires;
			const auto add = [&](std::uint32_t face) {
				if (!links_.FaceHidden(face) && !std::exchange(seen[face], std::uint8_t(1)))
					faces.push_back(face);
			};
			for (const auto each : from)
			{
				if (kind == PartKind::Faces)
					add(each);
				else if (kind == PartKind::Edges)
				{
					if (links_.IsWire(each))
						wires.push_back(each);
					for (const auto face : links_.EdgeFaces(each))
						add(face);
				}
				else
				{
					for (const auto face : links_.VertexFaces(each))
						add(face);
					for (const auto edge : links_.VertexEdges(each))
					{
						if (links_.IsWire(edge) && EdgeShown(edge))
							wires.push_back(edge);
					}
				}
			}
			for (std::size_t i = 0; i < faces.size(); ++i)
			{
				for (const auto edge : links_.FaceEdges(faces[i]))
				{
					if (delimit.Any() && Stops(edge, delimit))
						continue;
					for (const auto face : links_.EdgeFaces(edge))
						add(face);
				}
			}
			std::unordered_set<std::uint32_t> done;
			for (const auto wire : wires)
			{
				if (done.contains(wire))
					continue;
				for (const auto each : links_.WalkEdgeLoop(wire))
				{
					done.insert(each);
					Put(PartKind::Edges, each, on);
				}
			}
			return Put(PartKind::Faces, faces, on);
		}
		std::vector<std::uint8_t> seen(links_.VertexEnd());
		std::vector<std::uint32_t> vertices, edges;
		const auto add = [&](std::uint32_t vertex) {
			if (!links_.VertexHidden(vertex) && !std::exchange(seen[vertex], std::uint8_t(1)))
				vertices.push_back(vertex);
		};
		for (const auto each : from)
		{
			if (kind == PartKind::Vertices)
				add(each);
			else
			{
				add(links_.EdgeVertex(each, 0));
				add(links_.EdgeVertex(each, 1));
			}
		}
		for (std::size_t i = 0; i < vertices.size(); ++i)
		{
			for (const auto edge : links_.VertexEdges(vertices[i]))
			{
				if (!EdgeShown(edge))
					continue;
				add(links_.OtherVertex(edge, vertices[i]));
				if (parts_.kind != PartKind::Vertices)
					edges.push_back(edge);
			}
		}
		if (parts_.kind == PartKind::Vertices)
			Put(PartKind::Vertices, vertices, on);
		else
			Put(PartKind::Edges, edges, on);
	}

	void PartsSelector::Linked(const Delimit& delimit)
	{
		const auto kind = parts_.kind;
		auto from = kind == PartKind::Vertices ? parts_.Vertices() : kind == PartKind::Edges ? parts_.Edges() : parts_.Faces();
		if (delimit.Any() && kind != PartKind::Faces)
		{
			// from the faces that are, else it would go over to the other side at once
			if (auto faces = parts_.Faces(); !faces.empty())
				return Spread(PartKind::Faces, std::move(faces), true, delimit);
		}
		Spread(kind, std::move(from), true, delimit);
	}

	void PartsSelector::LinkedFrom(PartKind kind, std::uint32_t index, bool on, const Delimit& delimit)
	{
		if (index < CountOf(kind))
			Spread(kind, {index}, on, delimit);
	}

	void PartsSelector::LinkedFlat(double degrees)
	{
		const double least = std::cos(degrees * Degree);
		auto faces = parts_.Faces();
		std::vector<std::uint8_t> seen(links_.FaceEnd());
		for (const auto face : faces)
			seen[face] = 1;
		for (std::size_t i = 0; i < faces.size(); ++i)
		{
			const auto normal = links_.FaceNormal(faces[i]);
			for (const auto edge : links_.FaceEdges(faces[i]))
			{
				for (const auto face : links_.EdgeFaces(edge))
				{
					if (seen[face] || links_.FaceHidden(face) || Dot(normal, links_.FaceNormal(face)) <= least - 1.0e-12)
						continue;
					seen[face] = 1;
					faces.push_back(face);
				}
			}
		}
		Put(PartKind::Faces, faces, true);
	}

	// ---- More and less ----

	void PartsSelector::More(bool faceStep)
	{
		std::vector<std::uint32_t> faces, edges;
		if (parts_.kind == PartKind::Faces)
		{
			std::vector<std::uint8_t> seen = parts_.faces;
			const auto add = [&](std::uint32_t face) {
				if (!links_.FaceHidden(face) && !std::exchange(seen[face], std::uint8_t(1)))
					faces.push_back(face);
			};
			for (const auto face : parts_.Faces())
			{
				for (const auto loop : links_.FaceLoops(face))
				{
					if (faceStep)
						std::ranges::for_each(links_.VertexFaces(links_.LoopVertex(loop)), add);
					else
						std::ranges::for_each(links_.EdgeFaces(links_.LoopEdge(loop)), add);
				}
			}
			return Put(PartKind::Faces, faces, true);
		}
		std::vector<std::uint8_t> seen(links_.FaceEnd());
		for (const auto vertex : parts_.Vertices())
		{
			for (const auto edge : links_.VertexEdges(vertex))
			{
				if (edge < parts_.edges.size() && !parts_.edges[edge] && EdgeShown(edge) && (!faceStep || links_.IsWire(edge)))
					edges.push_back(edge);
			}
			if (!faceStep)
				continue;
			for (const auto face : links_.VertexFaces(vertex))
			{
				if (!links_.FaceHidden(face) && !std::exchange(seen[face], std::uint8_t(1)))
					faces.push_back(face);
			}
		}
		Put(PartKind::Edges, edges, true);
		Put(PartKind::Faces, faces, true);
	}

	void PartsSelector::Less(bool faceStep)
	{
		std::vector<std::uint32_t> out;
		if (parts_.kind == PartKind::Faces)
		{
			for (const auto face : parts_.Faces())
			{
				const auto left = [&](std::uint32_t other) { return !parts_.faces[other]; };
				if (std::ranges::any_of(links_.FaceLoops(face), [&](std::uint32_t loop) {
						return faceStep ? std::ranges::any_of(links_.VertexFaces(links_.LoopVertex(loop)), left) : std::ranges::any_of(links_.EdgeFaces(links_.LoopEdge(loop)), left);
					}))
					out.push_back(face);
			}
			return Put(PartKind::Faces, out, false);
		}
		for (const auto vertex : parts_.Vertices())
		{
			const auto left = [&](std::uint32_t edge) { return edge >= parts_.edges.size() || !parts_.edges[edge]; };
			const bool edge = faceStep ? std::ranges::any_of(links_.VertexFaces(vertex), [&](std::uint32_t face) { return !parts_.faces[face]; }) ||
					std::ranges::any_of(links_.VertexEdges(vertex), [&](std::uint32_t each) { return links_.IsWire(each) && left(each); })
									   : std::ranges::any_of(links_.VertexEdges(vertex), left);
			if (edge)
				out.push_back(vertex);
		}
		if (parts_.kind == PartKind::Vertices)
			return Put(PartKind::Vertices, out, false);
		for (const auto vertex : out)
		{
			for (const auto edge : links_.VertexEdges(vertex))
				Put(PartKind::Edges, edge, false);
		}
	}

	// ---- The shortest way ----

	namespace
	{
		/// Longer the sharper it turns, for the straightest of those as long
		double CostOf(const Vector3d& a, const Vector3d& b, const Vector3d& c, bool skipFirst = false, bool skipLast = false)
		{
			const auto one = b - a, two = c - b;
			const double first = Length(one), last = Length(two);
			const double facing = first > 0.0 && last > 0.0 ? std::abs(Dot(one, two)) / (first * last) : 0.0;
			return ((skipFirst ? 0.0 : first) + (skipLast ? 0.0 : last)) * (1.0 + 0.5 * (2.0 - std::sqrt(facing)));
		}

		/// around( at, came from, fn( next, cost ) ) gives what's beside one. guess never says more than what's still to go
		template <class Around, class Guess>
		std::vector<std::uint32_t> Shortest(std::uint32_t count, std::uint32_t from, std::uint32_t to, Around&& around, Guess&& guess)
		{
			struct Entry
			{
				double all;
				double cost;
				std::uint32_t at;

				bool operator>(const Entry& other) const { return std::tie(all, at) > std::tie(other.all, other.at); }
			};
			std::vector<double> costs(count, Box::Infinity);
			std::vector<std::uint32_t> before(count, MeshParts::None);
			std::vector<std::uint8_t> done(count);
			std::priority_queue<Entry, std::vector<Entry>, std::greater<>> next;
			costs[from] = 0.0;
			next.push({guess(from), 0.0, from});
			while (!next.empty() && !done[to])
			{
				const auto entry = next.top();
				next.pop();
				if (std::exchange(done[entry.at], std::uint8_t(1)))
					continue;
				around(entry.at, before[entry.at], [&](std::uint32_t beside, double cost) {
					if (done[beside] || entry.cost + cost >= costs[beside])
						return;
					costs[beside] = entry.cost + cost;
					before[beside] = entry.at;
					next.push({costs[beside] + guess(beside), costs[beside], beside});
				});
			}
			std::vector<std::uint32_t> path;
			if (!done[to])
				return path;
			for (auto at = to; at != MeshParts::None; at = before[at])
				path.push_back(at);
			std::ranges::reverse(path);
			return path;
		}
	}

	std::vector<std::uint32_t> PartsSelector::PathOf(PartKind kind, std::uint32_t from, std::uint32_t to, const PathChoice& choice) const
	{
		const auto place = [&](std::uint32_t vertex) { return links_.Position(vertex); };
		if (kind == PartKind::Vertices)
		{
			const auto end = place(to);
			return Shortest(links_.VertexEnd(), from, to, [&](std::uint32_t vertex, std::uint32_t, auto&& go) {
				const auto take = [&](std::uint32_t other) {
					if (!links_.VertexHidden(other))
						go(other, choice.topology ? 1.0 : Distance(place(vertex), place(other)));
				};
				for (const auto edge : links_.VertexEdges(vertex))
				{
					if (EdgeShown(edge))
						take(links_.OtherVertex(edge, vertex));
				}
				if (!choice.faceStep)
					return;
				for (const auto face : links_.VertexFaces(vertex))
				{
					if (links_.FaceHidden(face))
						continue;
					for (const auto other : links_.FaceVertices(face))
					{
						if (other != vertex)
							take(other);
					}
				}
			}, [&](std::uint32_t vertex) { return choice.topology ? 0.0 : Distance(place(vertex), end); });
		}
		if (kind == PartKind::Edges)
		{
			const auto middle = [&](std::uint32_t edge) { return (place(links_.EdgeVertex(edge, 0)) + place(links_.EdgeVertex(edge, 1))) * 0.5; };
			const auto end = middle(to);
			std::vector<std::uint8_t> passed(links_.VertexEnd());
			const bool over = choice.faceStep;
			return Shortest(links_.EdgeEnd(), from, to, [&](std::uint32_t edge, std::uint32_t before, auto&& go) {
				if (over && !links_.IsWire(edge))
				{
					for (const auto face : links_.EdgeFaces(edge))
					{
						if (links_.FaceHidden(face))
							continue;
						for (const auto other : links_.FaceEdges(face))
						{
							if (other != edge && EdgeShown(other))
								go(other, choice.topology ? 1.0 : CostOf(middle(edge), links_.FaceCentre(face), middle(other)));
						}
					}
					return;
				}
				passed[links_.EdgeVertex(edge, 0)] = passed[links_.EdgeVertex(edge, 1)] = 1;
				for (const int side : {0, 1})
				{
					const auto vertex = links_.EdgeVertex(edge, side);
					if (before != None && (links_.EdgeVertex(before, 0) == vertex || links_.EdgeVertex(before, 1) == vertex))
						continue;
					for (const auto other : links_.VertexEdges(vertex))
					{
						// never back over itself
						const auto far = links_.OtherVertex(other, vertex);
						if (other != edge && !passed[far] && EdgeShown(other))
							go(other, choice.topology ? 1.0 : CostOf(place(links_.OtherVertex(edge, vertex)), place(vertex), place(far)));
					}
				}
			}, [&](std::uint32_t edge) { return choice.topology ? 0.0 : Distance(middle(edge), end) * (over ? 1.5 : 3.0); });
		}
		const auto end = links_.FaceCentre(to);
		double wide = 0.0;
		for (const auto vertex : links_.FaceVertices(to))
			wide = std::max(wide, Distance(place(vertex), end));
		return Shortest(links_.FaceEnd(), from, to, [&](std::uint32_t face, std::uint32_t, auto&& go) {
			const auto middle = links_.FaceCentre(face);
			const auto take = [&](std::uint32_t other, const Vector3d& over) {
				if (other != face && !links_.FaceHidden(other))
					go(other, choice.topology ? 1.0 : CostOf(middle, over, links_.FaceCentre(other), face == from, other == to));
			};
			for (const auto loop : links_.FaceLoops(face))
			{
				const auto edge = links_.LoopEdge(loop);
				const auto a = place(links_.EdgeVertex(edge, 0)), along = place(links_.EdgeVertex(edge, 1)) - a;
				for (const auto other : links_.EdgeFaces(edge))
				{
					// where the way between the two middles is nearest to the edge
					const auto way = links_.FaceCentre(other) - middle, start = a - middle;
					const double aa = LengthSqr(along), ww = LengthSqr(way), aw = Dot(along, way), turn = aa * ww - aw * aw;
					const double t = turn > 1.0e-12 * aa * ww ? (aw * Dot(start, way) - ww * Dot(start, along)) / turn : 0.5;
					take(other, a + along * std::clamp(t, 0.0, 1.0));
				}
				if (!choice.faceStep)
					continue;
				const auto vertex = links_.LoopVertex(loop);
				for (const auto other : links_.VertexFaces(vertex))
					take(other, place(vertex));
			}
		}, [&](std::uint32_t face) { return choice.topology ? 0.0 : 1.5 * std::max(0.0, Distance(links_.FaceCentre(face), end) - wide); });
	}

	std::vector<std::uint32_t> PartsSelector::Between(PartKind kind, std::uint32_t from, std::uint32_t to) const
	{
		// how many away from either end, over edges, or for faces from one to the next
		const bool faces = kind == PartKind::Faces;
		const auto walk = [&](std::uint32_t start) {
			std::vector<std::uint32_t> away(faces ? links_.FaceEnd() : links_.VertexEnd(), None), all;
			const auto add = [&](std::uint32_t at, std::uint32_t far) {
				if (away[at] != None)
					return;
				away[at] = far;
				all.push_back(at);
			};
			if (kind == PartKind::Edges)
			{
				add(links_.EdgeVertex(start, 0), 0);
				add(links_.EdgeVertex(start, 1), 0);
			}
			else
				add(start, 0);
			for (std::size_t i = 0; i < all.size(); ++i)
			{
				const auto at = all[i];
				if (faces)
				{
					for (const auto edge : links_.FaceEdges(at))
					{
						for (const auto face : links_.EdgeFaces(edge))
						{
							if (!links_.FaceHidden(face))
								add(face, away[at] + 1);
						}
					}
					continue;
				}
				for (const auto edge : links_.VertexEdges(at))
				{
					if (EdgeShown(edge))
						add(links_.OtherVertex(edge, at), away[at] + 1);
				}
			}
			return away;
		};
		const auto one = walk(from), two = walk(to);
		auto least = None;
		for (std::size_t i = 0; i < one.size(); ++i)
		{
			if (one[i] != None && two[i] != None)
				least = std::min(least, one[i] + two[i]);
		}
		if (least == None)
			return {};
		const auto in = [&](std::uint32_t at) { return one[at] != None && two[at] != None && one[at] + two[at] == least; };
		std::vector<std::uint32_t> found;
		if (kind != PartKind::Edges)
		{
			for (std::uint32_t i = 0; i < one.size(); ++i)
			{
				if (in(i))
					found.push_back(i);
			}
			return found;
		}
		for (const auto edge : links_.Edges())
		{
			const auto a = links_.EdgeVertex(edge, 0), b = links_.EdgeVertex(edge, 1);
			if (edge == from || edge == to || (in(a) && in(b) && EdgeShown(edge)))
				found.push_back(edge);
		}
		return found;
	}

	bool PartsSelector::Path(PartKind kind, std::uint32_t from, std::uint32_t to, const PathChoice& choice)
	{
		if (from >= CountOf(kind) || to >= CountOf(kind) || Hidden(kind, from) || Hidden(kind, to))
			return false;
		const auto& flags = parts_.All(kind);
		if (from == to)
		{
			const bool on = !flags[to];
			Put(kind, to, on);
			parts_.SetActive(kind, on ? to : None);
			return true;
		}
		const auto path = choice.fill ? Between(kind, from, to) : PathOf(kind, from, to, choice);
		if (path.empty())
			return false;
		const bool on = !std::ranges::all_of(path, [&](std::uint32_t each) { return each < flags.size() && flags[each]; });
		Put(kind, path, on);
		parts_.SetActive(kind, on ? to : None);
		return true;
	}

	// ---- By what they're like ----

	namespace
	{
		/// Directions, and a number with each, to look up which are near one
		class Directions
		{
		public:
			explicit Directions(double angle) : cos_(std::cos(std::min(angle, std::numbers::pi))), cell_(std::max(1.0e-3, 2.0 * std::sin(std::min(angle, std::numbers::pi) * 0.5))) {}

			void Add(const Vector3d& way, double with = 0.0)
			{
				auto& cell = cells_[KeyOf(way.x, way.y, way.z)];
				// the same again adds nothing
				if (std::ranges::none_of(cell, [&](const auto& one) { return Dot(one.first, way) > 1.0 - 1.0e-12 && std::abs(one.second - with) <= 1.0e-9; }))
					cell.emplace_back(way, with);
			}

			template <class Fn>
			bool Any(const Vector3d& way, Fn&& fits) const
			{
				for (int x = -1; x <= 1; ++x)
				{
					for (int y = -1; y <= 1; ++y)
					{
						for (int z = -1; z <= 1; ++z)
						{
							const auto cell = cells_.find(KeyOf(way.x + x * cell_, way.y + y * cell_, way.z + z * cell_));
							if (cell != cells_.end() && std::ranges::any_of(cell->second, [&](const auto& one) { return Dot(one.first, way) >= cos_ - 1.0e-12 && fits(one.second); }))
								return true;
						}
					}
				}
				return false;
			}

		private:
			std::uint64_t KeyOf(double x, double y, double z) const
			{
				const auto part = [&](double value) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(value / cell_)) + 65536) & 0x1fffff; };
				return part(x) << 42 | part(y) << 21 | part(z);
			}

			double cos_;
			double cell_;
			std::unordered_map<std::uint64_t, std::vector<std::pair<Vector3d, double>>> cells_;
		};
	}

	void PartsSelector::Similar(SimilarBy by, Compare compare, double threshold)
	{
		const auto kind = by <= SimilarBy::VertexEdges ? PartKind::Vertices : by <= SimilarBy::EdgeAngle ? PartKind::Edges : PartKind::Faces;
		const auto count = CountOf(kind);
		const auto& flags = parts_.All(kind);
		std::vector<std::uint8_t> found(count);
		const auto each = [&](auto&& fits) {
			ForEach(count, 4096, Threads::All, [&](std::size_t i) {
				const auto index = static_cast<std::uint32_t>(i);
				if (!flags[i] && !Hidden(kind, index))
					found[i] = fits(index);
			});
		};
		const double angle = threshold * std::numbers::pi;
		const auto ways = [&](auto&& way) {
			Directions like(angle);
			for (std::uint32_t i = 0; i < count; ++i)
			{
				if (!flags[i])
					continue;
				const auto one = way(i);
				if (LengthSqr(one) > 0.0)
					like.Add(one);
			}
			each([&](std::uint32_t i) { return like.Any(way(i), [](double) { return true; }); });
		};
		const auto numbers = [&](auto&& value, auto&& loose) {
			std::vector<double> like;
			for (std::uint32_t i = 0; i < count; ++i)
			{
				if (flags[i])
					like.push_back(value(i));
			}
			std::erase_if(like, [](double one) { return !std::isfinite(one); });
			if (like.empty())
				return;
			std::ranges::sort(like);
			each([&](std::uint32_t i) {
				const double one = value(i);
				if (compare == Compare::Greater)
					return one > like.front();
				if (compare == Compare::Less)
					return one < like.back();
				const auto near = std::ranges::lower_bound(like, one - loose(one));
				return near != like.end() && *near <= one + loose(one);
			});
		};
		const auto exact = [](double) { return 0.0; };
		// a part of it, the same for huge ones and tiny ones
		const auto part = [&](double one) { return std::abs(one) * threshold + 1.0e-9; };
		switch (by)
		{
		case SimilarBy::VertexNormal:
			ways([&](std::uint32_t vertex) { return links_.VertexNormal(vertex); });
			break;
		case SimilarBy::VertexFaces:
			numbers([&](std::uint32_t vertex) { return static_cast<double>(links_.VertexFaceCount(vertex)); }, exact);
			break;
		case SimilarBy::VertexEdges:
			numbers([&](std::uint32_t vertex) { return static_cast<double>(links_.VertexEdgeCount(vertex)); }, exact);
			break;
		case SimilarBy::EdgeLength:
			numbers([&](std::uint32_t edge) { return Distance(links_.Position(links_.EdgeVertex(edge, 0)), links_.Position(links_.EdgeVertex(edge, 1))); }, part);
			break;
		case SimilarBy::EdgeDirection:
			ways([&](std::uint32_t edge) {
				auto way = math::Normalized(links_.Position(links_.EdgeVertex(edge, 1)) - links_.Position(links_.EdgeVertex(edge, 0)));
				// either way along it is the same
				const double sign = std::abs(way.x) > 1.0e-6 ? way.x : std::abs(way.y) > 1.0e-6 ? way.y : way.z;
				return sign < 0.0 ? -way : way;
			});
			break;
		case SimilarBy::EdgeFaces:
			numbers([&](std::uint32_t edge) { return static_cast<double>(links_.EdgeFaceCount(edge)); }, exact);
			break;
		case SimilarBy::EdgeAngle:
			numbers([&](std::uint32_t edge) { return links_.EdgeFaceAngle(edge).value_or(Box::Infinity); }, [&](double) { return threshold + 1.0e-6; });
			break;
		case SimilarBy::Material:
		{
			std::vector<std::uint8_t> like(std::max<std::size_t>(1, mesh_.materials.size()));
			for (const auto face : parts_.Faces())
			{
				if (mesh_.Material(face) < like.size())
					like[mesh_.Material(face)] = 1;
			}
			each([&](std::uint32_t face) { return mesh_.Material(face) < like.size() && like[mesh_.Material(face)]; });
			break;
		}
		case SimilarBy::Area:
			numbers([&](std::uint32_t face) { return links_.FaceArea(face); }, part);
			break;
		case SimilarBy::Sides:
			numbers([&](std::uint32_t face) { return static_cast<double>(links_.FaceSize(face)); }, exact);
			break;
		case SimilarBy::Perimeter:
			numbers([&](std::uint32_t face) {
				double length = 0.0;
				for (const auto edge : links_.FaceEdges(face))
					length += Distance(links_.Position(links_.EdgeVertex(edge, 0)), links_.Position(links_.EdgeVertex(edge, 1)));
				return length;
			}, part);
			break;
		case SimilarBy::FaceNormal:
			ways([&](std::uint32_t face) { return links_.FaceNormal(face); });
			break;
		case SimilarBy::Coplanar:
		{
			Directions like(angle);
			for (const auto face : parts_.Faces())
			{
				const auto normal = links_.FaceNormal(face);
				if (LengthSqr(normal) > 0.0)
					like.Add(normal, Dot(normal, links_.FaceCentre(face)));
			}
			each([&](std::uint32_t face) {
				const auto normal = links_.FaceNormal(face);
				const double at = Dot(normal, links_.FaceCentre(face));
				return like.Any(normal, [&](double other) { return std::abs(at - other) <= std::max(threshold, 1.0e-3); });
			});
			break;
		}
		}
		for (std::uint32_t i = 0; i < count; ++i)
		{
			if (found[i])
				Put(kind, i, true);
		}
	}

	void PartsSelector::NonManifold(const NonManifoldChoice& choice)
	{
		if (choice.vertices)
		{
			for (const auto vertex : links_.Vertices())
			{
				if (!links_.VertexHidden(vertex) && !links_.IsVertexManifold(vertex))
					Put(PartKind::Vertices, vertex, true);
			}
		}
		for (std::uint32_t edge = 0; edge < parts_.edges.size(); ++edge)
		{
			const auto faces = links_.EdgeFaceCount(edge, 3);
			const bool wrong = faces == 0 ? choice.wire : faces == 1 ? choice.boundaries : faces == 2 ? choice.nonContiguous && !links_.IsContinuous(edge) : choice.multipleFaces;
			if (wrong && EdgeShown(edge))
				Put(PartKind::Edges, edge, true);
		}
	}

	void PartsSelector::Loose()
	{
		if (parts_.kind == PartKind::Vertices)
		{
			for (const auto vertex : links_.Vertices())
			{
				if (links_.VertexEdge(vertex) == EditMesh::None && !links_.VertexHidden(vertex))
					Put(PartKind::Vertices, vertex, true);
			}
		}
		if (parts_.Picks(PartKind::Edges))
		{
			for (std::uint32_t edge = 0; edge < parts_.edges.size(); ++edge)
			{
				if (links_.IsWire(edge) && EdgeShown(edge))
					Put(PartKind::Edges, edge, true);
			}
		}
		if (parts_.Picks(PartKind::Faces))
		{
			for (const auto face : links_.Faces())
			{
				if (!links_.FaceHidden(face) && std::ranges::all_of(links_.FaceEdges(face), [&](std::uint32_t edge) { return links_.IsBoundary(edge); }))
					Put(PartKind::Faces, face, true);
			}
		}
	}

	void PartsSelector::Interior()
	{
		for (const auto face : links_.Faces())
		{
			if (!links_.FaceHidden(face) && std::ranges::all_of(links_.FaceEdges(face), [&](std::uint32_t edge) { return links_.EdgeFaceCount(edge, 3) > 2; }))
				Put(PartKind::Faces, face, true);
		}
	}

	void PartsSelector::BySides(std::uint32_t sides, Compare compare)
	{
		for (const auto face : links_.Faces())
		{
			if (!links_.FaceHidden(face) && Is(links_.FaceSize(face), sides, compare))
				Put(PartKind::Faces, face, true);
		}
	}

	void PartsSelector::Sharp(double degrees)
	{
		const double most = std::cos(degrees * Degree);
		std::vector<std::uint8_t> sharp(parts_.edges.size());
		ForEach(sharp.size(), 4096, Threads::All, [&](std::size_t i) {
			const auto edge = static_cast<std::uint32_t>(i);
			if (!links_.IsManifold(edge) || !EdgeShown(edge))
				return;
			const auto loop = links_.EdgeLoop(edge);
			sharp[i] = Dot(links_.FaceNormal(links_.LoopFace(loop)), links_.FaceNormal(links_.LoopFace(links_.RadialLoop(loop)))) < most;
		});
		for (std::uint32_t edge = 0; edge < sharp.size(); ++edge)
		{
			if (!sharp[edge])
				continue;
			if (parts_.kind != PartKind::Faces)
				Put(PartKind::Edges, edge, true);
			else
			{
				for (const auto face : links_.EdgeFaces(edge))
					Put(PartKind::Faces, face, true);
			}
		}
	}

	void PartsSelector::Random(double ratio, std::uint32_t seed, bool on)
	{
		std::vector<std::uint32_t> all;
		for (std::uint32_t i = 0; i < CountOf(parts_.kind); ++i)
		{
			if (!Hidden(parts_.kind, i))
				all.push_back(i);
		}
		const auto count = static_cast<std::size_t>(static_cast<double>(all.size()) * std::clamp(ratio, 0.0, 1.0));
		std::mt19937_64 random(seed);
		for (std::size_t i = 0; i < count; ++i)
		{
			std::swap(all[i], all[i + random() % (all.size() - i)]);
			Put(parts_.kind, all[i], on);
		}
	}

	void PartsSelector::Mirror(const std::array<bool, 3>& axes, bool extend)
	{
		const auto kind = parts_.kind;
		auto before = parts_;
		const auto tree = TreeOf(mesh_);
		constexpr double near = 0.05;
		if (!extend)
			Clear();
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			if (!axes[axis])
				continue;
			const auto vertices = before.Vertices();
			std::vector<std::uint32_t> other(before.vertices.size(), None);
			ForEach(vertices.size(), 256, Threads::All, [&](std::size_t i) {
				auto place = links_.Position(vertices[i]);
				place[axis] = -place[axis];
				double least = Box::Infinity;
				for (const auto vertex : tree->VerticesNear(place, near, {&mesh_, true}))
				{
					if (const double away = Distance(links_.Position(vertex), place); away < least)
					{
						least = away;
						other[vertices[i]] = vertex;
					}
				}
			});
			std::vector<std::uint32_t> found;
			if (kind == PartKind::Vertices)
			{
				for (const auto vertex : vertices)
				{
					if (other[vertex] != None)
						found.push_back(other[vertex]);
				}
			}
			else if (kind == PartKind::Edges)
			{
				for (const auto edge : before.Edges())
				{
					const auto [a, b] = mesh_.edges[edge];
					if (const auto twin = other[a] != None && other[b] != None ? links_.FindEdge(other[a], other[b]) : EditMesh::None; twin != EditMesh::None)
						found.push_back(twin);
				}
			}
			else
			{
				for (const auto face : before.Faces())
				{
					std::vector<std::uint32_t> corners;
					for (const auto vertex : links_.FaceVertices(face))
						corners.push_back(other[vertex]);
					if (const auto twin = std::ranges::find(corners, None) == corners.end() ? links_.FindFace(corners) : EditMesh::None; twin != EditMesh::None)
						found.push_back(twin);
				}
			}
			Put(kind, found, true);
			// the next axis mirrors these as well
			for (const auto each : found)
			{
				if (each < before.Own().size())
					before.Own()[each] = 1;
			}
			before.Follow(mesh_);
		}
	}

	// ---- Hiding ----

	std::shared_ptr<MeshData> HideParts(const MeshData& mesh, const EditMesh& links, const MeshParts& parts, bool unselected)
	{
		std::vector<std::uint8_t> vertices(mesh.VertexCount()), faces(mesh.FaceCount());
		for (std::uint32_t v = 0; v < vertices.size(); ++v)
			vertices[v] = mesh.VertexHidden(v);
		for (std::uint32_t f = 0; f < faces.size(); ++f)
			faces[f] = mesh.FaceHidden(f);
		bool changed = false;
		const auto hide = [&](std::uint8_t& flag) {
			changed = changed || !flag;
			flag = 1;
		};
		const auto taken = [&](std::uint8_t selected) { return (selected != 0) != unselected; };
		if (parts.kind == PartKind::Vertices)
		{
			for (std::uint32_t v = 0; v < vertices.size(); ++v)
			{
				if (!taken(parts.vertices[v]))
					continue;
				hide(vertices[v]);
				for (const auto face : links.VertexFaces(v))
					hide(faces[face]);
			}
		}
		else
		{
			// where to look for vertices with nothing left
			std::vector<std::uint8_t> touched(vertices.size());
			const auto hideFace = [&](std::uint32_t face) {
				hide(faces[face]);
				for (const auto vertex : links.FaceVertices(face))
					touched[vertex] = 1;
			};
			std::vector<std::uint8_t> wires(mesh.EdgeCount());
			for (std::uint32_t e = 0; e < parts.edges.size(); ++e)
			{
				if (!taken(parts.edges[e]))
					continue;
				if (links.IsWire(e))
				{
					// one with no face goes with its vertices
					wires[e] = parts.kind == PartKind::Edges || unselected;
					touched[mesh.edges[e].a] = touched[mesh.edges[e].b] = 1;
				}
				else if (parts.kind == PartKind::Edges)
				{
					for (const auto face : links.EdgeFaces(e))
						hideFace(face);
				}
			}
			if (parts.kind == PartKind::Faces)
			{
				for (std::uint32_t f = 0; f < faces.size(); ++f)
				{
					if (taken(parts.faces[f]) && links.HasFace(f))
						hideFace(f);
				}
			}
			for (std::uint32_t v = 0; v < vertices.size(); ++v)
			{
				const bool alone = unselected && links.VertexEdge(v) == EditMesh::None && !parts.vertices[v];
				const auto gone = [&](std::uint32_t edge) {
					return edge < wires.size() && links.IsWire(edge) ? wires[edge] != 0 : std::ranges::all_of(links.EdgeFaces(edge), [&](std::uint32_t face) { return faces[face] != 0; });
				};
				if (alone || (touched[v] && std::ranges::all_of(links.VertexEdges(v), gone)))
					hide(vertices[v]);
			}
		}
		if (!changed)
			return nullptr;
		auto hidden = std::make_shared<MeshData>(mesh);
		hidden->hiddenVertices.assign(vertices);
		hidden->hiddenFaces.assign(faces);
		return hidden;
	}

	std::shared_ptr<MeshData> RevealParts(const MeshData& mesh, MeshParts& parts, bool select)
	{
		const auto any = [](const hammermesh::Array<std::uint8_t>& flags) {
			for (std::size_t i = 0; i < flags.size(); ++i)
			{
				if (flags[i])
					return true;
			}
			return false;
		};
		if (!any(mesh.hiddenVertices) && !any(mesh.hiddenFaces))
			return nullptr;
		// all that could be selected before, the rest was hidden
		auto shown = MeshParts::Of(mesh, parts.kind);
		shown.SetAll(mesh, true);
		auto all = std::make_shared<MeshData>(mesh);
		all->hiddenVertices.clear();
		all->hiddenFaces.clear();
		if (select)
		{
			auto& flags = parts.Own();
			for (std::size_t i = 0; i < flags.size(); ++i)
				flags[i] = flags[i] || !shown.Own()[i];
		}
		parts.Follow(*all);
		return all;
	}
}

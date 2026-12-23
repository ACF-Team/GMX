#include "editor/face_cuts.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr auto None = EditMesh::None;
		using Index = std::uint32_t;
		using Point = FlatFace::Point;

		// What counts as the same place, for things this far from the middle of the map
		double Least(const Vector3d& at, double size)
		{
			return size * 1e-7 + (std::abs(at.x) + std::abs(at.y) + std::abs(at.z)) * 1e-13;
		}

		double Apart(const Point& a, const Point& b) { return std::hypot(b.x - a.x, b.y - a.y); }
		double Turn(const Point& a, const Point& b, const Point& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }
		double Along(const Point& a, const Point& b, const Point& p)
		{
			const double x = b.x - a.x, y = b.y - a.y, length = x * x + y * y;
			return length > 0.0 ? ((p.x - a.x) * x + (p.y - a.y) * y) / length : 0.0;
		}

		/// An edge's cuts, each with its vertex
		struct Splits
		{
			std::vector<double> at;
			std::vector<Index> vertices;

			Index Nearest(double t) const
			{
				std::size_t best = 0;
				for (std::size_t i = 1; i < at.size(); ++i)
				{
					if (std::abs(at[i] - t) < std::abs(at[best] - t))
						best = i;
				}
				return vertices[best];
			}
		};

		void Split(EditMesh& mesh, Index e, Splits& splits)
		{
			std::ranges::sort(splits.at);
			const auto first = mesh.EdgeVertex(e, 0), last = mesh.EdgeVertex(e, 1);
			const auto from = mesh.Position(first), to = mesh.Position(last);
			const double length = math::Distance(from, to), least = length > 0.0 ? Least(from, length) / length : 1.0;
			auto rest = e, at = first;
			double before = 0.0;
			for (const double t : splits.at)
			{
				if (t - before <= least)
					splits.vertices.push_back(at);
				else if (1.0 - t <= least)
					splits.vertices.push_back(last);
				else
				{
					const auto split = mesh.SplitEdge(rest, at, (t - before) / (1.0 - before));
					mesh.SetPosition(split.vertex, math::Lerp(from, to, t));
					splits.vertices.push_back(split.vertex);
					rest = split.edge;
					at = split.vertex;
					before = t;
				}
			}
		}

		/// The cuts of one face, joined where they meet
		class FacePlan
		{
		public:
			FacePlan(EditMesh& mesh, Index f) : mesh_(mesh), face_(f), flat_(mesh, f), least_(Least(flat_.origin, flat_.size))
			{
				for (std::size_t i = 0; i < flat_.vertices.size(); ++i)
					points_.push_back({flat_.outline[i], mesh.Position(flat_.vertices[i]), flat_.vertices[i]});
			}

			void Add(Index from, const Vector3d& fromAt, Index to, const Vector3d& toAt)
			{
				const auto a = Place(from, fromAt), b = Place(to, toAt);
				if (a != b)
					lines_.push_back({a, b});
			}

			void Make(std::vector<Index>& made)
			{
				Cross();
				const auto pieces = Pieces();
				if (pieces.empty())
					return;
				const auto count = flat_.vertices.size();
				if (pieces.size() == 1 && pieces.begin()->first < count && pieces.begin()->second < count)
				{
					const auto [a, b] = *pieces.begin();
					const auto split = mesh_.SplitFace(mesh_.FindLoop(face_, points_[a].vertex), mesh_.FindLoop(face_, points_[b].vertex));
					if (split.edge != None)
						made.push_back(split.edge);
					return;
				}
				std::vector<Index> edges, inside;
				for (const auto& [a, b] : pieces)
				{
					for (const auto p : {a, b})
					{
						if (points_[p].vertex != None)
							continue;
						points_[p].vertex = mesh_.AddVertex(points_[p].at);
						mesh_.MixVertexIn(points_[p].vertex, face_);
						inside.push_back(points_[p].vertex);
					}
					edges.push_back(mesh_.AddEdge(points_[a].vertex, points_[b].vertex));
				}
				mesh_.CutFace(face_, edges);
				for (const auto e : edges)
				{
					if (mesh_.IsWire(e))
						mesh_.RemoveEdge(e);
					else
						made.push_back(e);
				}
				for (const auto v : inside)
				{
					if (mesh_.VertexEdge(v) == None)
						mesh_.RemoveVertex(v);
				}
			}

		private:
			struct Dot
			{
				Point on;
				Vector3d at;
				Index vertex = None;
			};
			using Line = std::pair<std::size_t, std::size_t>;

			std::size_t Place(Index vertex, const Vector3d& at)
			{
				const auto on = flat_.On(at);
				for (std::size_t i = 0; i < points_.size(); ++i)
				{
					if (vertex != None ? points_[i].vertex == vertex : Apart(points_[i].on, on) <= least_)
						return i;
				}
				points_.push_back({on, at, vertex});
				return points_.size() - 1;
			}

			void Cross()
			{
				for (std::size_t i = 0; i < lines_.size(); ++i)
				{
					for (std::size_t k = i + 1; k < lines_.size(); ++k)
					{
						const auto &a = points_[lines_[i].first].on, &b = points_[lines_[i].second].on, &c = points_[lines_[k].first].on, &d = points_[lines_[k].second].on;
						const double c1 = Turn(a, b, c), c2 = Turn(a, b, d), a1 = Turn(c, d, a), a2 = Turn(c, d, b);
						if (!((c1 < 0.0) != (c2 < 0.0) && (a1 < 0.0) != (a2 < 0.0)) || c1 == c2)
							continue;
						const double t = a1 / (a1 - a2);
						Place(None, math::Lerp(points_[lines_[i].first].at, points_[lines_[i].second].at, t));
					}
				}
			}

			std::set<Line> Pieces() const
			{
				std::set<Line> pieces;
				const auto count = flat_.vertices.size();
				std::vector<std::pair<double, std::size_t>> on;
				for (const auto& [from, to] : lines_)
				{
					const auto &a = points_[from].on, &b = points_[to].on;
					const double length = Apart(a, b);
					on.clear();
					for (std::size_t p = 0; p < points_.size(); ++p)
					{
						const double t = Along(a, b, points_[p].on);
						if (p == from || p == to || (t > 0.0 && t < 1.0 && std::abs(Turn(a, b, points_[p].on)) <= least_ * length))
							on.push_back({p == from ? 0.0 : p == to ? 1.0 : t, p});
					}
					std::ranges::sort(on);
					for (std::size_t i = 0; i + 1 < on.size(); ++i)
					{
						const auto low = std::min(on[i].second, on[i + 1].second), high = std::max(on[i].second, on[i + 1].second);
						if (high < count)
						{
							// along its outline, or outside
							if (high - low == 1 || high - low == count - 1)
								continue;
							// another face with both has it
							if (const auto e = mesh_.FindEdge(points_[low].vertex, points_[high].vertex); e != None && !mesh_.IsWire(e))
								continue;
							if (!flat_.Through(points_[low].on, points_[high].on))
								continue;
						}
						pieces.insert({low, high});
					}
				}
				return pieces;
			}

			EditMesh& mesh_;
			Index face_;
			FlatFace flat_;
			double least_;
			// the outline's first
			std::vector<Dot> points_;
			std::vector<Line> lines_;
		};
	}

	FlatFace::FlatFace(const EditMesh& mesh, Index f)
	{
		for (const auto v : mesh.FaceVertices(f))
			vertices.push_back(v);
		origin = mesh.Position(vertices[0]);
		const auto normal = mesh.FaceNormal(f);
		right = math::Normalized(math::Cross(normal, std::abs(normal.z) < 0.7 ? Vector3d(0, 0, 1) : Vector3d(1, 0, 0)));
		// clockwise from the front comes out the other way round
		up = math::Cross(right, normal);
		for (const auto v : vertices)
		{
			outline.push_back(On(mesh.Position(v)));
			size = std::max({size, std::abs(outline.back().x), std::abs(outline.back().y)});
		}
	}

	bool FlatFace::Inside(const Point& p) const
	{
		bool inside = false;
		for (std::size_t i = 0, before = outline.size() - 1; i < outline.size(); before = i++)
		{
			const auto &a = outline[i], &b = outline[before];
			if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
				inside = !inside;
		}
		return inside;
	}

	bool FlatFace::Through(const Point& a, const Point& b) const
	{
		const double least = size * Apart(a, b) * 1e-9;
		for (std::size_t i = 0; i < outline.size(); ++i)
		{
			const auto &c = outline[i], &d = outline[(i + 1) % outline.size()];
			const double c1 = Turn(a, b, c), c2 = Turn(a, b, d), a1 = Turn(c, d, a), a2 = Turn(c, d, b);
			if (std::min(c1, c2) < -least && std::max(c1, c2) > least && std::min(a1, a2) < -least && std::max(a1, a2) > least)
				return false;
		}
		return Inside(Point{(a.x + b.x) * 0.5, (a.y + b.y) * 0.5});
	}

	void AddFaceCuts(const EditMesh& mesh, Index f, std::vector<CutPlace> places, std::vector<FaceCut>& cuts)
	{
		if (places.size() < 2)
			return;
		std::ranges::stable_sort(places, {}, &CutPlace::along);
		std::optional<FlatFace> flat;
		for (std::size_t i = 0; i + 1 < places.size(); ++i)
		{
			const auto &from = places[i].place, &to = places[i + 1].place;
			if (from.on == to.on && from.index == to.index && from.on != MeshPlace::On::Face)
				continue;
			// two on a face without dents always go through it
			if (places.size() > 2 || mesh.FaceSize(f) > 3)
			{
				if (!flat)
					flat.emplace(mesh, f);
				if (!flat->Inside((from.at + to.at) * 0.5))
					continue;
			}
			cuts.push_back({f, from, to});
		}
	}

	std::vector<Index> CutFaces(EditMesh& mesh, std::span<const FaceCut> cuts)
	{
		std::map<Index, Splits> edges;
		std::map<Index, std::vector<std::size_t>> faces;
		auto good = [&](const MeshPlace& place) {
			return place.on == MeshPlace::On::Vertex ? mesh.HasVertex(place.index) : place.on == MeshPlace::On::Edge ? mesh.HasEdge(place.index) : place.on == MeshPlace::On::Face;
		};
		for (std::size_t i = 0; i < cuts.size(); ++i)
		{
			const auto& cut = cuts[i];
			if (!mesh.HasFace(cut.face) || !good(cut.from) || !good(cut.to) || mesh.FaceNormal(cut.face) == Vector3d())
				continue;
			faces[cut.face].push_back(i);
			for (const auto& place : {cut.from, cut.to})
			{
				if (place.on == MeshPlace::On::Edge)
					edges[place.index].at.push_back(std::clamp(place.t, 0.0, 1.0));
			}
		}
		for (auto& [e, splits] : edges)
			Split(mesh, e, splits);

		std::vector<Index> made;
		for (const auto& [f, which] : faces)
		{
			FacePlan plan(mesh, f);
			for (const auto i : which)
			{
				auto vertex = [&](const MeshPlace& place) {
					return place.on == MeshPlace::On::Vertex ? place.index : place.on == MeshPlace::On::Edge ? edges[place.index].Nearest(place.t) : None;
				};
				const auto from = vertex(cuts[i].from), to = vertex(cuts[i].to);
				// not one of this face's
				if ((from != None && mesh.FindLoop(f, from) == None) || (to != None && mesh.FindLoop(f, to) == None))
					continue;
				plan.Add(from, from != None ? mesh.Position(from) : cuts[i].from.at, to, to != None ? mesh.Position(to) : cuts[i].to.at);
			}
			plan.Make(made);
		}
		std::erase_if(made, [&](Index e) { return !mesh.HasEdge(e) || mesh.IsWire(e); });
		std::ranges::sort(made);
		made.erase(std::ranges::unique(made).begin(), made.end());
		return made;
	}
}

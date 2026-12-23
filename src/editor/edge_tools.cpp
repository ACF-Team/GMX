#include "editor/edge_tools.h"

#include "editor/face_cuts.h"
#include "editor/region.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace gmx::editor
{
	using hammermesh::Float2;
	using hammermesh::MeshData;
	using math::Vector3d;

	namespace
	{
		constexpr auto None = EditMesh::None;
		using Index = std::uint32_t;
		using Weighted = EditMesh::Weighted;

		void Tidy(Indices& values)
		{
			std::ranges::sort(values);
			values.erase(std::ranges::unique(values).begin(), values.end());
		}

		bool Same(const Float2& a, const Float2& b) { return std::abs(a.u - b.u) + std::abs(a.v - b.v) <= 1e-3f + 1e-6f * (std::abs(a.u) + std::abs(a.v)); }

		bool HasUvs(const EditMesh& mesh, Index f) { return mesh.Mapping(f).mapping == hammermesh::UvMapping; }

		/// Which others something is with
		class Unions
		{
		public:
			explicit Unions(std::size_t count) : parents_(count) { std::iota(parents_.begin(), parents_.end(), Index(0)); }

			Index Of(Index i)
			{
				while (parents_[i] != i)
					i = parents_[i] = parents_[parents_[i]];
				return i;
			}
			/// The one that both are in then
			Index Join(Index a, Index b)
			{
				a = Of(a);
				b = Of(b);
				return parents_[std::max(a, b)] = std::min(a, b);
			}

		private:
			Indices parents_;
		};

		/// An edge as the curve its ends' normals make
		class RoundEdge
		{
		public:
			RoundEdge(const EditMesh& mesh, Index a, Index b, double smoothness) : a_(mesh.Position(a)), b_(mesh.Position(b)), smoothness_(smoothness)
			{
				if (smoothness == 0.0)
					return;
				const auto na = mesh.VertexNormal(a), nb = mesh.VertexNormal(b);
				const auto along = b_ - a_;
				nearA_ = a_ + (along - na * math::Dot(along, na)) / 3.0;
				nearB_ = b_ - (along - nb * math::Dot(along, nb)) / 3.0;
			}

			Vector3d At(double t) const
			{
				const auto flat = math::Lerp(a_, b_, t);
				if (smoothness_ == 0.0)
					return flat;
				const double s = 1.0 - t;
				const auto round = a_ * (s * s * s) + nearA_ * (3.0 * s * s * t) + nearB_ * (3.0 * s * t * t) + b_ * (t * t * t);
				return math::Lerp(flat, round, smoothness_);
			}

		private:
			Vector3d a_, b_, nearA_, nearB_;
			double smoothness_;
		};

		/// One face with some edges cut, made again
		class FaceDivider
		{
		public:
			/// corners as they were before the cuts, each with the new vertices on the way to the next
			FaceDivider(EditMesh& mesh, Index f, Indices corners, std::vector<Indices> sides, const Subdivision& how)
				: mesh_(mesh), face_(f), corners_(std::move(corners)), sides_(std::move(sides)), how_(how), cuts_(static_cast<std::size_t>(how.cuts))
			{
			}

			/// Its new vertices and faces are added
			void Divide(Subdivided& made)
			{
				const auto before = made.vertices.size();
				Plan(made.vertices);
				if (faces_.empty())
					return;
				if (Meets())
				{
					for (const auto& [v, weights] : inside_)
						mesh_.RemoveVertex(v);
					made.vertices.resize(before);
					return;
				}
				std::unordered_map<Index, Float2> uvs;
				for (const auto l : mesh_.FaceLoops(face_))
					uvs[mesh_.LoopVertex(l)] = mesh_.Uv(l);
				for (const auto& [v, weights] : inside_)
				{
					double u = 0.0, w = 0.0;
					for (std::size_t i = 0; i < corners_.size(); ++i)
					{
						const auto uv = uvs[corners_[i]];
						u += uv.u * weights[i];
						w += uv.v * weights[i];
					}
					uvs[v] = {static_cast<float>(u), static_cast<float>(w)};
				}
				for (const auto& face : faces_)
				{
					const auto f = mesh_.AddFace(face, face_);
					if (f == None)
						continue;
					for (const auto l : mesh_.FaceLoops(f))
						mesh_.SetUv(l, uvs[mesh_.LoopVertex(l)]);
					made.faces.push_back(f);
				}
				mesh_.RemoveFace(face_);
			}

		private:
			/// Whether an edge through it is one another face with the same vertices has
			bool Meets() const
			{
				std::unordered_set<Index> own;
				for (const auto e : mesh_.FaceEdges(face_))
					own.insert(e);
				return std::ranges::any_of(faces_, [&](const Indices& face) {
					for (std::size_t i = 0; i < face.size(); ++i)
					{
						if (const auto e = mesh_.FindEdge(face[i], face[(i + 1) % face.size()]); e != None && !own.contains(e) && !mesh_.IsWire(e))
							return true;
					}
					return false;
				});
			}

			bool Cut(std::size_t side) const { return !sides_[side % sides_.size()].empty(); }
			/// Along a side from 0, its corner, to one past the cuts, the next corner
			Index On(std::size_t side, std::size_t i) const
			{
				side %= sides_.size();
				return i == 0 ? corners_[side] : i > cuts_ ? corners_[(side + 1) % corners_.size()] : sides_[side][i - 1];
			}

			Index Inside(const Vector3d& at, const std::array<double, 4>& weights, Indices& vertices)
			{
				const auto v = mesh_.AddVertex(at);
				std::vector<Weighted> mix;
				for (std::size_t i = 0; i < corners_.size(); ++i)
					mix.push_back({corners_[i], weights[i]});
				mesh_.MixVertex(v, mix);
				inside_.push_back({v, weights});
				vertices.push_back(v);
				return v;
			}

			void Plan(Indices& vertices)
			{
				const auto size = sides_.size();
				const auto cut = std::ranges::count_if(sides_, [](const Indices& side) { return !side.empty(); });
				// the first cut side after one that isn't
				std::size_t from = 0;
				while (from < size && !(Cut(from) && !Cut(from + size - 1)))
					++from;
				from %= size;
				if (size == 4 && cut == 4)
					return Grid(vertices);
				if (size == 3 && cut == 3)
					return Triangles(vertices);
				if (size == 4 && cut == 3)
					return ThreeSides(from);
				if (cut == 2)
				{
					const auto corner = how_.ngons || how_.corner != Subdivision::Corner::StraightCut ? how_.corner : Subdivision::Corner::InnerVertex;
					if (size == 4 && Cut(from + 1) && corner != Subdivision::Corner::StraightCut)
						return AtCorner(from, corner, vertices);
					return Straight();
				}
				if (cut == 1 && !how_.ngons && size <= 4)
					OneSide(from);
			}

			void Grid(Indices& vertices)
			{
				const auto n = cuts_, across = n + 2;
				Indices points(across * across);
				auto at = [&](std::size_t x, std::size_t y) -> Index& { return points[y * across + x]; };
				for (std::size_t i = 0; i < across; ++i)
				{
					at(i, 0) = On(0, i);
					at(n + 1, i) = On(1, i);
					at(n + 1 - i, n + 1) = On(2, i);
					at(0, n + 1 - i) = On(3, i);
				}
				auto place = [&](std::size_t x, std::size_t y) { return mesh_.Position(at(x, y)); };
				for (std::size_t y = 1; y <= n; ++y)
				{
					for (std::size_t x = 1; x <= n; ++x)
					{
						const double s = static_cast<double>(x) / (n + 1), t = static_cast<double>(y) / (n + 1);
						const std::array weights{(1 - s) * (1 - t), s * (1 - t), s * t, (1 - s) * t};
						Vector3d straight;
						for (std::size_t i = 0; i < 4; ++i)
							straight += mesh_.Position(corners_[i]) * weights[i];
						const auto middle = math::Lerp(place(x, 0), place(x, n + 1), t) + math::Lerp(place(0, y), place(n + 1, y), s) - straight;
						at(x, y) = Inside(middle, weights, vertices);
					}
				}
				for (std::size_t y = 0; y <= n; ++y)
				{
					for (std::size_t x = 0; x <= n; ++x)
						faces_.push_back({at(x, y), at(x + 1, y), at(x + 1, y + 1), at(x, y + 1)});
				}
			}

			void Triangles(Indices& vertices)
			{
				const auto n = cuts_;
				// row i has i + 1 points, from the first side to the last one
				std::vector<Indices> rows(n + 2);
				for (std::size_t i = 0; i <= n + 1; ++i)
				{
					rows[i].resize(i + 1);
					rows[i][i] = On(2, n + 1 - i);
					rows[i][0] = On(0, i);
				}
				for (std::size_t i = 1; i <= n; ++i)
					rows[n + 1][i] = On(1, i);
				auto place = [&](std::size_t row, std::size_t i) { return mesh_.Position(rows[row][i]); };
				for (std::size_t i = 2; i <= n; ++i)
				{
					for (std::size_t k = 1; k < i; ++k)
					{
						const double b = static_cast<double>(i - k) / (n + 1), c = static_cast<double>(k) / (n + 1), a = 1.0 - b - c;
						// along each of the three ways through it
						const auto one = math::Lerp(place(i, 0), place(i, i), static_cast<double>(k) / i);
						const auto two = math::Lerp(place(k, k), place(n + 1, k), static_cast<double>(i - k) / (n + 1 - k));
						const auto three = math::Lerp(place(i - k, 0), place(n + 1, n + 1 - (i - k)), static_cast<double>(k) / (n + 1 - (i - k)));
						rows[i][k] = Inside((one + two + three) / 3.0, {a, b, c, 0.0}, vertices);
					}
				}
				for (std::size_t i = 0; i <= n; ++i)
				{
					for (std::size_t k = 0; k <= i; ++k)
					{
						faces_.push_back({rows[i][k], rows[i + 1][k], rows[i + 1][k + 1]});
						if (k < i)
							faces_.push_back({rows[i][k], rows[i + 1][k + 1], rows[i][k + 1]});
					}
				}
			}

			void OneSide(std::size_t from)
			{
				const auto n = cuts_;
				if (sides_.size() == 3)
				{
					for (std::size_t i = 0; i <= n; ++i)
						faces_.push_back({On(from, i), On(from, i + 1), On(from + 2, 0)});
					return;
				}
				const auto right = On(from + 2, 0), left = On(from + 3, 0);
				const auto half = (n + 1) / 2;
				for (std::size_t i = 0; i < half; ++i)
					faces_.push_back({On(from, i), On(from, i + 1), left});
				if (n % 2)
					faces_.push_back({On(from, half), right, left});
				else
					faces_.push_back({On(from, half), On(from, half + 1), right, left});
				for (std::size_t i = n % 2 ? half : half + 1; i <= n; ++i)
					faces_.push_back({On(from, i), On(from, i + 1), right});
			}

			void ThreeSides(std::size_t from)
			{
				const auto n = cuts_, half = n / 2;
				auto a = [&](std::size_t i) { return On(from, i); };
				auto b = [&](std::size_t i) { return On(from + 1, i); };
				auto c = [&](std::size_t i) { return On(from + 2, i); };
				for (std::size_t i = 0; i <= half; ++i)
					faces_.push_back({a(i), a(i + 1), c(n - i), c(n + 1 - i)});
				if (n % 2)
					faces_.push_back({a(half + 1), b(half + 1), c(half + 1)});
				else
					faces_.push_back({a(half + 1), b(half), b(half + 1), c(half)});
				faces_.push_back({a(n), a(n + 1), b(1)});
				faces_.push_back({b(n), b(n + 1), c(1)});
				for (std::size_t i = 1; i + half < n; ++i)
				{
					faces_.push_back({a(n - i), a(n - i + 1), b(i), b(i + 1)});
					faces_.push_back({b(n - i), b(n - i + 1), c(i), c(i + 1)});
				}
			}

			/// The two sides at a corner, from is the first
			void AtCorner(std::size_t from, Subdivision::Corner corner, Indices& vertices)
			{
				const auto n = cuts_;
				// both counted from the corner
				auto a = [&](std::size_t i) { return On(from, n + 1 - i); };
				auto b = [&](std::size_t i) { return On(from + 1, i); };
				const auto far = On(from + 3, 0);
				if (corner == Subdivision::Corner::Fan)
				{
					faces_.push_back({a(1), a(0), b(1), far});
					for (std::size_t i = 1; i <= n; ++i)
					{
						if (i < n)
							faces_.push_back({a(i + 1), a(i), far});
						faces_.push_back({b(i), b(i + 1), far});
					}
					faces_.push_back({a(n + 1), a(n), far});
					return;
				}
				if (corner == Subdivision::Corner::Path)
				{
					faces_.push_back({a(1), a(0), b(1)});
					for (std::size_t i = 1; i <= n; ++i)
						faces_.push_back({a(i + 1), a(i), b(i), b(i + 1)});
					faces_.push_back({a(n + 1), b(n + 1), far});
					return;
				}
				Indices middles{a(0)};
				for (std::size_t i = 1; i <= n; ++i)
				{
					const double t = static_cast<double>(i) / (n + 1);
					std::array<double, 4> weights{};
					weights[from] = t * 0.5;
					weights[(from + 1) % 4] = 1.0 - t;
					weights[(from + 2) % 4] = t * 0.5;
					middles.push_back(Inside((mesh_.Position(a(i)) + mesh_.Position(b(i))) * 0.5, weights, vertices));
				}
				middles.push_back(far);
				faces_.push_back({a(1), a(0), b(1), middles[1]});
				for (std::size_t i = 1; i <= n; ++i)
				{
					faces_.push_back({a(i + 1), a(i), middles[i], middles[i + 1]});
					faces_.push_back({middles[i], b(i), b(i + 1), middles[i + 1]});
				}
			}

			/// Two sides of any face joined by lines beside each other
			void Straight()
			{
				Indices round;
				std::vector<std::size_t> starts;
				for (std::size_t side = 0; side < sides_.size(); ++side)
				{
					round.push_back(corners_[side]);
					if (Cut(side))
						starts.push_back(round.size());
					round.insert(round.end(), sides_[side].begin(), sides_[side].end());
				}
				const auto size = round.size(), n = cuts_, first = starts[0], second = starts[1];
				const FlatFace flat(mesh_, face_);
				for (std::size_t i = 0; i < n; ++i)
				{
					if (!flat.Through(flat.On(mesh_.Position(round[first + i])), flat.On(mesh_.Position(round[second + n - 1 - i]))))
						return;
				}
				auto arc = [&](std::size_t from, std::size_t to) {
					Indices face;
					for (auto i = from; i != to; i = (i + 1) % size)
						face.push_back(round[i]);
					face.push_back(round[to]);
					return face;
				};
				faces_.push_back(arc(first + n - 1, second));
				for (std::size_t i = 0; i + 1 < n; ++i)
					faces_.push_back({round[first + i], round[first + i + 1], round[second + n - 2 - i], round[second + n - 1 - i]});
				faces_.push_back(arc(second + n - 1, first));
			}

			EditMesh& mesh_;
			Index face_;
			Indices corners_;
			std::vector<Indices> sides_;
			const Subdivision& how_;
			std::size_t cuts_;
			std::vector<Indices> faces_;
			/// How much each corner counts in them
			std::vector<std::pair<Index, std::array<double, 4>>> inside_;
		};
	}

	Subdivided Subdivide(EditMesh& mesh, std::span<const Index> edges, const Subdivision& how)
	{
		Subdivided made;
		if (how.cuts < 1)
			return made;
		Indices cut;
		std::ranges::copy_if(edges, std::back_inserter(cut), [&](Index e) { return mesh.HasEdge(e); });
		Tidy(cut);
		Indices placeOf(mesh.EdgeEnd(), None);
		Indices faces;
		for (std::size_t i = 0; i < cut.size(); ++i)
		{
			placeOf[cut[i]] = static_cast<Index>(i);
			for (const auto f : mesh.EdgeFaces(cut[i]))
				faces.push_back(f);
		}
		Tidy(faces);

		struct Side
		{
			Index corner;
			// None for one that isn't
			Index cut;
		};
		std::vector<Side> sides;
		std::vector<std::size_t> sizes;
		for (const auto f : faces)
		{
			sizes.push_back(mesh.FaceSize(f));
			for (const auto l : mesh.FaceLoops(f))
				sides.push_back({mesh.LoopVertex(l), placeOf[mesh.LoopEdge(l)]});
		}
		std::vector<RoundEdge> rounds;
		for (const auto e : cut)
			rounds.emplace_back(mesh, mesh.EdgeVertex(e, 0), mesh.EdgeVertex(e, 1), how.smoothness);

		Indices starts;
		std::vector<Indices> inside(cut.size());
		for (std::size_t i = 0; i < cut.size(); ++i)
		{
			auto rest = cut[i], at = mesh.EdgeVertex(rest, 0);
			starts.push_back(at);
			made.along.push_back(rest);
			for (int k = 0; k < how.cuts; ++k)
			{
				const auto split = mesh.SplitEdge(rest, at, 1.0 / (how.cuts + 1 - k));
				inside[i].push_back(split.vertex);
				made.vertices.push_back(split.vertex);
				made.along.push_back(split.edge);
				rest = split.edge;
				at = split.vertex;
			}
			for (int k = 0; k < how.cuts; ++k)
				mesh.SetPosition(inside[i][k], rounds[i].At((k + 1.0) / (how.cuts + 1)));
		}

		const auto before = mesh.EdgeEnd();
		auto side = sides.begin();
		for (std::size_t i = 0; i < faces.size(); ++i)
		{
			Indices corners;
			std::vector<Indices> points;
			for (std::size_t k = 0; k < sizes[i]; ++k, ++side)
			{
				corners.push_back(side->corner);
				auto& added = points.emplace_back();
				if (side->cut == None)
					continue;
				added = inside[side->cut];
				if (starts[side->cut] != side->corner)
					std::ranges::reverse(added);
			}
			FaceDivider(mesh, faces[i], std::move(corners), std::move(points), how).Divide(made);
		}
		for (auto e = before; e < mesh.EdgeEnd(); ++e)
		{
			if (mesh.HasEdge(e))
				made.across.push_back(e);
		}
		return made;
	}

	EdgeRing RingOf(const EditMesh& mesh, Index e)
	{
		EdgeRing ring;
		ring.edges = mesh.WalkEdgeRing(e, &ring.faces, true);
		return ring;
	}

	std::vector<std::pair<Vector3d, Vector3d>> LinesAcross(const EditMesh& mesh, const EdgeRing& ring, int cuts, double smoothness)
	{
		std::vector<std::pair<Vector3d, Vector3d>> lines;
		if (ring.edges.empty())
			return lines;
		auto points = [&](Index e, Index a) {
			const RoundEdge edge(mesh, a, mesh.OtherVertex(e, a), smoothness);
			std::vector<Vector3d> at;
			for (int k = 1; k <= cuts; ++k)
				at.push_back(edge.At(static_cast<double>(k) / (cuts + 1)));
			return at;
		};
		auto from = mesh.EdgeVertex(ring.edges[0], 0);
		auto before = points(ring.edges[0], from);
		if (ring.faces.empty())
		{
			for (const auto& at : before)
				lines.push_back({at, at});
			return lines;
		}
		for (std::size_t i = 0; i < ring.faces.size(); ++i)
		{
			const auto next = ring.edges[(i + 1) % ring.edges.size()];
			for (const auto l : mesh.FaceLoops(ring.faces[i]))
			{
				if (mesh.LoopEdge(l) != next)
					continue;
				// the end that's on the same side of the quad
				const auto a = mesh.LoopVertex(l), b = mesh.LoopVertex(mesh.NextLoop(l));
				from = mesh.LoopVertex(mesh.PreviousLoop(l)) == from ? a : b;
				break;
			}
			auto after = points(next, from);
			for (int k = 0; k < cuts; ++k)
				lines.push_back({before[k], after[k]});
			before = std::move(after);
		}
		return lines;
	}

	Subdivided CutRing(EditMesh& mesh, const EdgeRing& ring, int cuts, double smoothness)
	{
		return Subdivide(mesh, ring.edges, {.cuts = cuts, .smoothness = smoothness});
	}

	Moves Moves::To(const EditMesh& mesh, std::vector<std::pair<Index, Vector3d>> positions)
	{
		Moves moves;
		moves.positions = std::move(positions);
		for (const auto& [v, to] : moves.positions)
		{
			const auto at = mesh.Position(v);
			if (to == at)
				continue;
			const auto way = math::Normalized(to - at);
			// its corner in the face it goes over
			Index over = None;
			double best = 1e9;
			for (const auto l : mesh.VertexLoops(v))
			{
				const auto f = mesh.LoopFace(l);
				if (!HasUvs(mesh, f))
					continue;
				const auto normal = mesh.FaceNormal(f);
				if (normal == Vector3d())
					continue;
				const auto x = math::Normalized(mesh.Position(mesh.LoopVertex(mesh.NextLoop(l))) - at), y = math::Cross(x, normal);
				auto turned = [&](const Vector3d& along) {
					const double angle = std::atan2(math::Dot(along, y), math::Dot(along, x));
					return angle < -1e-9 ? angle + 2.0 * std::numbers::pi : angle;
				};
				const double wide = turned(mesh.Position(mesh.LoopVertex(mesh.PreviousLoop(l))) - at), angle = turned(way);
				const double beside = angle <= wide ? 0.0 : std::min(angle - wide, 2.0 * std::numbers::pi - angle);
				const double off = beside + std::abs(std::asin(std::clamp(math::Dot(way, normal), -1.0, 1.0)));
				if (off < best - 1e-9)
				{
					best = off;
					over = l;
				}
			}
			if (over == None)
				continue;
			const auto uv = mesh.UvAt(mesh.LoopFace(over), to);
			for (const auto l : mesh.VertexLoops(v))
			{
				const auto f = mesh.LoopFace(l);
				if (!HasUvs(mesh, f))
					continue;
				const bool joined = Same(mesh.Uv(l), mesh.Uv(over)) && mesh.Material(f) == mesh.Material(mesh.LoopFace(over));
				moves.uvs.push_back({l, joined ? uv : mesh.UvAt(f, to)});
			}
		}
		return moves;
	}

	void Moves::Apply(EditMesh& mesh) const
	{
		for (const auto& [v, to] : positions)
			mesh.SetPosition(v, to);
		for (const auto& [l, uv] : uvs)
			mesh.SetUv(l, uv);
	}

	void Moves::Apply(MeshData& mesh) const
	{
		for (const auto& [v, to] : positions)
			mesh.positions.Set(v, {to.x, to.y, to.z});
		for (const auto& [c, uv] : uvs)
			mesh.SetUv(c, uv);
	}

	namespace
	{
		/// Edges in a row, with what's on either side of them
		struct Run
		{
			Indices edges;
			/// One more than the edges, or as many when it's closed
			Indices vertices;
			bool closed = false;
			/// Each edge's loop on a side, None for nothing there
			std::array<Indices, 2> loops;
			/// The edges a vertex has on a side, between the last edge and the next one
			std::vector<std::array<Indices, 2>> beside;
			/// Its corner when both edges are the same face's
			std::vector<std::array<Index, 2>> corners;
		};

		struct Turned
		{
			/// Where it got to, None when something ended it
			Index loop = None;
			Indices beside;
			Index corner = None;
		};

		// The loop of a face's other edge at a vertex
		Index OtherAt(const EditMesh& mesh, Index l, Index v) { return mesh.LoopVertex(l) == v ? mesh.PreviousLoop(l) : mesh.NextLoop(l); }
		// The face's own corner there
		Index CornerAt(const EditMesh& mesh, Index l, Index v) { return mesh.LoopVertex(l) == v ? l : mesh.NextLoop(l); }

		// From an edge's loop round a vertex to another edge, or with None over a single face
		Turned TurnTo(const EditMesh& mesh, Index l, Index v, Index to)
		{
			Turned turned;
			const auto start = mesh.LoopEdge(l);
			for (;;)
			{
				const auto other = OtherAt(mesh, l, v);
				const auto e = mesh.LoopEdge(other);
				if (e == to)
				{
					turned.loop = other;
					if (turned.beside.empty())
						turned.corner = CornerAt(mesh, l, v);
					return turned;
				}
				if (e == start)
					return turned;
				turned.beside.push_back(e);
				if (to == None || !mesh.IsManifold(e))
					return turned;
				l = mesh.RadialLoop(other);
			}
		}

		// The other loop of an edge with up to two
		Index OtherLoop(const EditMesh& mesh, Index e, Index l)
		{
			const auto first = mesh.EdgeLoop(e), second = mesh.RadialLoop(first);
			return first != l ? first : second != l ? second : None;
		}

		void FindSides(const EditMesh& mesh, Run& run)
		{
			const auto count = run.edges.size();
			run.beside.resize(run.vertices.size());
			run.corners.resize(run.vertices.size(), {None, None});
			for (auto& loops : run.loops)
				loops.resize(count, None);
			// the first side's loops go along with it, when the faces agree
			auto pick = [&](Index e, Index v) {
				const auto first = mesh.EdgeLoop(e);
				std::array<Index, 2> loops{first, OtherLoop(mesh, e, first)};
				if (mesh.LoopVertex(first) != v)
					std::swap(loops[0], loops[1]);
				return loops;
			};
			const auto first = pick(run.edges[0], run.vertices[0]);
			for (std::size_t s = 0; s < 2; ++s)
			{
				run.loops[s][0] = first[s];
				if (!run.closed && first[s] != None)
					run.beside[0][s] = TurnTo(mesh, first[s], run.vertices[0], None).beside;
			}
			for (std::size_t i = 1; i <= count; ++i)
			{
				const auto place = i % run.vertices.size();
				const auto v = run.vertices[place];
				if (i == count && !run.closed)
				{
					for (std::size_t s = 0; s < 2; ++s)
					{
						if (run.loops[s][i - 1] != None)
							run.beside[place][s] = TurnTo(mesh, run.loops[s][i - 1], v, None).beside;
					}
					return;
				}
				const auto e = run.edges[i % count];
				std::array<Index, 2> reached{None, None};
				for (std::size_t s = 0; s < 2; ++s)
				{
					if (run.loops[s][i - 1] == None)
						continue;
					auto turned = TurnTo(mesh, run.loops[s][i - 1], v, e);
					reached[s] = turned.loop;
					run.beside[place][s] = std::move(turned.beside);
					run.corners[place][s] = turned.corner;
				}
				const auto got = reached;
				if (reached[0] == None && reached[1] == None)
					reached = pick(e, v);
				else if (reached[0] == None || reached[1] == None)
					reached[reached[0] != None] = OtherLoop(mesh, e, reached[reached[0] == None]);
				for (std::size_t s = 0; s < 2; ++s)
				{
					// from the next edge back to what ended it
					if (got[s] == None && reached[s] != None)
					{
						const auto back = TurnTo(mesh, reached[s], v, run.edges[i - 1]).beside;
						run.beside[place][s].insert(run.beside[place][s].end(), back.begin(), back.end());
					}
					if (i < count)
						run.loops[s][i] = reached[s];
				}
			}
		}

		// Nullopt when a vertex has more than two of them
		std::optional<std::vector<Run>> RunsOf(const EditMesh& mesh, std::span<const Index> edges)
		{
			std::map<Index, Indices> at;
			for (const auto e : edges)
			{
				if (!mesh.HasEdge(e) || mesh.IsWire(e) || mesh.EdgeFaceCount(e, 3) > 2)
					return std::nullopt;
				for (int end = 0; end < 2; ++end)
				{
					auto& here = at[mesh.EdgeVertex(e, end)];
					if (std::ranges::find(here, e) == here.end())
						here.push_back(e);
					if (here.size() > 2)
						return std::nullopt;
				}
			}
			std::vector<Run> runs;
			std::unordered_set<Index> done;
			auto walk = [&](Index v, bool closed) {
				auto& run = runs.emplace_back();
				run.closed = closed;
				run.vertices.push_back(v);
				for (auto e = at[v][0]; done.insert(e).second;)
				{
					run.edges.push_back(e);
					v = mesh.OtherVertex(e, v);
					if (closed && v == run.vertices[0])
						break;
					run.vertices.push_back(v);
					const auto& here = at[v];
					if (here.size() < 2)
						break;
					e = here[here[0] == e];
				}
				FindSides(mesh, run);
			};
			for (const auto& [v, here] : at)
			{
				if (here.size() == 1 && !done.contains(here[0]))
					walk(v, false);
			}
			for (const auto& [v, here] : at)
			{
				if (!done.contains(here[0]))
					walk(v, true);
			}
			return runs;
		}

		// Straight across a face from a corner
		Vector3d Across(const EditMesh& mesh, Index corner)
		{
			const auto f = mesh.LoopFace(corner);
			if (mesh.FaceSize(f) == 4)
				return mesh.Position(mesh.LoopVertex(mesh.NextLoop(mesh.NextLoop(corner))));
			const auto v = mesh.LoopVertex(corner);
			const auto at = mesh.Position(v), before = mesh.Position(mesh.LoopVertex(mesh.PreviousLoop(corner))), after = mesh.Position(mesh.LoopVertex(mesh.NextLoop(corner)));
			const auto along = math::Normalized(after - at) - math::Normalized(before - at);
			// the inside is right of the way round
			const auto inward = math::Normalized(math::Cross(along, mesh.FaceNormal(f)));
			const FlatFace flat(mesh, f);
			const auto from = flat.On(at);
			const FlatFace::Point way{math::Dot(inward, flat.right), math::Dot(inward, flat.up)};
			double nearest = 1e300;
			for (std::size_t i = 0; i < flat.outline.size(); ++i)
			{
				const auto k = (i + 1) % flat.outline.size();
				if (flat.vertices[i] == v || flat.vertices[k] == v)
					continue;
				const auto &a = flat.outline[i], &b = flat.outline[k];
				const double x = b.x - a.x, y = b.y - a.y, facing = way.x * y - way.y * x;
				if (facing == 0.0)
					continue;
				const double t = ((a.x - from.x) * y - (a.y - from.y) * x) / facing, s = ((a.x - from.x) * way.y - (a.y - from.y) * way.x) / facing;
				if (t > 0.0 && s >= 0.0 && s <= 1.0)
					nearest = std::min(nearest, t);
			}
			return nearest < 1e300 ? at + inward * nearest : (before + after) * 0.5;
		}
	}

	EdgeSlide EdgeSlide::Of(const EditMesh& mesh, std::span<const Index> edges)
	{
		EdgeSlide slide;
		const auto runs = RunsOf(mesh, edges);
		if (!runs)
			return slide;
		for (const auto& run : *runs)
		{
			for (std::size_t i = 0; i < run.vertices.size(); ++i)
			{
				const auto v = run.vertices[i];
				Vertex vertex{v, mesh.Position(v), {}, slide.runs};
				for (std::size_t s = 0; s < 2; ++s)
				{
					if (run.corners[i][s] != None)
					{
						vertex.sides[s] = Across(mesh, run.corners[i][s]) - vertex.from;
						continue;
					}
					// of several the one in the middle
					Vector3d middle;
					for (const auto e : run.beside[i][s])
						middle += math::Normalized(mesh.Position(mesh.OtherVertex(e, v)) - vertex.from);
					double best = -1e300;
					for (const auto e : run.beside[i][s])
					{
						const auto along = mesh.Position(mesh.OtherVertex(e, v)) - vertex.from;
						if (const double facing = math::Dot(math::Normalized(along), middle); facing > best + 1e-9)
						{
							best = facing;
							vertex.sides[s] = along;
						}
					}
				}
				slide.vertices.push_back(vertex);
			}
			++slide.runs;
		}
		return slide;
	}

	EdgeSlide EdgeSlide::Along(const EditMesh& mesh, std::span<const Index> vertices)
	{
		EdgeSlide slide;
		for (const auto v : vertices)
		{
			if (mesh.VertexEdgeCount(v, 3) != 2)
				continue;
			Vertex vertex{v, mesh.Position(v), {}, 0};
			int side = 0;
			for (const auto e : mesh.VertexEdges(v))
				vertex.sides[side++] = mesh.Position(mesh.OtherVertex(e, v)) - vertex.from;
			if (!slide.vertices.empty() && math::Dot(vertex.sides[0], slide.vertices[0].sides[0]) < 0.0)
				std::swap(vertex.sides[0], vertex.sides[1]);
			slide.vertices.push_back(vertex);
			slide.runs = 1;
		}
		return slide;
	}

	void EdgeSlide::Turn(Index run)
	{
		for (auto& vertex : vertices)
		{
			if (vertex.run == run)
				std::swap(vertex.sides[0], vertex.sides[1]);
		}
	}

	std::vector<std::pair<Index, Vector3d>> EdgeSlide::At(const SlideHow& how, std::size_t active) const
	{
		std::vector<std::pair<Index, Vector3d>> moved;
		if (vertices.empty())
			return moved;
		const double factor = how.clamp || how.even ? std::clamp(how.factor, -1.0, 1.0) : how.factor;
		auto length = [](const Vertex& vertex) { return math::Distance(vertex.sides[0], vertex.sides[1]); };
		const double reached = length(vertices[std::min(active, vertices.size() - 1)]) * ((how.flipped ? factor : -factor) + 1.0) * 0.5;
		for (const auto& vertex : vertices)
		{
			Vector3d by;
			if (how.even)
			{
				if (const double all = length(vertex); all > 0.0)
				{
					// from one side over where it was to the other
					const auto &a = vertex.sides[how.flipped], &b = vertex.sides[!how.flipped];
					const double t = std::min(all, reached) / all, middle = std::clamp(math::Dot(-a, b - a) / (all * all), 0.0, 1.0);
					by = t < middle ? a * (1.0 - t / middle) : middle < 1.0 ? b * ((t - middle) / (1.0 - middle)) : Vector3d();
				}
			}
			else if (how.clamp)
				by = vertex.sides[factor < 0.0] * std::abs(factor);
			else
			{
				const auto side = vertex.sides[how.side] == Vector3d() ? !how.side : how.side;
				by = vertex.sides[side] * (side ? -factor : factor);
			}
			moved.push_back({vertex.vertex, vertex.from + by});
		}
		return moved;
	}

	VertexSlide VertexSlide::Of(const EditMesh& mesh, std::span<const Index> vertices)
	{
		VertexSlide slide;
		for (const auto v : vertices)
		{
			Vertex vertex{v, mesh.Position(v), {}, 0};
			for (const auto e : mesh.VertexEdges(v))
			{
				if (!mesh.EdgeHidden(e))
					vertex.to.push_back(mesh.Position(mesh.OtherVertex(e, v)));
			}
			if (!vertex.to.empty())
				slide.vertices.push_back(std::move(vertex));
		}
		return slide;
	}

	void VertexSlide::Pick(const Vector3d& way)
	{
		for (auto& vertex : vertices)
		{
			double best = -1e300;
			for (std::size_t i = 0; i < vertex.to.size(); ++i)
			{
				if (const double facing = math::Dot(math::Normalized(vertex.to[i] - vertex.from), way); facing > best)
				{
					best = facing;
					vertex.picked = i;
				}
			}
		}
	}

	std::vector<std::pair<Index, Vector3d>> VertexSlide::At(const SlideHow& how, std::size_t active) const
	{
		std::vector<std::pair<Index, Vector3d>> moved;
		if (vertices.empty())
			return moved;
		const double factor = how.clamp ? std::clamp(how.factor, 0.0, 1.0) : how.factor;
		auto length = [](const Vertex& vertex) { return math::Distance(vertex.from, vertex.to[vertex.picked]); };
		const double reached = length(vertices[std::min(active, vertices.size() - 1)]) * (how.flipped ? 1.0 - factor : factor);
		for (const auto& vertex : vertices)
		{
			double t = factor;
			if (how.even)
			{
				const double all = length(vertex);
				t = all > 0.0 ? reached / all : 0.0;
				if (how.clamp)
					t = std::min(t, 1.0);
				if (how.flipped)
					t = 1.0 - t;
			}
			moved.push_back({vertex.vertex, math::Lerp(vertex.from, vertex.to[vertex.picked], t)});
		}
		return moved;
	}

	Indices ConnectInFaces(EditMesh& mesh, std::span<const Index> vertices)
	{
		const std::unordered_set<Index> picked(vertices.begin(), vertices.end());
		Indices faces;
		for (const auto v : picked)
		{
			if (!mesh.HasVertex(v))
				continue;
			for (const auto f : mesh.VertexFaces(v))
			{
				if (!mesh.FaceHidden(f))
					faces.push_back(f);
			}
		}
		Tidy(faces);
		std::vector<FaceCut> cuts;
		for (const auto f : faces)
		{
			Indices here;
			for (const auto v : mesh.FaceVertices(f))
			{
				if (picked.contains(v))
					here.push_back(v);
			}
			for (std::size_t i = 0; i < (here.size() < 3 ? here.size() - 1 : here.size()); ++i)
				cuts.push_back({f, MeshPlace::Vertex(mesh, here[i]), MeshPlace::Vertex(mesh, here[(i + 1) % here.size()])});
		}
		return CutFaces(mesh, cuts);
	}

	namespace
	{
		/// Where a plane goes through a face, along the line it makes in it
		std::vector<CutPlace> PlacesOn(const EditMesh& mesh, Index f, const Plane& plane, double threshold)
		{
			std::vector<CutPlace> places;
			const auto way = math::Cross(mesh.FaceNormal(f), plane.normal);
			const auto origin = mesh.Position(mesh.LoopVertex(mesh.FaceLoop(f)));
			auto above = [&](Index v) {
				const double d = plane.Above(mesh.Position(v));
				return std::abs(d) <= threshold ? 0.0 : d;
			};
			auto add = [&](const MeshPlace& place) { places.push_back({math::Dot(place.at - origin, way), place}); };
			for (const auto l : mesh.FaceLoops(f))
			{
				const auto v = mesh.LoopVertex(l), e = mesh.LoopEdge(l);
				const double here = above(v), next = above(mesh.LoopVertex(mesh.NextLoop(l)));
				if (here == 0.0)
					add(MeshPlace::Vertex(mesh, v));
				else if (next != 0.0 && (here < 0.0) != (next < 0.0))
				{
					const double a = plane.Above(mesh.Position(mesh.EdgeVertex(e, 0))), b = plane.Above(mesh.Position(mesh.EdgeVertex(e, 1)));
					add(MeshPlace::Edge(mesh, e, a / (a - b)));
				}
			}
			return places;
		}

		// As near as numbers go this far from the middle of the map
		double Least(const Vector3d& at) { return 1e-9 + (std::abs(at.x) + std::abs(at.y) + std::abs(at.z)) * 1e-13; }
	}

	Indices ConnectPath(EditMesh& mesh, Index from, Index to)
	{
		if (from == to || !mesh.HasVertex(from) || !mesh.HasVertex(to))
			return {};
		const auto a = mesh.Position(from), b = mesh.Position(to);
		auto normal = math::Cross(b - a, mesh.VertexNormal(from) + mesh.VertexNormal(to));
		// straight through to the other side: along one of its edges first
		for (auto e = mesh.VertexEdge(from), first = e; e != None && math::Length(normal) <= math::Distance(a, b) * 1e-6;)
		{
			normal = math::Cross(b - a, math::Normalized(mesh.Position(mesh.OtherVertex(e, from)) - a));
			e = mesh.NextEdge(e, from);
			if (e == first)
				break;
		}
		if (math::Normalize(normal) == 0.0)
			return {};
		const Plane plane{normal, math::Dot(normal, a)};
		const double threshold = math::Distance(a, b) * 1e-7 + Least(a);

		// places by vertex, or by edge after those
		const std::uint64_t edgesFrom = mesh.VertexEnd();
		auto keyOf = [&](const MeshPlace& place) { return place.on == MeshPlace::On::Edge ? edgesFrom + place.index : place.index; };
		struct Reached
		{
			double cost = 1e300;
			std::uint64_t before = 0;
			std::optional<FaceCut> cut;
			MeshPlace place;
			bool done = false;
		};
		std::unordered_map<std::uint64_t, Reached> reached;
		std::unordered_map<Index, std::vector<FaceCut>> cutsOf;
		using Entry = std::pair<double, std::uint64_t>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<>> next;
		reached[from] = {0.0, from, std::nullopt, MeshPlace::Vertex(mesh, from)};
		next.push({0.0, from});
		while (!next.empty())
		{
			const auto [cost, key] = next.top();
			next.pop();
			if (std::exchange(reached[key].done, true))
				continue;
			if (key == to)
				break;
			const auto place = reached[key].place;
			auto reach = [&](const MeshPlace& other, const std::optional<FaceCut>& cut) {
				const double total = cost + math::Distance(place.at, other.at);
				auto& there = reached[keyOf(other)];
				if (total < there.cost && !there.done)
				{
					there = {total, key, cut, other};
					next.push({total, keyOf(other)});
				}
			};
			auto over = [&](Index f) {
				if (mesh.FaceHidden(f))
					return;
				const auto [found, added] = cutsOf.try_emplace(f);
				if (added)
					AddFaceCuts(mesh, f, PlacesOn(mesh, f, plane, threshold), found->second);
				for (const auto& cut : found->second)
				{
					if (keyOf(cut.from) == key)
						reach(cut.to, cut);
					else if (keyOf(cut.to) == key)
						reach(cut.from, cut);
				}
			};
			if (place.on == MeshPlace::On::Edge)
			{
				for (const auto f : mesh.EdgeFaces(place.index))
					over(f);
				continue;
			}
			for (const auto e : mesh.VertexEdges(place.index))
			{
				const auto v = mesh.OtherVertex(e, place.index);
				if (std::abs(plane.Above(mesh.Position(v))) <= threshold && !mesh.EdgeHidden(e))
					reach(MeshPlace::Vertex(mesh, v), std::nullopt);
			}
			for (const auto f : mesh.VertexFaces(place.index))
				over(f);
		}
		if (!reached.contains(to))
			return {};
		std::vector<FaceCut> cuts;
		for (std::uint64_t at = to; at != from; at = reached[at].before)
		{
			if (reached[at].cut)
				cuts.push_back(*reached[at].cut);
		}
		return CutFaces(mesh, cuts);
	}

	void DissolveVertices(EditMesh& mesh, std::span<const Index> vertices)
	{
		for (const auto v : vertices)
			mesh.DissolveVertex(v);
	}

	namespace
	{
		// A vertex that has two edges left, unless a triangle would go with it
		bool CanTakeOut(const EditMesh& mesh, Index v)
		{
			return mesh.HasVertex(v) && mesh.VertexEdgeCount(v, 3) == 2 && std::ranges::none_of(mesh.VertexFaces(v), [&](Index f) { return mesh.FaceSize(f) <= 3; });
		}

		/// Faces made one over edges between them, all those unions has together at once, or over one edge after another when
		/// they can't be
		void JoinOver(EditMesh& mesh, Unions& unions, const Indices& edges)
		{
			struct Group
			{
				Indices faces, edges;
			};
			std::vector<Group> groups;
			Indices placeOf(mesh.FaceEnd(), None);
			std::vector<bool> over(mesh.EdgeEnd()), in(mesh.FaceEnd());
			for (const auto e : edges)
			{
				over[e] = true;
				const auto l = mesh.EdgeLoop(e);
				const auto a = mesh.LoopFace(l), b = mesh.LoopFace(mesh.RadialLoop(l));
				auto& place = placeOf[unions.Of(a)];
				if (place == None)
				{
					place = static_cast<Index>(groups.size());
					groups.emplace_back();
				}
				groups[place].edges.push_back(e);
				for (const auto f : {a, b})
				{
					if (!in[f])
						groups[place].faces.push_back(f);
					in[f] = true;
				}
			}
			for (const auto& group : groups)
			{
				// no edge between two of them that stays
				const bool whole = std::ranges::all_of(group.faces, [&](Index f) {
					return std::ranges::all_of(mesh.FaceLoops(f), [&](Index l) {
						const auto e = mesh.LoopEdge(l), other = mesh.LoopFace(mesh.RadialLoop(l));
						return over[e] || !mesh.IsManifold(e) || !in[other] || unions.Of(other) != unions.Of(f);
					});
				});
				if (whole && !mesh.DissolveFaces(group.faces).empty())
					continue;
				for (const auto e : group.edges)
					mesh.JoinFaces(e);
			}
		}
	}

	void DissolveEdges(EditMesh& mesh, std::span<const Index> edges, bool vertices)
	{
		Unions unions(mesh.FaceEnd());
		Indices over, ends;
		// two triangles stay a quad
		std::unordered_set<Index> stay;
		for (const auto e : edges)
		{
			if (!mesh.HasEdge(e))
				continue;
			const auto a = mesh.EdgeVertex(e, 0), b = mesh.EdgeVertex(e, 1);
			ends.insert(ends.end(), {a, b});
			if (!mesh.IsManifold(e))
				continue;
			const auto l = mesh.EdgeLoop(e);
			const auto one = mesh.LoopFace(l), other = mesh.LoopFace(mesh.RadialLoop(l));
			unions.Join(one, other);
			over.push_back(e);
			if (mesh.FaceSize(one) == 3 && mesh.FaceSize(other) == 3)
				stay.insert({a, b});
		}
		Tidy(over);
		Tidy(ends);
		JoinOver(mesh, unions, over);
		if (!vertices)
			return;
		for (const auto v : ends)
		{
			if (!stay.contains(v) && CanTakeOut(mesh, v))
				mesh.JoinEdges(v);
		}
	}

	void DissolveLimited(EditMesh& mesh, std::span<const Index> faces, const DissolveHow& how)
	{
		std::vector<bool> in(mesh.FaceEnd());
		// by group, as long as their areas
		std::vector<Vector3d> normals(mesh.FaceEnd());
		Indices vertices;
		for (const auto f : faces)
		{
			if (!mesh.HasFace(f))
				continue;
			in[f] = true;
			normals[f] = mesh.FaceNormal(f) * mesh.FaceArea(f);
			for (const auto v : mesh.FaceVertices(f))
				vertices.push_back(v);
		}
		Tidy(vertices);
		auto angle = [](const Vector3d& a, const Vector3d& b) {
			return a == Vector3d() || b == Vector3d() ? 0.0 : std::atan2(math::Length(math::Cross(a, b)), math::Dot(a, b));
		};
		auto apart = [&](Index l, Index across) {
			const auto a = mesh.LoopFace(l), b = mesh.LoopFace(across);
			const bool uvs = HasUvs(mesh, a);
			if (how.materials && (mesh.Material(a) != mesh.Material(b) || uvs != HasUvs(mesh, b) || (!uvs && !(mesh.Mapping(a) == mesh.Mapping(b)))))
				return true;
			return how.uvs && uvs && HasUvs(mesh, b) && (!Same(mesh.Uv(l), mesh.Uv(mesh.NextLoop(across))) || !Same(mesh.Uv(mesh.NextLoop(l)), mesh.Uv(across)));
		};
		using Entry = std::pair<double, Index>;
		std::priority_queue<Entry, std::vector<Entry>, std::greater<>> next;
		for (const auto e : mesh.Edges())
		{
			if (!mesh.IsContinuous(e))
				continue;
			const auto l = mesh.EdgeLoop(e), across = mesh.RadialLoop(l);
			const auto a = mesh.LoopFace(l), b = mesh.LoopFace(across);
			if (!in[a] || !in[b] || apart(l, across))
				continue;
			if (const double between = angle(normals[a], normals[b]); between <= how.angle)
				next.push({between, e});
		}
		Unions unions(mesh.FaceEnd());
		Indices over;
		while (!next.empty())
		{
			const auto [cost, e] = next.top();
			next.pop();
			const auto l = mesh.EdgeLoop(e);
			const auto a = unions.Of(mesh.LoopFace(l)), b = unions.Of(mesh.LoopFace(mesh.RadialLoop(l)));
			if (a != b)
			{
				// the faces they're in by now
				if (const double now = angle(normals[a], normals[b]); now > cost + 1e-12)
				{
					if (now <= how.angle)
						next.push({now, e});
					continue;
				}
				const auto sum = normals[a] + normals[b];
				normals[unions.Join(a, b)] = sum;
			}
			over.push_back(e);
		}
		JoinOver(mesh, unions, over);

		for (const auto v : vertices)
		{
			if (!CanTakeOut(mesh, v))
				continue;
			const auto e = mesh.VertexEdge(v), other = mesh.NextEdge(e, v);
			const auto at = mesh.Position(v), a = mesh.Position(mesh.OtherVertex(e, v)), b = mesh.Position(mesh.OtherVertex(other, v));
			if (!how.boundaries && angle(at - a, b - at) > how.angle)
				continue;
			const double all = math::Distance(a, at) + math::Distance(at, b);
			// the texture may bend as much as the edge does
			const bool even = !how.uvs || std::ranges::all_of(mesh.VertexLoops(v), [&](Index l) {
				if (!HasUvs(mesh, mesh.LoopFace(l)))
					return true;
				const auto before = mesh.Uv(mesh.PreviousLoop(l)), after = mesh.Uv(mesh.NextLoop(l)), uv = mesh.Uv(l);
				const float t = all > 0.0 ? static_cast<float>(math::Distance(mesh.Position(mesh.LoopVertex(mesh.PreviousLoop(l))), at) / all) : 0.0f;
				const double off = std::hypot(std::lerp(before.u, after.u, t) - uv.u, std::lerp(before.v, after.v, t) - uv.v);
				return off <= 0.1 + std::hypot(after.u - before.u, after.v - before.v) * how.angle;
			});
			if (even)
				mesh.JoinEdges(v);
		}
	}

	Index Merge(EditMesh& mesh, std::span<const Index> vertices, const Vector3d& at, Index keep)
	{
		Indices all;
		std::ranges::copy_if(vertices, std::back_inserter(all), [&](Index v) { return mesh.HasVertex(v); });
		Tidy(all);
		if (all.empty())
			return None;
		if (!mesh.HasVertex(keep))
		{
			keep = all[0];
			std::vector<Weighted> weights;
			for (const auto v : all)
				weights.push_back({v, 1.0 / all.size()});
			mesh.MixVertex(keep, weights);
		}
		mesh.SetPosition(keep, at);
		std::vector<std::pair<Index, Index>> pairs;
		for (const auto v : all)
		{
			if (v != keep)
				pairs.push_back({v, keep});
		}
		mesh.Weld(pairs);
		return keep;
	}

	Indices Collapse(EditMesh& mesh, std::span<const Index> edges)
	{
		Unions unions(mesh.VertexEnd());
		Indices vertices;
		for (const auto e : edges)
		{
			if (!mesh.HasEdge(e))
				continue;
			const auto a = mesh.EdgeVertex(e, 0), b = mesh.EdgeVertex(e, 1);
			unions.Join(a, b);
			vertices.insert(vertices.end(), {a, b});
		}
		Tidy(vertices);
		std::map<Index, Indices> groups;
		for (const auto v : vertices)
			groups[unions.Of(v)].push_back(v);
		Indices left;
		std::vector<std::pair<Index, Index>> pairs;
		for (const auto& [keep, group] : groups)
		{
			std::vector<Weighted> weights;
			Vector3d middle;
			for (const auto v : group)
			{
				weights.push_back({v, 1.0 / group.size()});
				middle += mesh.Position(v) / static_cast<double>(group.size());
				if (v != keep)
					pairs.push_back({v, keep});
			}
			mesh.MixVertex(keep, weights);
			mesh.SetPosition(keep, middle);
			left.push_back(keep);
		}
		mesh.Weld(pairs);
		std::erase_if(left, [&](Index v) { return !mesh.HasVertex(v); });
		return left;
	}

	namespace
	{
		// A little way into a face from the middle of one of its edges
		Vector3d Beside(const EditMesh& mesh, Index l)
		{
			const auto middle = (mesh.Position(mesh.LoopVertex(l)) + mesh.Position(mesh.LoopVertex(mesh.NextLoop(l)))) * 0.5;
			return math::Lerp(middle, mesh.FaceCentre(mesh.LoopFace(l)), 0.1);
		}

		// The edge a rip goes on along past its end
		Index OnFrom(const EditMesh& mesh, Index e, Index v, const Pull& pull)
		{
			const auto count = std::ranges::count_if(mesh.VertexEdges(v), [&](Index at) { return !mesh.IsWire(at); });
			const auto one = mesh.EdgeLoop(e), other = mesh.RadialLoop(one);
			auto l = pull(Beside(mesh, one)) <= pull(Beside(mesh, other)) ? one : other;
			for (std::ptrdiff_t i = 0; i < (count == 3 ? 1 : count / 2); ++i)
			{
				l = OtherAt(mesh, l, v);
				if (!mesh.IsManifold(mesh.LoopEdge(l)))
					return None;
				l = mesh.RadialLoop(l);
			}
			return mesh.LoopEdge(l) == e ? None : mesh.LoopEdge(l);
		}

		Index RipVertex(EditMesh& mesh, Index v, const Pull& pull)
		{
			const auto count = mesh.VertexFaceCount(v);
			if (count < 2)
				return None;
			const auto at = mesh.Position(v);
			double shortest = 1e300;
			for (const auto e : mesh.VertexEdges(v))
				shortest = std::min(shortest, math::Distance(at, mesh.Position(mesh.OtherVertex(e, v))));
			auto towards = [&](const Vector3d& to) { return pull(at + math::Normalized(to - at) * (shortest * 0.5)); };
			Index best = None, borders = 0;
			double nearest = 1e300;
			for (const auto e : mesh.VertexEdges(v))
			{
				if (mesh.IsWire(e))
					continue;
				borders += mesh.IsBoundary(e);
				if (const double far = towards(mesh.Position(mesh.OtherVertex(e, v))); best == None || far < nearest)
				{
					nearest = far;
					best = e;
				}
			}
			Indices loops;
			if (borders > 2)
			{
				// faces that only meet at the vertex: the lot that's nearest
				for (const auto l : mesh.VertexLoops(v))
				{
					if (const double far = towards(mesh.FaceCentre(mesh.LoopFace(l))); loops.empty() || far < nearest)
					{
						nearest = far;
						loops = {l};
					}
				}
				for (std::size_t i = 0; i < loops.size(); ++i)
				{
					for (const auto e : {mesh.LoopEdge(loops[i]), mesh.LoopEdge(mesh.PreviousLoop(loops[i]))})
					{
						for (const auto l : mesh.EdgeLoops(e))
						{
							if (const auto corner = CornerAt(mesh, l, v); std::ranges::find(loops, corner) == loops.end())
								loops.push_back(corner);
						}
					}
				}
			}
			else if (mesh.IsBoundary(best) || count == 2)
				loops.push_back(CornerAt(mesh, mesh.EdgeLoop(best), v));
			else if (mesh.IsManifold(best))
			{
				for (const auto l : mesh.EdgeLoops(best))
					loops.push_back(CornerAt(mesh, l, v));
			}
			return mesh.DetachLoops(v, loops);
		}
	}

	Elements Rip(EditMesh& mesh, std::span<const Index> edges, std::span<const Index> vertices, const Pull& pull)
	{
		Elements pulled;
		if (edges.empty())
		{
			for (const auto v : vertices)
			{
				if (!mesh.HasVertex(v))
					continue;
				if (const auto added = RipVertex(mesh, v, pull); added != None)
					pulled.vertices.push_back(added);
			}
			return pulled;
		}
		Indices opened;
		std::ranges::copy_if(edges, std::back_inserter(opened), [&](Index e) { return mesh.HasEdge(e) && mesh.IsManifold(e); });
		Tidy(opened);
		// loops stay with their faces
		std::vector<std::array<Indices, 2>> sides;
		auto split = opened;
		if (const auto runs = RunsOf(mesh, opened))
		{
			for (const auto& run : *runs)
			{
				sides.push_back(run.loops);
				if (run.closed)
					continue;
				for (const auto& [e, v] : {std::pair{run.edges.front(), run.vertices.front()}, std::pair{run.edges.back(), run.vertices.back()}})
				{
					if (mesh.IsVertexBoundary(v))
						continue;
					if (const auto next = OnFrom(mesh, e, v, pull); next != None)
						split.push_back(next);
				}
			}
		}
		else
		{
			for (const auto e : opened)
				sides.push_back({Indices{mesh.EdgeLoop(e)}, Indices{mesh.RadialLoop(mesh.EdgeLoop(e))}});
		}
		const auto before = mesh.VertexCount();
		mesh.SplitEdges(split);
		if (mesh.VertexCount() == before)
			return pulled;
		for (const auto& side : sides)
		{
			std::array<double, 2> far{1e300, 1e300};
			for (std::size_t s = 0; s < 2; ++s)
			{
				for (const auto l : side[s])
				{
					if (l != None)
						far[s] = std::min(far[s], pull(Beside(mesh, l)));
				}
			}
			for (const auto l : side[far[1] < far[0]])
			{
				if (l == None)
					continue;
				pulled.edges.push_back(mesh.LoopEdge(l));
				pulled.vertices.insert(pulled.vertices.end(), {mesh.LoopVertex(l), mesh.LoopVertex(mesh.NextLoop(l))});
			}
		}
		Tidy(pulled.edges);
		Tidy(pulled.vertices);
		return pulled;
	}

	Index RotateEdge(EditMesh& mesh, Index e, bool counterclockwise)
	{
		if (!mesh.HasEdge(e) || !mesh.IsContinuous(e))
			return None;
		const auto l = mesh.EdgeLoop(e), across = mesh.RadialLoop(l);
		const auto first = mesh.LoopFace(l), second = mesh.LoopFace(across);
		auto after = [&](Index loop) { return mesh.LoopVertex(mesh.NextLoop(mesh.NextLoop(loop))); };
		auto before = [&](Index loop) { return mesh.LoopVertex(mesh.PreviousLoop(loop)); };
		const auto a = counterclockwise ? before(l) : after(l), b = counterclockwise ? before(across) : after(across);
		if (first == second || a == b || mesh.FindEdge(a, b) != None)
			return None;
		Indices others;
		for (const auto v : mesh.FaceVertices(second))
			others.push_back(v);
		const auto joined = mesh.JoinFaces(e);
		if (joined == None)
			return None;
		const auto split = mesh.SplitFace(mesh.FindLoop(joined, a), mesh.FindLoop(joined, b));
		if (split.edge == None)
			return None;
		// the one with more of what was the second's gets what that had
		auto had = [&](Index f) { return std::ranges::count_if(mesh.FaceVertices(f), [&](Index v) { return std::ranges::find(others, v) != others.end(); }); };
		if (had(split.face) >= had(joined))
			mesh.CopyFace(second, split.face);
		else
		{
			mesh.CopyFace(joined, split.face);
			mesh.CopyFace(second, joined);
		}
		return split.edge;
	}

	MeshData Extract(const MeshData& mesh, const Elements& what)
	{
		MeshData part;
		part.defaultMapping = mesh.defaultMapping;
		for (const auto& group : mesh.groups)
			part.groups.push_back({group.name, {}});
		std::unordered_map<Index, Index> vertices, edges;
		auto vertex = [&](Index v) {
			const auto [found, added] = vertices.try_emplace(v, part.VertexCount());
			if (added)
			{
				part.positions.push_back(mesh.positions[v]);
				if (!mesh.colours.empty())
					part.colours.push_back(mesh.colours[v]);
				if (!mesh.blends.empty())
					part.blends.push_back(mesh.blends[v]);
				if (!mesh.hiddenVertices.empty())
					part.hiddenVertices.push_back(mesh.hiddenVertices[v]);
				for (std::size_t g = 0; g < mesh.groups.size(); ++g)
				{
					if (!mesh.groups[g].weights.empty())
						part.groups[g].weights.push_back(mesh.groups[g].weights[v]);
				}
			}
			return found->second;
		};
		auto edge = [&](Index e) {
			const auto [found, added] = edges.try_emplace(e, part.EdgeCount());
			if (added)
			{
				const auto a = vertex(mesh.edges[e].a), b = vertex(mesh.edges[e].b);
				part.edges.push_back({std::min(a, b), std::max(a, b)});
			}
			return found->second;
		};
		auto faces = what.faces;
		Tidy(faces);
		std::map<Index, Index> materials;
		for (const auto f : faces)
			materials[mesh.Material(f)] = 0;
		for (auto& [from, to] : materials)
		{
			to = static_cast<Index>(part.materials.size());
			part.materials.push_back(from < mesh.materials.size() ? mesh.materials[from] : std::string());
		}
		if (part.materials.empty())
			part.materials = mesh.materials;
		for (const auto f : faces)
		{
			const auto to = part.FaceCount();
			part.faceFirst.push_back(part.CornerCount());
			part.faceSize.push_back(mesh.FaceSize(f));
			for (auto c = mesh.FaceStart(f), end = c + mesh.FaceSize(f); c < end; ++c)
			{
				part.cornerVerts.push_back(vertex(mesh.cornerVerts[c]));
				part.cornerEdges.push_back(edge(mesh.cornerEdges[c]));
				if (!mesh.uvs.empty())
					part.uvs.push_back(mesh.uvs[c]);
			}
			part.SetMaterial(to, materials[mesh.Material(f)]);
			part.SetMapping(to, mesh.Mapping(f));
			part.SetLightmapScale(to, mesh.LightmapScale(f));
			part.SetSmoothing(to, mesh.Smoothing(f));
			part.SetFaceHidden(to, mesh.FaceHidden(f));
		}
		for (const auto e : what.edges)
			edge(e);
		for (const auto v : what.vertices)
			vertex(v);
		return part;
	}
}

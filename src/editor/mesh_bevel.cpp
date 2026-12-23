#include "editor/mesh_bevel.h"

#include "editor/face_tools.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr std::uint32_t None = EditMesh::None;

		/// A profile's superellipse, 2 for a circle
		double PowerOf(double profile)
		{
			if (profile > 0.999)
				return 1000.0;
			if (profile < 0.001)
				return 0.0;
			return -std::numbers::ln2 / std::log(std::sqrt(profile));
		}

		/// Points of it at even steps, as how far they are from the corner towards each end
		std::vector<std::array<double, 2>> ProfileOf(double power, int segments)
		{
			// by the part of a quarter turn
			auto point = [&](double part) -> std::array<double, 2> {
				if (part <= 0.0)
					return {1.0, 0.0};
				if (part >= 1.0)
					return {0.0, 1.0};
				const double x = std::cos(part * std::numbers::pi * 0.5), y = std::sin(part * std::numbers::pi * 0.5);
				const double high = std::max(x, y), low = std::min(x, y);
				double size = 0.0;
				if (power > 100.0)
					size = 1.0 / high;
				else if (power > 0.05)
					size = std::pow(1.0 + std::pow(low / high, power), -1.0 / power) / high;
				return {1.0 - size * y, 1.0 - size * x};
			};
			constexpr std::size_t Fine = 512;
			std::vector<std::array<double, 2>> fine{point(0.0)}, points;
			std::vector<double> lengths{0.0};
			for (std::size_t i = 1; i <= Fine; ++i)
			{
				fine.push_back(point(static_cast<double>(i) / Fine));
				lengths.push_back(lengths.back() + std::hypot(fine[i][0] - fine[i - 1][0], fine[i][1] - fine[i - 1][1]));
			}
			std::size_t at = 0;
			for (int k = 0; k <= segments; ++k)
			{
				const double want = lengths.back() * k / segments;
				while (at + 2 < lengths.size() && lengths[at + 1] < want)
					++at;
				const double length = lengths[at + 1] - lengths[at], t = length > 0.0 ? std::clamp((want - lengths[at]) / length, 0.0, 1.0) : 0.0;
				// on the curve itself, but for what jumps at the ends
				if (power > 0.05)
					points.push_back(point((static_cast<double>(at) + t) / Fine));
				else
					points.push_back({fine[at][0] + (fine[at + 1][0] - fine[at][0]) * t, fine[at][1] + (fine[at + 1][1] - fine[at][1]) * t});
			}
			return points;
		}

		/// x for a x = b, each column of b, in b's place. a is symmetric with size rows
		void SolveSymmetric(std::vector<double>& a, std::vector<double>& b, std::size_t size, std::size_t columns)
		{
			for (std::size_t i = 0; i < size; ++i)
			{
				for (std::size_t j = 0; j <= i; ++j)
				{
					double sum = a[i * size + j];
					for (std::size_t k = 0; k < j; ++k)
						sum -= a[i * size + k] * a[j * size + k];
					a[i * size + j] = i == j ? std::sqrt(std::max(sum, 1.0e-12)) : sum / a[j * size + j];
				}
			}
			auto take = [&](std::size_t i, std::size_t k, double by) {
				if (by == 0.0)
					return;
				for (std::size_t c = 0; c < columns; ++c)
					b[i * columns + c] -= by * b[k * columns + c];
			};
			auto divide = [&](std::size_t i) {
				for (std::size_t c = 0; c < columns; ++c)
					b[i * columns + c] /= a[i * size + i];
			};
			for (std::size_t i = 0; i < size; ++i)
			{
				for (std::size_t k = 0; k < i; ++k)
					take(i, k, a[i * size + k]);
				divide(i);
			}
			for (std::size_t i = size; i-- > 0;)
			{
				for (std::size_t k = i + 1; k < size; ++k)
					take(i, k, a[k * size + i]);
				divide(i);
			}
		}
	}

	/// A corner with sides of as many segments each, as squares round its middle. Numbers are those of what's round it,
	/// a side after another, then those inside
	struct BevelGrid
	{
		std::uint32_t round = 0;
		std::uint32_t inside = 0;
		std::vector<std::vector<std::uint32_t>> faces;
		/// How much of each one round it goes into each one inside, evenly between them
		std::vector<double> even;
		/// The same with one more ring outside of it, going straight on from there
		std::vector<double> smooth;

		static std::shared_ptr<const BevelGrid> Of(int sides, int segments);

	private:
		void Lay(int sides, int segments);
		void Weigh(int segments);
	};

	std::shared_ptr<const BevelGrid> BevelGrid::Of(int sides, int segments)
	{
		static std::mutex mutex;
		static std::map<std::pair<int, int>, std::shared_ptr<const BevelGrid>> made;
		const std::scoped_lock lock(mutex);
		auto& grid = made[{sides, segments}];
		if (!grid)
		{
			auto fresh = std::make_shared<BevelGrid>();
			fresh->Lay(sides, segments);
			fresh->Weigh(segments);
			grid = std::move(fresh);
		}
		return grid;
	}

	void BevelGrid::Lay(int sides, int segments)
	{
		const int half = segments / 2;
		const bool middle = segments % 2 == 0;
		round = static_cast<std::uint32_t>(sides * segments);
		std::map<std::array<int, 3>, std::uint32_t> places;
		// a along a side from its corner, b along the one before it
		auto number = [&](int side, int a, int b) -> std::uint32_t {
			side %= sides;
			const int before = (side + sides - 1) % sides;
			if (b == 0)
				return static_cast<std::uint32_t>(side * segments + a);
			if (a == 0)
				return static_cast<std::uint32_t>(before * segments + segments - b);
			std::array<int, 3> place{side, a, b};
			if (middle && a == half && b == half)
				place = {0, half, half};
			// the line to the middle is the next one's too
			else if (middle && b == half)
				place = {before, half, a};
			return places.insert({place, round + static_cast<std::uint32_t>(places.size())}).first->second;
		};
		for (int side = 0; side < sides; ++side)
		{
			for (int a = 0; a < half; ++a)
			{
				for (int b = 0; b < half; ++b)
					faces.push_back({number(side, a, b), number(side, a + 1, b), number(side, a + 1, b + 1), number(side, a, b + 1)});
			}
			for (int b = 0; !middle && b < half; ++b)
				faces.push_back({number(side, half, b), number(side + 1, b, half), number(side + 1, b + 1, half), number(side, half, b + 1)});
		}
		if (!middle)
		{
			std::vector<std::uint32_t> face;
			for (int side = 0; side < sides; ++side)
				face.push_back(number(side, half, half));
			faces.push_back(std::move(face));
		}
		inside = static_cast<std::uint32_t>(places.size());
	}

	void BevelGrid::Weigh(int segments)
	{
		if (!inside)
			return;
		const std::uint32_t all = round + inside;
		const std::size_t size = inside, known = std::size_t(round) * 2;
		std::vector<std::vector<std::uint32_t>> beside(all);
		for (const auto& face : faces)
		{
			for (std::size_t i = 0; i < face.size(); ++i)
			{
				const auto a = face[i], b = face[(i + 1) % face.size()];
				if (std::ranges::find(beside[a], b) != beside[a].end())
					continue;
				beside[a].push_back(b);
				beside[b].push_back(a);
			}
		}
		std::vector<double> a(size * size);
		even.assign(size * round, 0.0);
		for (std::uint32_t i = 0; i < inside; ++i)
		{
			a[i * size + i] = static_cast<double>(beside[round + i].size());
			for (const auto j : beside[round + i])
			{
				if (j >= round)
					a[i * size + j - round] -= 1.0;
				else
					even[i * std::size_t(round) + j] += 1.0;
			}
		}
		SolveSymmetric(a, even, size, round);

		// bent as little as can be, everywhere but at the corners
		a.assign(size * size, 0.0);
		smooth.assign(size * known, 0.0);
		std::vector<std::pair<std::uint32_t, double>> row;
		for (std::uint32_t i = 0; i < all; ++i)
		{
			if (i < round && i % static_cast<std::uint32_t>(segments) == 0)
				continue;
			row.clear();
			for (const auto j : beside[i])
				row.push_back({j, 1.0});
			if (i < round)
				row.push_back({all + i, 1.0});
			row.push_back({i, -static_cast<double>(row.size())});
			for (const auto& [p, x] : row)
			{
				if (p < round || p >= all)
					continue;
				for (const auto& [q, y] : row)
				{
					if (q >= round && q < all)
						a[(p - round) * size + q - round] += x * y;
					else
						smooth[(p - round) * known + (q < round ? q : q - inside)] -= x * y;
				}
			}
		}
		SolveSymmetric(a, smooth, size, known);
	}

	struct Bevel::Plans
	{
		std::vector<std::uint32_t> cutOf;
		/// What a face's corner becomes, from the edge before it to the one after
		std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> corners;
		/// New vertices on edges that stay, by the edge and its vertex they're next to
		std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> onEdges;
		std::unordered_map<std::uint32_t, std::uint32_t> copyOf;
	};

	struct Bevel::Draft
	{
		/// The vertex, among the points
		static constexpr std::uint32_t Itself = None;

		struct Line
		{
			std::vector<std::uint32_t> points;
			/// Which of them only other faces have
			std::vector<std::uint8_t> extra;
			/// Along the edge it's across, or zero
			Vector3d edge;
			std::uint32_t cut = None;
		};
		struct Side
		{
			std::uint32_t line = 0;
			bool back = false;
		};
		struct Hole
		{
			std::vector<Side> sides;
			/// The vertex is still there and closes it
			bool kept = false;
			std::vector<std::uint32_t> copies;
			/// Ways of what's in it
			std::vector<Vector3d> inside = {};
		};
		/// Each point's way from the vertex, for an amount of 1
		std::vector<Vector3d> ways;
		std::vector<Line> lines;
		std::vector<Hole> holes;
		/// A face's corner and its points, from the edge before it to the one after
		std::vector<std::pair<std::uint32_t, std::vector<std::uint32_t>>> corners;
		std::map<std::uint32_t, std::uint32_t> onEdges;
		/// Their vertices once they're in the mesh, or when they were already
		std::map<std::uint32_t, std::uint32_t> vertices;

		std::uint32_t Add(const Vector3d& way)
		{
			ways.push_back(way);
			return static_cast<std::uint32_t>(ways.size() - 1);
		}
		Vector3d WayOf(std::uint32_t point) const { return point == Itself ? Vector3d() : ways[point]; }
		std::uint32_t First(const Side& side) const { return side.back ? lines[side.line].points.back() : lines[side.line].points.front(); }
		std::uint32_t Last(const Side& side) const { return First({side.line, !side.back}); }
		/// Without the extra ones
		std::vector<std::uint32_t> PointsOf(const Side& side) const
		{
			const auto& line = lines[side.line];
			std::vector<std::uint32_t> points;
			for (std::size_t i = 0; i < line.points.size(); ++i)
			{
				if (!line.extra[i])
					points.push_back(line.points[i]);
			}
			if (side.back)
				std::ranges::reverse(points);
			return points;
		}
		/// The ways round a hole
		std::vector<Vector3d> Around(const Hole& hole) const
		{
			std::vector<Vector3d> around;
			for (const auto& side : hole.sides)
			{
				const auto points = PointsOf(side);
				for (const auto point : std::span(points).first(points.size() - 1))
					around.push_back(ways[point]);
			}
			if (hole.kept)
				around.insert(around.end(), {ways[Last(hole.sides.back())], Vector3d()});
			return around;
		}
		/// Bent towards corner by a profile
		std::uint32_t AddLine(std::uint32_t from, std::uint32_t to, const Vector3d& corner, std::span<const std::array<double, 2>> profile)
		{
			Line line;
			line.points.push_back(from);
			for (std::size_t k = 1; k + 1 < profile.size(); ++k)
				line.points.push_back(Add(corner + (ways[from] - corner) * profile[k][0] + (ways[to] - corner) * profile[k][1]));
			line.points.push_back(to);
			line.extra.assign(line.points.size(), 0);
			lines.push_back(std::move(line));
			return static_cast<std::uint32_t>(lines.size() - 1);
		}
	};

	Bevel::Bevel(EditMesh mesh, const Options& options) : mesh_(std::move(mesh)), options_(options), power_(PowerOf(options.profile)), firstNew_(mesh_.FaceEnd())
	{
		options_.segments = std::clamp(options_.segments, 1, MostSegments);
		full_ = ProfileOf(power_, options_.segments);
		blunt_ = ProfileOf(std::min(power_, 12.0), options_.segments);
		for (int k = 0; k <= options_.segments; ++k)
			flat_.push_back({1.0 - static_cast<double>(k) / options_.segments, static_cast<double>(k) / options_.segments});
		Plans plans;
		std::vector<std::uint32_t> touched;
		if (options_.vertices)
		{
			for (const auto v : mesh_.Vertices())
			{
				if (mesh_.VertexSelected(v) && !mesh_.VertexHidden(v))
					touched.push_back(v);
			}
		}
		else
		{
			plans.cutOf.assign(mesh_.EdgeEnd(), None);
			for (const auto e : mesh_.Edges())
			{
				if (!mesh_.EdgeSelected(e) || mesh_.EdgeHidden(e) || !mesh_.IsContinuous(e))
					continue;
				const auto l = mesh_.EdgeLoop(e), m = mesh_.RadialLoop(l);
				const auto f = mesh_.LoopFace(l), g = mesh_.LoopFace(m);
				const auto a = mesh_.LoopVertex(l), b = mesh_.LoopVertex(m);
				if (mesh_.FaceNormal(f) == Vector3d() || mesh_.FaceNormal(g) == Vector3d() || mesh_.Position(a) == mesh_.Position(b))
					continue;
				plans.cutOf[e] = static_cast<std::uint32_t>(cuts_.size());
				Cut cut{{CopyOf(f, plans), CopyOf(g, plans)}, {a, b}, mesh_.EdgeFaceAngle(e).value_or(0.0), {}, {}};
				cut.ends[0].assign(static_cast<std::size_t>(options_.segments) + 1, a);
				cut.ends[1].assign(static_cast<std::size_t>(options_.segments) + 1, b);
				cuts_.push_back(std::move(cut));
				touched.insert(touched.end(), {a, b});
			}
			std::ranges::sort(touched);
			touched.erase(std::ranges::unique(touched).begin(), touched.end());
		}

		for (const auto v : touched)
		{
			std::vector<std::uint32_t> left;
			for (const auto l : mesh_.VertexLoops(v))
				left.push_back(l);
			// each part of the faces round it, open ones from their first edge
			for (const bool closed : {false, true})
			{
				while (true)
				{
					const auto start = std::ranges::find_if(left, [&](std::uint32_t l) { return closed || !mesh_.IsContinuous(mesh_.LoopEdge(l)); });
					if (start == left.end())
						break;
					std::vector<std::uint32_t> fan{*start};
					left.erase(start);
					while (true)
					{
						const auto l = mesh_.PreviousLoop(fan.back());
						if (!mesh_.IsContinuous(mesh_.LoopEdge(l)))
							break;
						const auto next = std::ranges::find(left, mesh_.RadialLoop(l));
						if (next == left.end())
							break;
						fan.push_back(*next);
						left.erase(next);
					}
					if (options_.vertices)
						CutVertex(v, fan, plans);
					else
						CutEdges(v, std::move(fan), closed, plans);
				}
			}
		}
		if (!moved_.empty())
			Rebuild(plans, touched);
	}

	std::uint32_t Bevel::CopyOf(std::uint32_t f, Plans& plans)
	{
		const auto [found, added] = plans.copyOf.insert({f, static_cast<std::uint32_t>(copies_.size())});
		if (added)
			copies_.push_back(FaceCopy::Of(mesh_, f));
		return found->second;
	}

	std::uint32_t Bevel::AddMoved(std::uint32_t v, const Vector3d& way)
	{
		const auto at = mesh_.Position(v);
		const auto vertex = mesh_.AddVertex(at, v);
		movedAt_[vertex] = static_cast<std::uint32_t>(moved_.size());
		moved_.push_back({vertex, at, way});
		return vertex;
	}

	std::uint32_t Bevel::AddFace(std::span<const std::uint32_t> vertices, std::uint32_t like)
	{
		std::vector<std::uint32_t> all;
		for (std::size_t i = 0; i < vertices.size(); ++i)
		{
			const auto a = vertices[i], b = vertices[(i + 1) % vertices.size()];
			if (a == b)
				continue;
			all.push_back(a);
			if (const auto found = between_.find({a, b}); found != between_.end())
				all.insert(all.end(), found->second.begin(), found->second.end());
			else if (const auto back = between_.find({b, a}); back != between_.end())
				all.insert(all.end(), back->second.rbegin(), back->second.rend());
		}
		return mesh_.AddFace(all, like);
	}

	// Round a vertex

	double Bevel::FarOf(std::uint32_t cut) const
	{
		// at most 20 times as far on nearly flat and folded edges
		const double half = std::abs(cuts_[cut].bend) * 0.5;
		if (options_.kind == Width::Width)
			return 0.5 / std::max(std::cos(half), 0.05);
		if (options_.kind == Width::Depth)
			return half < 0.01 ? 1.0 : 1.0 / std::max(std::sin(half), 0.05);
		return 1.0;
	}

	void Bevel::CutEdges(std::uint32_t v, std::vector<std::uint32_t> corners, bool closed, Plans& plans, bool even)
	{
		// the edge between a corner and the next one round the vertex is the one before it in its face
		auto past = [&](std::uint32_t l) { return mesh_.PreviousLoop(l); };
		auto cutAt = [&](std::uint32_t l) { return plans.cutOf[mesh_.LoopEdge(l)]; };
		const auto at = mesh_.Position(v);
		auto wayOf = [&](std::uint32_t l) { return mesh_.Position(mesh_.OtherVertex(mesh_.LoopEdge(l), v)) - at; };
		std::vector<std::size_t> cut;
		auto count = [&] {
			cut.clear();
			for (std::size_t i = 0; i < corners.size(); ++i)
			{
				if (cutAt(past(corners[i])) != None)
					cut.push_back(i);
			}
		};
		count();
		if (cut.empty())
			return;
		if (closed)
		{
			// starting after one
			std::ranges::rotate(corners, corners.begin() + static_cast<std::ptrdiff_t>((cut[0] + 1) % corners.size()));
			count();
		}
		const std::size_t cuts = cut.size();
		const bool percent = options_.kind == Width::Percent && !even;
		double evenly = 0.0;
		if (options_.kind == Width::Percent)
		{
			for (const auto l : corners)
				evenly = evenly > 0.0 ? std::min(evenly, Length(wayOf(l)) * 0.01) : Length(wayOf(l)) * 0.01;
		}
		else
		{
			for (const auto i : cut)
				evenly += FarOf(cutAt(past(corners[i]))) / static_cast<double>(cuts);
		}
		auto farOf = [&](std::uint32_t l) { return even ? evenly : FarOf(cutAt(l)); };
		constexpr auto Itself = Draft::Itself;
		Draft draft;
		// false when it has to be looked at whether it fits
		const bool gentle = IsGentle(corners);
		bool sure = (cuts < 4 || gentle) && (options_.kind == Width::Offset || cuts == 1);

		// where a cut ends in a corner beside it, on the corner's other edge when that isn't nearly in line.
		// out: the cut is on the edge after the corner
		struct End
		{
			std::uint32_t point = 0;
			bool slides = false;
			bool boundary = false;
		};
		auto end = [&](std::uint32_t l, bool out) {
			const auto along = out ? l : past(l), other = out ? past(l) : l;
			const auto edge = mesh_.LoopEdge(other);
			const auto inward = Inward(mesh_, along), way = wayOf(other), unit = Normalized(way);
			const double facing = Dot(unit, inward), far = farOf(along);
			const auto cutWay = Normalized(wayOf(along));
			const bool sharp = Dot(unit, cutWay) > 0.0;
			End made;
			made.boundary = mesh_.IsBoundary(edge);
			made.slides = facing > (sharp ? 0.02 : 0.3) && !draft.onEdges.contains(edge) && !plans.onEdges.contains({edge, v});
			std::vector<std::uint32_t> points;
			if (made.slides)
			{
				made.point = draft.Add(percent ? way * 0.01 : unit * (far / facing));
				points = {made.point};
				if (!made.boundary)
					draft.onEdges[edge] = made.point;
			}
			else
			{
				// square to it, or halfway to the other edge when that's nearer
				const auto free = sharp ? Normalized(unit + cutWay) : inward;
				made.point = draft.Add(free * (percent ? Length(wayOf(along)) * 0.005 : far / std::max(Dot(free, inward), 0.01)));
				points = out ? std::vector{Itself, made.point} : std::vector{made.point, Itself};
			}
			draft.corners.push_back({l, std::move(points)});
			return made;
		};

		// all the corners between two cuts to one point
		auto one = [&](std::span<const std::uint32_t> between) -> std::optional<std::uint32_t> {
			const auto first = between.front(), last = past(between.back());
			const std::array inward{Inward(mesh_, first), Inward(mesh_, last)};
			const std::array far{farOf(first), farOf(last)};
			std::vector<Sector> sectors;
			Vector3d normal, whole;
			for (const auto l : between)
			{
				sectors.push_back(SectorOf(mesh_, l));
				normal += sectors.back().normal;
			}
			Normalize(normal);
			if (between.size() == 1)
				whole = wayOf(first) + wayOf(last);
			for (const auto l : between.first(between.size() - 1))
				whole += wayOf(past(l)) / static_cast<double>(between.size() - 1);
			std::optional<Vector3d> way;
			if (between.size() == 2)
			{
				// on the edge in between when both sides come to nearly the same place on it
				const auto unit = Normalized(whole);
				const double a = Dot(unit, inward[0]), b = Dot(unit, inward[1]);
				const bool flat = Dot(sectors[0].normal, sectors[1].normal) > 0.9999;
				if (std::min(a, b) > 0.15 && std::max(a, b) < std::min(a, b) * (flat ? 1.0001 : 4.0))
					way = percent ? whole * 0.01 : unit * ((far[0] / a + far[1] / b) * 0.5);
			}
			if (!way)
			{
				// others only where it's nearly flat
				if (between.size() > 1 && std::ranges::any_of(sectors, [&](const Sector& sector) { return Dot(sector.normal, normal) < 0.97; }))
					return std::nullopt;
				way = OntoSectors(sectors, percent ? whole * 0.01 : EvenOffset(inward, far));
				sure = sure && between.size() == 1;
			}
			const auto point = draft.Add(*way);
			for (const auto l : between)
				draft.corners.push_back({l, {point}});
			return point;
		};

		// a line over the faces between two ends, which have to be nearly flat
		auto across = [&](std::span<const std::uint32_t> between, const End& from, const End& to) -> std::uint32_t {
			if (between.size() < 3 || !from.slides || !to.slides)
				return None;
			const auto rays = between.size() - 3;
			const auto made = draft.AddLine(to.point, from.point, {}, rays ? blunt_ : full_);
			auto& line = draft.lines[made];
			std::vector<std::uint32_t> stops{from.point};
			if (rays)
			{
				const auto a = draft.ways[to.point], b = draft.ways[from.point];
				auto normal = Cross(a, b);
				if (!(Normalize(normal) > Length(a) * Length(b) * 0.05))
					return None;
				const auto x = Normalized(a), y = Cross(normal, x);
				// the edges in between come through it in order, from its end to its start
				std::size_t limit = line.points.size() - 1;
				for (std::size_t i = 1; i <= rays; ++i)
				{
					const auto ray = Normalized(wayOf(past(between[i])));
					if (std::abs(Dot(ray, normal)) > 0.3)
						return None;
					const double rx = Dot(ray, x), ry = Dot(ray, y);
					bool found = false;
					for (std::size_t k = 0; k < limit && !found; ++k)
					{
						const auto p = draft.ways[line.points[k]], q = draft.ways[line.points[k + 1]];
						const double px = Dot(p, x), py = Dot(p, y), sx = Dot(q, x) - px, sy = Dot(q, y) - py, turn = rx * sy - ry * sx;
						if (std::abs(turn) < 1.0e-9 * std::hypot(sx, sy))
							continue;
						const double far = (px * sy - py * sx) / turn, t = (px * ry - py * rx) / turn;
						if (!(far > 0.0) || t < -1.0e-6 || t > 1.0 + 1.0e-6)
							continue;
						found = true;
						constexpr double Near = 0.02;
						if ((t < Near && k == 0) || (t > 1.0 - Near && k + 1 == limit))
							return None;
						auto stop = t < Near ? k : k + 1;
						if (t >= Near && t <= 1.0 - Near)
						{
							line.points.insert(line.points.begin() + static_cast<std::ptrdiff_t>(stop), draft.Add(ray * far));
							line.extra.insert(line.extra.begin() + static_cast<std::ptrdiff_t>(stop), 1);
						}
						else
							draft.ways[line.points[stop]] = ray * far;
						limit = stop;
						stops.push_back(line.points[stop]);
						draft.onEdges[mesh_.LoopEdge(past(between[i]))] = line.points[stop];
					}
					if (!found)
						return None;
				}
				sure = false;
			}
			stops.push_back(to.point);
			for (std::size_t i = 1; i + 1 < between.size(); ++i)
			{
				const auto start = std::ranges::find(line.points, stops[i]), stop = std::ranges::find(line.points, stops[i - 1]);
				draft.corners.push_back({between[i], std::vector<std::uint32_t>(start, stop + 1)});
			}
			return made;
		};

		// what's between two cuts, from the first one's side to the second one's
		struct Gap
		{
			std::uint32_t from = 0, to = 0;
			enum class Kind
			{
				Point,
				Line,
				/// The vertex stays
				Kept,
				/// The mesh ends there
				Open,
			};
			Kind kind = Kind::Point;
			std::uint32_t line = None;
		};
		using Kind = Gap::Kind;
		auto gap = [&](std::size_t start, std::size_t stop) -> Gap {
			const auto between = std::span<const std::uint32_t>(corners).subspan(start, stop - start + 1);
			if (cuts > 1)
			{
				if (const auto point = one(between))
					return {*point, *point, Kind::Point, None};
			}
			const auto from = end(between.front(), true), to = end(between.back(), false);
			const auto without = draft;
			const auto line = across(between, from, to);
			if (line != None)
				return {from.point, to.point, Kind::Line, line};
			draft = without;
			sure = false;
			return {from.point, to.point, Kind::Kept, None};
		};
		std::vector<Gap> gaps;
		for (std::size_t j = 1; j < cuts; ++j)
			gaps.push_back(gap(cut[j - 1] + 1, cut[j]));
		if (closed)
			gaps.push_back(gap(0, cut[0]));
		else
		{
			const auto from = end(corners[cut.back() + 1], true), to = end(corners[cut.front()], false);
			const bool open = from.slides && from.boundary && to.slides && to.boundary;
			gaps.push_back({from.point, to.point, open ? Kind::Open : Kind::Kept, None});
			sure = sure && open;
		}

		// how each cut ends, from the gap before it to the one after
		std::vector<Draft::Side> ends;
		const bool goesOn = cuts == 2 && gaps[0].kind == Kind::Point && gaps[1].kind == Kind::Point;
		for (std::size_t j = 0; j < cuts; ++j)
		{
			const auto &first = gaps[(j + cuts - 1) % cuts], &second = gaps[j];
			const auto edge = Normalized(wayOf(past(corners[cut[j]])));
			if (goesOn && j == 1)
				ends.push_back({ends[0].line, true});
			else if (cuts == 1 && second.kind == Kind::Line)
				ends.push_back({second.line, false});
			else
			{
				const bool alone = cuts == 1 || goesOn;
				const auto corner = alone ? Vector3d() : edge * ((Dot(draft.ways[first.to], edge) + Dot(draft.ways[second.from], edge)) * 0.5);
				const auto line = draft.AddLine(first.to, second.from, corner, first.kind == Kind::Kept || second.kind == Kind::Kept ? blunt_ : full_);
				if (!alone)
					draft.lines[line].edge = edge;
				ends.push_back({line, false});
			}
			draft.lines[ends.back().line].cut = cutAt(past(corners[cut[j]]));
		}

		// the holes, each from one gap where the vertex stays to the next
		std::vector<std::uint32_t> copies;
		for (const auto l : corners)
			copies.push_back(CopyOf(mesh_.LoopFace(l), plans));
		const auto kept = static_cast<std::size_t>(std::ranges::find(gaps, Kind::Kept, &Gap::kind) - gaps.begin());
		const bool any = kept < cuts;
		if (any || (cuts > 1 && !goesOn))
		{
			Draft::Hole hole{{}, any, copies};
			for (std::size_t i = 0; i < cuts; ++i)
			{
				const auto j = any ? (kept + 1 + i) % cuts : i;
				hole.sides.push_back(ends[j]);
				if (gaps[j].kind == Kind::Line)
					hole.sides.push_back({gaps[j].line, true});
				else if (gaps[j].kind == Kind::Open)
					hole.sides.push_back({draft.AddLine(gaps[j].from, gaps[j].to, {}, flat_), false});
				else if (gaps[j].kind == Kind::Kept)
					draft.holes.push_back(std::exchange(hole, {{}, true, copies}));
			}
			if (!hole.sides.empty())
				draft.holes.push_back(std::move(hole));
		}
		// the cuts end in the vertex where nothing else fits
		if (!Settle(v, draft, sure, gentle))
			return even || options_.kind == Width::Offset ? void() : CutEdges(v, std::move(corners), closed, plans, true);
		Put(v, draft, plans);
		for (std::size_t j = 0; j < cuts; ++j)
		{
			auto& own = cuts_[cutAt(past(corners[cut[j]]))];
			const bool second = own.vertices[1] == v;
			auto& vertices = own.ends[second];
			vertices.clear();
			for (const auto point : draft.PointsOf(ends[j]))
				vertices.push_back(draft.vertices.at(point));
			// the face an edge goes out in comes after it, and that's the first one at its first vertex
			if (!second)
				std::ranges::reverse(vertices);
		}
	}

	void Bevel::CutVertex(std::uint32_t v, const std::vector<std::uint32_t>& corners, Plans& plans)
	{
		const auto at = mesh_.Position(v);
		Draft draft;
		auto pointOn = [&](std::uint32_t l) {
			const auto e = mesh_.LoopEdge(l);
			const auto [found, added] = draft.onEdges.insert({e, 0});
			if (added)
			{
				const auto way = mesh_.Position(mesh_.OtherVertex(e, v)) - at;
				found->second = draft.Add(options_.kind == Width::Percent ? way * 0.01 : Normalized(way));
				if (const auto there = plans.onEdges.find({e, v}); there != plans.onEdges.end())
					draft.vertices[found->second] = there->second;
			}
			return found->second;
		};
		const auto start = corners.front(), end = mesh_.PreviousLoop(corners.back());
		const bool ring = mesh_.LoopEdge(start) == mesh_.LoopEdge(end);
		const bool keeps = !ring && (!mesh_.IsBoundary(mesh_.LoopEdge(start)) || !mesh_.IsBoundary(mesh_.LoopEdge(end)));
		const bool two = ring && corners.size() == 2;
		Draft::Hole hole;
		hole.kept = keeps;
		for (std::size_t i = 0; i < corners.size(); ++i)
		{
			const auto l = corners[i];
			const auto from = pointOn(l), to = pointOn(mesh_.PreviousLoop(l));
			const auto side = two && i == 1 ? Draft::Side{0, true} : Draft::Side{draft.AddLine(from, to, {}, keeps ? blunt_ : full_), false};
			hole.sides.push_back(side);
			hole.copies.push_back(CopyOf(mesh_.LoopFace(l), plans));
			draft.corners.push_back({l, draft.PointsOf({side.line, !side.back})});
		}
		if (!two && (keeps || corners.size() > 1))
		{
			if (!keeps && !ring)
				hole.sides.push_back({draft.AddLine(pointOn(end), pointOn(start), {}, full_), false});
			draft.holes.push_back(std::move(hole));
		}
		const bool gentle = IsGentle(corners);
		if (Settle(v, draft, gentle || (corners.size() < 4 && options_.segments == 1), gentle))
			Put(v, draft, plans);
	}

	bool Bevel::IsGentle(std::span<const std::uint32_t> corners) const
	{
		std::vector<Vector3d> normals;
		Vector3d sum;
		for (const auto l : corners)
			sum += normals.emplace_back(mesh_.FaceNormal(mesh_.LoopFace(l)));
		Normalize(sum);
		return std::ranges::all_of(normals, [&](const Vector3d& normal) { return Dot(normal, sum) > 0.9; });
	}

	bool Bevel::Settle(std::uint32_t v, Draft& draft, bool sure, bool gentle) const
	{
		std::vector<std::uint8_t> done(draft.holes.size());
		auto evenly = [&] {
			for (std::size_t i = 0; i < draft.holes.size(); ++i)
			{
				auto& hole = draft.holes[i];
				if (done[i])
					continue;
				const auto around = draft.Around(hole);
				if (hole.kept)
				{
					hole.inside.assign(1, {});
					for (const auto& way : around)
						hole.inside[0] += way / static_cast<double>(around.size());
					continue;
				}
				const auto grid = BevelGrid::Of(static_cast<int>(hole.sides.size()), options_.segments);
				hole.inside.assign(grid->inside, {});
				for (std::size_t j = 0; j < hole.inside.size(); ++j)
				{
					for (std::size_t k = 0; k < around.size(); ++k)
						hole.inside[j] += around[k] * grid->even[j * around.size() + k];
				}
			}
		};
		for (std::size_t i = 0; i < draft.holes.size(); ++i)
			done[i] = options_.segments == 1 || (draft.holes[i].kept && draft.holes[i].sides.size() == 1);
		evenly();
		for (std::size_t i = 0; i < draft.holes.size(); ++i)
		{
			auto& hole = draft.holes[i];
			if (done[i] || hole.kept)
				continue;
			const auto around = draft.Around(hole);
			const auto grid = BevelGrid::Of(static_cast<int>(hole.sides.size()), options_.segments);
			done[i] = PlaceConvex(draft, i, *grid, around, hole.inside);
			if (!done[i])
				hole.inside = PlaceSmooth(draft, i, *grid, around);
		}
		const bool all = std::ranges::all_of(done, [](std::uint8_t one) { return one != 0; });
		if ((sure && (all || gentle)) || !Crosses(v, draft))
			return true;
		if (!all)
		{
			evenly();
			if (!Crosses(v, draft))
				return true;
		}
		if (options_.segments == 1)
			return false;
		// without any bend
		for (auto& line : draft.lines)
		{
			if (std::ranges::find(line.extra, std::uint8_t(1)) != line.extra.end())
				continue;
			for (std::size_t k = 1; k + 1 < line.points.size(); ++k)
				draft.ways[line.points[k]] = Lerp(draft.ways[line.points.front()], draft.ways[line.points.back()], static_cast<double>(k) / static_cast<double>(line.points.size() - 1));
		}
		for (std::size_t i = 0; i < done.size(); ++i)
			done[i] = draft.holes[i].inside.empty();
		evenly();
		return !Crosses(v, draft);
	}

	bool Bevel::Crosses(std::uint32_t v, const Draft& draft) const
	{
		double size = 0.0;
		for (const auto& way : draft.ways)
			size = std::max(size, Length(way));
		const double far = size * 8.0, least = size * 1.0e-4;
		struct Piece
		{
			std::vector<Vector3d> points;
			std::vector<std::uint32_t> triangles;
			Vector3d low, high;
		};
		std::vector<Piece> pieces;
		auto add = [&](std::vector<Vector3d> points) {
			for (std::size_t i = points.size(); i-- > 0;)
			{
				if (points.size() > 1 && points[i] == points[(i + 1) % points.size()])
					points.erase(points.begin() + static_cast<std::ptrdiff_t>(i));
			}
			if (points.size() < 3)
				return;
			Piece piece{std::move(points), {}, {}, {}};
			hammermesh::TriangulatePolygon(static_cast<std::uint32_t>(piece.points.size()), [&](std::uint32_t k) { return &piece.points[k].x; }, piece.triangles);
			piece.low = piece.high = piece.points[0];
			for (const auto& point : piece.points)
			{
				for (std::size_t k = 0; k < 3; ++k)
				{
					piece.low[k] = std::min(piece.low[k], point[k]);
					piece.high[k] = std::max(piece.high[k], point[k]);
				}
			}
			pieces.push_back(std::move(piece));
		};
		const auto at = mesh_.Position(v);
		auto unit = [&](std::uint32_t l) { return Normalized(mesh_.Position(mesh_.OtherVertex(mesh_.LoopEdge(l), v)) - at); };
		// the faces, up to some way from it
		for (const auto l : mesh_.VertexLoops(v))
		{
			if (mesh_.LoopFace(l) >= firstNew_)
				continue;
			const auto found = std::ranges::find_if(draft.corners, [&](const auto& corner) { return corner.first == l; });
			std::vector<Vector3d> points;
			if (found == draft.corners.end())
				points.push_back({});
			else
			{
				for (const auto point : found->second)
					points.push_back(draft.WayOf(point));
			}
			const auto first = points.front(), last = points.back();
			points.push_back(last + unit(l) * far);
			points.push_back(first + unit(mesh_.PreviousLoop(l)) * far);
			add(std::move(points));
		}
		for (const auto& line : draft.lines)
		{
			if (line.cut == None)
				continue;
			const auto& cut = cuts_[line.cut];
			const auto edge = Normalized(mesh_.Position(cut.vertices[cut.vertices[0] == v]) - at) * far;
			for (std::size_t k = 0; k + 1 < line.points.size(); ++k)
			{
				const auto &a = draft.ways[line.points[k]], &b = draft.ways[line.points[k + 1]];
				add({a, b, b + edge, a + edge});
			}
		}
		for (const auto& hole : draft.holes)
		{
			auto around = draft.Around(hole);
			if (hole.inside.empty())
				add(std::move(around));
			else if (hole.kept)
			{
				for (std::size_t i = 0; i < around.size(); ++i)
					add({around[i], around[(i + 1) % around.size()], hole.inside[0]});
			}
			else
			{
				for (const auto& face : BevelGrid::Of(static_cast<int>(hole.sides.size()), options_.segments)->faces)
				{
					std::vector<Vector3d> points;
					for (const auto i : face)
						points.push_back(i < around.size() ? around[i] : hole.inside[i - around.size()]);
					add(std::move(points));
				}
			}
		}
		auto goesThrough = [&](const Piece& one, const Piece& two) {
			for (std::size_t k = 0; k < 3; ++k)
			{
				if (one.low[k] > two.high[k] || two.low[k] > one.high[k])
					return false;
			}
			for (std::size_t t = 0; t + 2 < two.triangles.size(); t += 3)
			{
				const std::array corners{two.points[two.triangles[t]], two.points[two.triangles[t + 1]], two.points[two.triangles[t + 2]]};
				auto normal = Cross(corners[1] - corners[0], corners[2] - corners[0]);
				if (!(Normalize(normal) > least * least))
					continue;
				for (std::size_t k = 0; k < one.points.size(); ++k)
				{
					const auto &a = one.points[k], &b = one.points[(k + 1) % one.points.size()];
					const double from = Dot(a - corners[0], normal), to = Dot(b - corners[0], normal);
					if (!((from > least && to < -least) || (from < -least && to > least)))
						continue;
					const auto place = a + (b - a) * (from / (from - to));
					bool inside = true;
					for (std::size_t c = 0; c < 3; ++c)
						inside = inside && Dot(Cross(Normalized(corners[(c + 1) % 3] - corners[c]), place - corners[c]), normal) > least;
					if (inside)
						return true;
				}
			}
			return false;
		};
		for (std::size_t i = 0; i < pieces.size(); ++i)
		{
			for (std::size_t j = 0; j < pieces.size(); ++j)
			{
				if (i != j && goesThrough(pieces[i], pieces[j]))
					return true;
			}
		}
		return false;
	}

	void Bevel::Put(std::uint32_t v, Draft& draft, Plans& plans)
	{
		auto vertexOf = [&](std::uint32_t point) {
			if (point == Draft::Itself)
				return v;
			const auto [found, added] = draft.vertices.insert({point, None});
			if (added)
				found->second = AddMoved(v, draft.ways[point]);
			return found->second;
		};
		for (const auto& line : draft.lines)
		{
			std::uint32_t last = None;
			std::vector<std::uint32_t> extra;
			for (std::size_t i = 0; i < line.points.size(); ++i)
			{
				const auto vertex = vertexOf(line.points[i]);
				if (line.extra[i])
				{
					extra.push_back(vertex);
					continue;
				}
				if (!extra.empty())
					between_[{last, vertex}] = std::exchange(extra, {});
				last = vertex;
			}
		}
		for (const auto& [l, points] : draft.corners)
		{
			auto& vertices = plans.corners[l];
			for (const auto point : points)
				vertices.push_back(vertexOf(point));
		}
		for (const auto& [e, point] : draft.onEdges)
			plans.onEdges[{e, v}] = vertexOf(point);
		for (std::size_t i = 0; i < draft.holes.size(); ++i)
			Fill(v, draft, i);
	}

	void Bevel::Fill(std::uint32_t v, const Draft& draft, std::size_t which)
	{
		const auto& hole = draft.holes[which];
		Corner corner;
		corner.copies = hole.copies;
		for (const auto& side : hole.sides)
		{
			const auto points = draft.PointsOf(side);
			for (const auto point : std::span(points).first(points.size() - 1))
				corner.around.push_back(draft.vertices.at(point));
		}
		if (hole.kept)
			corner.around.insert(corner.around.end(), {draft.vertices.at(draft.Last(hole.sides.back())), v});
		if (hole.inside.empty() && (hole.kept || options_.segments == 1))
			corner.faces.push_back(AddFace(corner.around, None));
		else if (hole.kept)
		{
			const auto tip = AddMoved(v, hole.inside[0]);
			for (std::size_t i = 0; i < corner.around.size(); ++i)
				corner.faces.push_back(AddFace(std::array{corner.around[i], corner.around[(i + 1) % corner.around.size()], tip}, None));
		}
		else
		{
			const auto grid = BevelGrid::Of(static_cast<int>(hole.sides.size()), options_.segments);
			std::vector<std::uint32_t> inside, vertices;
			for (const auto& way : hole.inside)
				inside.push_back(AddMoved(v, way));
			for (const auto& face : grid->faces)
			{
				vertices.clear();
				for (const auto i : face)
					vertices.push_back(i < grid->round ? corner.around[i] : inside[i - grid->round]);
				corner.faces.push_back(AddFace(vertices, None));
			}
		}
		std::erase(corner.faces, None);
		corners_.push_back(std::move(corner));
	}

	bool Bevel::PlaceConvex(const Draft& draft, std::size_t which, const BevelGrid& grid, std::span<const Vector3d> around, std::vector<Vector3d>& inside) const
	{
		const auto& hole = draft.holes[which];
		if (power_ < 0.1 || std::ranges::any_of(hole.sides, [&](const auto& side) { return draft.lines[side.line].edge == Vector3d(); }))
			return false;
		const double sign = cuts_[draft.lines[hole.sides[0].line].cut].bend > 0.0 ? 1.0 : -1.0;
		struct Plane
		{
			Vector3d normal;
			/// How far under it the bevels at its edges start on the other side
			double depth = 0.0;
			double least = std::numeric_limits<double>::infinity();
		};
		std::vector<Plane> planes;
		const std::size_t segments = static_cast<std::size_t>(options_.segments), count = hole.sides.size();
		for (std::size_t i = 0; i < count; ++i)
		{
			const auto& cut = cuts_[draft.lines[hole.sides[i].line].cut];
			if (cut.bend * sign < 0.1)
				return false;
			const auto &from = around[i * segments], &to = around[(i + 1) % count * segments];
			for (const auto copy : cut.copies)
			{
				const auto normal = copies_[copy].normal * sign;
				const double depth = -std::min(Dot(from, normal), Dot(to, normal));
				auto found = std::ranges::find_if(planes, [&](const Plane& plane) { return Dot(plane.normal, normal) > 0.9999; });
				if (found == planes.end())
					found = planes.insert(planes.end(), Plane{normal});
				found->depth = std::max(found->depth, depth);
				found->least = std::min(found->least, depth);
			}
		}
		std::vector<Vector3d> normals;
		std::vector<double> depths;
		for (const auto& plane : planes)
		{
			if (!(plane.least > plane.depth * 0.7) || !(plane.depth > 0.0))
				return false;
			normals.push_back(plane.normal);
			depths.push_back(plane.depth);
		}
		// somewhere under all of them
		auto middle = -EvenOffset(normals, depths);
		double more = 1.0;
		for (const auto& plane : planes)
		{
			const double depth = -Dot(middle, plane.normal);
			if (!(depth > plane.depth * 0.2))
				return false;
			more = std::max(more, plane.depth / depth);
		}
		middle *= more;
		auto isOut = [&](const Vector3d& at) {
			double sum = 0.0;
			for (const auto& plane : planes)
			{
				const double high = std::max(0.0, 1.0 + Dot(at, plane.normal) / plane.depth);
				sum = power_ > 100.0 ? std::max(sum, high) : sum + std::pow(high, power_);
			}
			return sum > 1.0;
		};
		auto onto = [&](const Vector3d& at) {
			const auto way = at - middle;
			double low = 0.0, high = 1.0;
			for (int i = 0; i < 8 && !isOut(middle + way * high); ++i)
				high *= 1.5;
			for (int i = 0; i < 48; ++i)
			{
				const double t = (low + high) * 0.5;
				(isOut(middle + way * t) ? high : low) = t;
			}
			return middle + way * high;
		};
		// uneven bevels don't start right on it
		std::vector<Vector3d> off;
		for (const auto& at : around)
		{
			off.push_back(at - onto(at));
			if (Length(off.back()) > Length(middle) * 0.15)
				return false;
		}
		for (std::size_t i = 0; i < inside.size(); ++i)
		{
			inside[i] = onto(inside[i]);
			for (std::size_t j = 0; j < off.size(); ++j)
				inside[i] += off[j] * grid.even[i * off.size() + j];
		}
		return true;
	}

	std::vector<Vector3d> Bevel::PlaceSmooth(const Draft& draft, std::size_t which, const BevelGrid& grid, std::span<const Vector3d> around) const
	{
		const auto& hole = draft.holes[which];
		const std::size_t round = grid.round, segments = static_cast<std::size_t>(options_.segments);
		Vector3d middle;
		for (const auto& at : around)
			middle += at / static_cast<double>(round);
		std::vector<Vector3d> outside(round);
		for (std::size_t side = 0; side < hole.sides.size(); ++side)
		{
			double length = 0.0;
			for (std::size_t k = side * segments; k < (side + 1) * segments; ++k)
				length += Distance(around[k], around[(k + 1) % round]) / static_cast<double>(segments);
			const auto& edge = draft.lines[hole.sides[side].line].edge;
			for (std::size_t k = side * segments + 1; k < (side + 1) * segments; ++k)
				outside[k] = around[k] + (edge == Vector3d() ? Normalized(around[k] - middle) : edge) * length;
		}
		std::vector<Vector3d> inside(grid.inside);
		for (std::size_t i = 0; i < inside.size(); ++i)
		{
			for (std::size_t j = 0; j < round; ++j)
				inside[i] += around[j] * grid.smooth[i * round * 2 + j] + outside[j] * grid.smooth[i * round * 2 + round + j];
		}
		return inside;
	}

	void Bevel::Rebuild(Plans& plans, std::span<const std::uint32_t> touched)
	{
		std::vector<std::uint32_t> fresh;
		for (auto& cut : cuts_)
		{
			const auto& [a, b] = cut.ends;
			// nothing between two tips
			for (std::size_t k = 0; k + 1 < a.size() && (a.front() != a.back() || b.front() != b.back()); ++k)
				cut.faces.push_back(AddFace(std::array{b[k], a[k], a[k + 1], b[k + 1]}, None));
			fresh.insert(fresh.end(), cut.faces.begin(), cut.faces.end());
		}
		for (const auto& corner : corners_)
			fresh.insert(fresh.end(), corner.faces.begin(), corner.faces.end());
		std::erase(fresh, None);

		std::vector<std::uint32_t> faces, edges;
		for (const auto& [l, vertices] : plans.corners)
			faces.push_back(mesh_.LoopFace(l));
		for (const auto& [place, vertex] : plans.onEdges)
		{
			for (const auto f : mesh_.EdgeFaces(place.first))
				faces.push_back(f);
		}
		std::ranges::sort(faces);
		faces.erase(std::ranges::unique(faces).begin(), faces.end());
		for (const auto f : faces)
		{
			Rebuilt made{None, CopyOf(f, plans), {}, {}};
			std::uint32_t corner = 0;
			auto add = [&](std::uint32_t vertex, std::uint32_t from) {
				made.vertices.push_back(vertex);
				made.corners.push_back(from);
			};
			for (const auto l : mesh_.FaceLoops(f))
			{
				const auto v = mesh_.LoopVertex(l);
				edges.push_back(mesh_.LoopEdge(l));
				const auto found = plans.corners.find(l);
				const auto vertices = found == plans.corners.end() ? std::span(&v, 1) : std::span<const std::uint32_t>(found->second);
				const auto before = plans.onEdges.find({mesh_.LoopEdge(mesh_.PreviousLoop(l)), v}), after = plans.onEdges.find({mesh_.LoopEdge(l), v});
				if (vertices.front() == v && before != plans.onEdges.end())
					add(before->second, None);
				for (const auto vertex : vertices)
					add(vertex, vertex == v ? corner : None);
				if (vertices.back() == v && after != plans.onEdges.end())
					add(after->second, None);
				++corner;
			}
			made.face = mesh_.AddFace(made.vertices, f);
			rebuilt_.push_back(std::move(made));
		}
		for (const auto f : faces)
			mesh_.RemoveFace(f);
		for (const auto e : edges)
		{
			if (mesh_.HasEdge(e) && mesh_.IsWire(e))
				mesh_.RemoveEdge(e);
		}
		for (const auto v : touched)
		{
			if (mesh_.VertexEdge(v) == None)
				mesh_.RemoveVertex(v);
		}
		SelectFaces(mesh_, fresh);
		if (options_.vertices)
		{
			for (const auto& moved : moved_)
				mesh_.SelectVertex(moved.vertex, true);
		}

		// without gaps in the numbers it's taken out of the mesh much faster
		const auto maps = mesh_.Compact();
		auto renumber = [](std::vector<std::uint32_t>& numbers, const EditMesh::IndexMap& map) {
			for (auto& number : numbers)
				number = number == None ? None : map.New(number);
		};
		movedAt_.clear();
		for (std::uint32_t i = 0; i < moved_.size(); ++i)
		{
			moved_[i].vertex = maps.vertices.New(moved_[i].vertex);
			movedAt_[moved_[i].vertex] = i;
		}
		for (auto& cut : cuts_)
		{
			renumber(cut.ends[0], maps.vertices);
			renumber(cut.ends[1], maps.vertices);
			renumber(cut.faces, maps.faces);
		}
		for (auto& corner : corners_)
		{
			renumber(corner.around, maps.vertices);
			renumber(corner.faces, maps.faces);
		}
		for (auto& face : rebuilt_)
		{
			renumber(face.vertices, maps.vertices);
			if (face.face != None)
				face.face = maps.faces.New(face.face);
		}
	}

	// Its size

	namespace
	{
		struct Flat
		{
			double x = 0.0;
			double y = 0.0;
		};

		/// No edges cross and the front is in front. Touching is fine
		bool IsSimple(std::span<const Flat> points, double size)
		{
			auto side = [](const Flat& a, const Flat& b, const Flat& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
			const std::size_t count = points.size();
			const double least = size * size * 1.0e-9;
			double area = 0.0;
			for (std::size_t i = 0; i < count; ++i)
				area += points[i].x * points[(i + 1) % count].y - points[i].y * points[(i + 1) % count].x;
			if (area < -least)
				return false;
			auto apart = [&](double a, double b) { return (a > least && b < -least) || (a < -least && b > least); };
			for (std::size_t i = 0; i < count; ++i)
			{
				const auto &a = points[i], &b = points[(i + 1) % count];
				for (std::size_t j = i + 2; j < count; ++j)
				{
					const auto &c = points[j], &d = points[(j + 1) % count];
					if ((j + 1) % count != i && apart(side(a, b, c), side(a, b, d)) && apart(side(c, d, a), side(c, d, b)))
						return false;
				}
			}
			return true;
		}
	}

	double Bevel::LimitOf(const Rebuilt& face, double most) const
	{
		const auto& copy = copies_[face.copy];
		const auto& normal = copy.normal;
		if (normal == Vector3d())
			return most;
		struct Moving
		{
			Vector3d from;
			Vector3d way;
		};
		std::vector<Moving> corners;
		double size = 0.0;
		for (std::size_t i = 0; i < face.vertices.size(); ++i)
		{
			if (const auto found = movedAt_.find(face.vertices[i]); found != movedAt_.end())
				corners.push_back({moved_[found->second].from - copy.points[0], moved_[found->second].way});
			else
				corners.push_back({copy.points[face.corners[i]] - copy.points[0], {}});
			size = std::max(size, Length(corners.back().from));
		}
		const std::size_t count = corners.size();
		bool plain = true;
		for (std::size_t i = 0; i < count; ++i)
		{
			const auto &before = corners[(i + count - 1) % count], &at = corners[i], &after = corners[(i + 1) % count];
			const auto along = after.from - at.from, back = before.from - at.from, alongWay = after.way - at.way, backWay = before.way - at.way;
			const double length = LengthSqr(along), closing = Dot(along, alongWay);
			// an edge gets to nothing
			if (length > 0.0 && closing < 0.0)
				most = std::min(most, -length / closing);
			const double c = Dot(Cross(back, along), normal);
			if (c < std::sqrt(length) * Length(back) * 1.0e-4 || c <= 0.0)
			{
				plain = false;
				continue;
			}
			// a corner gets to be straight
			const double b = Dot(Cross(backWay, along) + Cross(back, alongWay), normal), a = Dot(Cross(backWay, alongWay), normal);
			const double root = b * b - 4.0 * a * c;
			if (root < 0.0)
				continue;
			const double q = -0.5 * (b + (b < 0.0 ? -std::sqrt(root) : std::sqrt(root)));
			for (const double t : {a != 0.0 ? q / a : -1.0, q != 0.0 ? c / q : -1.0})
			{
				if (t > 0.0)
					most = std::min(most, t);
			}
		}
		if (plain || !std::isfinite(most))
			return most;

		// what bends in can be run into from the side
		const auto x = Normalized(Cross(normal, std::abs(normal.z) < 0.7 ? Vector3d{0, 0, 1} : Vector3d{1, 0, 0})), y = Cross(x, normal);
		std::vector<Flat> flat(count);
		auto fits = [&](double t) {
			for (std::size_t i = 0; i < count; ++i)
			{
				const auto at = corners[i].from + corners[i].way * t;
				flat[i] = {Dot(at, x), Dot(at, y)};
			}
			return IsSimple(flat, size);
		};
		// one that crosses itself already
		if (!fits(0.0))
			return most;
		constexpr int Looks = 8;
		int good = 0;
		while (good < Looks && fits(most * (good + 1) / Looks))
			++good;
		if (good == Looks)
			return most;
		double low = most * good / Looks, high = most * (good + 1) / Looks;
		for (int i = 0; i < 24; ++i)
		{
			const double middle = (low + high) * 0.5;
			(fits(middle) ? low : high) = middle;
		}
		return low;
	}

	double Bevel::Limit()
	{
		if (!limit_)
		{
			limit_ = options_.kind == Width::Percent ? 100.0 : std::numeric_limits<double>::infinity();
			for (const auto& face : rebuilt_)
				limit_ = LimitOf(face, *limit_);
		}
		return *limit_;
	}

	void Bevel::Set(double amount, bool clamp, int material)
	{
		used_ = std::max(0.0, amount);
		met_ = clamp && used_ >= Limit();
		if (met_)
			used_ = Limit();
		for (const auto& moved : moved_)
			mesh_.SetPosition(moved.vertex, moved.from + moved.way * used_);
		for (const auto& face : rebuilt_)
		{
			const auto& copy = copies_[face.copy];
			if (copy.mapping.mapping == hammermesh::BrushMapping || face.face == None)
				continue;
			auto l = mesh_.FindLoop(face.face, face.vertices[0]);
			for (std::size_t i = 0; i < face.vertices.size(); ++i, l = mesh_.NextLoop(l))
				mesh_.SetUv(l, face.corners[i] != None ? copy.uvs[face.corners[i]] : copy.Uv(mesh_.Position(face.vertices[i])));
		}
		for (const auto& cut : cuts_)
			DressCut(cut, material);
		for (const auto& corner : corners_)
			DressCorner(corner, material);
	}

	// Its texture

	void Bevel::DressCut(const Cut& cut, int material)
	{
		const auto& [a, b] = cut.ends;
		const auto &left = copies_[cut.copies[0]], &right = copies_[cut.copies[1]];
		const std::size_t count = cut.faces.size();
		auto at = [&](std::uint32_t v) { return mesh_.Position(v); };
		const auto smoothing = left.smoothing & right.smoothing & SmoothGroup;

		// one picture over both sides stays one
		bool joined = left.mapping.mapping != hammermesh::BrushMapping && right.mapping.mapping != hammermesh::BrushMapping && left.material == right.material;
		for (const auto v : cut.vertices)
		{
			auto uv = [&](const FaceCopy& copy) { return copy.uvs[static_cast<std::size_t>(std::ranges::find(copy.vertices, v) - copy.vertices.begin())]; };
			joined = joined && std::abs(uv(left).u - uv(right).u) < 0.01f && std::abs(uv(left).v - uv(right).v) < 0.01f;
		}
		if (joined)
		{
			std::vector<hammermesh::Float2> uvs[2];
			for (const int end : {0, 1})
			{
				const auto& arc = end ? b : a;
				std::vector<double> lengths{0.0};
				for (std::size_t k = 0; k < count; ++k)
					lengths.push_back(lengths.back() + Distance(at(arc[k]), at(arc[k + 1])));
				const auto from = left.Uv(at(arc.front())), to = right.Uv(at(arc.back()));
				for (const double length : lengths)
				{
					const auto t = static_cast<float>(lengths.back() > 0.0 ? length / lengths.back() : 0.0);
					uvs[end].push_back({from.u + (to.u - from.u) * t, from.v + (to.v - from.v) * t});
				}
			}
			for (std::size_t k = 0; k < count; ++k)
			{
				const auto f = cut.faces[k];
				if (f == None)
					continue;
				mesh_.SetMapping(f, left.mapping);
				mesh_.SetMaterial(f, material >= 0 ? static_cast<std::uint32_t>(material) : left.material);
				mesh_.SetLightmapScale(f, left.lightmapScale);
				mesh_.SetSmoothing(f, smoothing);
				for (const int end : {0, 1})
				{
					const auto& arc = end ? b : a;
					const auto &from = uvs[end][k], &to = uvs[end][k + 1];
					const auto one = mesh_.FindLoop(f, arc[k]), two = mesh_.FindLoop(f, arc[k + 1]);
					mesh_.SetUv(one, from);
					mesh_.SetUv(two, to);
					// and others in between
					const double length = Distance(at(arc[k]), at(arc[k + 1]));
					for (auto l = end ? two : one; l != (end ? one : two); l = mesh_.NextLoop(l))
					{
						const auto t = static_cast<float>(length > 0.0 ? Distance(at(arc[k]), at(mesh_.LoopVertex(l))) / length : 0.0);
						mesh_.SetUv(l, {from.u + (to.u - from.u) * t, from.v + (to.v - from.v) * t});
					}
				}
			}
			return;
		}
		// from the bigger one across
		const bool second = right.area > left.area * 1.01;
		auto texture = second ? right.Along(at(b.back()), at(a.back())) : left.Along(at(a.front()), at(b.front()));
		for (std::size_t i = 0; i < count; ++i)
		{
			const auto k = second ? count - 1 - i : i;
			const auto f = cut.faces[k];
			if (f == None)
				continue;
			texture.Put(mesh_, f);
			mesh_.SetSmoothing(f, smoothing);
			if (i + 1 < count)
			{
				const auto copy = FaceCopy::Of(mesh_, f);
				texture = second ? copy.Along(at(b[k]), at(a[k])) : copy.Along(at(a[k + 1]), at(b[k + 1]));
			}
			if (material >= 0)
				mesh_.SetMaterial(f, static_cast<std::uint32_t>(material));
		}
	}

	void Bevel::DressCorner(const Corner& corner, int material)
	{
		if (corner.faces.empty())
			return;
		Vector3d normal, about;
		for (const auto f : corner.faces)
			normal += mesh_.FaceNormal(f) * mesh_.FaceArea(f);
		Normalize(normal);
		const FaceCopy* best = nullptr;
		double most = 0.0;
		std::uint32_t smoothing = SmoothGroup;
		for (const auto which : corner.copies)
		{
			const auto& copy = copies_[which];
			smoothing &= copy.smoothing;
			// what it faces most like, then the biggest
			const double facing = Dot(copy.normal, normal);
			if (!best || facing > most + 0.01 || (facing > most - 0.01 && copy.area > best->area * 1.01))
			{
				best = &copy;
				most = facing;
			}
		}
		// held where it meets that one
		double least = std::numeric_limits<double>::infinity();
		for (const auto v : corner.around)
		{
			const auto at = mesh_.Position(v);
			if (const double off = std::abs(Dot(at - best->points[0], best->normal)); off < least - 1.0e-9)
			{
				least = off;
				about = at;
			}
		}
		const auto texture = best->Turned(about, normal == Vector3d() ? best->normal : normal);
		for (const auto f : corner.faces)
		{
			texture.Put(mesh_, f);
			mesh_.SetSmoothing(f, smoothing);
			if (material >= 0)
				mesh_.SetMaterial(f, static_cast<std::uint32_t>(material));
		}
	}

	void Bevel::Finish()
	{
		if (!met_)
			return;
		std::vector<std::uint32_t> made, kept, wires;
		for (const auto& moved : moved_)
			made.push_back(moved.vertex);
		for (const auto& face : rebuilt_)
			kept.insert(kept.end(), face.vertices.begin(), face.vertices.end());
		std::vector<std::uint8_t> isMade(mesh_.VertexEnd());
		for (const auto v : made)
			isMade[v] = 1;
		std::ranges::sort(kept);
		kept.erase(std::ranges::unique(kept).begin(), kept.end());
		std::erase_if(kept, [&](std::uint32_t v) { return isMade[v] || !mesh_.HasVertex(v); });
		std::vector<std::uint8_t> wasWire(mesh_.EdgeEnd());
		for (const auto e : mesh_.Edges())
			wasWire[e] = mesh_.IsWire(e);
		MergeNear(mesh_, made, std::max(used_ * 1.0e-6, 1.0e-7), kept);
		// what the faces that went leave behind
		for (const auto e : mesh_.Edges())
		{
			if (mesh_.IsWire(e) && (e >= wasWire.size() || !wasWire[e]))
				wires.push_back(e);
		}
		mesh_.Remove({{}, wires, {}}, EditMesh::Removal::Edges);
	}
}

#include "editor_qt/logic/select_view.h"

#include "editor/bounds.h"
#include "editor/pick.h"
#include "editor/runs.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <memory>
#include <numbers>
#include <unordered_set>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;
	using Point = SelectArea::Point;

	namespace
	{
		/// Blender's
		constexpr double PickReach = 75.0;
		constexpr double SelectedBias = 5.0;
		constexpr double SamePlace = 3.0;
		/// Where a perspective view starts
		constexpr double NearPlane = 1.0;

		double Turn(const Point& a, const Point& b, const Point& c)
		{
			return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
		}

		/// Around some points
		SelectArea::Piece Hull(std::vector<Point> points)
		{
			std::ranges::sort(points, [](const Point& a, const Point& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
			SelectArea::Piece hull;
			for (int side = 0; side < 2; ++side)
			{
				const auto start = hull.size();
				for (const auto& point : points)
				{
					while (hull.size() >= start + 2 && Turn(hull[hull.size() - 2], hull.back(), point) <= 0.0)
						hull.pop_back();
					hull.push_back(point);
				}
				hull.pop_back();
				std::ranges::reverse(points);
			}
			return hull;
		}

		/// Points that hardly change a line taken out
		void Simplify(const std::vector<Point>& points, std::size_t from, std::size_t to, std::vector<std::uint8_t>& keep)
		{
			constexpr double least = 0.75;
			double most = 0.0;
			std::size_t farthest = from;
			const auto &a = points[from], &b = points[to];
			const double length = std::hypot(b.x - a.x, b.y - a.y);
			for (std::size_t i = from + 1; i < to; ++i)
			{
				const double off = length > 0.0 ? std::abs(Turn(a, b, points[i])) / length : std::hypot(points[i].x - a.x, points[i].y - a.y);
				if (off > most)
				{
					most = off;
					farthest = i;
				}
			}
			if (most <= least)
				return;
			keep[farthest] = 1;
			Simplify(points, from, farthest, keep);
			Simplify(points, farthest, to, keep);
		}
	}

	SelectArea SelectArea::Box(const Point& a, const Point& b)
	{
		// one that wasn't dragged still has a pixel
		const double left = std::min(a.x, b.x) - 0.5, right = std::max(a.x, b.x) + 0.5, top = std::min(a.y, b.y) - 0.5, bottom = std::max(a.y, b.y) + 0.5;
		SelectArea area;
		area.pieces_.push_back({{left, top}, {right, top}, {right, bottom}, {left, bottom}});
		return area;
	}

	SelectArea SelectArea::Circle(const Point& from, const Point& to, double radius)
	{
		constexpr int sides = 24;
		std::vector<Point> points;
		for (int i = 0; i < sides; ++i)
		{
			const double turn = 2.0 * std::numbers::pi * i / sides;
			// as large as the circle, half in and half out
			const double x = std::cos(turn) * radius * 1.0043, y = std::sin(turn) * radius * 1.0043;
			points.push_back({from.x + x, from.y + y});
			points.push_back({to.x + x, to.y + y});
		}
		SelectArea area;
		area.whole_ = false;
		area.pieces_.push_back(Hull(std::move(points)));
		return area;
	}

	SelectArea SelectArea::Lasso(std::vector<Point> points)
	{
		SelectArea area;
		if (points.size() < 3)
			return area;
		points.push_back(points.front());
		std::vector<std::uint8_t> keep(points.size());
		keep.front() = keep[points.size() / 2] = 1;
		Simplify(points, 0, points.size() / 2, keep);
		Simplify(points, points.size() / 2, points.size() - 1, keep);
		std::vector<Point> corners;
		for (std::size_t i = 0; i + 1 < points.size(); ++i)
		{
			if (keep[i])
				corners.push_back(points[i]);
		}

		// from top to bottom, cut wherever a side starts, ends or crosses another
		struct Line
		{
			Point high;
			Point low;

			double At(double y) const { return high.x + (low.x - high.x) * (y - high.y) / (low.y - high.y); }
		};
		std::vector<Line> lines;
		std::vector<double> cuts;
		for (std::size_t i = 0; i < corners.size(); ++i)
		{
			const auto &a = corners[i], &b = corners[(i + 1) % corners.size()];
			cuts.push_back(a.y);
			if (a.y != b.y)
				lines.push_back(a.y < b.y ? Line{a, b} : Line{b, a});
		}
		for (std::size_t i = 0; i < lines.size(); ++i)
		{
			for (std::size_t j = i + 1; j < lines.size(); ++j)
			{
				const double high = std::max(lines[i].high.y, lines[j].high.y), low = std::min(lines[i].low.y, lines[j].low.y);
				if (high >= low)
					continue;
				const double before = lines[i].At(high) - lines[j].At(high), after = lines[i].At(low) - lines[j].At(low);
				if (before * after < 0.0)
					cuts.push_back(high + (low - high) * before / (before - after));
			}
		}
		std::ranges::sort(cuts);
		/// Between two lines, and where it started
		std::map<std::pair<std::size_t, std::size_t>, double> open;
		const auto close = [&](const std::pair<std::size_t, std::size_t>& between, double high, double low) {
			const auto &left = lines[between.first], &right = lines[between.second];
			area.pieces_.push_back({{left.At(high), high}, {right.At(high), high}, {right.At(low), low}, {left.At(low), low}});
		};
		double last = cuts.front();
		for (std::size_t i = 0; i + 1 < cuts.size(); ++i)
		{
			const double high = cuts[i], low = cuts[i + 1], middle = (high + low) * 0.5;
			if (low - high < 1.0e-6)
				continue;
			std::vector<std::pair<double, std::size_t>> across;
			for (std::size_t line = 0; line < lines.size(); ++line)
			{
				if (lines[line].high.y < middle && lines[line].low.y > middle)
					across.emplace_back(lines[line].At(middle), line);
			}
			std::ranges::sort(across);
			std::map<std::pair<std::size_t, std::size_t>, double> goes;
			for (std::size_t k = 0; k + 1 < across.size(); k += 2)
			{
				const std::pair between{across[k].second, across[k + 1].second};
				const auto was = open.find(between);
				goes.emplace(between, was != open.end() ? was->second : high);
			}
			for (const auto& [between, start] : open)
			{
				if (!goes.contains(between))
					close(between, start, last);
			}
			open = std::move(goes);
			last = low;
		}
		for (const auto& [between, start] : open)
			close(between, start, last);
		return area;
	}

	bool SelectArea::Has(const Point& point) const
	{
		return std::ranges::any_of(pieces_, [&](const Piece& piece) {
			bool left = false, right = false;
			for (std::size_t i = 0; i < piece.size(); ++i)
			{
				const double turn = Turn(piece[i], piece[(i + 1) % piece.size()], point);
				left = left || turn > 0.0;
				right = right || turn < 0.0;
			}
			return !(left && right);
		});
	}

	Region RegionOf(const Camera& camera, int height, const SelectArea::Piece& piece)
	{
		const auto forward = camera.Forward(), right = camera.Right(), up = camera.Up();
		Point middle;
		for (const auto& point : piece)
		{
			middle.x += point.x / static_cast<double>(piece.size());
			middle.y += point.y / static_cast<double>(piece.size());
		}
		const auto inside = camera.RayAt(middle.x, middle.y, height);
		std::vector<Plane> planes;
		for (std::size_t i = 0; i < piece.size(); ++i)
		{
			const auto &a = piece[i], &b = piece[(i + 1) % piece.size()];
			// a corner of a lasso can be two in one place
			if (std::hypot(b.x - a.x, b.y - a.y) < 1.0e-6)
				continue;
			const auto ray = camera.RayAt(a.x, a.y, height);
			const auto out = camera.orthographic ? right * (b.y - a.y) + up * (b.x - a.x) : Cross(ray.along, camera.RayAt(b.x, b.y, height).along);
			Plane plane{math::Normalized(out)};
			plane.distance = Dot(plane.normal, ray.from);
			const double side = camera.orthographic ? Dot(plane.normal, inside.from - ray.from) : Dot(plane.normal, inside.along);
			if (side < 0.0)
				plane = {-plane.normal, -plane.distance};
			planes.push_back(plane);
		}
		planes.push_back({forward, Dot(forward, inside.from) + (camera.orthographic ? 0.0 : NearPlane)});
		return Region(std::move(planes));
	}

	bool PicksThrough(const Editor& editor, const ViewState& view)
	{
		return editor.xray || view.shading == Shading::Wireframe;
	}

	namespace
	{
		/// Whether an object hides what's behind it. Lines and entities' boxes don't
		bool Hides(const Object& object)
		{
			return !std::holds_alternative<std::monostate>(object.shape) && !std::holds_alternative<CurvePtr>(object.shape) && !IsTrigger(object);
		}

		/// Whether other objects are in front of a place in the world
		class Blockers
		{
		public:
			Blockers(const Editor& editor, const Camera& camera) : editor_(editor), camera_(camera), from_(camera.Position()), forward_(camera.Forward())
			{
				if (camera.orthographic)
					from_ = camera.RayAt(0.0, 0.0, 1).from;
			}

			bool operator()(const Vector3d& place, Id self) const
			{
				PickChoice choice;
				choice.locked = true;
				choice.backs = false;
				choice.slope = 0.0;
				choice.skip = [&](const Object& object) { return object.id == self || !Hides(object); };
				Ray ray{from_, place - from_, 1.0};
				if (camera_.orthographic)
				{
					const double depth = Dot(place - from_, forward_);
					ray = {place - forward_ * depth, forward_ * depth, 1.0};
				}
				const double length = Length(ray.along);
				if (!(length > 0.0))
					return false;
				// what it lies on isn't in front of it
				ray.most = std::max(0.0, 1.0 - 0.05 / length - 1.0e-9);
				return Pick(editor_.Map(), editor_.Places(), ray, choice).object != nullptr;
			}

		private:
			const Editor& editor_;
			const Camera& camera_;
			Vector3d from_;
			Vector3d forward_;
		};

		/// The mesh in Edit Mode as a view sees it
		class SeenMesh
		{
		public:
			SeenMesh(const Editor& editor, const ViewState& view, const Camera& camera)
				: editor_(editor), camera_(camera), height_(view.height), mesh_(editor.EditedMesh()), through_(PicksThrough(editor, view)), blockers_(editor, camera)
			{
				if (!mesh_)
					return;
				const auto& placement = editor.Shown(editor.Editing())->placement;
				space_ = std::make_unique<const Space>(MatrixOf(placement), InverseOf(placement));
				scale_ = placement.scale;
				tree_ = TreeOf(*mesh_);
				choice_.showing = {mesh_.get(), through_};
				if (through_)
					return;
				Eye eye;
				eye.parallel = camera.orthographic;
				const auto forward = camera.Forward();
				eye.point = camera.orthographic ? math::Normalized(math::VectorRotate(forward, space_->inverse)) : math::VectorTransform(camera.Position(), space_->inverse);
				if (camera.orthographic && camera.cut)
				{
					const auto from = math::VectorTransform(camera.RayAt(0.0, 0.0, height_).from, space_->inverse);
					const auto normal = math::Normalized(math::VectorIRotate(forward, space_->matrix));
					eye.cut = Plane{normal, Dot(normal, from)};
				}
				choice_.eye = eye;
				if (Blocked())
					choice_.covered = [this](const Vector3d& own) { return blockers_(math::VectorTransform(own, space_->matrix), editor_.Editing()); };
			}

			explicit operator bool() const { return mesh_ && tree_; }
			bool Through() const { return through_; }
			const hammermesh::MeshData& Mesh() const { return *mesh_; }
			const MeshTree& Tree() const { return *tree_; }
			/// With what's hidden behind left out, unless it picks through
			const MeshChoice& Seen() const { return choice_; }
			MeshChoice All() const { return {false, std::nullopt, choice_.showing}; }

			Region Own(const SelectArea::Piece& piece) const { return RegionOf(camera_, height_, piece).Into(space_->matrix, space_->inverse); }

			Vector3d Place(std::uint32_t vertex) const
			{
				const auto& at = mesh_->positions[vertex];
				return {at.x, at.y, at.z};
			}
			Vector3d Middle(std::uint32_t face) const
			{
				const auto first = mesh_->FaceStart(face), count = mesh_->FaceSize(face);
				const auto start = Place(mesh_->cornerVerts[first]);
				Vector3d sum;
				for (auto c = first; c < first + count; ++c)
					sum += Place(mesh_->cornerVerts[c]) - start;
				return start + sum / static_cast<double>(count);
			}
			Camera::Seen See(const Vector3d& own) const { return camera_.See(math::VectorTransform(own, space_->matrix), height_); }
			double Near() const { return camera_.orthographic ? -Box::Infinity : NearPlane; }

			bool Covered(const Vector3d& own, std::uint32_t vertex = MeshTree::None, std::uint32_t other = MeshTree::None) const
			{
				return choice_.eye && (tree_->Covered(own, *choice_.eye, choice_.showing, vertex, other) || (choice_.covered && choice_.covered(own)));
			}
			std::optional<MeshHit> Hit(double x, double y) const
			{
				const auto ray = camera_.RayAt(x, y, height_);
				const auto hit = tree_->Cast({math::VectorTransform(ray.from, space_->inverse), math::VectorRotate(ray.along, space_->inverse), ray.most}, choice_.showing, scale_);
				return hit && !(choice_.covered && choice_.covered(hit->point)) ? hit : std::nullopt;
			}

		private:
			/// Whether anything that could be in front of it is there at all
			bool Blocked() const
			{
				const auto world = editor_.Places().BoundsOf(editor_.Editing());
				if (world.Empty())
					return false;
				const auto forward = camera_.Forward();
				double farthest = -Box::Infinity, left = Box::Infinity, right = -Box::Infinity, top = Box::Infinity, bottom = -Box::Infinity;
				bool behind = false;
				for (int i = 0; i < 8; ++i)
				{
					const auto seen = camera_.See(world.Corner(i), height_);
					farthest = std::max(farthest, Dot(forward, world.Corner(i)));
					behind = behind || (!camera_.orthographic && seen.depth < NearPlane);
					left = std::min(left, seen.x), right = std::max(right, seen.x);
					top = std::min(top, seen.y), bottom = std::max(bottom, seen.y);
				}
				// all the view when it's in the mesh
				constexpr double wide = 16384.0;
				if (behind)
					left = top = -wide, right = bottom = wide;
				const auto area = SelectArea::Box({std::max(left, -wide), std::max(top, -wide)}, {std::min(right, wide), std::min(bottom, wide)});
				auto planes = RegionOf(camera_, height_, area.Pieces().front()).Planes();
				planes.push_back({-forward, -farthest});
				bool any = false;
				editor_.Places().Each(Region(std::move(planes)), [&](const ObjectPtr& object, const Box&) { any = any || (object->id != editor_.Editing() && !object->hidden && Hides(*object)); });
				return any;
			}

			const Editor& editor_;
			const Camera& camera_;
			int height_;
			MeshPtr mesh_;
			MeshTreePtr tree_;
			struct Space
			{
				math::Matrix3x4d matrix;
				math::Matrix3x4d inverse;
			};
			std::unique_ptr<const Space> space_;
			Vector3d scale_;
			bool through_;
			MeshChoice choice_;
			Blockers blockers_;
		};

		void Tidy(std::vector<std::uint32_t>& numbers)
		{
			std::ranges::sort(numbers);
			const auto twice = std::ranges::unique(numbers);
			numbers.erase(twice.begin(), twice.end());
		}
	}

	std::vector<std::uint32_t> PartsIn(const Editor& editor, const ViewState& view, const Camera& camera, const SelectArea& area, PartKind kind)
	{
		const SeenMesh seen(editor, view, camera);
		if (!seen)
			return {};
		std::vector<Region> regions;
		for (const auto& piece : area.Pieces())
			regions.push_back(seen.Own(piece));
		const auto gather = [&](auto&& find) {
			std::vector<std::uint32_t> all;
			for (const auto& region : regions)
			{
				auto some = find(region);
				if (all.empty())
					all = std::move(some);
				else
					all.insert(all.end(), some.begin(), some.end());
			}
			if (regions.size() > 1)
				Tidy(all);
			return all;
		};
		if (kind == PartKind::Vertices)
			return gather([&](const Region& region) { return seen.Tree().Vertices(region, seen.Seen()); });
		if (kind == PartKind::Faces)
		{
			auto faces = gather([&](const Region& region) { return seen.Tree().Faces(region, seen.Seen()); });
			// by the dots in their middles, as nothing else says which of those behind each other
			if (seen.Through())
			{
				std::erase_if(faces, [&](std::uint32_t face) {
					const auto middle = seen.Middle(face);
					return std::ranges::none_of(regions, [&](const Region& region) { return region.Contains(middle); });
				});
			}
			return faces;
		}
		auto edges = gather([&](const Region& region) { return seen.Tree().Edges(region, seen.Seen()); });
		if (!area.PrefersWhole() || edges.empty())
			return edges;
		std::vector<std::uint8_t> in(seen.Mesh().VertexCount());
		for (const auto vertex : gather([&](const Region& region) { return seen.Tree().Vertices(region, seen.All()); }))
			in[vertex] = 1;
		std::vector<std::uint32_t> whole;
		std::ranges::copy_if(edges, std::back_inserter(whole), [&](std::uint32_t edge) {
			const auto [a, b] = seen.Mesh().edges[edge];
			return in[a] && in[b];
		});
		return whole.empty() ? edges : whole;
	}

	namespace
	{
		/// Places on an object to look at, up to most: the middles of faces towards the eye, then nearly their corners
		std::vector<Vector3d> SamplesOf(const Object& object, const Box& world, const Camera& camera, std::size_t most)
		{
			std::vector<Vector3d> places;
			if (const auto* mesh = std::get_if<MeshPtr>(&object.shape); mesh && *mesh && (*mesh)->FaceCount())
			{
				const auto& data = **mesh;
				const auto matrix = MatrixOf(object.placement);
				const auto from = camera.Position(), forward = camera.Forward();
				// a mirrored one has its corners the other way round
				const double side = Dot(Cross(matrix.Column(0), matrix.Column(1)), matrix.Column(2)) < 0.0 ? -1.0 : 1.0;
				const std::size_t faces = std::min<std::size_t>(data.FaceCount(), std::max<std::size_t>(8, most));
				std::vector<Vector3d> corners, later;
				for (std::size_t i = 0; i < faces && places.size() < most; ++i)
				{
					const auto face = static_cast<std::uint32_t>(i * data.FaceCount() / faces);
					const auto first = data.FaceStart(face), count = data.FaceSize(face);
					corners.clear();
					Vector3d middle, out;
					for (auto c = first; c < first + count; ++c)
					{
						const auto& at = data.positions[data.cornerVerts[c]];
						// from the middle of it, as it can be far out
						corners.push_back(math::VectorTransform(Vector3d{at.x, at.y, at.z}, matrix) - world.Centre());
						middle += corners.back() / static_cast<double>(count);
						if (corners.size() > 2)
							out += Cross(corners[corners.size() - 1] - corners[0], corners[corners.size() - 2] - corners[0]);
					}
					middle += world.Centre();
					if (Dot(out, camera.orthographic ? forward : middle - from) * side >= 0.0)
						continue;
					places.push_back(middle);
					for (const auto& corner : corners)
						later.push_back(math::Lerp(middle, corner + world.Centre(), 0.95));
				}
				for (std::size_t i = 0; i < later.size() && places.size() < most; ++i)
					places.push_back(later[i]);
				return places;
			}
			places.push_back(world.Centre());
			for (int i = 0; i < 8 && places.size() < most; ++i)
				places.push_back(math::Lerp(world.Centre(), world.Corner(i), 0.95));
			return places;
		}

		/// Takes out the ones with something in front of them
		void OnlySeen(const Editor& editor, const ViewState& view, const Camera& camera, const SelectArea& area, const std::vector<Region>& regions, std::vector<ObjectPtr>& objects)
		{
			if (objects.empty())
				return;
			Point low{Box::Infinity, Box::Infinity}, high{-Box::Infinity, -Box::Infinity};
			for (const auto& piece : area.Pieces())
			{
				for (const auto& point : piece)
				{
					low = {std::min(low.x, point.x), std::min(low.y, point.y)};
					high = {std::max(high.x, point.x), std::max(high.y, point.y)};
				}
			}
			// what's hit all over it, for big things that show only somewhere
			constexpr double most = 16384.0;
			const double wide = high.x - low.x, tall = high.y - low.y, apart = std::max(3.0, std::sqrt(wide * tall / most));
			const auto across = static_cast<std::size_t>(wide / apart) + 1, down = static_cast<std::size_t>(tall / apart) + 1;
			PickChoice choice;
			choice.locked = true;
			choice.backs = false;
			choice.slope = 0.0;
			choice.skip = [](const Object& object) { return !Hides(object); };
			std::vector<Id> hit(across * down);
			ForEach(hit.size(), 64, Threads::All, [&](std::size_t i) {
				const Point at{low.x + (static_cast<double>(i % across) + 0.5) * wide / static_cast<double>(across), low.y + (static_cast<double>(i / across) + 0.5) * tall / static_cast<double>(down)};
				if (!area.Has(at))
					return;
				if (const auto picked = Pick(editor.Map(), editor.Places(), camera.RayAt(at.x, at.y, view.height), choice); picked.object)
					hit[i] = picked.object->id;
			});
			std::unordered_set<Id> seen(hit.begin(), hit.end());

			std::vector<std::uint8_t> shown(objects.size());
			std::vector<std::size_t> left;
			for (std::size_t i = 0; i < objects.size(); ++i)
			{
				shown[i] = seen.contains(objects[i]->id);
				if (!shown[i])
					left.push_back(i);
			}
			const Blockers blockers(editor, camera);
			constexpr std::size_t rays = 1000000;
			const std::size_t each = std::clamp<std::size_t>(rays / std::max<std::size_t>(1, left.size()), 2, 24);
			ForEach(left.size(), 64, Threads::All, [&](std::size_t i) {
				const auto& object = objects[left[i]];
				const auto places = SamplesOf(*object, editor.Places().BoundsOf(object->id), camera, each);
				shown[left[i]] = std::ranges::any_of(places, [&](const Vector3d& place) {
					// with few of them those beside the area count too
					return (each < 4 || std::ranges::any_of(regions, [&](const Region& region) { return region.Contains(place); })) && !blockers(place, object->id);
				});
			});
			std::size_t i = 0;
			std::erase_if(objects, [&](const ObjectPtr&) { return !shown[i++]; });
		}
	}

	std::vector<ObjectPtr> ObjectsIn(const Editor& editor, const ViewState& view, const Camera& camera, const SelectArea& area)
	{
		std::vector<Region> regions;
		for (const auto& piece : area.Pieces())
			regions.push_back(RegionOf(camera, view.height, piece));
		std::vector<ObjectPtr> objects;
		PickChoice choice;
		if (view.shading == Shading::Wireframe)
			choice.lines = [](const Object&) { return true; };
		if (regions.size() == 1)
			objects = PickIn(editor.Map(), editor.Places(), regions.front(), false, choice);
		else
		{
			std::vector<std::vector<ObjectPtr>> found(regions.size());
			ForEach(regions.size(), 1, Threads::All, [&](std::size_t i) { found[i] = PickIn(editor.Map(), editor.Places(), regions[i], false, choice, Threads::One); });
			for (auto& some : found)
				std::ranges::move(some, std::back_inserter(objects));
			const auto id = [](const ObjectPtr& object) { return object->id; };
			std::ranges::sort(objects, {}, id);
			const auto twice = std::ranges::unique(objects, {}, id);
			objects.erase(twice.begin(), twice.end());
		}
		if (!PicksThrough(editor, view))
			OnlySeen(editor, view, camera, area, regions, objects);
		return objects;
	}

	namespace
	{
		struct Near
		{
			std::uint32_t index = MeshParts::None;
			/// Both added up, across and down, as Blender measures it
			double distance = 0.0;
			/// With the selected ones farther away
			double biased = 0.0;
			Vector3d place;
		};

		/// The nearest one of some, in squares that get bigger. find( region ) gives the ones in one, measure( near ) how far
		/// it is and where, false for one that isn't there. covered( near ) for one that isn't seen
		template <class Find, class Measure, class Covered>
		std::optional<Near> Nearest(const SeenMesh& seen, double x, double y, double limit, const std::vector<std::uint8_t>& selected, std::uint32_t last, Find&& find, Measure&& measure,
			Covered&& covered)
		{
			double done = -1.0;
			for (const double half : {8.0, 24.0, PickReach})
			{
				const double most = std::min(half, limit);
				const auto region = seen.Own(SelectArea::Box({x - half, y - half}, {x + half, y + half}).Pieces().front());
				std::vector<Near> found;
				for (const auto index : find(region))
				{
					Near near;
					near.index = index;
					if (!measure(near))
						continue;
					near.biased = near.distance + (seen.Through() && index < selected.size() && selected[index] ? SelectedBias : 0.0);
					if (near.distance < limit && near.biased <= most && near.biased > done)
						found.push_back(near);
				}
				// again at the same place goes on to the next one there
				if (last != MeshParts::None && done < 0.0)
				{
					const auto next = std::ranges::min_element(found, {}, [&](const Near& near) { return near.biased < SamePlace && near.index > last ? near.index : MeshParts::None; });
					if (next != found.end() && next->biased < SamePlace && next->index > last)
						return *next;
				}
				std::ranges::sort(found, [](const Near& a, const Near& b) { return a.biased < b.biased || (a.biased == b.biased && a.index < b.index); });
				for (const auto& near : found)
				{
					if (!covered(near))
						return near;
				}
				if (half >= limit)
					break;
				done = most;
			}
			return std::nullopt;
		}

		double Apart(const Camera::Seen& at, double x, double y)
		{
			return std::abs(at.x - x) + std::abs(at.y - y);
		}
	}

	PartAt PartUnder(const Editor& editor, const ViewState& view, const Camera& camera, double x, double y, std::uint8_t kinds, const PartAt& last)
	{
		const SeenMesh seen(editor, view, camera);
		const auto parts = editor.Parts();
		if (!seen || !parts || !parts->Fits(seen.Mesh()))
			return {};
		const auto& mesh = seen.Mesh();
		const auto before = [&](PartKind kind) { return last.kind == kind && seen.Through() ? last.index : MeshParts::None; };
		const auto wants = [&](PartKind kind) { return (kinds & MeshParts::Bit(kind)) != 0; };
		double limit = PickReach;
		PartAt found, face;
		if (wants(PartKind::Faces))
		{
			const auto middle = [&](Near& near) {
				near.place = seen.Middle(near.index);
				const auto at = seen.See(near.place);
				near.distance = Apart(at, x, y);
				return at.depth > seen.Near();
			};
			if (const auto under = seen.Hit(x, y))
				face = {PartKind::Faces, under->face};
			if (seen.Through())
			{
				if (const auto near = Nearest(seen, x, y, limit, parts->faces, before(PartKind::Faces), [&](const Region& region) { return seen.Tree().Faces(region, seen.All()); }, middle, [](const Near&) { return false; }))
				{
					found = {PartKind::Faces, near->index};
					limit = std::min(PickReach / 2.0, near->distance);
				}
			}
			else if (face)
			{
				found = face;
				Near near;
				near.index = face.index;
				middle(near);
				limit = std::min(PickReach / 2.0, near.distance);
			}
		}
		if (wants(PartKind::Edges) && limit > 0.0)
		{
			double t = 0.0;
			const auto along = [&](Near& near) {
				const auto [a, b] = mesh.edges[near.index];
				auto from = seen.Place(a), to = seen.Place(b);
				auto start = seen.See(from), end = seen.See(to);
				const double least = seen.Near();
				if (start.depth <= least && end.depth <= least)
					return false;
				if (start.depth < least || end.depth < least)
				{
					const auto cut = math::Lerp(from, to, (least - start.depth) / (end.depth - start.depth));
					(start.depth < least ? from : to) = cut;
					start = seen.See(from);
					end = seen.See(to);
				}
				const double wide = end.x - start.x, tall = end.y - start.y, length = wide * wide + tall * tall;
				t = length > 0.0 ? std::clamp(((x - start.x) * wide + (y - start.y) * tall) / length, 0.0, 1.0) : 0.0;
				near.distance = std::abs(start.x + wide * t - x) + std::abs(start.y + tall * t - y);
				// farther along it the farther away it goes
				if (!camera.orthographic)
					t = t * start.depth / (end.depth + t * (start.depth - end.depth));
				near.place = math::Lerp(from, to, t);
				return true;
			};
			const auto near = Nearest(seen, x, y, limit, parts->edges, before(PartKind::Edges), [&](const Region& region) { return seen.Tree().Edges(region, seen.All()); }, along, [&](const Near& at) {
				const auto [a, b] = mesh.edges[at.index];
				return seen.Covered(at.place, a, b);
			});
			if (near)
			{
				found = {PartKind::Edges, near->index};
				const auto [a, b] = mesh.edges[near->index];
				limit = std::min(PickReach / 2.0, Apart(seen.See((seen.Place(a) + seen.Place(b)) * 0.5), x, y));
			}
		}
		if (wants(PartKind::Vertices) && limit > 0.0)
		{
			const auto near = Nearest(seen, x, y, limit, parts->vertices, before(PartKind::Vertices), [&](const Region& region) { return seen.Tree().Vertices(region, seen.All()); }, [&](Near& at) {
				at.place = seen.Place(at.index);
				const auto place = seen.See(at.place);
				at.distance = Apart(place, x, y);
				return place.depth > seen.Near();
			}, [&](const Near& at) { return seen.Covered(at.place, at.index); });
			if (near)
				found = {PartKind::Vertices, near->index};
		}
		// a big face whose middle is far off
		return found ? found : face;
	}
}

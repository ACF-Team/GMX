#include "editor_qt/logic/edited_view.h"

#include "editor/bounds.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	using math::Vector3d;

	std::optional<EditedView> EditedView::Of(const Editor& editor, const ViewState& view)
	{
		const auto mesh = editor.EditedMesh();
		if (!mesh)
			return std::nullopt;
		EditedView seen;
		const auto& placement = editor.Shown(editor.Editing())->placement;
		seen.camera_ = view.camera;
		seen.height_ = view.height;
		seen.scale_ = view.scale;
		seen.mesh_ = mesh;
		seen.space_ = std::make_shared<const Space>(MatrixOf(placement), InverseOf(placement));
		seen.through_ = editor.xray || view.shading == Shading::Wireframe;
		seen.eye_.parallel = view.camera.orthographic;
		seen.eye_.point = seen.eye_.parallel ? seen.OwnWay(view.camera.Forward()) : seen.Own(view.camera.Position());
		return seen;
	}

	const MeshTree& EditedView::Tree() const
	{
		if (!tree_)
			tree_ = TreeOf(*mesh_);
		return *tree_;
	}

	Vector3d EditedView::World(const Vector3d& point) const { return math::VectorTransform(point, space_->world); }
	Vector3d EditedView::Own(const Vector3d& point) const { return math::VectorTransform(point, space_->own); }
	Vector3d EditedView::OwnWay(const Vector3d& way) const { return math::VectorRotate(way, space_->own); }

	std::optional<std::pair<FlatLine::Point, FlatLine::Point>> EditedView::SeeLine(Vector3d a, Vector3d b) const
	{
		auto from = See(a), to = See(b);
		if (!camera_.orthographic)
		{
			constexpr double near = 1.0;
			if (from.depth < near && to.depth < near)
				return std::nullopt;
			if (from.depth < near)
				from = See(math::Lerp(a, b, (near - from.depth) / (to.depth - from.depth)));
			else if (to.depth < near)
				to = See(math::Lerp(a, b, (near - from.depth) / (to.depth - from.depth)));
		}
		return std::pair{FlatLine::Point{from.x, from.y}, FlatLine::Point{to.x, to.y}};
	}

	Ray EditedView::RayAt(double x, double y) const
	{
		const auto ray = camera_.RayAt(x, y, height_);
		return {Own(ray.from), OwnWay(ray.along), ray.most};
	}

	double EditedView::AlongLine(const Ray& ray, const Vector3d& a, const Vector3d& b)
	{
		const auto line = b - a, between = a - ray.from;
		const double aa = math::Dot(line, line), ab = math::Dot(line, ray.along), bb = math::Dot(ray.along, ray.along);
		const double size = aa * bb - ab * ab;
		if (!(size > aa * bb * 1.0e-12))
			return 0.0;
		return std::clamp((ab * math::Dot(ray.along, between) - bb * math::Dot(line, between)) / size, 0.0, 1.0);
	}

	double EditedView::PixelAt(const Vector3d& point) const
	{
		const double units = camera_.UnitsPerPixel(height_) * (camera_.orthographic ? 1.0 : std::max(See(point).depth, 1.0e-3) / camera_.distance);
		return units * math::Length(OwnWay(camera_.Right()));
	}

	bool EditedView::Shows(const Vector3d& point, std::uint32_t vertex, std::uint32_t other) const
	{
		return through_ || !Tree().Covered(point, eye_, {mesh_.get(), true}, vertex, other);
	}

	Region EditedView::Around(double x, double y, double reach) const
	{
		return Region(std::array{camera_.RayAt(x - reach, y - reach, height_), camera_.RayAt(x + reach, y - reach, height_), camera_.RayAt(x + reach, y + reach, height_),
						  camera_.RayAt(x - reach, y + reach, height_)})
			.Into(space_->world, space_->own);
	}

	namespace
	{
		// a small place first, there can be thousands in a big one
		template <class Fn>
		EditedView::Nearest Widening(double reach, Fn&& fn)
		{
			for (double within = std::min(6.0, reach);; within = std::min(within * 3.0, reach))
			{
				const auto found = fn(within);
				if (found.which != EditedView::None || within >= reach)
					return found;
			}
		}
	}

	EditedView::Nearest EditedView::VertexAt(double x, double y, double reach, const std::function<bool(std::uint32_t)>& good) const
	{
		return Widening(reach, [&](double within) {
			std::vector<Nearest> found;
			for (const auto v : Tree().Vertices(Around(x, y, within), {.showing = {mesh_.get(), true}}))
			{
				if (good && !good(v))
					continue;
				const auto& p = mesh_->positions[v];
				const Vector3d at(p.x, p.y, p.z);
				const auto seen = See(at);
				if (const double away = std::hypot(seen.x - x, seen.y - y); InFront(seen) && away <= within)
					found.push_back({v, away, 0.0, at});
			}
			std::ranges::sort(found, {}, [](const Nearest& nearest) { return std::pair(nearest.away, nearest.which); });
			for (const auto& nearest : found)
			{
				if (Shows(nearest.at, nearest.which))
					return nearest;
			}
			return Nearest();
		});
	}

	EditedView::Nearest EditedView::EdgeAt(double x, double y, double reach, const std::function<bool(std::uint32_t)>& good) const
	{
		const auto ray = RayAt(x, y);
		return Widening(reach, [&](double within) {
			std::vector<Nearest> found;
			for (const auto e : Tree().Edges(Around(x, y, within), {.showing = {mesh_.get(), true}}))
			{
				if (good && !good(e))
					continue;
				const auto &p = mesh_->positions[mesh_->edges[e].a], &q = mesh_->positions[mesh_->edges[e].b];
				const Vector3d a(p.x, p.y, p.z), b(q.x, q.y, q.z);
				const double t = AlongLine(ray, a, b);
				const auto at = math::Lerp(a, b, t);
				const auto seen = See(at);
				if (const double away = std::hypot(seen.x - x, seen.y - y); InFront(seen) && away <= within)
					found.push_back({e, away, t, at});
			}
			std::ranges::sort(found, {}, [](const Nearest& nearest) { return std::pair(nearest.away, nearest.which); });
			for (const auto& nearest : found)
			{
				if (Shows(nearest.at, mesh_->edges[nearest.which].a, mesh_->edges[nearest.which].b))
					return nearest;
			}
			return Nearest();
		});
	}

	FlatLine DotAt(double x, double y, double size, ShapeColor color)
	{
		const double half = size * 0.5;
		return {{{x - half, y - half}, {x + half, y - half}, {x + half, y + half}, {x - half, y + half}}, color, 1.0f, true, false, color};
	}
}

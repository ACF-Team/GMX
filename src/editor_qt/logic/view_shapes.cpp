#include "editor_qt/logic/view_shapes.h"

#include "editor/bounds.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr double NearPlane = 1.0;
		constexpr std::size_t MostBoxes = 8000;
		/// More than these are only lines
		constexpr std::size_t MostSolid = 2000;
		/// How far from what a view looks at its entities show over a compiled map
		constexpr double EntitiesWithin = 4096.0;

		bool IsTrigger(const Object& object)
		{
			return object.entity && object.entity->classname.Str().starts_with("trigger");
		}
		bool IsPoint(const Object& object)
		{
			return std::holds_alternative<std::monostate>(object.shape);
		}
	}

	Vector3d OutOf(const ShapeBox& box, const int (&face)[4])
	{
		const auto at = (box.corners[face[0]] + box.corners[face[2]]) * 0.5;
		const auto normal = Cross(box.corners[face[1]] - box.corners[face[0]], box.corners[face[3]] - box.corners[face[0]]);
		return (Dot(normal, at - box.middle) < 0.0 ? -normal : normal) / std::max(Length(normal), 1.0e-12);
	}

	double LightOn(const Vector3d& out)
	{
		return 0.86 + 0.24 * Dot(out, Vector3d{-0.36, -0.48, 0.8});
	}

	std::vector<ShapeLine> GridOf(const Camera& camera, const ViewState& state, double grid, int width, int height, double least, const GridColors& colors)
	{
		std::vector<ShapeLine> drawn;
		if (!state.overlays || (!state.grid && !state.axes))
			return drawn;
		const double units = camera.UnitsPerPixel(height);
		double fine = grid;
		while (fine / units < least)
			fine *= 2.0;
		const double coarse = fine * 8.0;
		const auto side = camera.LooksFrom();
		// the two axes the grid lies along
		std::size_t a = 0, b = 1;
		if (side && *side != Viewpoint::Top && *side != Viewpoint::Bottom)
		{
			a = *side == Viewpoint::Front || *side == Viewpoint::Back ? 0 : 1;
			b = 2;
		}
		const std::size_t other = 3 - a - b;
		const bool flat = side && camera.orthographic;
		const double whole = std::hypot(width, height) * units * (flat ? 0.5 : 2.0);
		// on what they lie on, never cut away
		const double depth = flat ? camera.target[other] + (camera.cut ? camera.Forward()[other] * (*camera.cut + 1.0) : 0.0) : 0.0;
		auto lines = [&](std::size_t along, std::size_t across, double step, ShapeColor color) {
			// far away the fine ones would run into each other
			const double reach = !flat && step < coarse ? whole * 0.25 : whole;
			const double middle = camera.target[across];
			for (double at = std::ceil((middle - reach) / step) * step; at <= middle + reach; at += step)
			{
				if (std::abs(at) < step * 0.001)
					continue;
				ShapeLine line;
				line.from[across] = line.to[across] = at;
				line.from[along] = camera.target[along] - reach;
				line.to[along] = camera.target[along] + reach;
				line.from[other] = line.to[other] = depth;
				line.color = color;
				drawn.push_back(line);
			}
		};
		if (state.grid)
		{
			for (auto [step, color] : {std::pair(fine, colors.fine), std::pair(coarse, colors.coarse)})
			{
				lines(a, b, step, color);
				lines(b, a, step, color);
			}
		}
		if (state.axes)
		{
			for (auto axis : {a, b})
			{
				ShapeLine line;
				line.from[axis] = camera.target[axis] - whole;
				line.to[axis] = camera.target[axis] + whole;
				if (flat && camera.cut)
					line.from[other] = line.to[other] = depth;
				line.color = colors.axes[axis];
				line.width = flat ? 1.0f : 1.5f;
				drawn.push_back(line);
			}
		}
		return drawn;
	}

	std::vector<ShapeBox> BoxesIn(const Editor& editor, const Camera& camera, Shading shading, int width, int height, bool level)
	{
		struct Found
		{
			ObjectPtr object;
			Box world;
			double depth;
			double size;
		};
		const auto forward = camera.Forward(), from = camera.Position();
		const double units = camera.UnitsPerPixel(height);
		std::vector<Found> found;
		auto add = [&](ObjectPtr object) {
			const auto world = editor.Places().BoundsOf(object->id);
			const double radius = Length(world.Size()) * 0.5, depth = Dot(world.Centre() - from, forward);
			const double pixel = camera.orthographic ? units : units * std::max(depth - radius, NearPlane) / camera.distance;
			if (radius >= pixel * 1.5)
				found.push_back({std::move(object), world, depth, radius / pixel});
		};
		if (level)
		{
			Box near;
			near.Add(camera.target - Vector3d{EntitiesWithin, EntitiesWithin, EntitiesWithin});
			near.Add(camera.target + Vector3d{EntitiesWithin, EntitiesWithin, EntitiesWithin});
			for (auto& seen : editor.Places().In(near))
			{
				if ((IsPoint(*seen.object) || IsTrigger(*seen.object)) && !editor.selection.Has(seen.object->id))
					add(std::move(seen.object));
			}
			std::size_t left = MostBoxes;
			for (auto id = editor.selection.Ids().begin(); id != editor.selection.Ids().end() && left; ++id, --left)
			{
				if (auto object = editor.Map().Objects().Find(*id); object && !editor.Places().BoundsOf(*id).Empty())
					add(std::move(object));
			}
		}
		else
		{
			for (auto& seen : editor.Places().In(camera.Sees(width, height)))
				add(std::move(seen.object));
		}
		if (found.size() > MostBoxes)
		{
			std::ranges::nth_element(found, found.begin() + MostBoxes, std::ranges::greater(), &Found::size);
			found.resize(MostBoxes);
		}
		std::unordered_map<Id, bool> folders;
		std::erase_if(found, [&](const Found& each) {
			const auto& object = *each.object;
			if (object.hidden || !object.folder)
				return object.hidden;
			auto [folder, added] = folders.try_emplace(object.folder, false);
			if (added)
				folder->second = editor.IsHidden(object);
			return folder->second;
		});
		std::ranges::sort(found, std::ranges::greater(), &Found::depth);

		const bool solid = shading != Shading::Wireframe && found.size() <= MostSolid;
		std::vector<ShapeBox> boxes;
		boxes.reserve(found.size());
		for (const auto& each : found)
		{
			auto& box = boxes.emplace_back();
			// a box around it that isn't turned with it, for a big mesh
			const auto& shape = each.object->shape;
			const auto* mesh = std::get_if<MeshPtr>(&shape);
			const bool turned = each.object->placement.angles != Vector3d{} && mesh && *mesh && (*mesh)->VertexCount() <= 1000;
			const auto own = turned ? OwnBoundsOf(*each.object) : each.world;
			const auto matrix = MatrixOf(each.object->placement);
			for (int i = 0; i < 8; ++i)
				box.corners[i] = turned ? math::VectorTransform(own.Corner(i), matrix) : own.Corner(i);
			box.middle = each.world.Centre();
			box.point = IsPoint(*each.object);
			box.selected = editor.selection.Has(each.object->id);
			box.trigger = IsTrigger(*each.object);
			box.solid = solid && !box.point && !box.trigger;
		}
		return boxes;
	}
}

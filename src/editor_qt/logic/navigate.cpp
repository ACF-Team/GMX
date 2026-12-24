#include "editor_qt/logic/navigate.h"

#include "editor/pick.h"
#include "editor/terrain.h"
#include "editor_qt/logic/numbers.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		/// Where nothing is, or something's right in front, moving goes by at least this far
		constexpr double Least = 64.0;
		/// Times how high up a view is, what moving over the sky goes by
		constexpr double SkyTimes = 6.0;
		/// and what turning and panning go by at the most
		constexpr double HorizonTimes = 16.0;

		// a few pixels, for what's thinner than it's easy to hit
		PickChoice ChoiceFor(const Camera& camera, int height)
		{
			PickChoice choice;
			const double units = camera.UnitsPerPixel(height) * 5.0;
			choice.reach = camera.orthographic ? units : 0.0;
			choice.slope = camera.orthographic ? 0.0 : units / camera.distance;
			// as they're drawn
			choice.backs = false;
			return choice;
		}

		struct Hit
		{
			double depth = 0.0;
			ObjectPtr object;
		};

		/// The nearest thing the ray goes into, deeper than past
		std::optional<Hit> HitOf(const Editor& editor, const Camera& camera, Ray ray, int height, double past = 0.0)
		{
			auto choice = ChoiceFor(camera, height);
			choice.locked = true;
			choice.skip = [](const Object& object) { return IsTrigger(object); };
			const auto forward = camera.Forward(), eye = camera.Position();
			if (past > 0.0)
				ray.from = ray.At(past / Dot(ray.along, forward));
			auto hit = Pick(editor.Map(), editor.Places(), ray, choice);
			// it may start in a prop's box
			if (hit.object && hit.along <= 0.0)
			{
				auto all = PickAll(editor.Map(), editor.Places(), ray, choice);
				const auto next = std::ranges::find_if(all, [](const Picked& each) { return each.along > 0.0; });
				hit = next != all.end() ? std::move(*next) : Picked{};
			}
			return hit.object ? std::optional(Hit{Dot(hit.point - eye, forward), hit.object}) : std::nullopt;
		}

		std::optional<Hit> HitAt(const Editor& editor, const ViewState& view, double x, double y, double past = 0.0)
		{
			return HitOf(editor, view.camera, view.camera.RayAt(x, y, view.height), view.height, past);
		}

		struct Ground
		{
			ObjectPtr object;
			double height = 0.0;
		};

		/// The ground over or under a place. Where several are, the one that's drawn
		std::optional<Ground> GroundOver(const Editor& editor, const Vector3d& at)
		{
			PickChoice choice;
			choice.locked = true;
			choice.slope = 0.0;
			choice.skip = [](const Object& object) { return !std::holds_alternative<HeightmapPtr>(object.shape); };
			std::optional<Ground> top;
			double order = 0.0;
			for (auto& hit : PickAll(editor.Map(), editor.Places(), {{at.x, at.y, FarthestPlace}, {0.0, 0.0, -1.0}}, choice))
			{
				const auto* text = hit.object->settings ? FindSetting(*hit.object->settings, "order") : nullptr;
				const double its = text ? ParseNumber(*text).value_or(0.0) : 0.0;
				if (top && its <= order)
					continue;
				order = its;
				top = Ground{std::move(hit.object), hit.point.z};
			}
			return top;
		}

		/// How far it's down to something, or up to the ground from under it
		std::optional<double> HighUp(const Editor& editor, const ViewState& view)
		{
			const auto eye = view.camera.Position();
			auto down = view.camera;
			down.pitch = 90.0;
			down.distance = 1.0;
			down.target = eye - Vector3d{0.0, 0.0, 1.0};
			std::optional<double> high;
			if (const auto under = HitOf(editor, down, {eye, {0.0, 0.0, -1.0}}, view.height))
				high = under->depth;
			if (const auto ground = GroundOver(editor, eye))
				high = std::min(high.value_or(FarthestPlace), std::abs(eye.z - ground->height));
			return high;
		}

		/// For a place with nothing at it: by how high up it is over the ground. Without one, the grid, but no farther than the nearest thing in the map. leaving is for going
		/// there, which gets no faster the farther it is from everything
		double EmptyDepth(const Editor& editor, const ViewState& view, double x, double y, bool leaving = false)
		{
			const auto& camera = view.camera;
			if (camera.orthographic)
				return camera.distance;
			if (const auto ground = GroundOver(editor, camera.Position()))
				return std::max(std::abs(camera.Position().z - ground->height) * SkyTimes, Least * 2.0);
			double depth = camera.distance;
			const auto ray = camera.RayAt(x, y, view.height);
			if (const auto near = editor.Places().NearestTo(ray.from); !near.empty())
			{
				const auto at = editor.Places().BoundsOf(near.front().object->id).Centre();
				depth = leaving && Dot(at - ray.from, ray.along) < 0.0 ? std::min(depth, near.front().distance) : near.front().distance;
			}
			if (const double grid = -ray.from.z / ray.along.z * Dot(ray.along, camera.Forward()); view.overlays && view.grid && grid > 0.0)
				depth = std::min(depth, grid);
			return std::max(depth, Least * 2.0);
		}
	}

	std::vector<ObjectPtr> SelectableAt(const Editor& editor, const ViewState& view, const Camera& camera, double x, double y)
	{
		const auto ray = camera.RayAt(x, y, view.height);
		auto choice = ChoiceFor(camera, view.height);
		choice.lines = [wires = view.shading == Shading::Wireframe](const Object& object) { return wires || IsTrigger(object); };
		std::vector<ObjectPtr> found;
		std::unordered_set<Id> has;
		auto add = [&] {
			for (auto& hit : PickAll(editor.Map(), editor.Places(), ray, choice))
			{
				if (has.insert(hit.object->id).second)
					found.push_back(std::move(hit.object));
			}
		};
		add();
		// inside a trigger's lines, and what the view is in. In wireframe only lines are there
		if (view.shading == Shading::Wireframe)
			return found;
		choice.lines = nullptr;
		choice.backs = true;
		add();
		return found;
	}

	void ZoomAt(const Editor& editor, ViewState& view, double factor, double x, double y)
	{
		auto& camera = view.camera;
		if (!camera.orthographic)
		{
			auto hit = HitAt(editor, view, x, y);
			constexpr double close = Camera::Nearest * 1.01;
			if (factor < 1.0 && hit && hit->depth <= close)
			{
				hit = HitAt(editor, view, x, y, close);
				if (!hit)
					return;
			}
			const double depth = hit ? hit->depth : EmptyDepth(editor, view, x, y, factor < 1.0);
			camera.Reach(factor > 1.0 ? std::max(depth, Least) : depth);
		}
		camera.Zoom(factor, x, y, view.height);
	}

	void ReachAt(const Editor& editor, ViewState& view, double x, double y, Reaching reaching)
	{
		if (view.camera.orthographic)
			return;
		const auto hit = HitAt(editor, view, x, y);
		double depth = hit ? hit->depth : EmptyDepth(editor, view, x, y);
		if (const auto high = reaching == Reaching::Pan && hit ? HighUp(editor, view) : std::nullopt)
			depth = std::min(depth, std::max(*high, Least) * HorizonTimes);
		view.camera.Reach(std::max(depth, Least));
	}

	void ReachMiddle(const Editor& editor, ViewState& view)
	{
		auto& camera = view.camera;
		const auto hit = HitAt(editor, view, 0.0, 0.0);
		if (!hit)
		{
			if (camera.orthographic)
				return;
			// the sky
			if (const auto high = HighUp(editor, view))
				camera.Reach(std::clamp(camera.distance, Least, std::max(*high, Least) * HorizonTimes));
			return;
		}
		// the ground's box has everything in it
		if (!std::holds_alternative<HeightmapPtr>(hit->object->shape) && editor.Places().BoundsOf(hit->object->id).Contains(camera.target) && (camera.orthographic || camera.distance < hit->depth * 2.0))
			return;
		double depth = hit->depth;
		// near the ground, turning around something at the horizon would throw it far off
		if (!camera.orthographic)
		{
			if (const auto high = HighUp(editor, view))
				depth = std::min(depth, std::max(*high, Least) * HorizonTimes);
		}
		camera.Reach(depth);
	}

	double LiftOut(const Editor& editor, const Camera& from, const Camera& to)
	{
		if (from.orthographic || to.orthographic)
			return 0.0;
		const auto start = from.Position(), end = to.Position();
		const auto under = GroundOver(editor, end);
		if (!under || end.z >= under->height + Camera::Nearest)
			return 0.0;
		if (const auto was = GroundOver(editor, start); was && start.z < was->height)
			return 0.0;
		// a tunnel's way in is a hole in the ground
		if (end.z < under->height)
		{
			const auto crossed = PickOn(under->object, {start, end - start});
			if (!crossed || crossed->along > 1.0)
				return 0.0;
		}
		return under->height + Camera::Nearest - end.z;
	}

	void CenterAt(const Editor& editor, ViewState& view, double x, double y)
	{
		auto& camera = view.camera;
		const auto ray = camera.RayAt(x, y, view.height);
		const auto hit = HitAt(editor, view, x, y);
		const double depth = hit ? hit->depth : EmptyDepth(editor, view, x, y);
		const auto was = camera;
		camera.target = ray.At((depth + Dot(camera.Position() - ray.from, camera.Forward())) / Dot(ray.along, camera.Forward()));
		camera.target.z += LiftOut(editor, was, camera);
	}

	void CutThrough(const Editor& editor, ViewState& view, int steps)
	{
		auto& camera = view.camera;
		if (!camera.orthographic)
			return;
		auto whole = camera;
		whole.cut.reset();
		if (const auto span = editor.Places().SpanOf(whole.Sees(view.width, view.height), camera.Forward(), [&](const Object& object) { return !editor.IsHidden(object); }))
			camera.MoveThrough(steps, editor.grid, span->low, span->high, view.height);
	}

	Camera StartOf(const Editor& editor, Camera camera)
	{
		if (const auto& last = editor.LastCameras(); !last.empty())
		{
			// the one that looked the same way, or this one goes where the current one was
			const auto same = std::ranges::find_if(last, [&](const Camera& each) { return each.orthographic == camera.orthographic && (!camera.orthographic || each.LooksFrom() == camera.LooksFrom()); });
			if (same != last.end())
				return *same;
			camera.target = last.front().target;
			camera.distance = last.front().distance;
			camera.cut.reset();
			return camera;
		}
		const Camera fresh;
		if (!camera.orthographic)
		{
			camera.pitch = fresh.pitch;
			camera.yaw = fresh.yaw;
		}
		camera.target = {};
		camera.distance = fresh.distance;
		camera.cut.reset();
		const auto& all = editor.Places().Bounds();
		if (editor.PlayerStart())
			camera.target = *editor.PlayerStart();
		else if (!all.Empty())
		{
			constexpr double huge = 16384.0;
			if (Length(all.Size()) <= huge)
				camera.Frame(all, 1, 1);
			else if (const auto middle = editor.Places().NearestTo(all.Centre()); !middle.empty())
			{
				camera.Frame(editor.Places().BoundsOf(middle.front().object->id), 1, 1);
				camera.distance = std::max(camera.distance, 2048.0);
			}
		}
		return camera;
	}
}

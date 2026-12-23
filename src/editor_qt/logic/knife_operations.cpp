#include "editor_qt/logic/knife_operations.h"

#include "editor/bounds.h"
#include "editor_qt/logic/mesh_tool.h"
#include "editor_qt/logic/view_picture.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr auto None = EditMesh::None;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		using On = MeshPlace::On;

		// In pixels
		constexpr double VertexReach = 10.0;
		constexpr double EdgeReach = 8.0;
		constexpr double SamePlace = 3.0;
		constexpr double AngleStep = 30.0 * std::numbers::pi / 180.0;

		bool Confirms(const Key& key) { return key.name == "Enter" || key.name == "Space" || key.name == "Numpad Enter"; }
		bool Plain(const Key& key, const char* name) { return key.name == name && !key.ctrl && !key.shift && !key.alt; }
	}

	bool KnifeOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		if (!at.view)
			return false;
		at_ = at;
		Follow(editor, at);
		if (started_)
			Press(editor, at);
		drag_ = drag;
		return true;
	}

	bool KnifeOperation::Constrain(const EditedView& view, double& x, double& y) const
	{
		if (!last_ || (angle_ == Angle::Free && axis_ < 0))
			return false;
		const auto from = view.See(last_->at);
		if (!view.InFront(from))
			return false;
		// along a line on screen
		auto onto = [&](double wayX, double wayY) {
			const double length = std::hypot(wayX, wayY);
			if (length < 1e-6)
				return false;
			const double t = ((x - from.x) * wayX + (y - from.y) * wayY) / (length * length);
			x = from.x + wayX * t;
			y = from.y + wayY * t;
			return true;
		};
		const double step = std::max(1.0, view.PixelAt(last_->at)) * 16.0;
		if (axis_ >= 0)
		{
			Vector3d way;
			way[static_cast<std::size_t>(axis_)] = step;
			const auto to = view.See(last_->at + view.OwnWay(way));
			return onto(to.x - from.x, to.y - from.y);
		}
		if (angle_ == Angle::Screen)
		{
			const double angle = std::round(std::atan2(y - from.y, x - from.x) / AngleStep) * AngleStep;
			return onto(std::cos(angle), std::sin(angle));
		}
		// on the face under the mouse, from the cut or edge it goes on from
		const auto hit = view.FaceAt(x, y);
		if (!hit)
			return false;
		const auto& mesh = *view.Mesh();
		auto along = Vector3d();
		if (!cuts_.empty() && math::Distance(cuts_.back().to.at, last_->at) == 0.0)
			along = cuts_.back().from.at - last_->at;
		else
		{
			const auto first = mesh.FaceStart(hit->face), size = mesh.FaceSize(hit->face);
			for (auto c = first; c < first + size && along == Vector3d(); ++c)
			{
				const auto next = c + 1 < first + size ? c + 1 : first;
				const auto &p = mesh.positions[mesh.cornerVerts[c]], &q = mesh.positions[mesh.cornerVerts[next]];
				if (last_->on == On::Vertex ? mesh.cornerVerts[c] == last_->index : last_->on != On::Edge || mesh.cornerEdges[c] == last_->index)
					along = Vector3d(q.x - p.x, q.y - p.y, q.z - p.z);
			}
		}
		along -= hit->normal * math::Dot(along, hit->normal);
		if (math::Normalize(along) == 0.0)
			return false;
		const auto beside = math::Cross(hit->normal, along);
		const auto ray = view.RayAt(x, y);
		const double facing = math::Dot(ray.along, hit->normal);
		if (std::abs(facing) < 1e-9)
			return false;
		const auto to = ray.At(math::Dot(last_->at - ray.from, hit->normal) / facing) - last_->at;
		const double angle = std::round(std::atan2(math::Dot(to, beside), math::Dot(to, along)) / AngleStep) * AngleStep;
		const auto seen = view.See(last_->at + (along * std::cos(angle) + beside * std::sin(angle)) * step);
		return onto(seen.x - from.x, seen.y - from.y);
	}

	void KnifeOperation::Follow(const Editor& editor, const Pointer& at)
	{
		at_ = at;
		now_ = {};
		next_.clear();
		const auto view = at.view ? EditedView::Of(editor, *at.view) : std::nullopt;
		const auto links = editor.EditMeshOf();
		if (!view || !links)
			return;
		double x = at.x, y = at.y;
		const bool constrained = Constrain(*view, x, y);
		const double scale = at.view->scale;

		// earlier cuts count as edges and vertices too
		struct Near
		{
			double away = 1e300;
			MeshPlace place;
		};
		Near vertex, edge;
		auto closer = [&](Near& nearest, double away, double reach, const MeshPlace& place) {
			if (away <= reach && away < nearest.away && (view->Through() || view->Shows(place.at)))
				nearest = {away, place};
		};
		if (!at.ctrl)
		{
			if (const auto found = view->VertexAt(x, y, VertexReach * scale); found.which != None)
				vertex = {found.away, MeshPlace::Vertex(*links, found.which)};
			if (const auto found = view->EdgeAt(x, y, EdgeReach * scale); found.which != None)
			{
				auto place = MeshPlace::Edge(*links, found.which, found.t);
				if (constrained)
				{
					// where the line crosses it, not where it's nearest
					const auto ray = view->RayAt(x, y);
					const auto& eye = view->From();
					const auto out = math::Cross(eye.parallel ? eye.point : last_->at - eye.point, eye.parallel ? ray.from - last_->at : ray.along);
					const double low = math::Dot(links->Position(links->EdgeVertex(found.which, 0)) - last_->at, out), high = math::Dot(links->Position(links->EdgeVertex(found.which, 1)) - last_->at, out);
					if (low != high && (low < 0.0) != (high < 0.0))
						place = MeshPlace::Edge(*links, found.which, low / (low - high));
				}
				if (at.shift)
					place = MeshPlace::Edge(*links, found.which, 0.5);
				edge = {found.away, place};
			}
			for (const auto& cut : cuts_)
			{
				for (const auto& part : cut.parts)
				{
					for (const auto& end : {part.from, part.to})
					{
						const auto seen = view->See(end.at);
						if (view->InFront(seen))
							closer(vertex, std::hypot(seen.x - x, seen.y - y), VertexReach * scale, end);
					}
					const double t = at.shift ? 0.5 : EditedView::AlongLine(view->RayAt(x, y), part.from.at, part.to.at);
					const auto on = math::Lerp(part.from.at, part.to.at, t);
					const auto seen = view->See(on);
					if (view->InFront(seen))
						closer(edge, std::hypot(seen.x - x, seen.y - y), (at.shift ? 4.0 : 1.0) * EdgeReach * scale, {On::Face, part.face, 0.0, on});
				}
			}
		}
		// middles come before corners with Shift
		if (vertex.away < 1e300 && !(at.shift && edge.away < 1e300) && !constrained)
			now_ = vertex.place;
		else if (vertex.away <= 2.0 * scale)
			now_ = vertex.place;
		else if (edge.away < 1e300)
			now_ = edge.place;
		else if (const auto hit = view->FaceAt(x, y))
			now_ = {On::Face, hit->face, 0.0, hit->point};
		else
		{
			const auto ray = view->RayAt(x, y);
			const auto target = view->Own(at.view->camera.target);
			now_.at = ray.At(math::Dot(target - ray.from, ray.along) / math::LengthSqr(ray.along));
		}
		if (last_)
			next_ = PartsOf(editor, *view, *last_, now_);
	}

	std::vector<FaceCut> KnifeOperation::PartsOf(const Editor& editor, const EditedView& view, const MeshPlace& from, const MeshPlace& to) const
	{
		return CutsAlong(*editor.EditMeshOf(), view.Tree(), *view.Mesh(), {from, to, view.From(), through_ || view.Through(), [&](const Vector3d& at) { return view.PixelAt(at) * 0.5; }});
	}

	void KnifeOperation::Add(const Editor& editor, const MeshPlace& to)
	{
		if (const auto view = EditedView::Of(editor, *at_.view); view && last_)
		{
			cuts_.push_back({*last_, to, PartsOf(editor, *view, *last_, to), start_});
			last_ = to;
			fresh_ = false;
		}
	}

	void KnifeOperation::Press(const Editor& editor, const Pointer& at)
	{
		if (!last_)
		{
			last_ = start_ = now_;
			fresh_ = true;
		}
		else if (at.twice)
		{
			// back to where the row started
			if (cuts_.size() > 1)
				Add(editor, start_);
			last_.reset();
		}
		else
			Add(editor, now_);
		pressed_ = at;
		next_.clear();
	}

	void KnifeOperation::Undo()
	{
		if (cuts_.empty() || (last_ && fresh_))
			last_.reset();
		else
		{
			last_ = cuts_.back().from;
			start_ = cuts_.back().start;
			fresh_ = last_->at == start_.at;
			cuts_.pop_back();
		}
	}

	Operation::Step KnifeOperation::On(const Editor& editor, const OperationInput& input)
	{
		switch (input.kind)
		{
		case Kind::Move:
			Follow(editor, input.at);
			return Step::Goes;
		case Kind::Press:
			if (input.button == Button::Left)
			{
				Follow(editor, input.at);
				Press(editor, input.at);
				return Step::Goes;
			}
			if (input.button != Button::Right)
				return Step::Pass;
			if (!last_ && cuts_.empty())
				return Step::Cancelled;
			last_.reset();
			next_.clear();
			return Step::Goes;
		case Kind::Release:
			if (std::exchange(drag_, false) && input.button == Button::Left && last_)
			{
				Follow(editor, input.at);
				if (std::hypot(input.at.x - pressed_.x, input.at.y - pressed_.y) > SamePlace)
				{
					Press(editor, input.at);
					last_.reset();
				}
				return Step::Goes;
			}
			return Step::Same;
		case Kind::Wheel:
			return Step::Pass;
		case Kind::KeyUp:
			return Step::Same;
		case Kind::Key:
			break;
		}
		const auto& key = input.key;
		if (key.name == "Esc")
			return Step::Cancelled;
		if (Confirms(key))
			return std::ranges::all_of(cuts_, [](const Cut& cut) { return cut.parts.empty(); }) ? Step::Cancelled : Step::Done;
		if (key == Key{"Z", true, false, false})
		{
			if (!last_ && cuts_.empty())
				return Step::Cancelled;
			Undo();
		}
		else if (Plain(key, "C"))
			through_ = !through_;
		else if (Plain(key, "A"))
		{
			angle_ = static_cast<Angle>((static_cast<int>(angle_) + 1) % 3);
			axis_ = -1;
		}
		else if (Plain(key, "X") || Plain(key, "Y") || Plain(key, "Z"))
		{
			const int axis = key.name[0] - 'X';
			axis_ = axis_ == axis ? -1 : axis;
			angle_ = Angle::Free;
		}
		else
			return Step::Same;
		Follow(editor, input.at);
		return Step::Goes;
	}

	void KnifeOperation::Do(Stage& stage, bool last)
	{
		if (!last || !stage.Mesh() || !stage.partsBefore)
			return;
		std::vector<FaceCut> parts;
		for (const auto& cut : cuts_)
			parts.insert(parts.end(), cut.parts.begin(), cut.parts.end());
		auto mesh = OpenMesh(stage);
		const auto made = CutFaces(mesh, parts);
		if (made.empty())
			return;
		if (stage.partsBefore->kind != PartKind::Faces)
		{
			mesh.SelectNone();
			for (const auto e : made)
			{
				mesh.SelectEdge(e, true);
				mesh.SelectVertex(mesh.EdgeVertex(e, 0), true);
				mesh.SelectVertex(mesh.EdgeVertex(e, 1), true);
			}
		}
		PutMesh(stage, mesh);
	}

	std::string KnifeOperation::Status(const Editor&) const
	{
		constexpr const char* axes[] = {"X", "Y", "Z"};
		std::string text = "Knife";
		if (through_)
			text += "   Cut Through";
		if (angle_ != Angle::Free)
			text += angle_ == Angle::Screen ? "   Angle: Screen" : "   Angle: Relative";
		if (axis_ >= 0)
			text += std::string("   Axis: ") + axes[axis_];
		return text;
	}

	std::vector<Operation::Hint> KnifeOperation::Hints() const
	{
		return {{"mouse_left", {}, "Cut"}, {"mouse_right", {}, "Stop"}, {{}, "Enter", "Confirm"}, {{}, "Shift", "Midpoint"}, {{}, "Ctrl", "Ignore Snap"}, {{}, "C", "Cut Through"}, {{}, "A", "Angle"},
			{{}, "X Y Z", "Axis"}};
	}

	void KnifeOperation::Draw(const Editor& editor, const ViewState& state, const MarkColors& colors, ViewShapes& shapes) const
	{
		const auto view = EditedView::Of(editor, state);
		if (!view)
			return;
		auto parts = [&](const std::vector<FaceCut>& cuts, ShapeColor color) {
			for (const auto& cut : cuts)
			{
				shapes.over.push_back({view->World(cut.from.at), view->World(cut.to.at), color, static_cast<float>(2.0 * state.scale)});
				for (const auto* end : {&cut.from, &cut.to})
				{
					if (const auto at = view->See(end->at); end->on != On::Face && view->InFront(at))
						shapes.flat.push_back(DotAt(at.x, at.y, 5.0 * state.scale, color));
				}
			}
		};
		for (const auto& cut : cuts_)
			parts(cut.parts, colors.selected);
		if (&state != at_.view)
			return;
		if (last_)
		{
			if (const auto line = view->SeeLine(last_->at, now_.at))
				shapes.flat.push_back({{line->first, line->second}, colors.active, 1.0f, false, true, 0});
			parts(next_, colors.active);
		}
		if (const auto at = view->See(now_.at); view->InFront(at))
			shapes.flat.push_back(DotAt(at.x, at.y, (now_.on == On::Vertex ? 9.0 : now_.on == On::Edge ? 7.0 : 5.0) * state.scale, colors.active));
	}

	void AddKnifeCommands(Editor& editor)
	{
		const auto edit = [&editor] { return editor.mode == Mode::Edit && editor.EditedMesh(); };
		editor.commands.Add({"mesh.knife", "Knife Topology Tool", "Mesh", ParseKeys("K"), {}, [&editor] { editor.Start(std::make_unique<KnifeOperation>()); },
			[&editor, edit] { return editor.pointer.view && editor.view && edit(); }});
		UseTool(editor, "tool.knife");
		editor.toolDrags["tool.knife"] = [edit](const Pointer&) -> OperationPtr { return edit() ? std::make_unique<KnifeOperation>(true) : nullptr; };
		editor.toolClicks["tool.knife"] = [&editor, edit](const Pointer& at) {
			if (!edit())
				return false;
			editor.pointer = at;
			editor.Start(std::make_unique<KnifeOperation>(true));
			return true;
		};
	}
}

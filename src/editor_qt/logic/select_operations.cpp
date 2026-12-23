#include "editor_qt/logic/select_operations.h"

#include "editor_qt/logic/view_picture.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_set>

namespace gmx::editor
{
	using Kind = OperationInput::Kind;
	using Button = OperationInput::Button;

	Selection SelectObjects(const Editor& editor, const Selection& before, const std::vector<ObjectPtr>& found, SelectHow how)
	{
		auto selection = before;
		IdSet ids;
		if (how != SelectHow::Set)
			ids = before.Ids();
		if (how == SelectHow::Remove)
		{
			// a folder it's in is taken apart
			const auto& map = editor.Map().Objects();
			std::unordered_set<Id> folders;
			for (const auto& object : found)
			{
				auto at = object->folder;
				for (int depth = 0; at && depth < 64; ++depth)
				{
					if (ids.contains(at))
						folders.insert(at);
					const auto& folder = map.Find(at);
					at = folder ? folder->folder : Id{};
				}
			}
			for (const auto folder : folders)
				ids.erase(folder);
			for (const auto folder : folders)
			{
				editor.Tree().Inside(folder, [&](const Object& object) {
					if (!IsFolder(object))
						ids.insert(object.id);
				});
			}
			for (const auto& object : found)
				ids.erase(object->id);
		}
		else
		{
			ids.reserve(ids.size() + found.size());
			for (const auto& object : found)
				ids.insert(object->id);
		}
		const bool kept = ids.contains(before.Active());
		selection.Set(std::move(ids));
		if (!kept && how != SelectHow::Remove && !found.empty())
			selection.Add(found.front()->id);
		return selection;
	}

	MeshParts SelectParts(const Editor& editor, const MeshParts& before, const ViewState& view, const SelectArea& area, SelectHow how)
	{
		const auto links = editor.EditMeshOf();
		const auto mesh = editor.EditedMesh();
		if (!links || !mesh)
			return before;
		PartsSelector selector(before, *mesh, *links);
		if (how == SelectHow::Set)
			selector.Clear();
		for (const auto kind : {PartKind::Vertices, PartKind::Edges, PartKind::Faces})
		{
			if (before.Picks(kind))
				selector.Put(kind, PartsIn(editor, view, view.camera, area, kind), how != SelectHow::Remove);
		}
		return selector.Finish();
	}

	namespace
	{
		void Take(Stage& stage, const ViewState& view, const SelectArea& area, SelectHow how)
		{
			if (stage.partsBefore)
				stage.SetParts(std::make_shared<const MeshParts>(SelectParts(stage.editor, *stage.partsBefore, view, area, how)));
			else
				stage.SetSelection(SelectObjects(stage.editor, stage.before, ObjectsIn(stage.editor, view, view.camera, area), how));
		}

		SelectHow HowOf(const Pointer& at, SelectHow otherwise)
		{
			return at.ctrl ? SelectHow::Remove : at.shift ? SelectHow::Add : otherwise;
		}

		/// Dashes that show on anything
		void Outline(ViewShapes& shapes, std::vector<SelectArea::Point> points, bool closed)
		{
			FlatLine line;
			line.points = std::move(points);
			line.closed = closed;
			line.color = 0xff000000;
			shapes.flat.push_back(line);
			line.color = 0xffffffff;
			line.dashed = true;
			shapes.flat.push_back(std::move(line));
		}

		bool Ends(const OperationInput& input)
		{
			return input.kind == Kind::Key && (input.key.name == "Esc" || input.key.name == "Enter" || input.key.name == "Numpad Enter");
		}
	}

	// ---- Box ----

	bool BoxSelectOperation::Begin(const Editor&, const Pointer& at, bool drag)
	{
		from_ = to_ = at;
		if (!waits_)
			how_ = HowOf(at, SelectHow::Set);
		return at.view && (drag || waits_);
	}

	Operation::Step BoxSelectOperation::On(const Editor&, const OperationInput& input)
	{
		if (input.kind == Kind::Move)
		{
			if (moves_ && !waits_)
			{
				from_.x += input.at.x - to_.x;
				from_.y += input.at.y - to_.y;
			}
			to_ = input.at;
			if (waits_)
				from_ = to_;
			return Step::Goes;
		}
		if (input.kind == Kind::Wheel)
			return waits_ ? Step::Pass : Step::Same;
		if ((input.kind == Kind::Key || input.kind == Kind::KeyUp) && input.key.name == "Space")
			moves_ = input.kind == Kind::Key;
		if ((input.kind == Kind::Key && input.key.name == "Esc") || (input.kind == Kind::Press && input.button == Button::Right))
			return Step::Cancelled;
		if (input.kind == Kind::Press && waits_)
		{
			waits_ = false;
			button_ = input.button;
			how_ = button_ == Button::Middle ? SelectHow::Remove : HowOf(input.at, SelectHow::Add);
			from_ = to_ = input.at;
			return Step::Goes;
		}
		if (input.kind != Kind::Release || waits_ || input.button != button_)
			return Step::Same;
		to_ = input.at;
		return Step::Done;
	}

	void BoxSelectOperation::Do(Stage& stage, bool last)
	{
		if (last && from_.view)
			Take(stage, *from_.view, SelectArea::Box({from_.x, from_.y}, {to_.x, to_.y}), how_);
	}

	void BoxSelectOperation::Draw(const Editor&, const ViewState& view, const MarkColors&, ViewShapes& shapes) const
	{
		if (&view != from_.view)
			return;
		const double wide = view.width, tall = view.height;
		if (waits_)
		{
			Outline(shapes, {{-wide, to_.y}, {wide, to_.y}}, false);
			Outline(shapes, {{to_.x, -tall}, {to_.x, tall}}, false);
			return;
		}
		Outline(shapes, {{from_.x, from_.y}, {to_.x, from_.y}, {to_.x, to_.y}, {from_.x, to_.y}}, true);
	}

	// ---- Lasso ----

	bool LassoSelectOperation::Begin(const Editor&, const Pointer& at, bool drag)
	{
		last_ = at;
		if (!waits_)
		{
			// Blender's keys, Ctrl is held for the lasso itself
			how_ = at.shift ? SelectHow::Remove : SelectHow::Add;
			points_.push_back({at.x, at.y});
		}
		return at.view && (drag || waits_);
	}

	Operation::Step LassoSelectOperation::On(const Editor&, const OperationInput& input)
	{
		if (input.kind == Kind::Move)
		{
			if (moves_)
			{
				for (auto& point : points_)
				{
					point.x += input.at.x - last_.x;
					point.y += input.at.y - last_.y;
				}
			}
			else if (!waits_ && std::hypot(input.at.x - points_.back().x, input.at.y - points_.back().y) >= 3.0)
				points_.push_back({input.at.x, input.at.y});
			last_ = input.at;
			return Step::Goes;
		}
		if ((input.kind == Kind::Key || input.kind == Kind::KeyUp) && input.key.name == "Space")
			moves_ = input.kind == Kind::Key;
		if (input.kind == Kind::Key && input.key.name == "Esc")
			return Step::Cancelled;
		if (input.kind == Kind::Press && waits_)
		{
			if (input.button != Button::Left)
				return input.button == Button::Right ? Step::Cancelled : Step::Pass;
			waits_ = false;
			points_.push_back({input.at.x, input.at.y});
			return Step::Goes;
		}
		return input.kind == Kind::Release && !waits_ ? Step::Done : input.kind == Kind::Wheel && waits_ ? Step::Pass : Step::Same;
	}

	void LassoSelectOperation::Do(Stage& stage, bool last)
	{
		if (last && last_.view && points_.size() > 2)
			Take(stage, *last_.view, SelectArea::Lasso(points_), how_);
	}

	void LassoSelectOperation::Draw(const Editor&, const ViewState& view, const MarkColors&, ViewShapes& shapes) const
	{
		if (&view == last_.view && points_.size() > 1)
			Outline(shapes, points_, true);
	}

	// ---- Circle ----

	bool CircleSelectOperation::Begin(const Editor&, const Pointer& at, bool)
	{
		at_ = at;
		return at.view != nullptr;
	}

	void CircleSelectOperation::Paint(const Editor& editor, const Pointer& from, const Pointer& to)
	{
		const auto area = SelectArea::Circle({from.x, from.y}, {to.x, to.y}, *radius_);
		if (const auto before = parts_ ? parts_ : editor.Parts())
		{
			auto parts = SelectParts(editor, *before, *at_.view, area, how_);
			if (parts != *before)
				parts_ = std::make_shared<const MeshParts>(std::move(parts));
			return;
		}
		const auto& before = selection_ ? *selection_ : editor.selection;
		auto found = ObjectsIn(editor, *at_.view, at_.view->camera, area);
		// nothing new isn't a change
		if (std::ranges::all_of(found, [&](const ObjectPtr& object) { return before.Has(object->id) == (how_ == SelectHow::Add) && (how_ == SelectHow::Add || !editor.IsSelected(*object)); }))
			return;
		selection_ = SelectObjects(editor, before, found, how_);
	}

	Operation::Step CircleSelectOperation::On(const Editor& editor, const OperationInput& input)
	{
		const auto was = at_;
		switch (input.kind)
		{
		case Kind::Move:
			at_ = input.at;
			if (button_ != Button::None)
				Paint(editor, was, at_);
			return Step::Goes;
		case Kind::Press:
			if (input.button == Button::Right)
				return Step::Done;
			at_ = input.at;
			button_ = input.button;
			how_ = button_ == Button::Middle || input.at.ctrl ? SelectHow::Remove : SelectHow::Add;
			Paint(editor, at_, at_);
			return Step::Goes;
		case Kind::Release:
			if (input.button == button_)
				button_ = Button::None;
			return Step::Same;
		case Kind::Wheel:
		case Kind::Key:
		{
			// what's painted stays, as in Blender
			if (Ends(input))
				return Step::Done;
			const bool bigger = input.kind == Kind::Wheel ? input.notches < 0.0 : input.key.name == "Numpad +";
			if (input.kind == Kind::Key && !bigger && input.key.name != "Numpad -")
				return Step::Same;
			const double by = 2.0 + std::floor(*radius_ / 10.0);
			*radius_ = std::clamp(*radius_ + (bigger ? by : -by), 1.0, 1000.0);
			return Step::Goes;
		}
		default:
			return Step::Same;
		}
	}

	void CircleSelectOperation::Do(Stage& stage, bool)
	{
		if (parts_)
			stage.SetParts(parts_);
		if (selection_)
			stage.SetSelection(*selection_);
	}

	void CircleSelectOperation::Draw(const Editor&, const ViewState& view, const MarkColors&, ViewShapes& shapes) const
	{
		if (&view != at_.view)
			return;
		std::vector<SelectArea::Point> points;
		constexpr int sides = 48;
		for (int i = 0; i < sides; ++i)
		{
			const double turn = 2.0 * std::numbers::pi * i / sides;
			points.push_back({at_.x + std::cos(turn) * *radius_, at_.y + std::sin(turn) * *radius_});
		}
		Outline(shapes, std::move(points), true);
	}

	// ---- Settings ----

	SelectSetting CheckSetting(std::string label, bool value)
	{
		SelectSetting setting{std::move(label), {}};
		setting.property.kind = Property::Kind::Check;
		setting.property.value = value;
		return setting;
	}

	SelectSetting NumberSetting(std::string label, double value, double min, double max, double step, std::string unit)
	{
		SelectSetting setting{std::move(label), {}};
		auto& number = setting.property;
		number.kind = Property::Kind::Number;
		number.value = value;
		number.min = min;
		number.max = max;
		number.step = step;
		number.wholeSteps = step == 1.0 && unit.empty();
		number.unit = std::move(unit);
		number.atRight = true;
		return setting;
	}

	SelectSetting ChoiceSetting(std::string label, std::string value, std::vector<Choice> choices)
	{
		SelectSetting setting{std::move(label), {}};
		setting.property.kind = Property::Kind::Choice;
		setting.property.value = std::move(value);
		setting.property.choices = std::move(choices);
		return setting;
	}

	std::vector<PropertyRow> SettingsOperation::Settings(const Editor&, Changed changed)
	{
		std::vector<PropertyRow> rows;
		for (std::size_t i = 0; i < settings_.size(); ++i)
		{
			auto property = settings_[i].property;
			property.set = [this, i, changed](const Value& to, bool again) {
				settings_[i].property.value = to;
				changed(again);
			};
			auto& row = rows.emplace_back();
			row.label = settings_[i].label;
			row.fields.push_back(std::move(property));
		}
		return rows;
	}
}

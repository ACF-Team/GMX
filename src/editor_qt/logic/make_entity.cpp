#include "editor_qt/logic/make_entity.h"

#include "editor/bounds.h"
#include "editor/game_models.h"
#include "editor_qt/logic/browse.h"
#include "editor_qt/logic/make_meshes.h"
#include "editor_qt/logic/numbers.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::editor
{
	using math::Vector3d;

	void PlaceEntityOperation::Give(std::string key, std::string value, const Box& size)
	{
		given_.emplace_back(std::move(key), std::move(value));
		if (size.Finite())
			size_ = size;
	}

	void PlaceEntityOperation::Do(Stage& stage, bool)
	{
		if (!placed_)
			return;
		Object object;
		object.id = id_;
		object.entity = NewEntity(stage.editor, class_);
		if (!given_.empty())
		{
			auto entity = *object.entity;
			for (const auto& [key, value] : given_)
			{
				const auto has = std::ranges::find(entity.settings, key, &editor::Settings::value_type::first);
				if (has != entity.settings.end())
					has->second = value;
				else
					entity.settings.emplace_back(key, value);
			}
			object.entity = std::make_shared<const Entity>(std::move(entity));
		}
		if (const auto& active = stage.draft.Find(stage.before.Active()); active && IsFolder(*active))
			object.folder = active->id;
		const auto& normal = spot_.normal;
		constexpr double steep = 0.7;
		// out of a wall
		if (stands_ && std::abs(normal.z) < steep)
			object.placement.angles.y = std::nearbyint(std::atan2(normal.y, normal.x) * 180.0 / std::numbers::pi * 1.0e6) / 1.0e6;
		object.placement.origin = spot_.point;
		if (stands_)
		{
			const auto size = size_ ? *size_ : SizeFor(object, stage.editor.Places().Sizes());
			if (normal.z >= steep)
				object.placement.origin.z -= size.low.z;
			else if (normal.z <= -steep)
				object.placement.origin.z -= size.high.z;
			else
				object.placement.origin += normal * -std::min(size.low.x, 0.0);
		}
		if (origin_)
			object.placement.origin = *origin_;
		for (std::size_t axis = 0; axis < 3; ++axis)
			object.placement.origin[axis] = std::clamp(object.placement.origin[axis], -FarthestPlace, FarthestPlace);
		shown_ = object.placement.origin;
		stage.draft.Put(std::move(object));
		Selection selection;
		selection.Only(id_);
		stage.SetSelection(std::move(selection));
	}

	bool PlaceEntityOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		if (!placed_ && at.view)
			Follow(editor, at);
		return drag && at.view;
	}

	void PlaceEntityOperation::Follow(const Editor& editor, const Pointer& at)
	{
		spot_ = SpotAt(editor, at);
		stands_ = true;
		placed_ = true;
	}

	Operation::Step PlaceEntityOperation::On(const Editor& editor, const OperationInput& input)
	{
		const auto step = DragStep(input);
		if (step == Step::Goes)
			Follow(editor, input.at);
		return step;
	}

	std::string PlaceEntityOperation::Status(const Editor&) const
	{
		return class_ + "   " + NumberText(shown_.x, 3) + " " + NumberText(shown_.y, 3) + " " + NumberText(shown_.z, 3);
	}

	std::vector<PropertyRow> PlaceEntityOperation::Settings(const Editor& editor, Changed changed)
	{
		std::vector<PropertyRow> rows;
		rows.push_back(SettingRow("Class", ClassSetting(editor.entities.Classes(false, class_), class_, [this, changed](const std::string& to) {
			class_ = to;
			changed(false);
		})));
		auto location = VectorSetting({}, shown_, editor.snap ? editor.grid : 1.0, editor.snap, -FarthestPlace, [this, changed](const Vector3d& to, bool again) {
			origin_ = to;
			changed(again);
		});
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			auto name = std::exchange(location.fields[axis].name, {});
			rows.push_back(SettingRow(axis == 0 ? "Location " + name : std::move(name), std::move(location.fields[axis])));
		}
		return rows;
	}

	std::string EntityClass(const Editor& editor)
	{
		return editor.picked[2].empty() ? "info_player_start" : editor.picked[2];
	}

	std::unique_ptr<PlaceEntityOperation> PropWith(const Editor& editor, const std::string& model, const Spot& spot, bool stands)
	{
		const auto info = editor.window.modelInfo ? editor.window.modelInfo(model) : std::nullopt;
		auto place = std::make_unique<PlaceEntityOperation>(info ? PropClassOf(*info) : "prop_static", spot, stands);
		place->Give("model", KeyValueOf(1, FgdType::Studio, model), info ? info->size : Box());
		return place;
	}

	OperationPtr AddEntityAt(const Editor& editor)
	{
		if (!editor.view || editor.entities.IsSolid(EntityClass(editor)))
			return nullptr;
		return std::make_unique<PlaceEntityOperation>(EntityClass(editor), SpotToAdd(editor), !SideAxesOf(editor.view->camera));
	}

	EntityTool::EntityTool(Editor& editor) : editor_(editor)
	{
		editor.Watch([this](Editor::What what) {
			if (what == Editor::What::Map)
				last_ = {};
			if (what == Editor::What::Map || (what == Editor::What::Tools && editor_.tool != Name))
				mark_.reset();
		});
	}

	void EntityTool::MarkAt(const Pointer& at)
	{
		mark_ = SpotAt(editor_, at, mark_.value_or(last_)).point;
	}

	OperationPtr EntityTool::Drag(const Pointer& at)
	{
		if (editor_.entities.IsSolid(EntityClass(editor_)))
			return nullptr;
		if (!SideAxesOf(at.view->camera))
			return std::make_unique<PlaceEntityOperation>(EntityClass(editor_));
		return std::make_unique<ToolDrag>(ToolDrag::Does{"Entity", [this](const Pointer& to) { MarkAt(to); }, [this, was = mark_] { mark_ = was; },
			[this] { return mark_ ? NumberText(mark_->x, 3) + " " + NumberText(mark_->y, 3) + " " + NumberText(mark_->z, 3) : std::string(); }, this});
	}

	bool EntityTool::Click(const Pointer& at)
	{
		if (editor_.entities.IsSolid(EntityClass(editor_)))
			return true;
		if (SideAxesOf(at.view->camera))
		{
			MarkAt(at);
			editor_.Tell(Editor::What::Tools);
			editor_.Tell(Editor::What::View);
			return true;
		}
		editor_.pointer = at;
		editor_.Start(std::make_unique<PlaceEntityOperation>(EntityClass(editor_)));
		return true;
	}

	void EntityTool::Make()
	{
		if (!mark_)
			return;
		last_ = *mark_;
		mark_.reset();
		editor_.Start(std::make_unique<PlaceEntityOperation>(EntityClass(editor_), Spot{last_}, false));
	}

	void EntityTool::PutAway()
	{
		mark_.reset();
		editor_.Tell(Editor::What::Tools);
		editor_.Tell(Editor::What::View);
	}

	void EntityTool::Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (!mark_ || editor.tool != Name)
			return;
		Sketch sketch(view, shapes);
		constexpr double long_ = 65536.0;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			Vector3d along;
			along[axis] = long_;
			sketch.Line(*mark_ - along, *mark_ + along, WithAlpha(colors.selected, 0x90));
		}
		constexpr double half = 8.0;
		const Box box{*mark_ - Vector3d{half, half, half}, *mark_ + Vector3d{half, half, half}};
		for (const auto& [a, b] : BoxEdges)
			sketch.Line(box.Corner(a), box.Corner(b), colors.selected, 1.5f);
	}
}

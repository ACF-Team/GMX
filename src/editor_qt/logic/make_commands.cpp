#include "editor_qt/logic/editor.h"

#include "editor_qt/logic/make_block.h"
#include "editor_qt/logic/make_clip.h"
#include "editor_qt/logic/make_entity.h"
#include "editor_qt/logic/make_measure.h"
#include "editor_qt/logic/make_meshes.h"
#include "editor_qt/logic/make_paint.h"
#include "editor_qt/logic/menus.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		template <class Tool>
		Tool* AddTool(Editor& editor)
		{
			auto tool = std::make_unique<Tool>(editor);
			auto* added = tool.get();
			editor.handles.push_back(std::move(tool));
			return added;
		}
	}

	void Editor::AddMakeCommands()
	{
		constexpr auto* view_ = "3D View";
		constexpr auto* objects = "Object Mode";
		auto add = [&](const char* id, const char* text, const char* place, const char* keys, std::function<void()> run, std::function<bool()> canRun) {
			commands.Add({id, text, place, ParseKeys(keys), {}, std::move(run), std::move(canRun)});
		};
		auto* block = AddTool<BlockTool>(*this);
		auto* clip = AddTool<ClipTool>(*this);
		auto* entity = AddTool<EntityTool>(*this);
		auto* measure = AddTool<MeasureTool>(*this);

		toolDrags[BlockTool::Name] = [this, block](const Pointer& at) { return block->Start(*this, at); };
		toolPanels[BlockTool::Name] = [block] { return block->Panels(); };
		toolDrags[ClipTool::Name] = [clip](const Pointer& at) { return clip->Drag(at); };
		toolDrags[EntityTool::Name] = [entity](const Pointer& at) { return entity->Drag(at); };
		toolClicks[EntityTool::Name] = [entity](const Pointer& at) { return entity->Click(at); };
		toolDrags[MeasureTool::Name] = [measure](const Pointer& at) { return measure->Drag(at); };
		for (const auto* name : {BlockTool::Name, ClipTool::Name, MeasureTool::Name})
			toolClicks[name] = [](const Pointer&) { return true; };

		constexpr auto* material = "tool.material";
		toolDrags[material] = [this](const Pointer& at) -> OperationPtr {
			if (at.alt)
				return nullptr;
			return std::make_unique<PaintOperation>(Material(), at.shift);
		};
		toolClicks[material] = [this](const Pointer& at) {
			if (at.alt)
				return PickMaterial(*this, at), true;
			pointer = at;
			Start(std::make_unique<PaintOperation>(Material(), at.shift));
			return true;
		};
		rightClicks.push_back([this](const Pointer& at) { return tool == material && PickMaterial(*this, at); });

		// what a tool has drawn becomes something, or goes away
		auto drawn = [=, this] {
			return (tool == BlockTool::Name && block->Has()) || (tool == ClipTool::Name && clip->Has()) || (tool == EntityTool::Name && entity->Has());
		};
		add("tool.confirm", "Confirm", view_, "Enter, Numpad Enter", [=, this] {
			if (tool == BlockTool::Name)
				block->Make();
			else if (tool == ClipTool::Name)
				clip->Make();
			else if (tool == EntityTool::Name)
				entity->Make();
		}, drawn);
		add("tool.cancel", "Cancel", view_, "Esc", [=, this] {
			block->PutAway();
			clip->PutAway();
			entity->PutAway();
			measure->PutAway();
		}, [=, this] { return drawn() || (tool == MeasureTool::Name && measure->Measured()); });
		// again for the other side
		auto clipping = *commands.Find(ClipTool::Name);
		clipping.run = [this, clip] {
			if (tool == ClipTool::Name)
				return clip->NextSide();
			tool = ClipTool::Name;
			Tell(What::Tools);
		};
		commands.Add(std::move(clipping));

		auto seen = [this] { return view && mode != Mode::Sculpt; };
		for (int i = 0; i < ShapeKinds; ++i)
		{
			const auto kind = static_cast<ShapeKind>(i);
			auto id = "add." + Lowered(NameOf(kind));
			commands.Add({std::move(id), NameOf(kind), view_, {}, IconOf(kind), [this, kind] { Start(AddShapeAt(*this, kind)); }, seen});
		}
		commands.Add({"add.entity", "Entity", objects, {}, "entity", [this] { Start(AddEntityAt(*this)); }, [this] { return view && mode == Mode::Object && !entities.IsSolid(EntityClass(*this)); }});
		add("add.menu", "Add", view_, "Shift A", [this] { window.popup(AddMenu(mode)); }, [this, seen] { return seen() && window.popup; });

		auto meshes = [this](std::size_t least, auto&& which) {
			if (mode != Mode::Object || selection.Empty())
				return false;
			const auto some = SomeSelected(256);
			return static_cast<std::size_t>(std::ranges::count_if(some, [&](const ObjectPtr& object) { return std::holds_alternative<MeshPtr>(object->shape) && !object->locked && which(*object); })) >= least;
		};
		auto any = [](const Object&) { return true; };
		add("object.join", "Join", objects, "Ctrl J", [this] { JoinSelected(*this); }, [this, meshes, any] {
			return meshes(2, any) && Active() && std::holds_alternative<MeshPtr>(Active()->shape) && !Active()->locked;
		});
		auto canApply = [meshes, any] { return meshes(1, any); };
		add("object.apply", "Apply", objects, "Ctrl A", [this] { window.popup(ApplyMenu()); }, [this, canApply] { return window.popup && canApply(); });
		add("apply.location", "Location", objects, "", [this] { ApplySelected(*this, true, false, false); }, canApply);
		add("apply.rotation", "Rotation", objects, "", [this] { ApplySelected(*this, false, true, false); }, canApply);
		add("apply.scale", "Scale", objects, "", [this] { ApplySelected(*this, false, false, true); }, canApply);
		add("apply.all", "All Transforms", objects, "", [this] { ApplySelected(*this, true, true, true); }, canApply);
		add("apply.rotation_scale", "Rotation & Scale", objects, "", [this] { ApplySelected(*this, false, true, true); }, canApply);
		add("entity.tie", "Tie to Entity", objects, "Ctrl T", [this] { Start(std::make_unique<TieOperation>(*this)); }, canApply);
		add("entity.to_world", "Move to World", objects, "Ctrl Shift W", [this] { MoveToWorld(*this); }, [meshes] {
			return meshes(1, [](const Object& object) { return object.entity != nullptr; });
		});

		auto faces = [this] { return mode == Mode::Edit && parts_ && std::ranges::any_of(parts_->faces, [](std::uint8_t flag) { return flag != 0; }); };
		add("material.assign", "Assign", "Mesh", "", [this] { AssignMaterial(*this); }, faces);
		auto edits = [this] { return parts_ != nullptr; };
		add("material.select", "Select", "Mesh", "", [this] { SelectMaterial(*this, true); }, edits);
		add("material.deselect", "Deselect", "Mesh", "", [this] { SelectMaterial(*this, false); }, edits);
	}
}

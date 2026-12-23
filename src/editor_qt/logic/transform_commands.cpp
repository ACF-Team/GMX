#include "editor_qt/logic/transform_commands.h"

#include "editor_qt/logic/gizmo.h"
#include "editor_qt/logic/transform.h"

#include <memory>
#include <utility>

namespace gmx::editor
{
	void AddTransforms(Editor& editor)
	{
		using Way = TransformOperation::Way;
		constexpr auto* view = "3D View";
		const auto selected = [&editor] {
			const auto parts = editor.Parts();
			return editor.mode == Mode::Object ? !editor.selection.Empty() : parts && !parts->Empty();
		};
		const auto add = [&](const char* id, const char* text, const char* place, const char* keys, std::function<void()> run, std::function<bool()> canRun) {
			editor.commands.Add({id, text, place, ParseKeys(keys), {}, std::move(run), std::move(canRun)});
		};
		const auto start = [&editor](Way way, bool copies) {
			return [&editor, way, copies] {
				auto operation = std::make_unique<TransformOperation>(way);
				operation->Use(editor.proportional);
				if (copies)
					operation->Duplicate();
				editor.Start(std::move(operation));
			};
		};
		const auto withMouse = [&editor, selected] { return editor.pointer.view && editor.view && selected(); };
		add("object.move", "Move", view, "G", start(Way::Move, false), withMouse);
		add("object.rotate", "Rotate", view, "R", start(Way::Rotate, false), withMouse);
		add("object.scale", "Scale", view, "S", start(Way::Scale, false), withMouse);
		add("object.mirror", "Mirror", view, "Ctrl M", start(Way::Mirror, false), withMouse);
		add("object.duplicate", "Duplicate Objects", "Object Mode", "Shift D", start(Way::Move, true), [&editor, selected] { return editor.mode == Mode::Object && selected(); });
		add("mesh.duplicate", "Duplicate", "Mesh", "Shift D", start(Way::Move, true), [&editor, selected] { return editor.mode == Mode::Edit && selected(); });

		const auto toggle = [&](const char* id, const char* text, const char* keys, std::function<void(Proportional&)> change, bool Proportional::*which) {
			editor.commands.Add({id, text, "Mesh", ParseKeys(keys), {}, [&editor, change = std::move(change)] {
				change(editor.proportional);
				editor.Tell(Editor::What::Tools);
			}, nullptr, which ? std::function<bool()>([&editor, which] { return editor.proportional.*which; }) : nullptr});
		};
		toggle("mesh.proportional", "Proportional Editing", "O", [](Proportional& near) { near.on = !near.on; }, &Proportional::on);
		toggle("mesh.proportional_connected", "Connected Only", "Alt O", [](Proportional& near) { near.connected = !near.connected; }, &Proportional::connected);

		// away from the gizmo they select
		for (const auto* tool : {"tool.move", "tool.rotate", "tool.scale"})
		{
			editor.toolDrags[tool] = [&editor](const Pointer& at) {
				const auto box = editor.toolDrags.find("tool.select_box");
				return box != editor.toolDrags.end() ? box->second(at) : nullptr;
			};
			editor.toolClicks[tool] = [&editor](const Pointer& at) {
				const auto box = editor.toolClicks.find("tool.select_box");
				return box != editor.toolClicks.end() && box->second(at);
			};
		}
		editor.handles.push_back(std::make_unique<Gizmo>(editor.proportional));
		editor.rightClicks.push_back([&editor](const Pointer& at) {
			if (at.shift && !at.ctrl && !at.alt)
				PlaceCursor(editor, at);
			return at.shift && !at.ctrl && !at.alt;
		});
	}
}

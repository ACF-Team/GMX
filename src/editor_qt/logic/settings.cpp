#include "editor_qt/logic/settings.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		constexpr std::string_view FgdOn = "fgd.", FgdAdded = "fgd_added.";
	}

	void KeepSettings(const Editor& editor, Store& store)
	{
		store.Set("tool", editor.tool);
		store.Set("orientation", editor.orientation);
		store.Set("pivot", editor.pivot);
		store.Set("snap", editor.snap ? "1" : "0");
		store.Set("texture_lock", editor.textureLock ? "1" : "0");
		store.Set("grid", editor.grid);
		store.Set("speed", editor.speed);
		store.Set("sculpt", editor.sculpt.Text());
		store.Set("ground", editor.ground.Text());
	}

	void TakeSettings(Editor& editor, const Store& store)
	{
		if (const auto tool = store.Get("tool"); editor.commands.CanRun(tool) && tool.starts_with("tool."))
			editor.tool = tool;
		editor.orientation = store.Get("orientation", editor.orientation);
		editor.pivot = store.Get("pivot", editor.pivot);
		editor.snap = store.Is("snap", editor.snap);
		editor.textureLock = store.Is("texture_lock", editor.textureLock);
		editor.SetGrid(store.Number("grid", editor.grid));
		editor.SetSpeed(store.Number("speed", editor.speed));
		editor.sculpt.Read(store.Get("sculpt"));
		editor.ground.Read(store.Get("ground"));
	}

	void SetFgd(Editor& editor, Store& store, std::size_t which, bool on)
	{
		auto& fgd = editor.fgds[which];
		fgd.on = on;
		store.Set(std::string(FgdOn) + fgd.file, on ? "1" : "0");
	}

	void AddFgd(Editor& editor, Store& store, const std::string& file)
	{
		store.Set(std::string(FgdAdded) + file, "1");
		TakeFgds(editor, store);
	}

	void TakeFgds(Editor& editor, const Store& store)
	{
		for (const auto& file : store.Under(FgdAdded))
		{
			if (std::ranges::find(editor.fgds, file, &Editor::Fgd::file) == editor.fgds.end())
				editor.fgds.push_back({file, {}, true});
		}
		for (auto& fgd : editor.fgds)
			fgd.on = store.Is(std::string(FgdOn) + fgd.file, fgd.on);
	}
}

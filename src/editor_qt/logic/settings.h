#pragma once

#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/store.h"

namespace gmx::editor
{
	/// The tool, grid, speed and the like, kept between runs
	void KeepSettings(const Editor& editor, Store& store);
	void TakeSettings(Editor& editor, const Store& store);

	/// Turns one on or off, from then on
	void SetFgd(Editor& editor, Store& store, std::size_t which, bool on);
	/// One picked by hand, nothing for one that's there already
	void AddFgd(Editor& editor, Store& store, const std::string& file);
	/// Whenever the list was found again
	void TakeFgds(Editor& editor, const Store& store);
}

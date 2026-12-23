#pragma once

#include "editor_qt/logic/commands.h"
#include "editor_qt/logic/editor.h"

namespace gmx::editor
{
	/// Each with a name and its items
	Menu WindowMenus(const Editor& editor);
	Menu ViewMenus(Mode mode);
	/// For the right mouse button
	Menu AreaMenu();
	Menu ObjectMenu(Mode mode);
	/// Those with a key of their own
	Menu AddMenu(Mode mode);
	Menu ApplyMenu();
	/// Ctrl Tab's and the mode button's
	Menu ModeMenu();

	/// Commands of the tool panel, in groups
	std::vector<std::vector<std::string>> Tools(Mode mode);
	/// Commands of the bar at the top, in groups
	std::vector<std::vector<std::string>> TopBar();
}

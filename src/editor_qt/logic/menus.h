#pragma once

#include "editor_qt/logic/commands.h"
#include "editor_qt/logic/editor.h"

namespace gmx::editor
{
	/// Each with a name and its items
	Menu WindowMenus(const Editor& editor);
	/// terrain: a heightmap is in Sculpt Mode, not a mesh
	Menu ViewMenus(Mode mode, bool terrain = false);
	/// For the right mouse button
	Menu AreaMenu();
	Menu ObjectMenu(Mode mode, bool terrain = false);
	/// Those with a key of their own
	Menu AddMenu(Mode mode);
	/// Under the Play button
	Menu PlayMenu();
	Menu ApplyMenu();
	/// Ctrl Tab's and the mode button's
	Menu ModeMenu();

	/// Commands of the tool panel, in groups
	std::vector<std::vector<std::string>> Tools(Mode mode, bool terrain = false);
	/// Commands of the bar at the top, in groups
	std::vector<std::vector<std::string>> TopBar();

	/// What the left and right mouse buttons do in a view, and a key with them. Empty for nothing of its own
	struct ToolMouse
	{
		std::string left;
		std::string right;
		std::string key;
		std::string with;
	};
	ToolMouse MouseOf(const std::string& tool);
	/// Edit Mode's own of a command for objects, else the command
	std::string InMode(const std::string& command, Mode mode);
	/// The command whose keys do what a tool does. Empty for none
	std::string CommandOf(const std::string& tool);
}

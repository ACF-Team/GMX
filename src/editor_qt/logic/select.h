#pragma once

#include "editor_qt/logic/commands.h"
#include "editor_qt/logic/editor.h"

namespace gmx::editor
{
	/// Everything that selects: what clicks and drags do, and its commands
	void AddSelecting(Editor& editor);

	Menu SelectMenu(Mode mode);
}

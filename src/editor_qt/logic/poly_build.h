#pragma once

#include "editor_qt/logic/editor.h"

namespace gmx::editor
{
	/// The Poly Build tool, as in Blender: dragging a vertex moves it and an open edge extrudes, Ctrl adds a triangle or quad
	/// there, Shift and a click takes one away
	void AddPolyBuild(Editor& editor);
}

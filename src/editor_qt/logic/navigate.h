#pragma once

#include "editor_qt/logic/editor.h"

#include <vector>

namespace gmx::editor
{
	// Places in a view are in pixels from its middle, right and down positive

	/// What can be selected at a place, first what's seen there and then what it hides, the nearest first
	std::vector<ObjectPtr> SelectableAt(const Editor& editor, const ViewState& view, const Camera& camera, double x, double y);

	/// Zooms by what's at a place, as Blender does with Auto Depth and Zoom to Mouse Position. Up close to something it
	/// goes on through only when there's more behind. Smaller than 1 goes nearer
	void ZoomAt(const Editor& editor, ViewState& view, double factor, double x, double y);
	/// Puts the target as far as what's at a place, for a pan or a long zoom to go by. The picture stays the same
	void ReachAt(const Editor& editor, ViewState& view, double x, double y);
	/// Puts the target on what's in the middle, for turning around it. One that's in it already stays
	void ReachMiddle(const Editor& editor, ViewState& view);
	/// Cuts an orthographic view farther in, by what's in it
	void CutThrough(const Editor& editor, ViewState& view, int steps);
	/// Where a map that was just opened is looked at from: where it was the last time, or where the player starts, or all of
	/// it, or its middle when it's huge
	Camera StartOf(const Editor& editor, Camera camera);
}

#pragma once

#include "editor_qt/logic/editor.h"

namespace gmx::editor
{
	/// A box around its origin
	MeshPtr BoxMesh(const math::Vector3d& min, const math::Vector3d& max, std::vector<std::string> materials);

	/// A made-up street with a few hundred objects, and as many crates in folders on top of it
	std::unique_ptr<Document> SampleMap(std::size_t crates = 0);
	/// That map with its entities' descriptions and something to browse, its door selected
	void OpenSample(Editor& editor, std::size_t crates = 0);
}

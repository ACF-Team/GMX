#pragma once

#include "editor/object.h"

#include <vector>

namespace gmx::editor
{
	/// Named keys and values with more of them inside
	struct Section
	{
		SharedText name;
		Settings values;
		std::vector<Section> sections;

		bool operator==(const Section&) const = default;
	};
}

#pragma once

#include "editor/table.h"

#include <optional>
#include <string>

namespace gmx::editor
{
	/// The entities a map's sky and sun come from, as a compiled map has them, for views that show them as they're now
	class SkyText
	{
	public:
		/// The text when it's another than the last time. Quick when nothing of theirs was changed
		std::optional<std::string> Update(const Table& objects);

	private:
		Table seen_;
		std::optional<std::string> text_;
	};
}

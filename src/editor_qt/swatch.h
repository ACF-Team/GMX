#pragma once

#include <QPainter>

#include <string_view>

namespace gmx::editor
{
	/// Stands for a material's picture: a colour and pattern of its name's own
	void DrawSwatch(QPainter& painter, const QRect& rect, std::string_view name);
}

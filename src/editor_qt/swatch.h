#pragma once

#include <QPainter>

#include <functional>
#include <memory>
#include <string>

namespace gmx::editor
{
	struct Picture;

	/// A material's picture, null while it's on its way. Null itself when there's no game to have them from
	inline std::function<std::shared_ptr<const Picture>(const std::string& material)> pictureOf;

	/// A material's picture, or a colour and pattern of its name's own without a game. Checks are behind what can be seen through
	void DrawMaterial(QPainter& painter, const QRect& rect, const std::string& name);
}

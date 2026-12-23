#include "editor_qt/swatch.h"

#include "editor_qt/logic/properties.h"

namespace gmx::editor
{
	void DrawSwatch(QPainter& painter, const QRect& rect, std::string_view name)
	{
		unsigned hash = 2166136261u;
		for (char c : name)
			hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
		auto pick = [&](const char* word, int hue, int saturation, int value) {
			return HasText(name, word) ? std::optional(QColor::fromHsv(hue, saturation, value + static_cast<int>(hash % 40) - 20)) : std::nullopt;
		};
		auto color = QColor::fromHsv(static_cast<int>(hash % 360), 40, 150);
		for (const auto& known : {pick("brick", 14, 90, 130), pick("concrete", 45, 16, 150), pick("plaster", 42, 36, 185), pick("metal", 195, 26, 125), pick("wood", 34, 60, 165),
				 pick("grass", 90, 90, 85), pick("nature", 70, 60, 95), pick("trigger", 36, 255, 235), pick("nodraw", 52, 210, 235), pick("dev", 32, 240, 220), pick("glass", 200, 60, 175),
				 pick("skybox", 205, 110, 215), pick("clip", 0, 110, 170)})
			color = known.value_or(color);
		painter.save();
		painter.setClipRect(rect);
		painter.fillRect(rect, color);
		painter.setPen(color.darker(118));
		const int step = std::max(4, rect.height() / 7);
		int row = 0;
		for (int y = rect.top(); y <= rect.bottom(); y += step, ++row)
		{
			painter.drawLine(rect.left(), y, rect.right(), y);
			for (int x = rect.left() + (row % 2 ? step : 0); x <= rect.right(); x += step * 2)
				painter.drawLine(x, y, x, std::min(y + step, rect.bottom()));
		}
		painter.restore();
	}
}

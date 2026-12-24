#include "editor_qt/swatch.h"

#include "editor/game_materials.h"
#include "editor_qt/logic/properties.h"
#include "editor_qt/look.h"

namespace gmx::editor
{
	namespace
	{
		void DrawMadeUp(QPainter& painter, const QRect& rect, std::string_view name)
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

		void DrawChecks(QPainter& painter, const QRect& rect, int size, const QColor& one, const QColor& other)
		{
			painter.fillRect(rect, one);
			for (int y = 0; y < rect.height(); y += size)
			{
				for (int x = (y / size) % 2 * size; x < rect.width(); x += 2 * size)
					painter.fillRect(QRect(rect.x() + x, rect.y() + y, size, size).intersected(rect), other);
			}
		}
	}

	void DrawMaterial(QPainter& painter, const QRect& rect, const std::string& name)
	{
		if (!pictureOf)
			return DrawMadeUp(painter, rect, name);
		const auto& look = Look::Get();
		const auto picture = pictureOf(name);
		// the game's own look for what isn't there
		if (picture && picture->missing)
			return DrawChecks(painter, rect, std::max(1, rect.height() / 8), Qt::black, QColor(255, 0, 255));
		painter.fillRect(rect, look(Color::Section));
		if (!picture)
			return;
		if (picture->pixels.empty())
		{
			const int size = rect.height() * 5 / 14;
			look.Icon(painter, "material", QRect(rect.center().x() - size / 2, rect.center().y() - size / 2, size, size), look(Color::Dim));
			return;
		}
		// in its own shape
		const auto size = QSize(picture->width, picture->height).scaled(rect.size(), Qt::KeepAspectRatio);
		const QRect at(rect.x() + (rect.width() - size.width()) / 2, rect.y() + (rect.height() - size.height()) / 2, std::max(1, size.width()), std::max(1, size.height()));
		if (picture->clear)
			DrawChecks(painter, at, std::max(4, rect.height() / 14), QColor(150, 150, 150), QColor(105, 105, 105));
		const bool smooth = painter.testRenderHint(QPainter::SmoothPixmapTransform);
		painter.setRenderHint(QPainter::SmoothPixmapTransform);
		painter.drawImage(at, QImage(picture->pixels.data(), picture->width, picture->height, picture->width * 4, QImage::Format_ARGB32_Premultiplied));
		painter.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
	}
}

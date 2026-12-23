#pragma once

#include "editor_qt/logic/theme.h"

#include <QColor>
#include <QFont>
#include <QPainter>
#include <QString>

#include <vector>

namespace gmx::editor
{
	struct MarkColors;

	/// How everything in the window is drawn: colours, font, sizes and icons
	class Look
	{
	public:
		static Look& Get();

		/// The ones that come with the editor and the ones in a folder
		void Load(const QString& folder);
		const std::vector<Theme>& Themes() const { return themes_; }
		const Theme& Current() const { return themes_[theme_]; }
		void Use(std::string_view theme, double scale);
		double Scale() const { return scale_; }

		QColor operator()(Color color) const;
		int Px(double size) const { return qRound(size * scale_); }
		QFont Font(bool heading = false, double size = 13.0) const;

		void Icon(QPainter& painter, const QString& name, const QRectF& rect, const QColor& color) const;
		QIcon IconOf(const QString& name, Color color = Color::Text) const;
		/// Without what's behind it, for what's over a native window
		static QColor Solid(QColor color)
		{
			color.setAlpha(255);
			return color;
		}
		/// What's left when there's no room ends in dots
		void Text(QPainter& painter, const QRect& rect, const QString& text, const QColor& color, Qt::Alignment align = Qt::AlignLeft, bool heading = false) const;
		int TextWidth(const QString& text, bool heading = false) const;

	private:
		Look();
		QString Style() const;

		std::vector<Theme> themes_;
		std::size_t theme_ = 0;
		double scale_ = 1.0;
		QString family_;
	};

	inline QString Q(std::string_view text)
	{
		return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
	}

	/// What marks over the views are drawn in
	MarkColors MarkColorsOf(const Look& look);
}

#include "editor_qt/look.h"

#include "editor_qt/logic/view_shapes.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHash>
#include <QIcon>
#include <QPalette>
#include <QPainterPath>
#include <QStyleHints>
#include <QXmlStreamReader>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::editor
{
	namespace
	{
		/// An SVG path's d, for what the icons use
		class PathReader
		{
		public:
			explicit PathReader(QByteArray text) : text_(std::move(text)) {}

			QPainterPath Read()
			{
				char command = 0;
				while (Skip())
				{
					if (std::isalpha(static_cast<unsigned char>(text_[at_])))
						command = text_[at_++];
					else if (command == 0 || command == 'Z' || command == 'z')
						break;
					if (!Take(command))
						break;
					// points after a move are lines
					command = command == 'M' ? 'L' : command == 'm' ? 'l' : command;
				}
				return path_;
			}

		private:
			bool Skip()
			{
				while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == ','))
					++at_;
				return at_ < text_.size();
			}

			double Number()
			{
				Skip();
				const auto start = at_;
				bool point = false;
				while (at_ < text_.size())
				{
					const char c = text_[at_];
					if (c == '.' ? point : !(std::isdigit(static_cast<unsigned char>(c)) || (c == '-' && at_ == start)))
						break;
					point = point || c == '.';
					++at_;
				}
				return text_.mid(start, at_ - start).toDouble();
			}

			// an arc's flags can stand against what follows
			bool Flag()
			{
				Skip();
				return at_ < text_.size() && text_[at_++] == '1';
			}

			QPointF Point(bool relative)
			{
				const double x = Number(), y = Number();
				return relative ? path_.currentPosition() + QPointF(x, y) : QPointF(x, y);
			}

			bool Take(char command)
			{
				const bool relative = std::islower(static_cast<unsigned char>(command)) != 0;
				const auto from = path_.currentPosition();
				switch (std::toupper(static_cast<unsigned char>(command)))
				{
				case 'M':
					path_.moveTo(Point(relative));
					return true;
				case 'L':
					path_.lineTo(Point(relative));
					return true;
				case 'H':
					path_.lineTo(Number() + (relative ? from.x() : 0.0), from.y());
					return true;
				case 'V':
					path_.lineTo(from.x(), Number() + (relative ? from.y() : 0.0));
					return true;
				case 'C':
				{
					const auto a = Point(relative), b = Point(relative), to = Point(relative);
					last_ = b;
					path_.cubicTo(a, b, to);
					return true;
				}
				case 'S':
				{
					const auto b = Point(relative), to = Point(relative);
					path_.cubicTo(from * 2.0 - last_, b, to);
					last_ = b;
					return true;
				}
				case 'Q':
				{
					const auto a = Point(relative), to = Point(relative);
					path_.quadTo(a, to);
					return true;
				}
				case 'A':
				{
					const double rx = Number(), ry = Number();
					Number();
					const bool large = Flag(), sweep = Flag();
					Arc(from, Point(relative), rx, ry, large, sweep);
					return true;
				}
				case 'Z':
					path_.closeSubpath();
					return true;
				default:
					return false;
				}
			}

			void Arc(QPointF from, QPointF to, double rx, double ry, bool large, bool sweep)
			{
				if (rx <= 0.0 || ry <= 0.0 || from == to)
				{
					path_.lineTo(to);
					return;
				}
				const double x = (from.x() - to.x()) / 2.0 / rx, y = (from.y() - to.y()) / 2.0 / ry;
				const double length = x * x + y * y;
				if (length > 1.0)
				{
					rx *= std::sqrt(length);
					ry *= std::sqrt(length);
				}
				const double part = (large == sweep ? -1.0 : 1.0) * std::sqrt(std::max(0.0, 1.0 / std::max(length, 1.0e-12) - 1.0));
				const QPointF center((from.x() + to.x()) / 2.0 + part * y * rx, (from.y() + to.y()) / 2.0 - part * x * ry);
				const auto angle = [&](QPointF point) { return std::atan2(-(point.y() - center.y()) / ry, (point.x() - center.x()) / rx) * 180.0 / std::numbers::pi; };
				double span = angle(to) - angle(from);
				if (sweep && span > 0.0)
					span -= 360.0;
				if (!sweep && span < 0.0)
					span += 360.0;
				path_.arcTo(QRectF(center.x() - rx, center.y() - ry, rx * 2.0, ry * 2.0), angle(from), span);
			}

			QByteArray text_;
			qsizetype at_ = 0;
			QPainterPath path_;
			QPointF last_;
		};

		const QPainterPath& PathOf(const QString& name)
		{
			static QHash<QString, QPainterPath> paths;
			if (auto path = paths.constFind(name); path != paths.constEnd())
				return *path;
			QPainterPath all;
			QFile file(":/editor/icons/" + name + ".svg");
			if (file.open(QIODevice::ReadOnly))
			{
				QXmlStreamReader xml(&file);
				while (!xml.atEnd())
				{
					if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"path")
						all.addPath(PathReader(xml.attributes().value("d").toLatin1()).Read());
				}
			}
			return *paths.insert(name, all);
		}

		QString Css(const QColor& color)
		{
			return QString("rgba(%1,%2,%3,%4)").arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
		}
	}

	Look& Look::Get()
	{
		static Look look;
		return look;
	}

	Look::Look()
	{
		const int font = QFontDatabase::addApplicationFont(":/editor/fonts/InterVariable.ttf");
		if (font >= 0)
			family_ = QFontDatabase::applicationFontFamilies(font).value(0);
		Load({});
	}

	void Look::Load(const QString& folder)
	{
		const auto name = themes_.empty() ? std::string() : Current().name;
		themes_.clear();
		for (const auto& from : {QString(":/editor/themes"), folder})
		{
			if (from.isEmpty())
				continue;
			for (const auto& entry : QDir(from).entryInfoList({"*.theme"}, QDir::Files, QDir::Name | QDir::Reversed))
			{
				QFile file(entry.filePath());
				if (!file.open(QIODevice::ReadOnly))
					continue;
				const auto text = file.readAll();
				if (auto theme = Theme::Parse({text.constData(), static_cast<std::size_t>(text.size())}, themes_))
					themes_.push_back(std::move(*theme));
			}
		}
		if (themes_.empty())
			qFatal("the editor's themes can't be read");
		theme_ = 0;
		for (std::size_t i = 0; i < themes_.size(); ++i)
			theme_ = themes_[i].name == name ? i : theme_;
	}

	void Look::Use(std::string_view theme, double scale)
	{
		for (std::size_t i = 0; i < themes_.size(); ++i)
			theme_ = themes_[i].name == theme ? i : theme_;
		scale_ = std::clamp(scale, 0.5, 3.0);
		// the title bars
		QGuiApplication::styleHints()->setColorScheme(Current().dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
		QPalette palette;
		for (auto [role, color] : {std::pair(QPalette::Window, Color::Panel), std::pair(QPalette::WindowText, Color::Text), std::pair(QPalette::Base, Color::Field),
				 std::pair(QPalette::AlternateBase, Color::Section), std::pair(QPalette::Text, Color::Text), std::pair(QPalette::Button, Color::Button),
				 std::pair(QPalette::ButtonText, Color::Text), std::pair(QPalette::Highlight, Color::Selected), std::pair(QPalette::HighlightedText, Color::SelectedText),
				 std::pair(QPalette::PlaceholderText, Color::Dim)})
			palette.setColor(role, (*this)(color));
		for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
			palette.setColor(QPalette::Disabled, role, (*this)(Color::Dim));
		qApp->setPalette(palette);
		qApp->setFont(Font());
		// Windows has its own for these
		for (const char* widget : {"QMenu", "QMenuBar", "QMessageBox", "QMessageBoxLabel", "QToolButton", "QTipLabel", "QAbstractItemView"})
			qApp->setFont(Font(), widget);
		qApp->setStyleSheet(Style());
	}

	QColor Look::operator()(Color color) const
	{
		const auto& c = Current()[color];
		return {c.r, c.g, c.b, c.a};
	}

	QFont Look::Font(bool heading, double size) const
	{
		auto font = family_.isEmpty() ? QFontDatabase::systemFont(QFontDatabase::GeneralFont) : QFont(family_);
		font.setPixelSize(std::max(1, Px(size)));
		font.setWeight(heading ? QFont::DemiBold : QFont::Medium);
		return font;
	}

	void Look::Icon(QPainter& painter, const QString& name, const QRectF& rect, const QColor& color) const
	{
		painter.save();
		painter.setRenderHint(QPainter::Antialiasing);
		painter.translate(rect.topLeft());
		painter.scale(rect.width() / 16.0, rect.height() / 16.0);
		painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
		painter.setBrush(Qt::NoBrush);
		painter.drawPath(PathOf(name));
		painter.restore();
	}

	QIcon Look::IconOf(const QString& name, Color shown) const
	{
		QIcon icon;
		for (auto mode : {QIcon::Normal, QIcon::Disabled, QIcon::Active})
		{
			QPixmap pixmap(Px(32), Px(32));
			pixmap.fill(Qt::transparent);
			QPainter painter(&pixmap);
			auto color = (*this)(mode == QIcon::Active ? Color::SelectedText : shown);
			if (mode == QIcon::Disabled)
				color.setAlphaF(0.4f);
			Icon(painter, name, pixmap.rect(), color);
			painter.end();
			icon.addPixmap(pixmap, mode);
		}
		return icon;
	}

	void Look::Text(QPainter& painter, const QRect& rect, const QString& text, const QColor& color, Qt::Alignment align, bool heading) const
	{
		painter.setFont(Font(heading));
		painter.setPen(color);
		painter.drawText(rect, static_cast<int>(align | Qt::AlignVCenter) | Qt::TextSingleLine, painter.fontMetrics().elidedText(text, Qt::ElideRight, rect.width()));
	}

	int Look::TextWidth(const QString& text, bool heading) const
	{
		return QFontMetrics(Font(heading)).horizontalAdvance(text);
	}

	QString Look::Style() const
	{
		const auto& self = *this;
		return QString(R"(
QLineEdit { background: %1; color: %2; border: 1px solid %3; padding: 0 %4px; selection-background-color: %5; selection-color: %6; }
QLineEdit:focus { border-color: %5; }
QMenu { background: %7; color: %2; border: 1px solid %3; padding: %8px 0; menu-scrollable: 1; }
QMenu::item { padding: %8px %9px %8px %10px; }
QMenu::item:selected { background: %5; color: %6; }
QMenu::item:disabled { color: %11; }
QMenu::item:disabled:selected { background: %7; }
QMenu::separator { height: 1px; background: %3; margin: %8px 0; }
QMenu::icon { left: %4px; }
QScrollBar:vertical { background: transparent; width: %12px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: %12px; margin: 0; }
QScrollBar::handle { background: %13; min-height: %9px; min-width: %9px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QDialog, QMessageBox { background: %7; color: %2; }
QMessageBox QLabel { color: %2; }
QPushButton { background: %14; color: %2; border: 1px solid %3; padding: %8px %4px; min-width: %15px; }
QPushButton:hover { background: %16; }
)")
			.arg(Css(self(Color::Field)), Css(self(Color::Text)), Css(self(Color::Line)))
			.arg(Px(8))
			.arg(Css(self(Color::Selected)), Css(self(Color::SelectedText)), Css(self(Color::Panel)))
			.arg(Px(5))
			.arg(Px(24))
			.arg(Px(32))
			.arg(Css(self(Color::Dim)))
			.arg(Px(8))
			.arg(Css(self(Color::Line)), Css(self(Color::Button)))
			.arg(Px(70))
			.arg(Css(self(Color::ButtonHover)));
	}

	MarkColors MarkColorsOf(const Look& look)
	{
		MarkColors colors;
		colors.wire = look(Color::ViewObject).rgba();
		colors.selected = look(Color::ViewSelected).rgba();
		colors.edge = qRgba(0, 0, 0, 200);
		colors.vertex = qRgba(0, 0, 0, 255);
		colors.active = qRgba(255, 255, 255, 255);
		auto face = look(Color::ViewSelected);
		face.setAlpha(72);
		colors.face = face.rgba();
		constexpr Color axes[] = {Color::AxisX, Color::AxisY, Color::AxisZ};
		for (int i = 0; i < 3; ++i)
			colors.axes[i] = look(axes[i]).rgba();
		return colors;
	}
}

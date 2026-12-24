#include "editor_qt/widgets.h"

#include "editor_qt/drag.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/browser.h"
#include "editor_qt/choice_list.h"
#include "editor_qt/look.h"

#include <QApplication>
#include <QColorDialog>
#include <QCoreApplication>
#include <QEnterEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>

#include <algorithm>
#include <cmath>
#include <optional>

namespace gmx::editor
{
	namespace
	{
		bool mouseLeft = false;

		class Tip : public QWidget
		{
		public:
			Tip() : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus)
			{
				setAttribute(Qt::WA_ShowWithoutActivating);
				setAttribute(Qt::WA_TransparentForMouseEvents);
			}

			void Show(const QRect& over, const QString& name, const QString& key, TipPlace place)
			{
				const auto& look = Look::Get();
				name_ = name;
				key_ = key;
				resize(look.TextWidth(name) + (key.isEmpty() ? 0 : look.TextWidth(key) + look.Px(14)) + look.Px(20) + 1, look.Px(29));
				const bool beside = place == TipPlace::Beside;
				QPoint at = beside ? QPoint(over.right() + look.Px(6), over.center().y() - height() / 2) : QPoint(over.left(), over.bottom() + look.Px(6));
				if (const auto* screen = QGuiApplication::screenAt(over.center()))
				{
					const auto all = screen->availableGeometry();
					if (beside && at.x() + width() > all.right())
						at.setX(over.left() - width() - look.Px(6));
					at.setX(std::clamp(at.x(), all.left(), std::max(all.left(), all.right() - width())));
					if (at.y() + height() > all.bottom())
						at.setY(over.top() - height() - look.Px(6));
				}
				move(at);
				show();
				raise();
				update();
			}

		protected:
			void paintEvent(QPaintEvent*) override
			{
				const auto& look = Look::Get();
				QPainter painter(this);
				painter.fillRect(rect(), look(Color::Tip));
				const auto inside = rect().adjusted(look.Px(10), 0, -look.Px(10) + 1, 0);
				look.Text(painter, inside, name_, look(Color::TipText));
				look.Text(painter, inside, key_, look(Color::TipKey), Qt::AlignRight);
			}

		private:
			QString name_;
			QString key_;
		};

		QPointer<Tip> tip;

		class TipFilter : public QObject
		{
		public:
			using QObject::QObject;

			static TipFilter& Get()
			{
				static TipFilter filter;
				return filter;
			}

			bool eventFilter(QObject* watched, QEvent* event) override
			{
				auto* widget = static_cast<QWidget*>(watched);
				if (event->type() == QEvent::Enter && !QApplication::activePopupWidget())
				{
					const auto name = widget->property("tipName").toString();
					const auto key = widget->property("tipKey").value<std::function<QString()>>();
					ShowTip({widget->mapToGlobal(QPoint()), widget->size()}, name, key ? key() : QString(), static_cast<TipPlace>(widget->property("tipPlace").toInt()));
				}
				else if (event->type() == QEvent::Leave || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::Hide)
					HideTip();
				return false;
			}
		};

		void DrawBox(QPainter& painter, const QRect& rect, const QColor& fill, const QColor& line, bool noLeft = false, bool noTop = false)
		{
			painter.fillRect(rect, line);
			painter.fillRect(rect.adjusted(noLeft ? 0 : 1, noTop ? 0 : 1, -1, -1), fill);
		}

		QColor Faded(QColor color)
		{
			color.setAlphaF(color.alphaF() * 0.45f);
			return color;
		}

		class TextBox : public Field
		{
		public:
			TextBox(QWidget* parent, const Property& property) : Field(parent)
			{
				auto* layout = new QHBoxLayout(this);
				layout->setContentsMargins(0, 0, 0, 0);
				line_ = new Line(this);
				line_->setFixedHeight(Look::Get().Px(24));
				line_->setMinimumWidth(1);
				layout->addWidget(line_);
				line_->next = [this](bool back) { next ? next(back) : line_->End(true); };
				line_->done = [this](bool apply) {
					const auto text = line_->text().toStdString();
					line_->setModified(false);
					if (!apply || !property_.set)
						line_->setText(Q(std::get<std::string>(property_.value)));
					line_->setCursorPosition(0);
					if (!apply || !property_.set || text == std::get<std::string>(property_.value))
						return;
					property_.value = text;
					// what it changes may be this
					auto set = property_.set;
					set(text, false);
				};
				line_->installEventFilter(this);
				Set(property);
			}

			void Set(const Property& property) override
			{
				const bool typed = line_->hasFocus() && line_->isModified();
				property_ = property;
				line_->setReadOnly(!property.set);
				line_->setTextMargins(-2, 0, property.icon.empty() ? 0 : Look::Get().Px(24), 0);
				const auto text = Q(std::get<std::string>(property.value));
				if (!typed && line_->text() != text)
				{
					line_->setText(text);
					line_->setCursorPosition(0);
				}
			}

			bool CanType() const override { return property_.set != nullptr; }
			void Type() override
			{
				line_->setFocus();
				line_->selectAll();
			}
			Line* Typing() const override { return line_->hasFocus() ? line_ : nullptr; }

		protected:
			bool eventFilter(QObject*, QEvent* event) override
			{
				const auto& look = Look::Get();
				const QRect icon(line_->width() - look.Px(24), look.Px(4), look.Px(16), look.Px(16));
				const auto overIcon = [&] { return property_.library && property_.set && static_cast<QMouseEvent*>(event)->position().x() >= icon.x() - look.Px(4); };
				if (event->type() == QEvent::MouseMove && !(static_cast<QMouseEvent*>(event)->buttons() & Qt::LeftButton))
					line_->setCursor(overIcon() ? Qt::ArrowCursor : Qt::IBeamCursor);
				if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) && overIcon())
				{
					HideTip();
					if (static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton)
						BrowseFrom(*this, *property_.library, property_.item, [set = property_.set, of = property_.valueOf](const std::string& item, bool again) { set(of ? of(item) : item, again); });
					return true;
				}
				if (event->type() == QEvent::Enter && !line_->hasFocus() && look.TextWidth(line_->text()) > line_->width() - look.Px(property_.icon.empty() ? 18 : 39))
					ShowTip({line_->mapToGlobal(QPoint()), line_->size()}, line_->text(), {});
				if (event->type() == QEvent::Leave || event->type() == QEvent::MouseButtonPress)
					HideTip();
				if (event->type() == QEvent::Paint)
				{
					if (line_->hasFocus())
					{
						// the icon goes over what it draws itself
						line_->removeEventFilter(this);
						QCoreApplication::sendEvent(line_, event);
						line_->installEventFilter(this);
					}
					QPainter painter(line_);
					if (!line_->hasFocus())
					{
						DrawBox(painter, line_->rect(), look(line_->underMouse() && property_.set ? Color::FieldHover : Color::Field), look(Color::Line));
						const int end = property_.icon.empty() ? look.Px(9) : look.Px(28);
						look.Text(painter, line_->rect().adjusted(look.Px(9), 0, -end, 0), line_->text(), look(property_.set ? Color::Text : Color::Dim));
					}
					if (!property_.icon.empty())
						look.Icon(painter, Q(property_.icon), icon, look(Color::Dim));
					return true;
				}
				return false;
			}

		private:
			Property property_;
			Line* line_;
		};

		class CheckBox : public Field
		{
		public:
			CheckBox(QWidget* parent, const Property& property) : Field(parent)
			{
				const int size = Look::Get().Px(18);
				setFixedSize(size, size);
				Set(property);
			}

			void Set(const Property& property) override
			{
				property_ = property;
				update();
			}

		protected:
			void paintEvent(QPaintEvent*) override
			{
				const auto& look = Look::Get();
				QPainter painter(this);
				const bool on = std::get<bool>(property_.value);
				if (!property_.set)
					painter.setOpacity(0.45);
				DrawBox(painter, rect(), look(on ? Color::Selected : Color::Field), look(on ? Color::Selected : Color::Check));
				if (on)
				{
					const int edge = look.Px(1);
					look.Icon(painter, "check", rect().adjusted(edge, edge, -edge, -edge), look(Color::SelectedText));
				}
			}

			void mousePressEvent(QMouseEvent* event) override
			{
				if (event->button() != Qt::LeftButton || !property_.set)
					return;
				const bool on = !std::get<bool>(property_.value);
				property_.value = on;
				update();
				auto set = property_.set;
				set(on, false);
			}

		private:
			Property property_;
		};

		/// A check that's a button of an icon or a letter
		class IconCheck : public Field
		{
		public:
			IconCheck(QWidget* parent, const Property& property) : Field(parent)
			{
				const bool letter = property.icon.size() == 1;
				auto* layout = new QHBoxLayout(this);
				layout->setContentsMargins(0, 0, 0, 0);
				button_ = new Button(this, letter ? QString() : Q(property.icon), letter ? Q(property.icon) : QString());
				button_->SetCentered();
				if (!letter)
					setFixedSize(Look::Get().Px(24), Look::Get().Px(24));
				if (property.name != property.icon)
					SetTip(*button_, Q(property.name));
				layout->addWidget(button_);
				Set(property);
			}

			void Set(const Property& property) override
			{
				const bool on = std::get<bool>(property.value);
				button_->SetOn(on);
				button_->setEnabled(property.set != nullptr);
				button_->clicked = property.set ? std::function([set = property.set, on] { set(!on, false); }) : nullptr;
			}

		protected:
			void showEvent(QShowEvent*) override
			{
				if (joinedLeft_)
					button_->JoinLeft();
			}

		private:
			Button* button_;
		};

		/// A curve from the left to the right
		class GraphBox : public Field
		{
		public:
			GraphBox(QWidget* parent, const Property& property) : Field(parent)
			{
				setFixedHeight(Look::Get().Px(88));
				Set(property);
			}

			void Set(const Property& property) override
			{
				points_ = property.points;
				update();
			}

		protected:
			void paintEvent(QPaintEvent*) override
			{
				const auto& look = Look::Get();
				QPainter painter(this);
				DrawBox(painter, rect(), look(Color::Field), look(Color::Line), joinedLeft_, joinedAbove_);
				auto line = look(Color::Line);
				line.setAlphaF(0.4f);
				for (int i = 1; i < 4; ++i)
				{
					painter.fillRect(width() * i / 4, 1, 1, height() - 2, line);
					painter.fillRect(1, height() * i / 4, width() - 2, 1, line);
				}
				if (points_.size() < 2)
					return;
				const double edge = look.Px(8), wide = width() - 2.0 * edge, tall = height() - 2.0 * edge;
				QPolygonF curve;
				for (std::size_t i = 0; i < points_.size(); ++i)
					curve.push_back({edge + wide * static_cast<double>(i) / static_cast<double>(points_.size() - 1), edge + tall * (1.0 - std::clamp(points_[i], 0.0, 1.0))});
				auto under = curve;
				under.push_back({curve.last().x(), height() - 1.0});
				under.push_back({curve.first().x(), height() - 1.0});
				painter.setRenderHint(QPainter::Antialiasing);
				const auto color = look(Color::Selected);
				auto fill = color;
				fill.setAlphaF(0.2f);
				painter.setPen(Qt::NoPen);
				painter.setBrush(fill);
				painter.drawPolygon(under);
				painter.setBrush(Qt::NoBrush);
				painter.setPen(QPen(color, 1.5 * look.Scale()));
				painter.drawPolyline(curve);
				painter.setPen(Qt::NoPen);
				painter.setBrush(color);
				for (const auto& end : {curve.first(), curve.last()})
					painter.drawEllipse(end, look.Px(3), look.Px(3));
			}

		private:
			std::vector<double> points_;
		};

		class ChoiceBox : public Field
		{
		public:
			ChoiceBox(QWidget* parent, const Property& property) : Field(parent)
			{
				setFixedHeight(Look::Get().Px(24));
				Set(property);
			}

			void Set(const Property& property) override
			{
				property_ = property;
				update();
			}

		protected:
			void paintEvent(QPaintEvent*) override
			{
				const auto& look = Look::Get();
				QPainter painter(this);
				DrawBox(painter, rect(), look(underMouse() ? Color::FieldHover : Color::Field), look(Color::Line));
				const auto& value = std::get<std::string>(property_.value);
				auto text = value;
				for (const auto& choice : property_.choices)
					text = choice.value == value ? choice.text : text;
				look.Text(painter, rect().adjusted(look.Px(8), 0, -look.Px(28), 0), Q(text), look(property_.set ? Color::Text : Color::Dim));
				look.Icon(painter, "down", QRect(width() - look.Px(24), look.Px(4), look.Px(16), look.Px(16)), look(Color::Dim));
			}

			void enterEvent(QEnterEvent*) override { update(); }
			void leaveEvent(QEvent*) override { update(); }

			void mousePressEvent(QMouseEvent* event) override
			{
				if (event->button() != Qt::LeftButton || !property_.set)
					return;
				if (property_.typed)
					new ChoiceList(*this, property_.choices, std::get<std::string>(property_.value), [set = property_.set](const std::string& to) { set(to, false); });
				else
					ChooseFrom(*this, property_.choices, std::get<std::string>(property_.value), [set = property_.set](const std::string& to) { set(to, false); });
			}

		private:
			Property property_;
		};

		/// Buttons beside each other, one of them on
		class ButtonRow : public Field
		{
		public:
			ButtonRow(QWidget* parent, const Property& property) : Field(parent)
			{
				auto* layout = new QHBoxLayout(this);
				layout->setContentsMargins(0, 0, 0, 0);
				layout->setSpacing(0);
				for (const auto& choice : property.choices)
				{
					auto* button = new Button(this, {}, Q(choice.text));
					button->SetCentered();
					if (!buttons_.empty())
						button->JoinLeft();
					buttons_.push_back(button);
				}
				int widest = 0;
				for (const auto* button : buttons_)
					widest = std::max(widest, button->sizeHint().width());
				// a long one gets more where they don't fit as wide as each other
				const bool same = widest * static_cast<int>(buttons_.size()) <= Look::Get().Px(180);
				for (auto* button : buttons_)
					layout->addWidget(button, same ? 1 : button->sizeHint().width());
				Set(property);
			}

			void Set(const Property& property) override
			{
				for (std::size_t i = 0; i < buttons_.size(); ++i)
				{
					const auto& value = property.choices[i].value;
					buttons_[i]->SetOn(value == std::get<std::string>(property.value));
					buttons_[i]->setEnabled(property.set != nullptr);
					buttons_[i]->clicked = property.set ? std::function([set = property.set, value] { set(value, false); }) : nullptr;
				}
			}

		private:
			std::vector<Button*> buttons_;
		};

		class PushButton : public Field
		{
		public:
			PushButton(QWidget* parent, const Property& property) : Field(parent)
			{
				auto* layout = new QHBoxLayout(this);
				layout->setContentsMargins(0, 0, 0, 0);
				button_ = new Button(this, {}, Q(property.name));
				button_->SetCentered();
				layout->addWidget(button_);
				Set(property);
			}

			void Set(const Property& property) override
			{
				button_->setEnabled(property.set != nullptr);
				button_->clicked = property.set ? std::function([set = property.set] { set(std::string(), false); }) : nullptr;
			}

		private:
			Button* button_;
		};

		class ColorBox : public Field
		{
		public:
			ColorBox(QWidget* parent, const Property& property) : Field(parent)
			{
				setFixedHeight(Look::Get().Px(24));
				Set(property);
			}

			void Set(const Property& property) override
			{
				property_ = property;
				update();
			}

		protected:
			QColor Now() const
			{
				const auto parts = Q(std::get<std::string>(property_.value)).split(' ', Qt::SkipEmptyParts);
				auto part = [&](qsizetype i) { return std::clamp(parts.value(i, "255").toInt(), 0, 255); };
				return {part(0), part(1), part(2)};
			}

			/// A light's brightness is after its colour
			QString Rest() const
			{
				const auto parts = Q(std::get<std::string>(property_.value)).split(' ', Qt::SkipEmptyParts);
				return parts.size() > 3 ? " " + parts.mid(3).join(' ') : QString();
			}

			void paintEvent(QPaintEvent*) override
			{
				QPainter painter(this);
				DrawBox(painter, rect(), Now(), Look::Get()(Color::Line));
			}

			void mousePressEvent(QMouseEvent* event) override
			{
				if (event->button() != Qt::LeftButton || !property_.set)
					return;
				auto* dialog = new QColorDialog(Now(), window());
				dialog->setAttribute(Qt::WA_DeleteOnClose);
				auto again = std::make_shared<bool>(false);
				QObject::connect(dialog, &QColorDialog::currentColorChanged, this, [this, again, rest = Rest()](const QColor& color) {
					if (property_.set)
						property_.set(QString("%1 %2 %3").arg(color.red()).arg(color.green()).arg(color.blue()).append(rest).toStdString(), std::exchange(*again, true));
				});
				QObject::connect(dialog, &QColorDialog::rejected, this, [this, again, was = property_.value] {
					if (*again && property_.set)
						property_.set(was, true);
				});
				dialog->open();
			}

		private:
			Property property_;
		};
	}

	void SetTip(QWidget& widget, const QString& name, std::function<QString()> key, TipPlace place)
	{
		widget.setProperty("tipName", name);
		widget.setProperty("tipKey", QVariant::fromValue(std::move(key)));
		widget.setProperty("tipPlace", static_cast<int>(place));
		widget.installEventFilter(&TipFilter::Get());
	}

	void ShowTipOn(QWidget& widget, const QRect& part, const QString& name, TipPlace place)
	{
		widget.installEventFilter(&TipFilter::Get());
		ShowTip({widget.mapToGlobal(part.topLeft()), part.size()}, name, {}, place);
	}

	void ShowTip(const QRect& over, const QString& name, const QString& key, TipPlace place)
	{
		if (name.isEmpty())
			return HideTip();
		if (!tip)
		{
			tip = new Tip;
			QObject::connect(qApp, &QCoreApplication::aboutToQuit, tip, [] { delete tip; });
		}
		tip->Show(over, name, key, place);
	}

	void HideTip()
	{
		if (tip)
			tip->hide();
	}

	QWidget* TipShown()
	{
		return tip && tip->isVisible() ? tip.data() : nullptr;
	}

	bool MoveMouse(const QMouseEvent& event, const QPoint& to)
	{
		if (mouseLeft || !event.spontaneous())
			return false;
		QCursor::setPos(to);
		return true;
	}

	void LeaveMouse()
	{
		mouseLeft = true;
	}

	Button::Button(QWidget* parent, QString icon, QString text, bool arrow, Style style)
		: QWidget(parent), icon_(std::move(icon)), text_(std::move(text)), arrow_(arrow), style_(style)
	{
		setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
	}

	void Button::SetOn(bool on)
	{
		if (on_ != on)
		{
			on_ = on;
			update();
		}
	}

	void Button::SetText(QString text)
	{
		if (text_ != text)
		{
			text_ = std::move(text);
			updateGeometry();
			update();
		}
	}

	void Button::SetIcon(QString icon)
	{
		if (icon_ != icon)
		{
			icon_ = std::move(icon);
			update();
		}
	}

	QSize Button::sizeHint() const
	{
		const auto& look = Look::Get();
		if (style_ == Style::Flat)
			return {look.Px(iconSize_ + (iconSize_ > 16 ? 14 : 12)), look.Px(iconSize_ + (iconSize_ > 16 ? 14 : 12))};
		if (style_ == Style::Menu)
			return {look.TextWidth(text_) + look.Px(14), look.Px(24)};
		if (text_.isEmpty() && !arrow_)
			return {look.Px(26), look.Px(24)};
		int width = 0, parts = 0;
		auto part = [&](int size) { width += size + (parts++ > 0 ? look.Px(6) : 0); };
		if (!icon_.isEmpty())
			part(look.Px(16));
		if (!text_.isEmpty())
			part(look.TextWidth(text_));
		if (arrow_)
			part(look.Px(16));
		return {width + look.Px(16) + (joined_ ? 1 : 2), look.Px(24)};
	}

	QSize Button::minimumSizeHint() const
	{
		return {std::min(sizeHint().width(), Look::Get().Px(26)), sizeHint().height()};
	}

	void Button::paintEvent(QPaintEvent*)
	{
		const auto& look = Look::Get();
		QPainter painter(this);
		if (!isEnabled())
			painter.setOpacity(0.45);
		const bool hot = isEnabled() && (over_ || down_);
		auto color = look(on_ ? Color::SelectedText : Color::Text);
		if (style_ == Style::Boxed)
			DrawBox(painter, rect(), look(on_ ? Color::Selected : hot ? Color::ButtonHover : Color::Button), look(on_ ? Color::Selected : Color::Line), joined_);
		else if (on_)
			painter.fillRect(rect(), look(Color::Selected));
		else if (hot)
			painter.fillRect(rect(), look(Color::ButtonHover));

		const int icon = look.Px(iconSize_);
		if (text_.isEmpty() && (!arrow_ || width() < look.Px(2 * (8 + iconSize_))))
		{
			look.Icon(painter, icon_, QRectF((width() - icon) / 2.0, (height() - icon) / 2.0, icon, icon), color);
			return;
		}
		if (style_ == Style::Menu || centered_)
		{
			look.Text(painter, rect(), text_, color, Qt::AlignHCenter);
			return;
		}
		int x = look.Px(8) + (joined_ ? 0 : 1);
		if (!icon_.isEmpty())
		{
			look.Icon(painter, icon_, QRectF(x, (height() - icon) / 2.0, icon, icon), color);
			x += icon + look.Px(6);
		}
		const int end = width() - 1 - look.Px(8) - (arrow_ ? icon + look.Px(6) : 0);
		if (!text_.isEmpty())
			look.Text(painter, {x, 0, std::max(0, end - x + 1), height()}, text_, color);
		if (arrow_)
			look.Icon(painter, "down", QRectF(width() - 1 - look.Px(8) - icon, (height() - icon) / 2.0, icon, icon), color);
	}

	void Button::enterEvent(QEnterEvent*)
	{
		if (centered_ && Look::Get().TextWidth(text_) > width())
			ShowTip({mapToGlobal(QPoint()), size()}, text_, {});
		over_ = true;
		update();
	}

	void Button::leaveEvent(QEvent*)
	{
		if (centered_)
			HideTip();
		over_ = false;
		update();
	}

	void Button::changeEvent(QEvent* event)
	{
		if (event->type() == QEvent::EnabledChange)
			update();
	}

	void Button::Open()
	{
		for (QPointer<Button> button(this); button;)
			button = button->ShowMenu();
	}

	Button* Button::MenuAt(const QPoint& global, bool pressed)
	{
		auto* button = dynamic_cast<Button*>(QApplication::widgetAt(global));
		if (!button || button == this || !button->menu || !button->isEnabled())
			return nullptr;
		const bool beside = button->parentWidget() == parentWidget() && style_ == Style::Menu && button->style_ == Style::Menu;
		return pressed || beside ? button : nullptr;
	}

	Button* Button::ShowMenu()
	{
		/// The menu that's open gets the whole program's mouse
		class Watcher : public QObject
		{
		public:
			Watcher(Button& button, QMenu& menu) : button_(button), menu_(menu) {}

			QPointer<Button> next;

			bool eventFilter(QObject* watched, QEvent* event) override
			{
				const bool pressed = event->type() == QEvent::MouseButtonPress;
				auto* over = qobject_cast<QMenu*>(watched);
				if (!over || (!pressed && event->type() != QEvent::MouseMove))
					return false;
				const auto at = static_cast<QMouseEvent*>(event)->globalPosition().toPoint();
				if (over->rect().contains(over->mapFromGlobal(at)))
					return false;
				next = button_.MenuAt(at, pressed);
				if (!next)
					return false;
				menu_.close();
				return true;
			}

		private:
			Button& button_;
			QMenu& menu_;
		};

		const QPointer<Button> self(this);
		QMenu shown(this);
		menu(shown);
		if (shown.isEmpty())
			return nullptr;
		Watcher watcher(*this, shown);
		qApp->installEventFilter(&watcher);
		down_ = true;
		update();
		shown.exec(mapToGlobal(QPoint(0, height())));
		if (!self)
			return nullptr;
		over_ = down_ = false;
		update();
		return watcher.next;
	}

	void Button::mousePressEvent(QMouseEvent* event)
	{
		if (event->button() != Qt::LeftButton)
			return;
		down_ = true;
		update();
		if (menu)
			Open();
	}

	void Button::mouseReleaseEvent(QMouseEvent* event)
	{
		if (event->button() != Qt::LeftButton || !down_)
			return;
		down_ = false;
		update();
		// it can go away in there
		if (auto run = clicked; run && rect().contains(event->position().toPoint()))
			run();
	}

	Line::Line(QWidget* parent) : QLineEdit(parent) {}

	void Line::FocusMoved(QWidget* from, QWidget* to)
	{
		auto* line = dynamic_cast<Line*>(to);
		if (!line || line == from)
			return;
		const auto* last = dynamic_cast<Line*>(from);
		line->before_ = last ? last->before_.data() : from;
	}

	void Line::End(bool apply)
	{
		if (std::exchange(ending_, true))
			return;
		if (hasFocus() && before_ && before_->isVisible() && before_->window() == window())
			before_->setFocus();
		else
			clearFocus();
		ending_ = false;
		// it can go away in there
		if (auto run = done)
			run(apply);
	}

	bool Line::event(QEvent* event)
	{
		if (event->type() == QEvent::KeyPress)
		{
			const auto key = static_cast<QKeyEvent*>(event)->key();
			if (key == Qt::Key_Tab || key == Qt::Key_Backtab)
			{
				if (auto run = next)
					run(key == Qt::Key_Backtab);
				else
					End(true);
				return true;
			}
		}
		return QLineEdit::event(event);
	}

	void Line::keyPressEvent(QKeyEvent* event)
	{
		const int key = event->key();
		if (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter)
			return End(key != Qt::Key_Escape);
		QLineEdit::keyPressEvent(event);
		if (event->isAccepted())
			return;
		// a command's key is for the command, with what was typed applied
		const bool held = key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt || key == Qt::Key_AltGr || key == Qt::Key_Meta;
		if (!held && (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier) || (key >= Qt::Key_F1 && key <= Qt::Key_F35)))
			End(true);
		else
			event->accept();
	}

	void Line::mouseDoubleClickEvent(QMouseEvent* event)
	{
		QLineEdit::mouseDoubleClickEvent(event);
		if (number)
			selectAll();
	}

	void Line::focusOutEvent(QFocusEvent* event)
	{
		QLineEdit::focusOutEvent(event);
		// a menu over it isn't the end
		if (event->reason() != Qt::PopupFocusReason)
			End(true);
	}

	SearchField::SearchField(QWidget* parent) : Line(parent)
	{
		done = [this](bool apply) {
			if (!apply)
				clear();
		};
		const auto& look = Look::Get();
		setFixedHeight(look.Px(24));
		setTextMargins(look.Px(20), 0, 0, 0);
		setMinimumWidth(look.Px(34));
	}

	void SearchField::paintEvent(QPaintEvent* event)
	{
		QLineEdit::paintEvent(event);
		const auto& look = Look::Get();
		QPainter painter(this);
		look.Icon(painter, "search", QRectF(look.Px(8.0), look.Px(4.0), look.Px(16.0), look.Px(16.0)), look(Color::Text));
	}

	Field* MakeField(QWidget* parent, const Property& property)
	{
		switch (property.kind)
		{
		case Property::Kind::Number:
			return new NumberField(parent, property);
		case Property::Kind::Check:
			return property.icon.empty() ? static_cast<Field*>(new CheckBox(parent, property)) : new IconCheck(parent, property);
		case Property::Kind::Graph:
			return new GraphBox(parent, property);
		case Property::Kind::Choice:
			return new ChoiceBox(parent, property);
		case Property::Kind::Buttons:
			return new ButtonRow(parent, property);
		case Property::Kind::Color:
			return new ColorBox(parent, property);
		case Property::Kind::Button:
			return new PushButton(parent, property);
		default:
			return new TextBox(parent, property);
		}
	}

	NumberField::NumberField(QWidget* parent, const Property& property) : Field(parent)
	{
		setFixedHeight(Look::Get().Px(24));
		setCursor(Qt::SizeHorCursor);
		Set(property);
	}

	void NumberField::Set(const Property& property)
	{
		property_ = property;
		update();
	}

	QSize NumberField::sizeHint() const
	{
		return {Look::Get().Px(64), Look::Get().Px(24)};
	}

	QString NumberField::Shown() const
	{
		// a slider's don't jump about
		if (property_.slider > 0.0)
			return QString::number(property_.Number(), 'f', property_.decimals) + Q(property_.unit);
		return Q(NumberText(property_.Number(), property_.decimals) + property_.unit);
	}

	void NumberField::paintEvent(QPaintEvent*)
	{
		const auto& look = Look::Get();
		QPainter painter(this);
		DrawBox(painter, rect(), look(over_ && property_.set ? Color::FieldHover : Color::Field), look(Color::Line), joinedLeft_, joinedAbove_);
		if (property_.slider > 0.0)
			painter.fillRect(QRectF(1, 1, (width() - 2) * Filled(property_.Number()), height() - 2), look(Color::Slider));
		const int edge = look.Px(width() < look.Px(60) ? 4 : 9);
		const auto inside = rect().adjusted(edge, 0, -edge, 0);
		const auto name = Q(property_.name);
		look.Text(painter, inside, name, look(Color::Label));
		const int taken = name.isEmpty() ? 0 : look.TextWidth(name) + look.Px(6);
		look.Text(painter, inside.adjusted(taken, 0, 0, 0), Shown(), look(property_.set ? Color::Text : Color::Dim), property_.atRight ? Qt::AlignRight : Qt::AlignLeft);
	}

	double NumberField::Filled(double value) const
	{
		return std::pow(std::clamp((value - property_.min) / (property_.max - property_.min), 0.0, 1.0), 1.0 / property_.slider);
	}

	void NumberField::enterEvent(QEnterEvent*)
	{
		over_ = true;
		update();
	}

	void NumberField::leaveEvent(QEvent*)
	{
		over_ = false;
		update();
	}

	void NumberField::Put(double value, bool again)
	{
		value = std::clamp(value, property_.min, property_.max);
		if (value == property_.Number() && !again)
			return;
		property_.value = value;
		update();
		if (auto set = property_.set; set && !(property_.atEnd && dragging_))
			set(value, again);
	}

	void NumberField::mousePressEvent(QMouseEvent* event)
	{
		if (event->button() != Qt::LeftButton || !property_.set)
			return;
		pressed_ = true;
		dragging_ = changed_ = false;
		start_ = property_.Number();
		moved_ = 0.0;
		last_ = event->globalPosition();
		MouseDrag::Begin(*this, Qt::LeftButton, [this] {
			dragging_ = pressed_ = false;
			setCursor(Qt::SizeHorCursor);
			if (!changed_)
				return;
			if (!property_.atEnd)
				return Put(start_, true);
			property_.value = start_;
			update();
		});
	}

	void NumberField::mouseMoveEvent(QMouseEvent* event)
	{
		if (!pressed_)
			return;
		const auto at = event->globalPosition();
		moved_ += (at.x() - last_.x()) * (event->modifiers() & Qt::ShiftModifier ? 0.1 : 1.0);
		last_ = at;
		if (!dragging_)
		{
			if (std::abs(moved_) < 3.0)
				return;
			dragging_ = true;
			setCursor(Qt::BlankCursor);
		}
		// a real mouse stays where it is and never reaches the screen's edge
		if (const auto middle = mapToGlobal(rect().center()); std::abs(at.x() - middle.x()) > 200.0 && MoveMouse(*event, middle))
			last_ = middle;
		const double steps = moved_ / 10.0;
		const bool ctrl = event->modifiers() & Qt::ControlModifier;
		double to = 0.0;
		if (property_.slider > 0.0)
		{
			// as far as the mouse went
			const double part = std::clamp(Filled(start_) + moved_ / std::max(1, width() - 2), 0.0, 1.0), unit = std::pow(10.0, ctrl ? -1 : -std::min(property_.decimals, 2));
			to = property_.min + (property_.max - property_.min) * std::pow(part, property_.slider);
			to = std::round(to / unit) * unit;
		}
		else
			to = start_ + (property_.wholeSteps || ctrl ? std::round(steps) : steps) * property_.step;
		if (std::clamp(to, property_.min, property_.max) == property_.Number())
			return;
		Put(to, changed_);
		changed_ = true;
	}

	void NumberField::mouseReleaseEvent(QMouseEvent* event)
	{
		if (event->button() != Qt::LeftButton || !pressed_)
			return;
		const bool dragged = dragging_;
		pressed_ = dragging_ = false;
		setCursor(Qt::SizeHorCursor);
		if (!dragged)
			Type();
		else if (property_.atEnd && changed_)
			Put(property_.Number(), true);
	}

	void NumberField::Type()
	{
		if (editor_ || !property_.set)
			return;
		editor_ = new Line(this);
		editor_->number = true;
		editor_->setGeometry(rect());
		editor_->setText(Q(NumberText(property_.Number(), std::max(property_.decimals, 6))));
		editor_->selectAll();
		editor_->next = [this](bool back) { next ? next(back) : editor_->End(true); };
		editor_->done = [this](bool apply) {
			auto* line = std::exchange(editor_, nullptr);
			const auto value = Evaluate(line->text().toStdString());
			line->hide();
			line->deleteLater();
			if (apply && value && line->isModified())
				Put(*value, false);
		};
		editor_->show();
		editor_->setFocus();
	}

	Slider::Slider(QWidget* parent, double least, double most) : QWidget(parent), least_(least), most_(most), value_(least)
	{
		const auto& look = Look::Get();
		setFixedSize(look.Px(140), look.Px(24));
	}

	void Slider::Set(double value)
	{
		value_ = value;
		update();
	}

	void Slider::paintEvent(QPaintEvent*)
	{
		const auto& look = Look::Get();
		QPainter painter(this);
		DrawBox(painter, rect(), look(Color::Field), look(Color::Line));
		const double part = std::log(value_ / least_) / std::log(most_ / least_);
		painter.fillRect(QRectF(1, 1, (width() - 2) * std::clamp(part, 0.0, 1.0), height() - 2), look(Color::Slider));
	}

	void Slider::mousePressEvent(QMouseEvent* event)
	{
		if (event->button() != Qt::LeftButton)
			return;
		MouseDrag::Begin(*this, Qt::LeftButton, [this, was = value_] {
			held_ = false;
			if (changed)
				changed(was);
		});
		held_ = true;
		Move(event->position().x());
	}

	void Slider::mouseMoveEvent(QMouseEvent* event)
	{
		if (held_)
			Move(event->position().x());
	}

	void Slider::Move(double x)
	{
		const double part = std::clamp((x - 1.0) / (width() - 2), 0.0, 1.0);
		const double value = least_ * std::pow(most_ / least_, part);
		// two digits are enough
		const double unit = std::pow(10.0, std::floor(std::log10(value)) - 1.0);
		if (changed)
			changed(std::round(value / unit) * unit);
	}

	void ChooseFrom(QWidget& under, const std::vector<Choice>& choices, const std::string& now, const std::function<void(const std::string&)>& picked)
	{
		QMenu menu(&under);
		menu.setMinimumWidth(under.width());
		std::optional<std::string> chosen;
		for (const auto& choice : choices)
		{
			auto* action = menu.addAction(Q(choice.text));
			if (choice.value == now)
				menu.setActiveAction(action);
			// exec gives the active one after Esc too
			QObject::connect(action, &QAction::triggered, &menu, [&chosen, value = choice.value] { chosen = value; });
		}
		menu.exec(under.mapToGlobal(QPoint(0, under.height())));
		if (chosen && *chosen != now)
			picked(*chosen);
	}
}

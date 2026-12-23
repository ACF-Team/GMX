#include "editor_qt/widgets.h"

#include "editor_qt/logic/numbers.h"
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
#include <QPointer>
#include <QScreen>

#include <algorithm>
#include <cmath>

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
					ShowTip({widget->mapToGlobal(QPoint()), widget->size()}, name, widget->property("tipKey").toString(), static_cast<TipPlace>(widget->property("tipPlace").toInt()));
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
				line_ = new QLineEdit(this);
				line_->setFixedHeight(Look::Get().Px(24));
				line_->setMinimumWidth(1);
				layout->addWidget(line_);
				setFocusProxy(line_);
				QObject::connect(line_, &QLineEdit::editingFinished, this, [this] {
					const auto text = line_->text().toStdString();
					if (text == std::get<std::string>(property_.value) || !property_.set)
						return;
					property_.value = text;
					// what it changes may be this
					auto set = property_.set;
					set(text, false);
				});
				line_->installEventFilter(this);
				Set(property);
			}

			void Set(const Property& property) override
			{
				const bool typed = line_->hasFocus() && line_->isModified();
				property_ = property;
				line_->setReadOnly(!property.set);
				line_->setTextMargins(-2, 0, property.icon.empty() ? 0 : Look::Get().Px(20), 0);
				const auto text = Q(std::get<std::string>(property.value));
				if (!typed && line_->text() != text)
				{
					line_->setText(text);
					line_->setCursorPosition(0);
				}
			}

		protected:
			bool eventFilter(QObject*, QEvent* event) override
			{
				const auto& look = Look::Get();
				const QRect icon(line_->width() - look.Px(24), look.Px(4), look.Px(16), look.Px(16));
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
						const int end = property_.icon.empty() ? look.Px(9) : look.Px(30);
						look.Text(painter, line_->rect().adjusted(look.Px(9), 0, -end, 0), line_->text(), look(property_.set ? Color::Text : Color::Dim));
					}
					if (!property_.icon.empty())
						look.Icon(painter, Q(property_.icon), icon, look(Color::Dim));
					return true;
				}
				if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
				{
					line_->setText(Q(std::get<std::string>(property_.value)));
					line_->clearFocus();
					return true;
				}
				if (event->type() == QEvent::KeyPress && (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Return || static_cast<QKeyEvent*>(event)->key() == Qt::Key_Enter))
				{
					line_->clearFocus();
					return true;
				}
				return false;
			}

		private:
			Property property_;
			QLineEdit* line_;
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
				if (event->button() == Qt::LeftButton && property_.set)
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
					layout->addWidget(button, 1);
					buttons_.push_back(button);
				}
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
				dialog->setOption(QColorDialog::NoButtons);
				auto again = std::make_shared<bool>(false);
				QObject::connect(dialog, &QColorDialog::currentColorChanged, this, [this, again](const QColor& color) {
					if (property_.set)
						property_.set(QString("%1 %2 %3").arg(color.red()).arg(color.green()).arg(color.blue()).toStdString(), std::exchange(*again, true));
				});
				dialog->open();
			}

		private:
			Property property_;
		};
	}

	void SetTip(QWidget& widget, const QString& name, const QString& key, TipPlace place)
	{
		widget.setProperty("tipName", name);
		widget.setProperty("tipKey", key);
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
		over_ = true;
		update();
	}

	void Button::leaveEvent(QEvent*)
	{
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
		QMenu shown(this);
		menu(shown);
		if (shown.isEmpty())
			return;
		const QPointer<Button> self(this);
		shown.exec(mapToGlobal(QPoint(0, height())));
		if (!self)
			return;
		over_ = down_ = false;
		update();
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

	SearchField::SearchField(QWidget* parent) : QLineEdit(parent)
	{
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

	void SearchField::keyPressEvent(QKeyEvent* event)
	{
		if (event->key() == Qt::Key_Escape)
		{
			clear();
			clearFocus();
		}
		else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
			clearFocus();
		else
			QLineEdit::keyPressEvent(event);
	}

	Field* MakeField(QWidget* parent, const Property& property)
	{
		switch (property.kind)
		{
		case Property::Kind::Number:
			return new NumberField(parent, property);
		case Property::Kind::Check:
			return new CheckBox(parent, property);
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
		setFocusPolicy(Qt::TabFocus);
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
		return Q(NumberText(property_.Number(), property_.decimals) + property_.unit);
	}

	void NumberField::paintEvent(QPaintEvent*)
	{
		const auto& look = Look::Get();
		QPainter painter(this);
		DrawBox(painter, rect(), look(over_ && property_.set ? Color::FieldHover : Color::Field), look(Color::Line), joinedLeft_, joinedAbove_);
		const auto inside = rect().adjusted(look.Px(9), 0, -look.Px(9), 0);
		const auto name = Q(property_.name);
		look.Text(painter, inside, name, look(Color::Label));
		const int taken = name.isEmpty() ? 0 : look.TextWidth(name) + look.Px(6);
		look.Text(painter, inside.adjusted(taken, 0, 0, 0), Shown(), look(property_.set ? Color::Text : Color::Dim), property_.atRight ? Qt::AlignRight : Qt::AlignLeft);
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
		if (event->button() == Qt::RightButton && dragging_)
		{
			// back to what it was
			dragging_ = pressed_ = false;
			setCursor(Qt::SizeHorCursor);
			if (changed_)
				Put(start_, true);
			return;
		}
		if (event->button() != Qt::LeftButton || !property_.set)
			return;
		pressed_ = true;
		dragging_ = changed_ = false;
		start_ = property_.Number();
		moved_ = 0.0;
		last_ = event->globalPosition();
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
		const double to = start_ + (property_.wholeSteps || event->modifiers() & Qt::ControlModifier ? std::round(steps) : steps) * property_.step;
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

	void NumberField::focusInEvent(QFocusEvent* event)
	{
		if (event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason)
			Type();
	}

	void NumberField::Type()
	{
		if (editor_ || !property_.set)
			return;
		editor_ = new QLineEdit(this);
		editor_->setGeometry(rect());
		editor_->setText(Q(NumberText(property_.Number(), std::max(property_.decimals, 6))));
		editor_->selectAll();
		editor_->installEventFilter(this);
		editor_->show();
		editor_->setFocus();
	}

	void NumberField::Finish(bool apply)
	{
		if (!editor_)
			return;
		auto* line = std::exchange(editor_, nullptr);
		const auto value = Evaluate(line->text().toStdString());
		line->removeEventFilter(this);
		line->hide();
		line->deleteLater();
		if (apply && value && line->isModified())
			Put(*value, false);
	}

	bool NumberField::eventFilter(QObject* watched, QEvent* event)
	{
		if (watched != editor_)
			return false;
		if (event->type() == QEvent::FocusOut)
		{
			// a menu over it isn't the end
			if (static_cast<QFocusEvent*>(event)->reason() != Qt::PopupFocusReason)
				Finish(true);
			return false;
		}
		if (event->type() != QEvent::KeyPress)
			return false;
		const auto key = static_cast<QKeyEvent*>(event)->key();
		if (key == Qt::Key_Tab || key == Qt::Key_Backtab)
		{
			// what's next is found first, the change can make the panel again
			auto* next = key == Qt::Key_Tab ? nextInFocusChain() : previousInFocusChain();
			for (int i = 0; i < 1000 && next != this; ++i)
			{
				if (dynamic_cast<NumberField*>(next) && next->isVisible() && next->window() == window() && static_cast<NumberField*>(next)->property_.set)
					break;
				next = key == Qt::Key_Tab ? next->nextInFocusChain() : next->previousInFocusChain();
			}
			const QPointer<QWidget> to(next);
			Finish(true);
			if (to && to != this)
				static_cast<NumberField*>(to.data())->Type();
			return true;
		}
		if (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter)
		{
			Finish(key != Qt::Key_Escape);
			return true;
		}
		return false;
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
		if (event->button() == Qt::LeftButton)
			mouseMoveEvent(event);
	}

	void Slider::mouseMoveEvent(QMouseEvent* event)
	{
		const double part = std::clamp((event->position().x() - 1.0) / (width() - 2), 0.0, 1.0);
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
		for (const auto& choice : choices)
		{
			auto* action = menu.addAction(Q(choice.text));
			if (choice.value == now)
				menu.setActiveAction(action);
			action->setData(Q(choice.value));
		}
		if (auto* action = menu.exec(under.mapToGlobal(QPoint(0, under.height()))))
			picked(action->data().toString().toStdString());
	}
}

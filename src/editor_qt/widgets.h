#pragma once

#include "editor_qt/logic/properties.h"

#include <QAbstractScrollArea>
#include <QLineEdit>
#include <QPointer>
#include <QWidget>

#include <functional>

class QMenu;

namespace gmx::editor
{
	/// Under it, or beside one that has more under it
	enum class TipPlace
	{
		Under,
		Beside,
	};
	/// The name and key shown at once when the mouse is over a widget. The key is asked for each time, it can change
	void SetTip(QWidget& widget, const QString& name, std::function<QString()> key = nullptr, TipPlace place = TipPlace::Under);
	void ShowTip(const QRect& over, const QString& name, const QString& key, TipPlace place = TipPlace::Under);
	/// For a part of a widget, until the mouse leaves it
	void ShowTipOn(QWidget& widget, const QRect& part, const QString& name, TipPlace place = TipPlace::Under);
	void HideTip();
	/// Null when none is shown
	QWidget* TipShown();

	/// Moves the mouse in a drag, as at the screen's edge. False when it stays where it is
	bool MoveMouse(const QMouseEvent& event, const QPoint& to);
	/// MoveMouse does nothing from then on
	void LeaveMouse();

	/// Something to click: an icon, text or both, with an arrow when it opens a menu
	class Button : public QWidget
	{
	public:
		enum class Style
		{
			Boxed,
			/// No box until the mouse is over it
			Flat,
			/// Text only
			Menu,
		};

		Button(QWidget* parent, QString icon, QString text = {}, bool arrow = false, Style style = Style::Boxed);

		void SetOn(bool on);
		void SetText(QString text);
		void SetIcon(QString icon);
		/// No line at its left, where another button is
		void JoinLeft() { joined_ = true; }
		void SetIconSize(int size) { iconSize_ = size; }
		void SetCentered() { centered_ = true; }

		std::function<void()> clicked;
		/// Shown under it when it's pressed
		std::function<void(QMenu&)> menu;

		QSize sizeHint() const override;
		/// Only its icon, or as much of its text as fits
		QSize minimumSizeHint() const override;

	protected:
		void paintEvent(QPaintEvent*) override;
		void enterEvent(QEnterEvent*) override;
		void leaveEvent(QEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void mouseReleaseEvent(QMouseEvent*) override;
		void changeEvent(QEvent*) override;

	private:
		void Open();
		/// Gives the button whose menu comes next, null for none
		Button* ShowMenu();
		/// One with a menu that was pressed, or that the mouse is over beside this one
		Button* MenuAt(const QPoint& global, bool pressed);

		QString icon_;
		QString text_;
		bool arrow_;
		Style style_;
		int iconSize_ = 16;
		bool joined_ = false;
		bool centered_ = false;
		bool on_ = false;
		bool over_ = false;
		bool down_ = false;
	};

	/// Text being typed. Enter, Tab and a click elsewhere end it, Esc too without applying it. The keyboard goes back to what
	/// had it before
	class Line : public QLineEdit
	{
	public:
		explicit Line(QWidget* parent);

		/// Once it's over, however it ended
		std::function<void(bool apply)> done;
		/// Tab, or with Shift. Null to only end it
		std::function<void(bool back)> next;
		/// A double click picks a whole number, its minus too
		bool number = false;

		void End(bool apply);
		/// Called by the application for every focus change
		static void FocusMoved(QWidget* from, QWidget* to);

	protected:
		bool event(QEvent*) override;
		void keyPressEvent(QKeyEvent*) override;
		void focusOutEvent(QFocusEvent*) override;
		void mouseDoubleClickEvent(QMouseEvent*) override;

	private:
		QPointer<QWidget> before_;
		bool ending_ = false;
	};

	class SearchField : public Line
	{
	public:
		explicit SearchField(QWidget* parent);

	protected:
		void paintEvent(QPaintEvent*) override;
	};

	/// A property's field. Set changes what it shows and what it does without touching a drag or typing that's going on
	class Field : public QWidget
	{
	public:
		using QWidget::QWidget;
		virtual void Set(const Property& property) = 0;
		/// For the ones that can be typed in
		virtual bool CanType() const { return false; }
		virtual void Type() {}
		/// Null when it isn't
		virtual Line* Typing() const { return nullptr; }
		/// Types in the next one or the one before. Null for a field on its own
		std::function<void(bool back)> next;
		/// No line where another field is
		void Join(bool left, bool above) { joinedLeft_ = left, joinedAbove_ = above; }

	protected:
		bool joinedLeft_ = false;
		bool joinedAbove_ = false;
	};
	Field* MakeField(QWidget* parent, const Property& property);

	/// Blender's number: dragged sideways or clicked and typed in, with arithmetic
	class NumberField : public Field
	{
	public:
		NumberField(QWidget* parent, const Property& property);

		void Set(const Property& property) override;
		bool CanType() const override { return property_.set != nullptr; }
		void Type() override;
		Line* Typing() const override { return editor_; }
		QSize sizeHint() const override;

	protected:
		void paintEvent(QPaintEvent*) override;
		void enterEvent(QEnterEvent*) override;
		void leaveEvent(QEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void mouseMoveEvent(QMouseEvent*) override;
		void mouseReleaseEvent(QMouseEvent*) override;

	private:
		QString Shown() const;
		void Put(double value, bool again);
		/// How much of a slider is
		double Filled(double value) const;

		Property property_;
		Line* editor_ = nullptr;
		bool over_ = false;
		bool pressed_ = false;
		bool dragging_ = false;
		bool changed_ = false;
		double start_ = 0.0;
		double moved_ = 0.0;
		QPointF last_;
	};

	/// A number from least to most on a curve, as speeds are felt
	class Slider : public QWidget
	{
	public:
		Slider(QWidget* parent, double least, double most);

		void Set(double value);
		std::function<void(double)> changed;

	protected:
		void paintEvent(QPaintEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void mouseMoveEvent(QMouseEvent*) override;

	private:
		void Move(double x);

		double least_;
		double most_;
		double value_;
		bool held_ = false;
	};

	/// Opens a menu of choices under a widget
	void ChooseFrom(QWidget& under, const std::vector<Choice>& choices, const std::string& now, const std::function<void(const std::string&)>& picked);
}

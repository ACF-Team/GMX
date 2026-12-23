#pragma once

#include "editor_qt/logic/properties.h"

#include <QAbstractScrollArea>
#include <QLineEdit>
#include <QWidget>

#include <functional>

class QMenu;

namespace gmx::editor
{
	/// The name and key shown at once when the mouse is over a widget
	/// Under it, or beside one that has more under it
	enum class TipPlace
	{
		Under,
		Beside,
	};
	void SetTip(QWidget& widget, const QString& name, const QString& key = {}, TipPlace place = TipPlace::Under);
	void ShowTip(const QRect& over, const QString& name, const QString& key, TipPlace place = TipPlace::Under);
	/// For a part of a widget, until the mouse leaves it
	void ShowTipOn(QWidget& widget, const QRect& part, const QString& name, const QString& key = {});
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
		bool HasText() const { return !text_.isEmpty(); }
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

	class SearchField : public QLineEdit
	{
	public:
		explicit SearchField(QWidget* parent);

	protected:
		void paintEvent(QPaintEvent*) override;
		void keyPressEvent(QKeyEvent*) override;
	};

	/// A property's field. Set changes what it shows and what it does without touching a drag or typing that's going on
	class Field : public QWidget
	{
	public:
		using QWidget::QWidget;
		virtual void Set(const Property& property) = 0;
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
		void Type();
		bool Typing() const { return editor_ != nullptr; }
		QSize sizeHint() const override;

	protected:
		void paintEvent(QPaintEvent*) override;
		void enterEvent(QEnterEvent*) override;
		void leaveEvent(QEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void mouseMoveEvent(QMouseEvent*) override;
		void mouseReleaseEvent(QMouseEvent*) override;
		void focusInEvent(QFocusEvent*) override;
		bool eventFilter(QObject* watched, QEvent* event) override;

	private:
		QString Shown() const;
		void Finish(bool apply);
		void Put(double value, bool again);

		Property property_;
		QLineEdit* editor_ = nullptr;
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
		double least_;
		double most_;
		double value_;
	};

	/// Opens a menu of choices under a widget
	void ChooseFrom(QWidget& under, const std::vector<Choice>& choices, const std::string& now, const std::function<void(const std::string&)>& picked);
}

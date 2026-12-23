#pragma once

#include "editor_qt/widgets.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QWidget>
#include <QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <algorithm>
#include <vector>

namespace gmx::editor
{
	/// A made up mouse and keyboard. What they do goes in where the system's own does, for popups, focus, hovering, double clicks
	/// and who has the mouse to work as they do by hand
	class Hand
	{
	public:
		explicit Hand(QWidget& main) : main_(main), at_(main.geometry().center()) { clock_.start(); }

		/// What's on top comes last
		std::vector<QWidget*> Windows() const
		{
			std::vector<QWidget*> found;
			for (auto* widget : QApplication::topLevelWidgets())
			{
				if (widget->isVisible() && !widget->isMinimized() && widget->windowHandle())
					found.push_back(widget);
			}
			const auto rank = [this](QWidget* widget) {
				return widget == TipShown() ? 5 : widget->windowType() == Qt::Popup ? 4 : widget->isModal() ? 3 : widget->windowType() == Qt::Tool ? 2 : widget == &main_ ? 0 : 1;
			};
			std::ranges::stable_sort(found, {}, rank);
			// the last menu opened is over the others
			if (auto* popup = QApplication::activePopupWidget(); popup && std::erase(found, popup))
				found.push_back(popup);
			return found;
		}

		const QPointF& At() const { return at_; }
		Qt::MouseButtons Held() const { return held_; }

		void Move(const QPointF& to, Qt::KeyboardModifiers keys = {})
		{
			at_ = to;
			auto* window = has_ ? has_.data() : WindowAt(to);
			if (window != over_ && !has_)
			{
				System::handleEnterLeaveEvent(window, over_, window ? window->mapFromGlobal(to) : QPointF(), to);
				over_ = window;
			}
			if (window)
				System::handleMouseEvent<System::AsynchronousDelivery>(window, Now(), window->mapFromGlobal(to), to, held_, Qt::NoButton, QEvent::MouseMove, keys);
		}

		void Button(Qt::MouseButton button, bool down, Qt::KeyboardModifiers keys = {})
		{
			auto* window = has_ ? has_.data() : WindowAt(at_);
			held_.setFlag(button, down);
			if (down && !has_)
				has_ = window;
			if (window)
			{
				auto* top = window;
				while (top->parent())
					top = top->parent();
				// one behind a modal window stays there
				if (auto* modal = QApplication::activeModalWidget(); modal && top->type() != Qt::Popup)
					top = modal->windowHandle();
				if (down && top->type() != Qt::Popup && QGuiApplication::focusWindow() != top)
					System::handleFocusWindowChanged<System::AsynchronousDelivery>(top, Qt::MouseFocusReason);
				System::handleMouseEvent<System::AsynchronousDelivery>(window, Now(), window->mapFromGlobal(at_), at_, held_, button, down ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease, keys);
			}
			if (!held_)
				has_ = nullptr;
		}

		void Wheel(int notches, Qt::KeyboardModifiers keys = {})
		{
			if (auto* window = WindowAt(at_))
				System::handleWheelEvent(window, Now(), window->mapFromGlobal(at_), at_, {}, keys & Qt::AltModifier ? QPoint(notches * 120, 0) : QPoint(0, notches * 120), keys);
		}

		void Key(int key, Qt::KeyboardModifiers keys, const QString& text, bool down)
		{
			auto* popup = QApplication::activePopupWidget();
			auto* modal = QApplication::activeModalWidget();
			auto* window = popup ? popup->windowHandle() : QGuiApplication::focusWindow() ? QGuiApplication::focusWindow() : modal ? modal->windowHandle() : main_.windowHandle();
			System::handleKeyEvent<System::AsynchronousDelivery>(window, Now(), down ? QEvent::KeyPress : QEvent::KeyRelease, key, keys, down ? text : QString());
		}

	private:
		using System = QWindowSystemInterface;

		QWindow* WindowAt(const QPointF& at) const
		{
			const auto windows = Windows();
			for (auto each = windows.rbegin(); each != windows.rend(); ++each)
			{
				if (*each != TipShown() && (*each)->geometry().contains(at.toPoint()))
					return (*each)->windowHandle();
			}
			return nullptr;
		}

		ulong Now() const { return static_cast<ulong>(clock_.elapsed()) + 1; }

		QWidget& main_;
		QPointF at_;
		Qt::MouseButtons held_;
		QPointer<QWindow> over_;
		/// Until the last button's up
		QPointer<QWindow> has_;
		QElapsedTimer clock_;
	};
}

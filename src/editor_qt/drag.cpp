#include "editor_qt/drag.h"

#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QWidget>

#include <optional>

namespace gmx::editor
{
	namespace
	{
		struct Held
		{
			QPointer<QWidget> owner;
			Qt::MouseButton button = Qt::NoButton;
			std::function<void()> cancel;
		};
		std::optional<Held> held;
		/// Pressed during a drag, their releases and menus don't count either
		Qt::MouseButtons ignored;

		void Cancel()
		{
			const auto was = std::exchange(held, std::nullopt);
			if (was->owner)
				was->cancel();
		}
	}

	void MouseDrag::Begin(QWidget& owner, Qt::MouseButton button, std::function<void()> cancel)
	{
		held = Held{&owner, button, std::move(cancel)};
	}

	bool MouseDrag::Going()
	{
		return held.has_value();
	}

	void MouseDrag::End()
	{
		held.reset();
	}

	bool MouseDrag::Handle(const QObject& to, const QEvent& event)
	{
		switch (event.type())
		{
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonDblClick:
		{
			const auto button = static_cast<const QMouseEvent&>(event).button();
			if (!held || button == held->button)
			{
				// the release of the last one can get lost
				held.reset();
				ignored.setFlag(button, false);
				return false;
			}
			ignored.setFlag(button);
			if (button == Qt::RightButton)
				Cancel();
			return true;
		}
		case QEvent::MouseButtonRelease:
		{
			const auto button = static_cast<const QMouseEvent&>(event).button();
			if (held && button == held->button)
				held.reset();
			// Qt's windows keep track of the buttons
			return ignored.testFlag(button) && to.isWidgetType();
		}
		case QEvent::MouseMove:
			if (held && !static_cast<const QMouseEvent&>(event).buttons().testFlag(held->button))
				held.reset();
			return false;
		case QEvent::ContextMenu:
			return ignored.testFlag(Qt::RightButton) && static_cast<const QContextMenuEvent&>(event).reason() == QContextMenuEvent::Mouse;
		case QEvent::Wheel:
			return held.has_value();
		case QEvent::KeyPress:
			if (!held)
				return false;
			if (static_cast<const QKeyEvent&>(event).key() == Qt::Key_Escape)
				Cancel();
			return true;
		default:
			return false;
		}
	}
}

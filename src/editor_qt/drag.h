#pragma once

#include <Qt>

#include <functional>

class QEvent;
class QObject;
class QWidget;

namespace gmx::editor
{
	/// What the mouse holds from a press until its release. Esc and the right mouse button put back what it did. No other key
	/// or button does anything meanwhile
	class MouseDrag
	{
	public:
		/// cancel isn't called without its owner
		static void Begin(QWidget& owner, Qt::MouseButton button, std::function<void()> cancel);
		static bool Going();
		/// Lets go without cancelling
		static void End();
		/// For every event before anything else has it. True when nothing else should
		static bool Handle(const QObject& to, const QEvent& event);
	};
}

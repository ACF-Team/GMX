#pragma once

#include "editor_qt/logic/areas.h"
#include "editor_qt/panel.h"

#include <QWidget>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace gmx::editor
{
	class Sidebar;
	class ViewPanel;

	/// A window's areas. They're resized by their edges, and from their corners split, joined, moved to another place or
	/// window and pulled out into one of their own, as Blender's
	class AreaHost : public QWidget
	{
	public:
		/// A pulled out one's window closes with its last area
		AreaHost(QWidget* parent, Application& app, Areas areas, bool pulledOut);
		~AreaHost() override;

		const Areas& All() const { return areas_; }
		bool PulledOut() const { return pulledOut_; }
		/// With what its panels keep
		std::string Text();
		void Set(Areas areas);
		/// Makes every panel again
		void Again();
		void Tell(Editor::What what);

		Panel* PanelOf(int area) const;
		Panel* PanelAt(const QPoint& local) const;
		QRect RectOf(int area) const;

		void SetKind(int area, const std::string& kind);
		int Split(int area, bool sideBySide, double at = 0.5);
		/// area grows over the one beside it
		void Join(int area, int over);
		void Close(int area);
		void Swap(int a, int b);
		void Move(int area, int to, Areas::Where where);
		/// One view to four and back
		void ToggleQuad(int area);
		/// Shows one area alone, or all of them again
		void Maximize(int area);
		/// Into a window of its own, with a copy left behind or not
		void PullOut(int area, const QPoint& global, bool copy);
		int Add(int beside, Areas::Where where, Areas::Area area);
		/// A view was clicked, or its camera moved. Its group's sidebar is about it from then on
		void Use(ViewPanel& view);

		/// What letting go of a corner would do
		struct Plan
		{
			enum class What
			{
				Nothing,
				Split,
				Move,
				Join,
				Swap,
				PullOut,
			};
			What what = What::Nothing;
			AreaHost* host = nullptr;
			int area = 0;
			Areas::Where where = Areas::Where::Over;
			bool sideBySide = false;
			double at = 0.5;
		};
		Plan PlanFor(int area, const QPoint& from, const QPoint& to, Qt::KeyboardModifiers keys) const;
		void Do(int area, const Plan& plan, const QPoint& at);
		/// The area one of whose corners is there, or 0
		int CornerAt(const QPoint& at) const;
		/// Before anything in the window gets it. True when it was for a corner
		bool HandleCorner(const QMouseEvent& event);
		bool HoldsCorner() const { return held_ != 0; }
		/// Back to how it was. False when no corner or edge is dragged
		bool CancelDrag();

	protected:
		void paintEvent(QPaintEvent*) override;
		void resizeEvent(QResizeEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void mouseMoveEvent(QMouseEvent*) override;
		void mouseReleaseEvent(QMouseEvent*) override;
		void contextMenuEvent(QContextMenuEvent*) override;
		void leaveEvent(QEvent*) override;

	private:
		class Preview;

		Rect Whole() const { return {0, 0, width(), height()}; }
		std::optional<Areas::Edge> EdgeAt(const QPoint& at) const;
		void Keep();
		/// Takes a panel away, once nothing uses it
		void Drop(Panel& panel);
		void Arrange();
		void ArrangeSidebars();
		void ShowPlan(int area, const Plan& plan);
		void HidePreviews();

		Application& app_;
		Areas areas_;
		bool pulledOut_;
		std::map<int, Panel*> panels_;
		std::vector<Sidebar*> sidebars_;
		Preview* preview_;
		std::optional<Areas::Edge> dragged_;
		std::vector<double> before_;
		int grabbed_ = 0;
		/// Where the current panel was, when it's gone
		std::optional<QPoint> lost_;
		/// The area whose corner is dragged
		int held_ = 0;
		QPoint heldFrom_;
	};
}

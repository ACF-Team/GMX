#pragma once

#include "editor_qt/panel.h"

#include <QAbstractScrollArea>

#include <array>
#include <optional>
#include <unordered_set>
#include <vector>

namespace gmx::editor
{
	class Line;
	class SearchField;

	/// The map's objects in their folders. Only the rows that show are ever looked at
	class ObjectList : public QAbstractScrollArea
	{
	public:
		ObjectList(QWidget* parent, Application& app);

		void Update();
		void ScrollTo(Id id);
		/// Scrolls to an object that was selected somewhere else
		void Follow();
		void Rename(Id id);

	protected:
		void paintEvent(QPaintEvent*) override;
		void resizeEvent(QResizeEvent*) override;
		void mousePressEvent(QMouseEvent*) override;
		void mouseMoveEvent(QMouseEvent*) override;
		void mouseReleaseEvent(QMouseEvent*) override;
		void mouseDoubleClickEvent(QMouseEvent*) override;
		void contextMenuEvent(QContextMenuEvent*) override;
		void keyPressEvent(QKeyEvent*) override;
		void scrollContentsBy(int x, int y) override;
		bool viewportEvent(QEvent*) override;

	private:
		int RowHeight() const;
		/// The one drawn there, wherever it is since
		std::optional<std::size_t> RowAt(int y) const;
		void Select(Id id, Qt::KeyboardModifiers keys);
		/// Hides or shows the ones from the last row dragged over to this one
		void DragEyes(std::size_t row);
		void MoveInto(Id folder);
		void DragTo(const QPoint& at);
		void Release();
		void PlaceName();
		void ShowName(const QPoint& at);

		Application& app_;
		std::vector<Id> drawn_;
		/// Where Shift selects from
		Id last_;
		/// Pressed and may be dragged. Null for none
		Id pressed_;
		QPoint pressedAt_;
		bool dragging_ = false;
		/// The folder it'd be let go of in, none for the top. Nothing outside of the list
		std::optional<Id> over_;
		/// The row the mouse is on then
		Id overRow_;
		/// Dragged over the eyes
		std::unordered_set<Id> eyes_;
		std::size_t lastEye_ = 0;
		bool hide_ = false;
		/// The active object and how many were selected when the list last looked
		Id active_;
		std::size_t selected_ = 0;
		Id tipped_;
		bool onEye_ = false;
		Line* name_ = nullptr;
		Id renamed_;
	};

	class ObjectPanel : public Panel
	{
	public:
		ObjectPanel(Application& app, AreaHost& host, int area, const std::string& state);

		std::string State() const override;
		void Tell(Editor::What what) override;
		std::vector<std::string_view> Places() const override;
		void Rename(Id id);
		void ShowActive();

	private:
		/// Shows only the kinds that are on with the search in them
		void Filter();

		SearchField* search_;
		class Button* filter_;
		ObjectList* list_;
		/// Meshes, curves, entities, others
		std::array<bool, 4> kinds_{true, true, true, true};
	};
}

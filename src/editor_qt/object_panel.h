#pragma once

#include "editor_qt/panel.h"

#include <QAbstractScrollArea>

#include <array>
#include <optional>

class QLineEdit;

namespace gmx::editor
{
	class SearchField;

	/// The map's objects in their folders. Only the rows that show are ever looked at
	class ObjectList : public QAbstractScrollArea
	{
	public:
		ObjectList(QWidget* parent, Application& app);

		void Update();
		void ScrollTo(Id id);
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

	private:
		int RowHeight() const;
		std::optional<std::size_t> RowAt(int y) const;
		void Click(std::size_t row, int x, Qt::KeyboardModifiers keys);
		void MoveInto(const ObjectTree::Row& row);
		void FinishRename(bool apply);

		Application& app_;
		std::optional<std::size_t> last_;
		std::optional<std::size_t> pressed_;
		std::optional<std::size_t> over_;
		QPoint pressedAt_;
		bool dragging_ = false;
		QLineEdit* name_ = nullptr;
		Id renamed_;
	};

	class ObjectPanel : public Panel
	{
	public:
		ObjectPanel(Application& app, AreaHost& host, int area, const std::string& state);

		std::string State() const override;
		void Tell(Editor::What what) override;
		std::vector<std::string_view> Places() const override;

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

#pragma once

#include "editor_qt/panel.h"

#include <QAbstractScrollArea>

#include <array>
#include <set>

namespace gmx::editor
{
	class SearchField;

	/// Materials, models, entities and sounds to pick from
	class BrowserPanel : public Panel
	{
	public:
		BrowserPanel(Application& app, AreaHost& host, int area, const std::string& state);

		std::string State() const override;
		void Tell(Editor::What what) override;

	protected:
		void resizeEvent(QResizeEvent*) override;

	private:
		class Folders;
		class Items;

		void Fit();
		void Pick(int library);
		void Fill();

		const std::string& Picked() const { return app.editor.picked[static_cast<std::size_t>(library_)]; }
		std::string& Folder() { return folders_[static_cast<std::size_t>(library_)]; }

		int library_ = 0;
		/// "All", "In This Map", "Favorites" or a folder, one for each library
		std::array<std::string, 4> folders_;
		/// "All" while there's no such folder
		std::string shown_;
		/// Only ones from the map, only favorites
		bool inMap_ = false;
		bool favorite_ = false;
		QWidget* row_;
		std::vector<Button*> buttons_;
		/// In place of the row when there's no room for it
		Button* list_;
		Button* filter_;
		SearchField* search_;
		Folders* tree_;
		Items* items_;
	};
}

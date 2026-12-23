#pragma once

#include "editor_qt/panel.h"

#include <QAbstractScrollArea>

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

	private:
		class Folders;
		class Items;

		void Pick(int library);
		void Fill();

		int library_ = 0;
		/// "All", "In This Map", "Favorites" or a folder
		std::string folder_ = "All";
		std::string picked_;
		/// Only ones from the map, only favorites
		bool inMap_ = false;
		bool favorite_ = false;
		std::vector<Button*> buttons_;
		SearchField* search_;
		Folders* folders_;
		Items* items_;
	};
}

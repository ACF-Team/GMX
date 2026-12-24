#pragma once

#include "editor_qt/panel.h"

namespace gmx::editor
{
	class Browser;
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
		void Fit();
		void Pick(std::size_t library);

		QWidget* row_;
		std::vector<Button*> buttons_;
		/// In place of the row when there's no room for it
		Button* list_;
		Button* filter_;
		SearchField* search_;
		Browser* browser_;
	};
}

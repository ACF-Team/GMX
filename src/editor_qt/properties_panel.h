#pragma once

#include "editor_qt/logic/pages.h"
#include "editor_qt/panel.h"

class QScrollArea;

namespace gmx::editor
{
	class PropertyView;
	class SearchField;

	/// The active object's settings, a tab for each side of it
	class PropertiesPanel : public Panel
	{
	public:
		PropertiesPanel(Application& app, AreaHost& host, int area, const std::string& state);

		std::string State() const override;
		void Tell(Editor::What what) override;

		void Pick(Tab tab);

	private:
		class Tabs;
		class Title;

		void Fill();

		/// What was picked. Shown when the object has it
		Tab tab_ = Tab::Entity;
		SearchField* search_;
		Tabs* tabs_;
		Title* title_;
		QScrollArea* scroll_;
		PropertyView* view_;
	};
}

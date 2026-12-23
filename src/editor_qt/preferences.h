#pragma once

#include "editor_qt/application.h"

#include <QWidget>

namespace gmx::editor
{
	class PropertyView;
	class SearchField;

	class PreferencesWindow : public QWidget
	{
	public:
		PreferencesWindow(Application& app, std::string section);

		const std::string& Section() const { return section_; }
		void Pick(const std::string& section);

	protected:
		void paintEvent(QPaintEvent*) override;
		void keyPressEvent(QKeyEvent* event) override;

	private:
		class Sections;
		class Rows;

		void Fill();
		PropertyRow Number(const char* label, const char* name, double fallback, double min, double max, double step, const char* unit);
		PropertyRow Check(const char* label, const char* name, bool fallback);

		Application& app_;
		std::string section_;
		Sections* sections_;
		QWidget* page_ = nullptr;
	};
}

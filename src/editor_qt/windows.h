#pragma once

#include "editor_qt/logic/areas.h"
#include "editor_qt/panel.h"

#include <QWidget>

#include <map>
#include <string>
#include <vector>

namespace gmx::editor
{
	class Slider;
	class NumberField;

	/// The main window: menus, layouts, the bar, tools, areas and status
	class MainWindow : public QWidget
	{
	public:
		explicit MainWindow(Application& app);

		AreaHost& Host() { return *host_; }
		static const std::vector<std::string>& Layouts();
		const std::string& Layout() const { return layout_; }
		void SetLayout(const std::string& layout);
		/// Everything but the areas' arrangement is made again
		void Again();
		void Tell(Editor::What what);
		void ToggleTools();
		/// Puts the layouts in the preferences
		void Keep();
		/// In the status bar until something else happens
		void ShowMessage(const QString& text);

	protected:
		void paintEvent(QPaintEvent*) override;
		void closeEvent(QCloseEvent*) override;

	private:
		class Tabs;
		class Bar;
		class Tools;
		class Status;

		void Make();
		static std::string DefaultLayout(const std::string& layout);

		Application& app_;
		std::string layout_;
		AreaHost* host_ = nullptr;
		Tabs* tabs_ = nullptr;
		Bar* bar_ = nullptr;
		Tools* tools_ = nullptr;
		Status* status_ = nullptr;
		bool closing_ = false;
	};

	/// A panel pulled out of the main window, and what's put beside it
	class PanelWindow : public QWidget
	{
	public:
		PanelWindow(Application& app, Areas areas);
		AreaHost& Host() { return *host_; }

	protected:
		void resizeEvent(QResizeEvent*) override;

	private:
		AreaHost* host_;
	};
}

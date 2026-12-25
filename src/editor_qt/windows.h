#pragma once

#include "editor_qt/logic/areas.h"
#include "editor_qt/panel.h"

#include <QWidget>

#include <map>
#include <string>
#include <vector>

namespace gmx::editor
{
	class Button;
	class Slider;
	class NumberField;

	/// Moved to where it can be reached, when it's off every screen
	QRect OnScreen(QRect at);

	/// The main window: menus, layouts, the bar, tools, areas and status
	class MainWindow : public QWidget
	{
	public:
		explicit MainWindow(Application& app);

		AreaHost& Host() { return *host_; }
		static const std::vector<std::string>& Layouts();
		const std::string& Layout() const { return layout_; }
		void SetLayout(const std::string& layout);
		/// The current one's areas as they come with the editor
		void ResetLayout();
		/// Everything but the areas' arrangement is made again
		void Again();
		void Tell(Editor::What what);
		void ToggleTools();
		/// The other layouts' views look at the start of the map that's open
		void ForgetCameras();
		/// Puts the layouts and where the windows are in the preferences
		void Keep();
		/// In the status bar until something else happens
		void ShowMessage(const QString& text);
		/// What the program is doing goes over it
		void ShowDoing();

	protected:
		void paintEvent(QPaintEvent*) override;
		void closeEvent(QCloseEvent*) override;
		void showEvent(QShowEvent*) override;

	private:
		class Tabs;
		class Bar;
		class Tools;
		class Status;

		void Make();
		Areas AreasOf(const std::string& layout) const;
		/// The pulled out ones from the last run
		void OpenWindows();
		static std::string DefaultLayout(const std::string& layout);

		Application& app_;
		std::string layout_;
		AreaHost* host_ = nullptr;
		Tabs* tabs_ = nullptr;
		Bar* bar_ = nullptr;
		Tools* tools_ = nullptr;
		Status* status_ = nullptr;
		Button* play_ = nullptr;
		bool shown_ = false;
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

#pragma once

#include "editor_qt/logic/areas.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/store.h"

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

class QKeyEvent;
class QTimer;
class QWidget;

namespace gmx::editor
{
	/// None for one the editor has no name for, as Shift on its own
	std::optional<Key> KeyOf(const QKeyEvent& event);

	class AreaHost;
	class GameViews;
	class MainWindow;
	class ObjectPanel;
	class Panel;
	class ViewPicture;

	/// The program: the open map, its windows and what's kept between runs
	class Application : public QObject
	{
	public:
		/// Where preferences are kept, empty for nowhere
		explicit Application(QString folder);
		~Application() override;

		Editor editor;
		Store store;
		/// Makes what draws the views. Null for lines
		std::function<std::unique_ptr<ViewPicture>()> makePicture;
		/// Draws the views with Garry's Mod's renderer, if it's there
		void UseGame();
		/// Windows open behind others and never take the keyboard
		bool background = false;

		MainWindow& Main() { return *main_; }
		const std::vector<AreaHost*>& Hosts() const { return hosts_; }
		void Join(AreaHost& host) { hosts_.push_back(&host); }
		void Leave(AreaHost& host) { std::erase(hosts_, &host); }

		/// A window with one panel
		AreaHost& OpenWindow(const std::string& kind, const std::string& state, const QRect& at);
		AreaHost& OpenWindow(Areas areas, const QRect& at);
		void OpenPreferences(const std::string& section = {});
		QWidget* Preferences() const { return preferences_; }
		/// Where the mouse is, or null
		Panel* PanelAt(const QPoint& global) const;
		/// The one the mouse is over, or was last
		Panel* Current() const;
		void SetCurrent(Panel* panel);

		void NewMap();
		/// On another thread. done is false when it couldn't be read
		void OpenMap(const std::filesystem::path& path, std::function<void(bool done)> done = nullptr);
		void ChooseMap();
		void SaveMap(bool as);
		/// Asks about unsaved changes, then runs then
		void AskToSave(std::function<void()> then);

		/// Makes every window again
		void UseLook(const std::string& theme, double scale);
		void SavePreferences();
		/// Asks for a theme file
		void AddTheme();
		/// Runs a command, then shows what it changed
		void Run(std::string_view command);
		/// Shows everything that changed at once, without waiting for the event loop
		void Flush();
		void ShowError(const QString& text);
		void ShowMessage(const QString& text);
		void Show(QWidget& window);

	protected:
		bool eventFilter(QObject* watched, QEvent* event) override;

	private:
		void Hook();
		void LetGo(LoadedMap map);
		/// On this object's thread
		void Later(std::function<void()> fn);
		/// Of a window's own parts. False when none was dragged
		bool HandleCorners(QObject& watched, QEvent& event);
		bool PressKey(const QWidget& widget, QKeyEvent& event);
		/// As a widget is shown
		static void Prepare(QWidget& widget);
		/// The object list the mouse is over, or any. Null for none
		ObjectPanel* Objects() const;
		QString DefaultFolder() const;

		void ShowLevel();

		QString folder_;
		std::unique_ptr<GameViews> game_;
		std::unique_ptr<MainWindow> main_;
		std::vector<AreaHost*> hosts_;
		QPointer<QWidget> preferences_;
		Panel* current_ = nullptr;
		unsigned told_ = 0;
		QTimer* flush_ = nullptr;
		std::vector<std::jthread> threads_;
		bool opening_ = false;
		bool cornerCursor_ = false;
		std::function<void()> afterSave_;
	};
}

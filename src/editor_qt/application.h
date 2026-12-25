#pragma once

#include "editor_qt/logic/sky_text.h"
#include "editor_qt/logic/areas.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/store.h"

#include <QMessageBox>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>

#include <expected>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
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
	class Content;
	class GamePlayer;
	class GameViews;
	class LevelMaker;
	class LiveMeshes;
	class MainWindow;
	class ObjectPanel;
	class Panel;
	class MaterialPictures;
	class SoundPlayer;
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
		/// The meshes the editor draws itself, with what changed. Null for none. wires: as only lines
		/// view and where it's seen from, null for one that doesn't show them
		const LiveMeshes* Meshes(bool wires, const ViewState* view = nullptr, const Camera* camera = nullptr);
		/// Draws the views with Garry's Mod's renderer, if it's there
		void UseGame();
		/// Lists what Garry's Mod and its addons have, if it's there
		void FindContent();
		/// One of the browser's. The same one again stops it
		void PlaySound(const std::string& sound);
		/// From then on
		void TurnFgd(std::size_t which, bool on);
		/// One picked by hand
		void AddFgd(const std::string& file);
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

		// a map that goes for another keeps its autosave, unless it's saved or AskToSave's was told it isn't wanted

		void NewMap();
		/// On another thread, and the open one stays until it's there. The last one asked for is the one that opens. done is
		/// false when this didn't
		void OpenMap(const std::filesystem::path& path, std::function<void(bool done)> done = nullptr);
		void ChooseMap();
		/// over: whatever another program did to its files
		void SaveMap(bool as, bool over = false);
		/// Runs then once the map can go: it's saved, or isn't wanted
		void AskToSave(std::function<void()> then);
		void Quit();
		/// Waits until all that's to be on disk is. Nothing's kept from then on
		void CloseFiles();
		bool Leaving() const { return leaving_; }
		/// Whether the map's being compiled for the game
		bool Playing() const;
		/// What the status bar says for as long as it's so. Empty for nothing
		QString Doing() const;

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
		using Read = std::function<std::expected<LoadedMap, std::string>()>;
		struct Opening
		{
			QString name;
			/// Empty for a map that was never saved
			std::filesystem::path path;
			Read read;
			std::function<void(bool)> done;
		};
		/// The open map as it is now, to know whether that's what was asked about
		using Asked = std::pair<const Session*, std::uint64_t>;

		void Watch(Session& session);
		void Open(Opening opening);
		void Arrive(const std::shared_ptr<std::expected<LoadedMap, std::string>>& arrived, std::size_t saves);
		/// In place of the open one
		void Replace(LoadedMap map);
		/// Its autosave goes with it when it's unwanted
		void LetGo(LoadedMap map, bool unwanted);
		/// Whether that was the answer about the map as it is now
		bool IsUnwanted();
		void ChooseFile(bool save, const QString& at, std::function<void(const std::filesystem::path&)> then);
		void Ask(const QString& title, const QString& text, QMessageBox::StandardButtons buttons, const QString& other, std::function<void(int)> then);
		void AddRecent(const std::filesystem::path& path);
		void KeepRecent();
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
		/// Empty for nowhere
		QString GameFolder() const;
		std::filesystem::path UnsavedFolder() const;

		/// Saves the map, compiles it into the game and plays it there. Stops that when it's at it
		void Play(bool play);
		/// What was made for the game, for the views too
		void TakeCompiled(const std::filesystem::path& bsp);
		void ShowLevel();
		/// Beside the open one, empty for none
		std::filesystem::path CompiledMap() const;
		void TakeContent();
		/// Again, what they show changed on its own
		void ShowViews();
		/// Beside the map, for when it's opened again
		void KeepCameras();

		QString folder_;
		std::unique_ptr<GameViews> game_;
		std::unique_ptr<LevelMaker> levels_;
		std::unique_ptr<GamePlayer> gamePlayer_;
		std::unique_ptr<Content> content_;
		std::unique_ptr<MaterialPictures> pictures_;
		std::unique_ptr<SoundPlayer> player_;
		std::string playing_;
		std::unique_ptr<LiveMeshes> meshes_;
		/// The compiled map the views have, and what the last one was made from
		int level_ = 0;
		Table levelObjects_;
		SkyText sky_;
		std::unique_ptr<MainWindow> main_;
		std::vector<AreaHost*> hosts_;
		QPointer<QWidget> preferences_;
		Panel* current_ = nullptr;
		unsigned told_ = 0;
		QTimer* flush_ = nullptr;
		/// Until the cameras are kept, once one moved
		QTimer* cameras_ = nullptr;
		std::vector<std::jthread> threads_;
		/// Of maps let go of, until nothing of theirs is written any more
		std::vector<std::shared_future<void>> closing_;
		std::optional<Opening> opening_;
		std::optional<Opening> next_;
		/// The map was changed for another since that opening began
		bool passed_ = false;
		std::optional<Asked> unwanted_;
		bool leaving_ = false;
		bool shown_ = false;
		bool cornerCursor_ = false;
		std::function<void()> afterSave_;
	};
}

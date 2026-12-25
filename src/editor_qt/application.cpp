#include "editor_qt/application.h"

#include "editor/files.h"
#include "editor/game_models.h"
#include "editor_qt/area_host.h"
#include "editor_qt/browser.h"
#include "editor_qt/drag.h"
#include "editor_qt/game_player.h"
#include "editor_qt/game_views.h"
#include "editor_qt/level_maker.h"
#include "editor_qt/logic/content.h"
#include "editor_qt/logic/live_meshes.h"
#include "editor_qt/logic/pictures.h"
#include "editor_qt/logic/settings.h"
#include "editor_qt/logic/view_picture.h"
#include "editor_qt/look.h"
#include "editor_qt/object_panel.h"
#include "editor_qt/preferences.h"
#include "editor_qt/sound_player.h"
#include "editor_qt/swatch.h"
#include "editor_qt/view_panel.h"
#include "editor_qt/widgets.h"
#include "editor_qt/windows.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <span>

namespace gmx::editor
{
	namespace
	{
		std::filesystem::path PathOf(const QString& text)
		{
			return std::filesystem::path(text.toStdU16String());
		}

		QString Shown(const std::filesystem::path& path)
		{
			return QString::fromStdU16String(path.u16string());
		}
	}

	std::optional<Key> KeyOf(const QKeyEvent& event)
	{
		Key key;
		key.ctrl = event.modifiers() & Qt::ControlModifier;
		key.shift = event.modifiers() & Qt::ShiftModifier;
		key.alt = event.modifiers() & Qt::AltModifier;
		const int code = event.key();
		if (event.modifiers() & Qt::KeypadModifier)
		{
			// with its lock off the numbers are other keys
			constexpr std::pair<int, const char*> pad[] = {{Qt::Key_Insert, "0"}, {Qt::Key_End, "1"}, {Qt::Key_Down, "2"}, {Qt::Key_PageDown, "3"}, {Qt::Key_Left, "4"}, {Qt::Key_Clear, "5"},
				{Qt::Key_Right, "6"}, {Qt::Key_Home, "7"}, {Qt::Key_Up, "8"}, {Qt::Key_PageUp, "9"}, {Qt::Key_Delete, "."}, {Qt::Key_Comma, "."}, {Qt::Key_Period, "."},
				{Qt::Key_Plus, "+"}, {Qt::Key_Minus, "-"}, {Qt::Key_Asterisk, "*"}, {Qt::Key_Slash, "/"}, {Qt::Key_Enter, "Enter"}};
			if (code >= Qt::Key_0 && code <= Qt::Key_9)
				key.name = "Numpad " + std::string(1, static_cast<char>('0' + code - Qt::Key_0));
			for (const auto& [from, name] : pad)
			{
				if (code == from)
					key.name = std::string("Numpad ") + name;
			}
			if (!key.name.empty())
				return key;
		}
		if ((code >= Qt::Key_A && code <= Qt::Key_Z) || (code >= Qt::Key_0 && code <= Qt::Key_9))
			key.name = std::string(1, static_cast<char>(code));
		else if (code >= Qt::Key_F1 && code <= Qt::Key_F24)
			key.name = "F" + std::to_string(code - Qt::Key_F1 + 1);
		else
		{
			constexpr std::pair<int, const char*> named[] = {{Qt::Key_Tab, "Tab"}, {Qt::Key_Backtab, "Tab"}, {Qt::Key_Space, "Space"}, {Qt::Key_Return, "Enter"}, {Qt::Key_Escape, "Esc"},
				{Qt::Key_Delete, "Delete"}, {Qt::Key_Backspace, "Backspace"}, {Qt::Key_Insert, "Insert"}, {Qt::Key_Home, "Home"}, {Qt::Key_End, "End"}, {Qt::Key_PageUp, "Page Up"},
				{Qt::Key_PageDown, "Page Down"}, {Qt::Key_Left, "Left"}, {Qt::Key_Right, "Right"}, {Qt::Key_Up, "Up"}, {Qt::Key_Down, "Down"}, {Qt::Key_BracketLeft, "["},
				{Qt::Key_BraceLeft, "["}, {Qt::Key_BracketRight, "]"}, {Qt::Key_BraceRight, "]"}, {Qt::Key_Comma, ","}, {Qt::Key_Less, ","}, {Qt::Key_Period, "."}, {Qt::Key_Greater, "."},
				{Qt::Key_Slash, "/"}, {Qt::Key_Question, "/"}, {Qt::Key_QuoteLeft, "`"}, {Qt::Key_AsciiTilde, "`"}, {Qt::Key_Minus, "-"}, {Qt::Key_Underscore, "-"}, {Qt::Key_Equal, "="},
				{Qt::Key_Plus, "="}, {Qt::Key_Exclam, "1"}, {Qt::Key_At, "2"}, {Qt::Key_NumberSign, "3"}};
			for (const auto& [from, name] : named)
			{
				if (code == from)
					key.name = name;
			}
		}
		return key.name.empty() ? std::nullopt : std::optional(std::move(key));
	}

	Application::Application(QString folder) : folder_(std::move(folder))
	{
		if (!folder_.isEmpty())
		{
			QFile file(folder_ + "/preferences.txt");
			if (file.open(QIODevice::ReadOnly))
				store = Store::Parse(file.readAll().toStdString());
			Look::Get().Load(folder_ + "/themes");
		}
		editor.keymap.Read(store.Get("keymap"));
		TakeSettings(editor, store);
		for (const auto& path : Q(store.Get("recent")).split('\n', Qt::SkipEmptyParts))
			editor.recent.push_back(PathOf(path));
		editor.Open(LoadedMap::New(UnsavedFolder()));
		Watch(*editor.File());
		Look::Get().Use(store.Get("theme", "Light"), store.Number("scale", 1.0));
		QApplication::setWindowIcon(Look::Get().IconOf("world", Color::Selected));
		flush_ = new QTimer(this);
		flush_->setSingleShot(true);
		QObject::connect(flush_, &QTimer::timeout, this, [this] { Flush(); });
		cameras_ = new QTimer(this);
		cameras_->setSingleShot(true);
		QObject::connect(cameras_, &QTimer::timeout, this, [this] { KeepCameras(); });
		Hook();
		main_ = std::make_unique<MainWindow>(*this);
		main_->Tell(Editor::What::Map);
		editor.Watch([this](Editor::What what) {
			told_ |= 1u << static_cast<unsigned>(what);
			if (!flush_->isActive())
				flush_->start(0);
		});
		QObject::connect(qApp, &QApplication::focusChanged, this, &Line::FocusMoved);
		qApp->installEventFilter(this);
	}

	Application::~Application()
	{
		qApp->removeEventFilter(this);
		afterSave_ = nullptr;
		pictureOf = nullptr;
		pictures_.reset();
		content_.reset();
		threads_.clear();
		delete preferences_;
		// windows of pulled out panels go with their hosts
		while (std::ranges::any_of(hosts_, &AreaHost::PulledOut))
			delete (*std::ranges::find_if(hosts_, &AreaHost::PulledOut))->window();
		main_.reset();
	}

	QString Application::GameFolder() const
	{
		return Q(store.Get("game", GameViews::FindGame().toStdString()));
	}

	void Application::FindContent()
	{
		const auto game = GameFolder();
		if (game.isEmpty())
			return;
		QFile fgd(":/editor/gmx.fgd");
		(void)fgd.open(QIODevice::ReadOnly);
		const auto kept = folder_.isEmpty() ? std::filesystem::path() : PathOf(folder_ + "/content");
		content_ = std::make_unique<Content>(Content::Places{PathOf(game), fgd.readAll().toStdString(), kept}, [this] { Later([this] { TakeContent(); }); });
		content_->Find();
		const int size = Look::Get().Scale() > 1.25 ? 256 : 128;
		pictures_ = std::make_unique<MaterialPictures>(kept.empty() ? kept : kept / ("pictures" + std::to_string(size)), size, [this] {
			Later([this] {
				pictures_->TakeArrived();
				editor.Tell(Editor::What::Pictures);
			});
		});
		pictureOf = [this](const std::string& material) { return pictures_->Of(material); };
		editor.window.textureSize = [this](const std::string& material) { return content_->SizeOf(material); };
		editor.window.modelInfo = [this](const std::string& model) { return content_->Files() ? ReadModelInfo(*content_->Files(), model) : std::nullopt; };
	}

	void Application::TakeContent()
	{
		const auto before = content_->Files();
		content_->Take(editor, store);
		if (content_->Files() != before)
			pictures_->Use(content_->Files());
	}

	void Application::PlaySound(const std::string& sound)
	{
		const bool again = player_ && player_->IsPlaying() && playing_ == sound;
		if (player_)
			player_->Stop();
		// no sounds out of nowhere
		if (again || background || !content_ || !content_->Files())
			return;
		if (!player_)
			player_ = std::make_unique<SoundPlayer>(folder_.isEmpty() ? QDir::tempPath() + "/gmx_editor" : folder_ + "/content");
		playing_ = sound;
		// reading a long one takes a while
		content_->ReadSound(sound, [this, sound](const std::shared_ptr<const Content::Sound>& read) {
			Later([this, sound, read] {
				if (playing_ == sound && player_)
					player_->Play(read->bytes, Q(read->type));
			});
		});
	}

	void Application::TurnFgd(std::size_t which, bool on)
	{
		SetFgd(editor, store, which, on);
		SavePreferences();
		if (content_)
			content_->ReadFgds(editor.fgds);
	}

	void Application::AddFgd(const std::string& file)
	{
		editor::AddFgd(editor, store, file);
		SavePreferences();
		if (content_)
			content_->ReadFgds(editor.fgds);
	}

	void Application::UseGame()
	{
		const auto game = GameFolder();
		if (game.isEmpty() || folder_.isEmpty())
			return;
		QDir().mkpath(folder_);
		QString error;
		game_ = GameViews::Start(game, folder_ + "/renderer.log", error);
		if (!game_)
			return ShowMessage(error);
		makePicture = [this] { return game_->Make(); };
		if (!content_)
			editor.window.textureSize = [this](const std::string& material) { return game_->MaterialSize(material); };
		meshes_ = std::make_unique<LiveMeshes>(editor, game_->Meshes());
		levels_ = LevelMaker::Make(editor, game);
		if (levels_)
		{
			levels_->made = [this](const std::filesystem::path& file) {
				levelObjects_ = levels_->Objects();
				game_->SetLevel(file, true);
				ShowViews();
			};
			levels_->failed = [this](const QString& text) { ShowMessage(text); };
		}
		ShowLevel();
		main_->Again();
		main_->Tell(Editor::What::Map);
	}

	const LiveMeshes* Application::Meshes(bool wires, const ViewState* view, const Camera* camera)
	{
		editor.UpdateStage();
		if (!meshes_)
			return nullptr;
		meshes_->SetColors(MarkColorsOf(Look::Get()));
		if (const auto text = sky_.Update(editor.Map().Objects()))
			game_->SetEntities(*text);
		if (const int number = game_->LevelNumber(); number != level_)
		{
			level_ = number;
			meshes_->Heights().SetLevel(levelObjects_);
		}
		if (view)
			meshes_->Heights().See(*view, *camera);
		meshes_->Update(wires);
		return meshes_.get();
	}

	void Application::ShowLevel()
	{
		if (!game_)
			return;
		if (levels_ && levels_->Want())
			return game_->SetLevel({});
		// a big one compiled before
		levelObjects_ = editor.Map().Objects();
		game_->SetLevel(CompiledMap());
	}

	std::filesystem::path Application::CompiledMap() const
	{
		auto file = editor.File() ? editor.File()->Path() : std::filesystem::path();
		std::error_code error;
		if (!file.empty() && !std::filesystem::exists(file.replace_extension(".bsp"), error))
			file.clear();
		return file;
	}

	void Application::Hook()
	{
		auto& window = editor.window;
		// each asks for itself
		auto ask = [this](std::function<void()> then) {
			unwanted_.reset();
			AskToSave(std::move(then));
		};
		window.newMap = [this, ask] { ask([this] { NewMap(); }); };
		window.open = [this, ask] { ask([this] { ChooseMap(); }); };
		window.openRecent = [this, ask](const std::filesystem::path& path) { ask([this, path] { OpenMap(path); }); };
		window.save = [this] { SaveMap(false); };
		window.saveAs = [this] { SaveMap(true); };
		window.quit = [this] { main_->close(); };
		window.preferences = [this] { OpenPreferences(); };
		window.aboutQt = [] { QApplication::aboutQt(); };
		window.fullscreen = [this] { main_->setWindowState(main_->windowState() ^ Qt::WindowFullScreen); };
		window.newWindow = [this] { OpenWindow("view", editor.view ? editor.view->Text() : std::string(), QRect(main_->pos() + QPoint(80, 80), QSize(900, 600))); };
		window.layout = [this](int by) {
			const auto& layouts = MainWindow::Layouts();
			const auto now = std::ranges::find(layouts, main_->Layout()) - layouts.begin();
			const auto count = static_cast<std::ptrdiff_t>(layouts.size());
			main_->SetLayout(layouts[static_cast<std::size_t>((now + by + count) % count)]);
		};
		window.fly = [this] {
			if (auto* view = dynamic_cast<ViewPanel*>(Current()))
				view->Canvas().StartFlying();
		};
		window.popup = [this](const Menu& items) {
			auto* panel = Current();
			if (!panel)
				return;
			auto* view = dynamic_cast<ViewPanel*>(panel);
			auto& canvas = view ? static_cast<QWidget&>(view->Canvas()) : *panel;
			const QPoint at(static_cast<int>(editor.pointer.x) + canvas.width() / 2, static_cast<int>(editor.pointer.y) + canvas.height() / 2);
			const auto place = !view ? QCursor::pos() : canvas.mapToGlobal(canvas.rect().contains(at) ? at : canvas.rect().center());
			// not from inside a key press
			QMetaObject::invokeMethod(&canvas, [this, &canvas, items, place] {
				QMenu menu(&canvas);
				FillMenu(menu, *this, items);
				menu.exec(place);
			}, Qt::QueuedConnection);
		};
		window.resetLayout = [this] { main_->ResetLayout(); };
		if (const auto game = GameFolder(), program = QCoreApplication::applicationDirPath() + "/gmxbsp.exe"; !game.isEmpty() && QFile::exists(program))
		{
			gamePlayer_ = std::make_unique<GamePlayer>(game, program, nullptr);
			gamePlayer_->changed = [this] { main_->ShowDoing(); };
			gamePlayer_->failed = [this](const QString& text) { ShowError(text); };
			gamePlayer_->made = [this](const std::filesystem::path& bsp) { TakeCompiled(bsp); };
			window.play = [this] { Play(true); };
			window.compile = [this] { Play(false); };
			window.playsAtCamera = [this] { return store.Is("play.at_camera", true); };
			window.playAtCamera = [this](bool on) { store.Set("play.at_camera", on ? "1" : "0"); };
			window.compilesFast = [this] { return store.Is("play.fast", false); };
			window.compileFast = [this](bool on) { store.Set("play.fast", on ? "1" : "0"); };
		}
		window.pickFile = [this](const std::string& title, const std::string& filter) {
			const auto file = QFileDialog::getOpenFileName(main_.get(), Q(title), DefaultFolder(), Q(filter));
			return file.isEmpty() ? std::filesystem::path() : PathOf(file);
		};
		window.say = [this](const std::string& text) { ShowMessage(Q(text)); };
		window.toolbar = [this] { main_->ToggleTools(); };
		window.hasToolbar = [this] { return store.Is("tools", true); };
		window.rename = [this] {
			if (auto* objects = Objects())
				objects->Rename(editor.selection.Active());
		};
		window.showActive = [this] {
			if (auto* objects = Objects())
				objects->ShowActive();
		};
		// on the area the mouse is over
		auto area = [this](auto fn) {
			return [this, fn] {
				if (auto* panel = Current())
					fn(panel->host, panel->area);
			};
		};
		window.quadView = area([](AreaHost& host, int id) { host.ToggleQuad(id); });
		window.maximizeArea = area([](AreaHost& host, int id) { host.Maximize(id); });
		window.closeArea = area([](AreaHost& host, int id) { host.Close(id); });
		window.areaToWindow = area([](AreaHost& host, int id) { host.PullOut(id, host.mapToGlobal(host.RectOf(id).topLeft() + QPoint(60, 60)), true); });
		window.splitArea = [this](bool sideBySide) {
			if (auto* panel = Current())
				panel->host.Split(panel->area, sideBySide);
		};
	}

	void Application::Show(QWidget& window)
	{
		// what a crash left of a map that was never saved, when nothing else was asked for
		if (&window == main_.get() && !std::exchange(shown_, true) && !opening_ && editor.File() && !editor.Changed())
		{
			Open({{}, {}, [folder = UnsavedFolder()]() -> std::expected<LoadedMap, std::string> {
				if (auto map = LoadedMap::Recover(folder))
					return std::move(*map);
				return std::unexpected(std::string());
			}, nullptr});
		}
		window.setAttribute(Qt::WA_ShowWithoutActivating, background);
		if (background)
			window.setWindowFlag(Qt::WindowDoesNotAcceptFocus);
		// a click on nothing ends typing too
		window.setFocusPolicy(Qt::ClickFocus);
		window.show();
		if (background)
			window.lower();
	}

	AreaHost& Application::OpenWindow(const std::string& kind, const std::string& state, const QRect& at)
	{
		return OpenWindow(Areas(kind, state), at);
	}

	AreaHost& Application::OpenWindow(Areas areas, const QRect& at)
	{
		auto* window = new PanelWindow(*this, std::move(areas));
		if (!at.isNull())
			window->setGeometry(at);
		Show(*window);
		return window->Host();
	}

	void Application::OpenPreferences(const std::string& section)
	{
		if (preferences_)
		{
			if (!section.empty())
				static_cast<PreferencesWindow*>(preferences_.data())->Pick(section);
			if (!background)
			{
				preferences_->raise();
				preferences_->activateWindow();
			}
			return;
		}
		auto* window = new PreferencesWindow(*this, section);
		preferences_ = window;
		window->move(OnScreen({main_->pos() + QPoint((main_->width() - window->width()) / 2, (main_->height() - window->height()) / 2), window->size()}).topLeft());
		Show(*window);
	}

	Panel* Application::PanelAt(const QPoint& global) const
	{
		Panel* found = nullptr;
		for (auto* host : hosts_)
		{
			if (!host->isVisible())
				continue;
			if (auto* panel = host->PanelAt(host->mapFromGlobal(global)))
				found = panel;
		}
		return found;
	}

	Panel* Application::Current() const
	{
		return current_;
	}

	void Application::SetCurrent(Panel* panel)
	{
		current_ = panel;
		if (auto* view = dynamic_cast<ViewPanel*>(panel))
			editor.view = &view->state;
	}

	ObjectPanel* Application::Objects() const
	{
		if (auto* objects = dynamic_cast<ObjectPanel*>(Current()))
			return objects;
		for (auto* host : hosts_)
		{
			for (const auto& placed : host->All().Place({0, 0, 1, 1}))
			{
				if (auto* objects = dynamic_cast<ObjectPanel*>(host->PanelOf(placed.id)); objects && objects->isVisible())
					return objects;
			}
		}
		return nullptr;
	}

	void Application::Run(std::string_view command)
	{
		editor.commands.Run(command);
	}

	void Application::Flush()
	{
		flush_->stop();
		const auto told = std::exchange(told_, 0);
		for (unsigned i = 0; i < 8; ++i)
		{
			if (!(told & (1u << i)))
				continue;
			const auto what = static_cast<Editor::What>(i);
			if (what == Editor::What::Map)
			{
				ShowLevel();
				main_->ForgetCameras();
				if (content_)
					content_->UseMap(CompiledMap());
				else
					TakeFgds(editor, store);
			}
			if (what == Editor::What::Objects && levels_ && editor.TakeCompiledChanged())
				levels_->Want();
			for (auto* host : std::vector(hosts_))
				host->Tell(what);
			TellBrowsing(what);
		}
		if (told & ~(1u << static_cast<unsigned>(Editor::What::View) | 1u << static_cast<unsigned>(Editor::What::Pictures)))
			main_->Tell(Editor::What::Tools);
		if (told & (1u << static_cast<unsigned>(Editor::What::View)) && !cameras_->isActive())
			cameras_->start(5000);
	}

	void Application::ShowViews()
	{
		for (auto* host : hosts_)
			host->Tell(Editor::What::View);
	}

	void Application::KeepCameras()
	{
		cameras_->stop();
		// the views may still be about the map before
		if (!editor.File() || editor.File()->Path().empty() || told_ & (1u << static_cast<unsigned>(Editor::What::Map)))
			return;
		std::vector<Camera> cameras;
		for (const auto* host : hosts_)
		{
			for (const auto& placed : host->All().Place({0, 0, 1000, 1000}))
			{
				const auto* view = dynamic_cast<ViewPanel*>(host->PanelOf(placed.id));
				if (!view)
					continue;
				cameras.push_back(view->state.camera);
				if (editor.view == &view->state)
					std::swap(cameras.front(), cameras.back());
			}
		}
		if (!cameras.empty())
			MapFile::WriteViews(editor.File()->Path(), TextOf(cameras));
	}

	bool Application::PressKey(const QWidget& widget, QKeyEvent& event)
	{
		if (QApplication::activePopupWidget() || QApplication::activeModalWidget())
			return false;
		if (qobject_cast<const QLineEdit*>(&widget) || widget.property("takesKeys").toBool() || widget.window() == preferences_)
			return false;
		const auto key = KeyOf(event);
		if (editor.Running())
		{
			// holding one down isn't pressing it again
			if (event.isAutoRepeat() && key && key->name.size() == 1 && key->name[0] >= 'A' && key->name[0] <= 'Z')
				return true;
			if (const int code = event.key(); code == Qt::Key_Shift || code == Qt::Key_Control || code == Qt::Key_Alt)
			{
				OperationInput input;
				input.at = editor.pointer;
				const bool held = event.type() == QEvent::KeyPress;
				(code == Qt::Key_Shift ? input.at.shift : code == Qt::Key_Control ? input.at.ctrl : input.at.alt) = held;
				editor.Input(input);
			}
			else if (key)
			{
				OperationInput input;
				input.kind = event.type() == QEvent::KeyRelease ? OperationInput::Kind::KeyUp : OperationInput::Kind::Key;
				input.at = editor.pointer;
				input.at.ctrl = key->ctrl;
				input.at.shift = key->shift;
				input.at.alt = key->alt;
				input.key = *key;
				editor.Input(input);
			}
			else if (event.key() == Qt::Key_Control || event.key() == Qt::Key_Shift || event.key() == Qt::Key_Alt)
			{
				// the same place with these held or let go of
				OperationInput input;
				input.at = editor.pointer;
				input.at.ctrl = event.modifiers() & Qt::ControlModifier;
				input.at.shift = event.modifiers() & Qt::ShiftModifier;
				input.at.alt = event.modifiers() & Qt::AltModifier;
				editor.Input(input);
			}
			return true;
		}
		if (!key || event.type() == QEvent::KeyRelease)
			return false;
		auto* panel = Current();
		const auto places = panel ? panel->Places() : std::vector<std::string_view>{"Window"};
		const auto* command = editor.keymap.Find(*key, places);
		// what can't run now still has its key
		if (!command)
			return editor.keymap.Has(*key, places);
		if (!event.isAutoRepeat() || command->repeats)
			Run(command->id);
		return true;
	}

	bool Application::HandleCorners(QObject& watched, QEvent& event)
	{
		const auto type = event.type();
		if (type == QEvent::Leave && cornerCursor_ && std::ranges::none_of(hosts_, &AreaHost::HoldsCorner))
		{
			cornerCursor_ = false;
			QGuiApplication::restoreOverrideCursor();
		}
		if ((type != QEvent::MouseMove && type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease) || QApplication::activePopupWidget() || QApplication::activeModalWidget())
			return false;
		const auto& mouse = static_cast<QMouseEvent&>(event);
		auto* window = static_cast<QWindow*>(&watched);
		while (window->parent())
			window = window->parent();
		bool over = false;
		for (auto* host : std::vector(hosts_))
		{
			if (host->window()->windowHandle() != window)
				continue;
			if (host->HandleCorner(mouse))
				return true;
			over = over || (mouse.buttons() == Qt::NoButton && host->CornerAt(host->mapFromGlobal(mouse.globalPosition().toPoint())));
		}
		if (over != cornerCursor_)
		{
			cornerCursor_ = over;
			if (over)
				QGuiApplication::setOverrideCursor(Qt::CrossCursor);
			else
				QGuiApplication::restoreOverrideCursor();
		}
		return false;
	}

	bool Application::eventFilter(QObject* watched, QEvent* event)
	{
		if (MouseDrag::Handle(*watched, *event))
			return true;
		if (watched->isWindowType())
			return HandleCorners(*watched, *event);
		if (event->type() == QEvent::Show && watched->isWidgetType())
			Prepare(*static_cast<QWidget*>(watched));
		// else what's typed goes on into it
		if (event->type() == QEvent::Hide && watched == QApplication::focusWidget())
			static_cast<QWidget*>(watched)->clearFocus();
		if ((event->type() != QEvent::KeyPress && event->type() != QEvent::KeyRelease) || !watched->isWidgetType())
			return false;
		return PressKey(*static_cast<QWidget*>(watched), *static_cast<QKeyEvent*>(event));
	}

	void Application::Prepare(QWidget& widget)
	{
		if (qobject_cast<QMenu*>(&widget))
			// a click beside it only closes it
			widget.setAttribute(Qt::WA_NoMouseReplay);
		else if (widget.focusPolicy() & Qt::TabFocus && !qobject_cast<QDialog*>(widget.window()))
			// Qt gives the keyboard to the next one with it when something's hidden or a window opens
			widget.setFocusPolicy(Qt::ClickFocus);
	}

	void Application::Later(std::function<void()> fn)
	{
		QMetaObject::invokeMethod(this, std::move(fn), Qt::QueuedConnection);
	}

	std::filesystem::path Application::UnsavedFolder() const
	{
		return folder_.isEmpty() ? std::filesystem::path() : PathOf(folder_ + "/unsaved");
	}

	bool Application::Playing() const
	{
		return gamePlayer_ && gamePlayer_->Busy();
	}

	void Application::Play(bool play)
	{
		if (Playing())
			return gamePlayer_->Stop();
		auto* file = editor.File();
		if (!file)
			return;
		if (file->Saving() || file->Changed() || file->Path().empty())
		{
			afterSave_ = [this, play] { Play(play); };
			if (!file->Saving())
				SaveMap(false);
			return;
		}
		GamePlayer::Order order{file->Path(), play, store.Is("play.fast", false), {}};
		if (store.Is("play.at_camera", true))
		{
			// the view that was used last, or any that looks as a player does
			if (editor.view && !editor.view->camera.orthographic)
				order.camera = editor.view->camera;
			for (const auto* host : hosts_)
			{
				for (const auto& placed : host->All().Place({0, 0, 1000, 1000}))
				{
					const auto* view = dynamic_cast<ViewPanel*>(host->PanelOf(placed.id));
					if (!order.camera && view && !view->state.camera.orthographic)
						order.camera = view->state.camera;
				}
			}
		}
		gamePlayer_->background = background;
		gamePlayer_->Start(std::move(order));
	}

	void Application::TakeCompiled(const std::filesystem::path& bsp)
	{
		// the views show a big map as it was last compiled, from beside it
		if (!editor.File() || !levels_ || editor.ObjectCount() <= LevelMaker::MostObjects)
			return;
		auto beside = editor.File()->Path().replace_extension(".bsp");
		std::error_code error;
		if (GamePlayer::GameName(editor.File()->Path()) + ".bsp" != TextOf(bsp.filename()) || std::filesystem::equivalent(beside, bsp, error))
			return;
		game_->SetLevel({});
		std::filesystem::remove(beside, error);
		std::filesystem::create_hard_link(bsp, beside, error);
		if (error)
			std::filesystem::copy_file(bsp, beside, std::filesystem::copy_options::overwrite_existing, error);
		ShowLevel();
	}

	QString Application::Doing() const
	{
		if (Playing())
			return gamePlayer_->Doing();
		if (const auto* now = next_ ? &*next_ : opening_ ? &*opening_ : nullptr; now && !now->name.isEmpty())
			return "Opening \"" + now->name + "\"";
		const auto* file = editor.File();
		if (file && file->Saving())
			return "Saving \"" + Q(editor.Name()) + "\"";
		return file && file->AutosaveFails() ? "Autosave failed" : QString();
	}

	void Application::Watch(Session& session)
	{
		session.Watch([this] { Later([this] { main_->ShowDoing(); }); });
	}

	bool Application::IsUnwanted()
	{
		return unwanted_ == Asked(editor.File(), editor.Map().State());
	}

	void Application::LetGo(LoadedMap map, bool unwanted)
	{
		if (!map.session)
			return;
		map.session->Watch(nullptr);
		if (unwanted)
			map.session->Forget();
		std::promise<void> closed;
		closing_.push_back(closed.get_future().share());
		// a big one takes a while, and may still be saving
		threads_.emplace_back([map = std::make_unique<LoadedMap>(std::move(map)), closed = std::move(closed)]() mutable {
			map->session->Close();
			closed.set_value();
			map.reset();
		});
	}

	void Application::Replace(LoadedMap map)
	{
		KeepCameras();
		const bool unwanted = IsUnwanted();
		unwanted_.reset();
		passed_ = true;
		auto* session = map.session.get();
		Watch(*session);
		// the same file may be the old one's still
		std::promise<void> gone;
		session->After(gone.get_future().share());
		LetGo(editor.Open(std::move(map)), unwanted);
		if (closing_.empty())
			gone.set_value();
		else
		{
			threads_.emplace_back([gone = std::move(gone), last = closing_.back()]() mutable {
				last.wait();
				gone.set_value();
			});
		}
	}

	void Application::NewMap()
	{
		Replace(LoadedMap::New(UnsavedFolder()));
	}

	void Application::OpenMap(const std::filesystem::path& path, std::function<void(bool)> done)
	{
		// what's asked for already
		if (opening_ && !next_ && SamePath(opening_->path, path) && !done)
			return;
		Open({Shown(path.filename()), path, nullptr, std::move(done)});
	}

	void Application::Open(Opening opening)
	{
		if (opening_)
		{
			// one at a time, two big ones wouldn't fit
			if (auto other = std::exchange(next_, std::move(opening)); other && other->done)
				other->done(false);
			return main_->ShowDoing();
		}
		if (!opening.read)
		{
			auto* file = editor.File();
			auto lock = file && SamePath(file->Path(), opening.path) ? file->Lock() : nullptr;
			opening.read = [path = opening.path, lock, closing = closing_] {
				for (const auto& closed : closing)
					closed.wait();
				return LoadedMap::Read(path, lock);
			};
		}
		opening_ = std::move(opening);
		passed_ = false;
		if (!opening_->name.isEmpty())
			QGuiApplication::setOverrideCursor(Qt::BusyCursor);
		main_->ShowDoing();
		threads_.emplace_back([this, read = opening_->read, saves = editor.File() ? editor.File()->Saves() : 0] {
			auto map = std::make_shared<std::expected<LoadedMap, std::string>>(read());
			Later([this, map, saves] { Arrive(map, saves); });
		});
	}

	void Application::Arrive(const std::shared_ptr<std::expected<LoadedMap, std::string>>& arrived, std::size_t saves)
	{
		// what's asked there is about the open one
		if (QApplication::activeModalWidget())
			return QTimer::singleShot(100, this, [this, arrived, saves] { Arrive(arrived, saves); });
		auto& read = *arrived;
		const auto opening = std::move(*opening_);
		opening_.reset();
		if (!opening.name.isEmpty())
			QGuiApplication::restoreOverrideCursor();
		main_->ShowDoing();
		auto finish = [done = opening.done](bool right) {
			if (done)
				done(right);
		};
		if (next_ || passed_)
		{
			if (read)
				LetGo(std::move(*read), false);
			finish(false);
			if (next_)
				Open(*std::exchange(next_, std::nullopt));
			return;
		}
		if (!read)
		{
			if (!read.error().empty())
				ShowError(Q(read.error()));
			std::error_code error;
			if (!opening.path.empty() && !std::filesystem::exists(LongPath(opening.path), error))
			{
				std::erase(editor.recent, opening.path);
				KeepRecent();
			}
			return finish(false);
		}
		// not freed here when it isn't used after all
		auto map = std::shared_ptr<LoadedMap>(new LoadedMap(std::move(*read)), [this](LoadedMap* left) {
			LetGo(std::move(*left), false);
			delete left;
		});
		// what was done while it was read
		AskToSave([this, map, saves, opening, finish] {
			auto* file = editor.File();
			if (file && !opening.path.empty() && SamePath(file->Path(), opening.path) && file->Saves() != saves)
				return OpenMap(opening.path, opening.done);
			Replace(std::move(*map));
			const auto& session = *editor.File();
			if (!opening.path.empty())
				AddRecent(opening.path);
			Flush();
			if (session.Recovered())
				ShowMessage("Recovered");
			if (const auto& warnings = session.Warnings(); !warnings.empty())
			{
				constexpr std::size_t Most = 10;
				QStringList lines;
				for (const auto& warning : std::span(warnings).first(std::min(Most, warnings.size())))
					lines.push_back(Q(warning));
				if (warnings.size() > Most)
					lines.push_back("...");
				ShowError(lines.join('\n'));
			}
			finish(true);
		});
	}

	void Application::KeepRecent()
	{
		QStringList paths;
		for (const auto& path : editor.recent)
			paths.push_back(Shown(path));
		store.Set("recent", paths.join('\n').toStdString());
		SavePreferences();
	}

	void Application::AddRecent(const std::filesystem::path& path)
	{
		std::error_code error;
		const auto whole = std::filesystem::absolute(path, error).make_preferred();
		editor.AddRecent(error ? path : whole);
		KeepRecent();
	}

	QString Application::DefaultFolder() const
	{
		const auto last = Q(store.Get("folder"));
		return !last.isEmpty() && QDir(last).exists() ? last : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
	}

	void Application::ChooseFile(bool save, const QString& at, std::function<void(const std::filesystem::path&)> then)
	{
		QFileDialog dialog(main_.get(), {}, at, "*" + Q(MapFile::Extension));
		dialog.setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
		dialog.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
		// it asks about a map that's there with the ending in place
		dialog.setDefaultSuffix(Q(MapFile::Extension.substr(1)));
		if (save)
			dialog.selectFile(at);
		if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
			return;
		const auto file = dialog.selectedFiles().front();
		store.Set("folder", QFileInfo(file).absolutePath().toStdString());
		then(PathOf(file));
	}

	void Application::ChooseMap()
	{
		ChooseFile(false, DefaultFolder(), [this](const std::filesystem::path& path) { OpenMap(path); });
	}

	void Application::SaveMap(bool as, bool over)
	{
		auto then = std::exchange(afterSave_, nullptr);
		if (!editor.File())
			return;
		auto save = [this, over, &then](const std::filesystem::path& path) {
			afterSave_ = std::move(then);
			auto* file = editor.File();
			// the views are left alone, a big map takes them a while
			const bool renamed = path != file->Path();
			file->Save(path, [this, file, path, renamed](const std::expected<MapFile::Saved, std::string>& saved) {
				Later([this, file, path, renamed, outside = file->ChangedOutside(), error = saved ? std::string() : saved.error()] {
					// let go of since
					if (editor.File() != file)
						return;
					auto after = std::exchange(afterSave_, nullptr);
					if (renamed)
						editor.Tell(Editor::What::Tools);
					Flush();
					main_->Tell(Editor::What::Tools);
					if (error.empty())
					{
						AddRecent(path);
						KeepCameras();
						ShowMessage("Saved \"" + Shown(path.filename()) + "\"");
						if (after)
							after();
					}
					else if (outside)
					{
						Ask("Save", Q(error), QMessageBox::Save | QMessageBox::Cancel, "Overwrite", [this, after](int button) {
							if (button != QMessageBox::Save)
								return;
							afterSave_ = after;
							SaveMap(false, true);
						});
					}
					else
						ShowError(Q(error));
				});
			}, over);
			main_->Tell(Editor::What::Tools);
		};
		const auto path = editor.File()->Path();
		if (!as && !path.empty())
			return save(path);
		ChooseFile(true, path.empty() ? DefaultFolder() + "/" + Q(editor.Name()) + Q(MapFile::Extension) : Shown(path), save);
	}

	void Application::Ask(const QString& title, const QString& text, QMessageBox::StandardButtons buttons, const QString& other, std::function<void(int)> then)
	{
		auto* box = new QMessageBox(QMessageBox::NoIcon, title, text, buttons, main_.get());
		box->button(buttons & QMessageBox::Discard ? QMessageBox::Discard : QMessageBox::Save)->setText(other);
		box->setAttribute(Qt::WA_DeleteOnClose);
		QObject::connect(box, &QMessageBox::finished, this, then);
		box->open();
	}

	void Application::AskToSave(std::function<void()> then)
	{
		auto again = [this, then] { AskToSave(then); };
		// it can still fail
		if (auto* file = editor.File(); file && file->Saving())
		{
			afterSave_ = again;
			return;
		}
		if (!editor.Changed() || IsUnwanted())
			return then();
		Ask("Save", "Save changes before closing?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, "Don't Save", [this, again](int button) {
			if (button == QMessageBox::Save)
			{
				afterSave_ = again;
				SaveMap(false);
			}
			else if (button == QMessageBox::Discard)
			{
				unwanted_ = Asked(editor.File(), editor.Map().State());
				again();
			}
		});
	}

	void Application::Quit()
	{
		unwanted_.reset();
		AskToSave([this] {
			leaving_ = true;
			SavePreferences();
			KeepCameras();
			for (auto* window : QApplication::topLevelWidgets())
				window->hide();
			if (IsUnwanted() && editor.File())
				editor.File()->Forget();
			CloseFiles();
			QCoreApplication::quit();
		});
	}

	void Application::CloseFiles()
	{
		if (auto* file = editor.File())
		{
			file->Watch(nullptr);
			file->Close();
		}
		for (const auto& closed : closing_)
			closed.wait();
	}

	void Application::ShowError(const QString& text)
	{
		auto* box = new QMessageBox(QMessageBox::Warning, "GMX", text, QMessageBox::Ok, main_.get());
		box->setAttribute(Qt::WA_DeleteOnClose);
		box->open();
	}

	void Application::ShowMessage(const QString& text)
	{
		main_->ShowMessage(text);
	}

	void Application::UseLook(const std::string& theme, double scale)
	{
		if (theme == Look::Get().Current().name && scale == Look::Get().Scale())
			return;
		HideTip();
		Look::Get().Use(theme, scale);
		store.Set("theme", Look::Get().Current().name);
		store.Set("scale", Look::Get().Scale());
		main_->Again();
		for (auto* host : std::vector(hosts_))
		{
			if (host->PulledOut())
				host->Again();
		}
		if (preferences_)
		{
			const auto at = preferences_->pos();
			const auto section = static_cast<PreferencesWindow*>(preferences_.data())->Section();
			preferences_->hide();
			preferences_->deleteLater();
			preferences_ = nullptr;
			OpenPreferences(section);
			preferences_->move(OnScreen({at, preferences_->size()}).topLeft());
		}
		main_->Tell(Editor::What::Map);
		SavePreferences();
	}

	void Application::AddTheme()
	{
		const auto file = QFileDialog::getOpenFileName(preferences_, {}, {}, "*.theme");
		if (file.isEmpty() || folder_.isEmpty())
			return;
		QDir().mkpath(folder_ + "/themes");
		QFile::copy(file, folder_ + "/themes/" + QFileInfo(file).fileName());
		Look::Get().Load(folder_ + "/themes");
		OpenPreferences("Themes");
	}

	void Application::SavePreferences()
	{
		main_->Keep();
		KeepSettings(editor, store);
		store.Set("keymap", editor.keymap.Text());
		if (folder_.isEmpty())
			return;
		QDir().mkpath(folder_);
		QSaveFile file(folder_ + "/preferences.txt");
		const auto text = store.Text();
		if (file.open(QIODevice::WriteOnly))
		{
			file.write(text.data(), static_cast<qint64>(text.size()));
			file.commit();
		}
	}
}

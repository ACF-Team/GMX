#include "editor_qt/application.h"

#include "editor_qt/area_host.h"
#include "editor_qt/drag.h"
#include "editor_qt/game_views.h"
#include "editor_qt/logic/settings.h"
#include "editor_qt/logic/view_picture.h"
#include "editor_qt/look.h"
#include "editor_qt/object_panel.h"
#include "editor_qt/preferences.h"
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

		QString TextOf(const std::filesystem::path& path)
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
		Look::Get().Use(store.Get("theme", "Light"), store.Number("scale", 1.0));
		QApplication::setWindowIcon(Look::Get().IconOf("world", Color::Selected));
		flush_ = new QTimer(this);
		flush_->setSingleShot(true);
		QObject::connect(flush_, &QTimer::timeout, this, [this] { Flush(); });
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
		threads_.clear();
		delete preferences_;
		// windows of pulled out panels go with their hosts
		while (std::ranges::any_of(hosts_, &AreaHost::PulledOut))
			delete (*std::ranges::find_if(hosts_, &AreaHost::PulledOut))->window();
		main_.reset();
	}

	void Application::UseGame()
	{
		const auto game = Q(store.Get("game", GameViews::FindGame().toStdString()));
		if (game.isEmpty() || folder_.isEmpty())
			return;
		QDir().mkpath(folder_);
		QString error;
		game_ = GameViews::Start(game, folder_ + "/renderer.log", error);
		if (!game_)
			return ShowMessage(error);
		makePicture = [this] { return game_->Make(); };
		ShowLevel();
		main_->Again();
		main_->Tell(Editor::What::Map);
	}

	void Application::ShowLevel()
	{
		if (!game_)
			return;
		// the map compiled, beside it
		auto file = editor.File() ? editor.File()->Path() : std::filesystem::path();
		std::error_code error;
		if (!file.empty() && !std::filesystem::exists(file.replace_extension(".bsp"), error))
			file.clear();
		game_->SetLevel(file);
	}

	void Application::Hook()
	{
		auto& window = editor.window;
		window.newMap = [this] { AskToSave([this] { NewMap(); }); };
		window.open = [this] { AskToSave([this] { ChooseMap(); }); };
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
		window.resetLayout = [this] { main_->ResetLayout(); };
		window.toolbar = [this] { main_->ToggleTools(); };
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
		for (unsigned i = 0; i < 6; ++i)
		{
			if (!(told & (1u << i)))
				continue;
			const auto what = static_cast<Editor::What>(i);
			if (what == Editor::What::Map)
			{
				ShowLevel();
				main_->ForgetCameras();
				TakeFgds(editor, store);
			}
			for (auto* host : std::vector(hosts_))
				host->Tell(what);
		}
		if (told & ~(1u << static_cast<unsigned>(Editor::What::View)))
			main_->Tell(Editor::What::Tools);
	}

	bool Application::PressKey(const QWidget& widget, QKeyEvent& event)
	{
		if (QApplication::activePopupWidget() || QApplication::activeModalWidget())
			return false;
		if (qobject_cast<const QLineEdit*>(&widget) || widget.property("takesKeys").toBool() || widget.window() == preferences_)
			return false;
		const auto key = KeyOf(event);
		if (!key)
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
		if (event->type() != QEvent::KeyPress || !watched->isWidgetType())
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

	void Application::LetGo(LoadedMap map)
	{
		// a big one takes a while, and may still be saving
		threads_.emplace_back([map = std::make_unique<LoadedMap>(std::move(map))]() mutable { map.reset(); });
	}

	void Application::NewMap()
	{
		LetGo(editor.Open(LoadedMap::New()));
	}

	void Application::OpenMap(const std::filesystem::path& path, std::function<void(bool)> done)
	{
		if (opening_)
			return;
		opening_ = true;
		QGuiApplication::setOverrideCursor(Qt::BusyCursor);
		threads_.emplace_back([this, path, done = std::move(done)] {
			auto read = std::make_shared<std::expected<LoadedMap, std::string>>(LoadedMap::Read(path));
			Later([this, read, done] {
				opening_ = false;
				QGuiApplication::restoreOverrideCursor();
				if (!*read)
					ShowError(Q(read->error()));
				else
				{
					LetGo(editor.Open(std::move(**read)));
					QStringList warnings;
					for (const auto& warning : editor.File()->Warnings())
						warnings.push_back(Q(warning));
					if (!warnings.empty())
						ShowError(warnings.join('\n'));
				}
				if (done)
					done(read->has_value());
			});
		});
	}

	QString Application::DefaultFolder() const
	{
		return Q(store.Get("folder"));
	}

	void Application::ChooseMap()
	{
		const auto file = QFileDialog::getOpenFileName(main_.get(), {}, DefaultFolder(), QString("*") + Q(MapFile::Extension));
		if (file.isEmpty())
			return;
		store.Set("folder", QFileInfo(file).absolutePath().toStdString());
		OpenMap(PathOf(file));
	}

	void Application::SaveMap(bool as)
	{
		if (!editor.File())
			return;
		auto path = editor.File()->Path();
		if (as || path.empty())
		{
			const auto start = path.empty() ? DefaultFolder() + "/" + Q(editor.Name()) + Q(MapFile::Extension) : TextOf(path);
			auto file = QFileDialog::getSaveFileName(main_.get(), {}, start, QString("*") + Q(MapFile::Extension));
			if (file.isEmpty())
			{
				afterSave_ = nullptr;
				return;
			}
			if (!file.endsWith(Q(MapFile::Extension)))
				file += Q(MapFile::Extension);
			store.Set("folder", QFileInfo(file).absolutePath().toStdString());
			path = PathOf(file);
		}
		editor.Save(path, [this, name = QFileInfo(TextOf(path)).fileName()](const std::expected<MapFile::Saved, std::string>& saved) {
			Later([this, name, error = saved ? std::string() : saved.error()] {
				auto then = std::exchange(afterSave_, nullptr);
				editor.Tell(Editor::What::Tools);
				Flush();
				if (!error.empty())
					return ShowError(Q(error));
				ShowMessage("Saved \"" + name + "\"");
				if (then)
					then();
			});
		});
	}

	void Application::AskToSave(std::function<void()> then)
	{
		if (!editor.Changed())
			return then();
		auto* box = new QMessageBox(QMessageBox::NoIcon, "Save", "Save changes before closing?", QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, main_.get());
		box->button(QMessageBox::Discard)->setText("Don't Save");
		box->setAttribute(Qt::WA_DeleteOnClose);
		QObject::connect(box, &QMessageBox::finished, this, [this, then = std::move(then)](int button) {
			if (button == QMessageBox::Save)
			{
				afterSave_ = then;
				SaveMap(false);
			}
			else if (button == QMessageBox::Discard)
			{
				editor.Discard();
				then();
			}
		});
		box->open();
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

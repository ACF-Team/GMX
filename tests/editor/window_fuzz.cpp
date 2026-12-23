#include "window_fuzz.h"

#include "random_steps.h"
#include "window_hand.h"

#include "editor_qt/application.h"
#include "editor_qt/area_host.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/view_panel.h"
#include "editor_qt/windows.h"

#include <QColorDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>

#include <deque>
#include <map>
#include <mutex>

using namespace gmx::editor;
using steps::Dice;
using steps::Steps;
using steps::Words;

namespace
{
	void Say(const std::string& what)
	{
		std::printf("%s\n", what.c_str());
		std::fflush(stdout);
	}

	[[noreturn]] void Fail(const std::string& wrong)
	{
		Say("wrong " + wrong);
		std::_Exit(1);
	}

	class Player : public QObject
	{
	public:
		Player(Application& app, QString folder, Steps list, std::optional<std::uint64_t> seed, std::size_t count)
			: app_(app), folder_(std::move(folder)), list_(std::move(list)), dice_(seed.value_or(0)), random_(seed), count_(seed ? count : list_.size()), hand_(app.Main())
		{
			qApp->installEventFilter(this);
			Later([this] { Next(); });
		}

	protected:
		/// Files are only in its own folder
		bool eventFilter(QObject* watched, QEvent* event) override
		{
			auto* dialog = event->type() == QEvent::Show ? qobject_cast<QFileDialog*>(watched) : nullptr;
			if (!dialog)
				return false;
			const bool saves = dialog->acceptMode() == QFileDialog::AcceptSave, maps = dialog->nameFilters().join(' ').contains("gmxmap");
			const bool takes = maps && ++dialogs_ % 3 != 0 && (saves || !saved_.isEmpty());
			if (takes && saves)
				saved_ = QDir(folder_).filePath(QString("map%1.gmxmap").arg(dialogs_));
			// open already in its loop
			QTimer::singleShot(1, dialog, [dialog, takes, file = saved_] {
				if (!takes)
					return dialog->reject();
				dialog->findChild<QLineEdit*>("fileNameEdit")->setText(file);
				QMetaObject::invokeMethod(dialog, "accept");
			});
			return false;
		}

	private:
		// A timer each: one that's in a menu's loop doesn't come again before it's closed
		void Later(std::function<void()> fn, int frames = 3)
		{
			QTimer::singleShot(1, Qt::PreciseTimer, this, [this, fn = std::move(fn), frames] {
				if (frames > 1)
					Later(fn, frames - 1);
				else
					fn();
			});
		}

		void Next()
		{
			if (inputs_.empty())
			{
				Check();
				if (at_ == count_ || app_.Leaving())
					return Finish(0);
				if (at_ == list_.size())
					list_.push_back(Pick());
				Say("step " + list_[at_]);
				Read(Words(list_[at_++]));
			}
			if (!inputs_.empty())
			{
				const auto input = std::move(inputs_.front());
				inputs_.pop_front();
				Later([this] { Next(); }, inputs_.empty() ? 3 : 1);
				input();
				return;
			}
			Later([this] { Next(); });
		}

		// Choosing

		std::string Place(QPointF global)
		{
			const auto at = global - app_.Main().geometry().topLeft();
			return std::to_string(std::lround(at.x())) + " " + std::to_string(std::lround(at.y()));
		}

		std::string Somewhere()
		{
			auto windows = hand_.Windows();
			if (auto* on = QApplication::activePopupWidget() ? QApplication::activePopupWidget() : QApplication::activeModalWidget(); on && dice_.Chance(0.9))
				windows = {on};
			auto* window = dice_.Of(windows);
			if (auto* menu = qobject_cast<QMenu*>(window); menu && !menu->actions().isEmpty() && dice_.Chance(0.9))
				return Place(menu->mapToGlobal(menu->actionGeometry(menu->actions()[static_cast<int>(dice_.Below(static_cast<std::uint64_t>(menu->actions().size())))]).center()));
			// a kind first, there are hundreds of some
			std::map<std::string, std::vector<QWidget*>> kinds;
			for (auto* widget : window->findChildren<QWidget*>())
			{
				if (widget->isVisible() && !widget->visibleRegion().isEmpty())
					kinds[typeid(*widget).name()].push_back(widget);
			}
			if (kinds.empty())
				return Place(window->geometry().center());
			auto kind = kinds.begin();
			std::advance(kind, static_cast<std::ptrdiff_t>(dice_.Below(kinds.size())));
			auto* widget = dice_.Of(kind->second);
			const auto seen = widget->visibleRegion().boundingRect();
			return Place(widget->mapToGlobal(QPointF(seen.x() + dice_.Between(0, seen.width()), seen.y() + dice_.Between(0, seen.height()))));
		}

		std::string Held()
		{
			std::string held;
			for (const auto& [key, often] : {std::pair{" ctrl", 0.1}, {" shift", 0.1}, {" alt", 0.04}})
				held += dice_.Chance(often) ? key : "";
			return held;
		}

		std::string Pick()
		{
			static constexpr const char* buttons[] = {"", "", "", "", " right", " middle"};
			const bool menu = QApplication::activePopupWidget() != nullptr;
			const bool typing = dynamic_cast<QLineEdit*>(QApplication::focusWidget()) != nullptr;
			const auto roll = dice_.Below(100);
			if (typing && roll < 40)
			{
				static constexpr const char* texts[] = {"12*4", "door", "-7.5", "1e30", "a b", "0", "brick", "((", "crate_1"};
				static constexpr const char* ends[] = {"key Return", "key Tab", "key Esc", "key Shift+Tab", "key Ctrl+A", "key Backspace"};
				return dice_.Chance(0.5) ? std::string("type ") + dice_.Of(texts) : dice_.Of(ends);
			}
			if (menu && roll < 30)
			{
				static constexpr const char* keys[] = {"key Esc", "key Esc", "key Down", "key Up", "key Right", "key Left", "key Return"};
				return dice_.Of(keys);
			}
			if (roll < 50)
			{
				auto step = "click " + Somewhere();
				step += dice_.Of(buttons);
				return step + Held();
			}
			if (roll < 56)
				return "double " + Somewhere();
			if (roll < 70)
			{
				auto step = "drag " + Somewhere();
				step += " " + Somewhere();
				step += dice_.Of(buttons);
				step += Held();
				return step + (dice_.Chance(0.15) ? " esc" : "");
			}
			if (roll < 74)
				return "move " + Somewhere();
			if (roll < 78)
			{
				auto step = "wheel " + Somewhere();
				step += dice_.Chance(0.5) ? " 1" : " -2";
				return step + Held();
			}
			if (roll < 94)
			{
				static constexpr const char* keys[] = {"Tab", "Tab", "Esc", "Esc", "Return", "Space", "Delete", "Home", "F2", "Ctrl+Space", "Ctrl+Z", "Ctrl+Z", "Ctrl+Shift+Z", "Ctrl+S", "Ctrl+N", "Ctrl+O", "Ctrl+,",
					"Ctrl+PgDown", "Ctrl+PgUp", "Ctrl+Alt+Q", "Shift+QuoteLeft", "Num+1", "Num+5", "Num+7", "Num+0", "Num+.", "Down", "Up", "Alt+H", "Ctrl+F", "[", "]", "1", "2", "3", "Shift+A", "Ctrl+Tab"};
				static constexpr const char* held[] = {"", "", "", "Shift+", "Ctrl+", "Alt+"};
				if (dice_.Chance(0.5))
					return std::string("key ") + dice_.Of(keys);
				std::string key = dice_.Of(held);
				const char letter = static_cast<char>('A' + dice_.Below(26));
				return key == "Ctrl+" && letter == 'Q' ? "key Esc" : "key " + key + letter;
			}
			if (roll < 97)
			{
				static constexpr const char* sizes[] = {"1920 1052", "1920 1052", "900 600", "640 400", "300 200", "2500 1400"};
				return std::string("size ") + dice_.Of(sizes);
			}
			return "wait 50";
		}

		// Doing

		void Do(std::function<void()> input) { inputs_.push_back(std::move(input)); }

		void Read(const Words& words)
		{
			const auto what = words.At(0);
			Qt::KeyboardModifiers keys;
			for (const auto& [name, key] : {std::pair{"ctrl", Qt::ControlModifier}, {"shift", Qt::ShiftModifier}, {"alt", Qt::AltModifier}})
				keys.setFlag(key, words.Has(name));
			const auto button = words.Has("right") ? Qt::RightButton : words.Has("middle") ? Qt::MiddleButton : Qt::LeftButton;
			const auto place = [&](std::size_t i) { return app_.Main().geometry().topLeft() + QPointF(words.Number(i), words.Number(i + 1)); };
			const auto to = place(1);
			if (what == "click" || what == "double" || what == "drag" || what == "move" || what == "wheel")
				Do([=, this] { hand_.Move(to, keys); });
			if (what == "click" || what == "double")
			{
				for (int i = 0; i < (what == "double" ? 2 : 1); ++i)
				{
					Do([=, this] { hand_.Button(button, true, keys); });
					Do([=, this] { hand_.Button(button, false, keys); });
				}
			}
			else if (what == "drag")
			{
				const auto end = place(3);
				Do([=, this] { hand_.Button(button, true, keys); });
				for (int i = 1; i <= 6; ++i)
					Do([=, this] { hand_.Move(to + (end - to) * i / 6.0, keys); });
				if (words.Has("esc"))
					Tap(Qt::Key_Escape, {}, {});
				Do([=, this] { hand_.Button(button, false, keys); });
			}
			else if (what == "wheel")
				Do([=, this, by = static_cast<int>(words.Number(3))] { hand_.Wheel(by, keys); });
			else if (what == "key")
			{
				auto name = QString::fromStdString(words.At(1));
				const bool pad = name.contains("Num+");
				name.remove("Num+");
				name.replace("QuoteLeft", "`");
				const auto sequence = QKeySequence::fromString(name, QKeySequence::PortableText);
				if (sequence.isEmpty())
					return;
				auto with = sequence[0].keyboardModifiers();
				with.setFlag(Qt::KeypadModifier, pad);
				const int key = sequence[0].key();
				const bool letter = key < 0x1000000 && !(with & (Qt::ControlModifier | Qt::AltModifier));
				Tap(key, with, !letter ? QString() : with & Qt::ShiftModifier ? QString(QChar(key)) : QString(QChar(key)).toLower());
			}
			else if (what == "type")
			{
				for (const QChar letter : QString::fromStdString(words.From(1)))
					Tap(letter.toUpper().unicode(), {}, letter);
			}
			else if (what == "size")
				Do([=, this, size = QSize(static_cast<int>(words.Number(1)), static_cast<int>(words.Number(2)))] { app_.Main().resize(size); });
			else if (what == "wait")
			{
				for (int i = 0; i < words.Number(1) / 2.0; ++i)
					Do([] {});
			}
		}

		void Tap(int key, Qt::KeyboardModifiers keys, const QString& text)
		{
			Do([=, this] { hand_.Key(key, keys, text, true); });
			Do([=, this] { hand_.Key(key, keys, text, false); });
		}

		// Checking

		void Check()
		{
			const auto& editor = app_.editor;
			for (const auto id : editor.selection.Ids())
			{
				if (!editor.Map().Objects().Find(id))
					Fail("selection: something that isn't there");
			}
			if (since_.isValid() && since_.elapsed() > 20000)
				Fail("slow: " + std::to_string(since_.elapsed()) + " ms");
			since_.start();
			if (QApplication::activePopupWidget() || QApplication::activeModalWidget() || app_.Leaving())
				return;
			// on nothing the window itself gets the keys
			if (const auto* focus = QApplication::focusWidget(); focus && !focus->isVisible())
				Fail(std::string("focus: on a hidden ") + typeid(*focus).name());
			if (auto* grabber = QWidget::mouseGrabber(); grabber && !hand_.Held() && !editor.Running() && !grabber->property("takesKeys").toBool())
				Fail(std::string("mouse: ") + typeid(*grabber).name() + " doesn't let go of it");
		}

		/// All that's open closes with Esc, and then the keyboard works in a view
		void Finish(int times)
		{
			const bool open = QApplication::activePopupWidget() || QApplication::activeModalWidget() || app_.editor.Running() || QWidget::mouseGrabber();
			if (app_.Leaving())
				std::_Exit(0);
			if (times < 2 || (open && times < 20))
			{
				Tap(Qt::Key_Escape, {}, {});
				return Drain([this, times] { Finish(times + 1); });
			}
			if (auto* left = QApplication::activePopupWidget() ? QApplication::activePopupWidget() : QApplication::activeModalWidget())
				Fail(std::string("open: ") + typeid(*left).name() + " \"" + left->windowTitle().toStdString() + "\" stays after Esc");
			if (app_.editor.Running())
				Fail("running: an operation doesn't end with Esc");
			for (auto* window : QApplication::topLevelWidgets())
			{
				if (window != &app_.Main() && window->isVisible())
					window->hide();
			}
			for (auto* canvas : app_.Main().findChildren<QWidget*>())
			{
				auto* view = dynamic_cast<ViewCanvas*>(canvas);
				if (!view || view->visibleRegion().boundingRect().height() < 100 || view->width() < 100)
					continue;
				const auto middle = view->mapToGlobal(QPointF(view->visibleRegion().boundingRect().center()));
				Do([this, middle] { hand_.Move(middle); });
				Do([this] { app_.Main().activateWindow(); });
				Do([this] { hand_.Button(Qt::MiddleButton, true); });
				Do([this] { hand_.Button(Qt::MiddleButton, false); });
				Tap(Qt::Key_7, Qt::KeypadModifier, "7");
				return Drain([this] {
					if (QGuiApplication::overrideCursor())
						Fail("cursor: stays another one");
					if (app_.editor.keymap.Changed("view.top") || (app_.editor.view && app_.editor.view->camera.Name() == "Top Orthographic"))
						std::_Exit(0);
					Fail("keys: a view doesn't get them");
				});
			}
			std::_Exit(0);
		}

		void Drain(std::function<void()> then)
		{
			if (inputs_.empty())
				return Later(std::move(then), 4);
			const auto input = std::move(inputs_.front());
			inputs_.pop_front();
			Later([this, then = std::move(then)] { Drain(then); }, 1);
			input();
		}

		Application& app_;
		QString folder_;
		Steps list_;
		Dice dice_;
		std::optional<std::uint64_t> random_;
		std::size_t count_ = 0;
		std::size_t at_ = 0;
		Hand hand_;
		std::deque<std::function<void()>> inputs_;
		QElapsedTimer since_;
		int dialogs_ = 0;
		QString saved_;
	};

	struct Ran
	{
		Steps list;
		std::string wrong;
	};

	Ran RunSteps(const QString& folder, const QStringList& what)
	{
		static std::atomic<int> runs = 0;
		const QDir own(folder + "/" + QString::number(++runs));
		own.mkpath(".");
		QProcess process;
		process.setProcessChannelMode(QProcess::MergedChannels);
		process.start(QCoreApplication::applicationFilePath(), QStringList{"-play", own.path()} + what);
		const bool ended = process.waitForFinished(60000);
		if (!ended)
		{
			process.kill();
			process.waitForFinished();
		}
		Ran ran;
		std::string last;
		for (const auto& line : process.readAll().split('\n'))
		{
			const auto text = line.trimmed().toStdString();
			if (text.starts_with("step "))
				ran.list.push_back(text.substr(5));
			else if (text.starts_with("wrong "))
				ran.wrong = text.substr(6);
			else if (!text.empty())
				last = text;
		}
		if (ran.wrong.empty() && !ended)
			ran.wrong = "stuck: " + last;
		else if (ran.wrong.empty() && (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0))
			ran.wrong = "crash: " + QString::number(static_cast<unsigned>(process.exitCode()), 16).toStdString() + " " + last;
		QDir(own.path()).removeRecursively();
		return ran;
	}
}

int PlayWindow(const QStringList& arguments)
{
	std::signal(SIGABRT, [](int) { std::_Exit(3); });
	Steps list;
	std::optional<std::uint64_t> seed;
	std::size_t count = 0;
	if (arguments.value(1) == "-seed")
	{
		seed = arguments.value(2).toULongLong();
		count = arguments.value(3).toULongLong();
	}
	else
	{
		QFile file(arguments.value(1));
		if (!file.open(QIODevice::ReadOnly))
			Fail("steps: can't be read");
		for (const auto& line : file.readAll().split('\n'))
		{
			if (!line.trimmed().isEmpty() && !line.startsWith('#'))
				list.push_back(line.trimmed().toStdString());
		}
	}
	LeaveMouse();
	Application app(arguments.value(0) + "/settings");
	app.background = true;
	// never the game
	app.editor.window.play = nullptr;
	app.Main().resize(1920, 1052);
	app.Main().move(200, 100);
	app.Show(app.Main());
	app.Main().setWindowFlag(Qt::WindowDoesNotAcceptFocus, false);
	app.Main().show();
	OpenSample(app.editor);
	Player player(app, arguments.value(0), std::move(list), seed, count);
	std::_Exit(QApplication::exec());
}

int FuzzWindow(const QStringList& arguments)
{
	// the same seeds everywhere unless it's asked to go on, fewer on a slow machine
	const bool on = arguments.size() > 0 || !steps::TextFrom("GMX_EDITOR_FUZZ_SECONDS").empty();
	const double seconds = arguments.size() > 0 ? arguments[0].toDouble() : steps::NumberFrom("GMX_EDITOR_FUZZ_SECONDS", 20.0);
	const auto first = arguments.size() > 1 ? arguments[1].toULongLong() : static_cast<std::uint64_t>(steps::NumberFrom("GMX_EDITOR_FUZZ_SEED", 1.0));
	constexpr int count = 60;
	const QTemporaryDir folder;
	QElapsedTimer clock;
	clock.start();
	std::mutex mutex;
	std::map<std::string, std::pair<std::uint64_t, Ran>> wrongs;
	std::size_t all = 0;
	std::atomic<std::uint64_t> next = first;
	{
		std::vector<std::jthread> threads;
		for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u); ++i)
		{
			threads.emplace_back([&] {
				while ((next == first || static_cast<double>(clock.elapsed()) < seconds * 1000.0) && (on || next < first + 24))
				{
					const auto seed = next++;
					auto ran = RunSteps(folder.path(), {"-seed", QString::number(seed), QString::number(count)});
					const std::scoped_lock lock(mutex);
					all += ran.list.size();
					if (!ran.wrong.empty() && !steps::Ignored(ran.wrong))
						wrongs.try_emplace(steps::Bare(ran.wrong), seed, std::move(ran));
					if (wrongs.size() >= 8)
						return;
				}
			});
		}
	}
	std::printf("%zu steps of seeds %llu to %llu\n", all, static_cast<unsigned long long>(first), static_cast<unsigned long long>(next - 1));
	int shown = 0;
	for (auto& [bare, from] : wrongs)
	{
		if (++shown > 8)
			break;
		auto& [seed, ran] = from;
		steps::Failure failure{ran.list.empty() ? 0 : ran.list.size() - 1, ran.wrong};
		const auto list = steps::Shrink(ran.list, failure, [&](const Steps& some) -> std::optional<steps::Failure> {
			const auto path = folder.filePath("steps.txt");
			QFile file(path);
			if (!file.open(QIODevice::WriteOnly))
				return std::nullopt;
			for (const auto& step : some)
				file.write(QByteArray::fromStdString(step + "\n"));
			file.close();
			const auto again = RunSteps(folder.path(), {path});
			return again.wrong.empty() || again.list.empty() ? std::nullopt : std::optional(steps::Failure{again.list.size() - 1, again.wrong});
		}, steps::NumberFrom("GMX_EDITOR_FUZZ_SHRINK", 20.0));
		std::printf("\nseed %llu, %s\n%zu of %zu steps:\n", static_cast<unsigned long long>(seed), failure.wrong.c_str(), list.size(), ran.list.size());
		for (const auto& step : list)
			std::printf("%s\n", step.c_str());
	}
	return wrongs.empty() ? 0 : 1;
}

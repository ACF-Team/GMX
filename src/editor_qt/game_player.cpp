#include "editor_qt/game_player.h"

#include "editor/files.h"
#include "editor_qt/look.h"

#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <QTimer>

#include <algorithm>
#include <format>
#include <fstream>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#include <Windows.h>

#include <TlHelp32.h>
#endif

namespace gmx::editor
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr const char* Program = "gmod_win64.exe";

		fs::path Whole(const QString& path) { return fs::path(path.toStdU16String()); }
		QString Shown(const fs::path& path) { return QString::fromStdU16String(path.u16string()); }

#ifdef Q_OS_WIN
		std::vector<DWORD> GameProcesses()
		{
			std::vector<DWORD> found;
			const auto all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
			if (all == INVALID_HANDLE_VALUE)
				return found;
			PROCESSENTRY32W each{.dwSize = sizeof(each)};
			for (auto more = Process32FirstW(all, &each); more; more = Process32NextW(all, &each))
			{
				if (_wcsicmp(each.szExeFile, L"gmod_win64.exe") == 0)
					found.push_back(each.th32ProcessID);
			}
			CloseHandle(all);
			return found;
		}
#endif
	}

	GamePlayer::GamePlayer(QString game, QString program, QObject* parent)
		: QObject(parent), game_(std::move(game)), program_(std::move(program)), process_(new QProcess(this)), second_(new QTimer(this))
	{
		second_->setInterval(1000);
		connect(second_, &QTimer::timeout, this, [this] { changed(); });
		process_->setProgram(program_);
		process_->setProcessChannelMode(QProcess::MergedChannels);
		auto environment = QProcessEnvironment::systemEnvironment();
		const auto bin = QDir::toNativeSeparators(game_ + "/bin/win64");
		environment.insert("PATH", bin + ";" + environment.value("PATH"));
		environment.insert("SDK_EXEC_DIR", bin);
		process_->setProcessEnvironment(environment);
#ifdef Q_OS_WIN
		process_->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments) {
			constexpr unsigned long noWindow = 0x08000000, belowNormal = 0x00004000;
			arguments->flags |= noWindow | belowNormal;
		});
#endif
		connect(process_, &QProcess::readyRead, this, [this] {
			const auto lines = QString::fromLocal8Bit(process_->readAll()).split('\n', Qt::SkipEmptyParts);
			if (!lines.empty() && !lines.last().trimmed().isEmpty())
				last_ = lines.last().trimmed().toStdString();
		});
		connect(process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) { Finish(status == QProcess::NormalExit && code == 0); });
		connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart)
			{
				last_ = process_->errorString().toStdString();
				Finish(false);
			}
		});
	}

	GamePlayer::~GamePlayer()
	{
		process_->disconnect(this);
		process_->kill();
		process_->waitForFinished(2000);
		std::error_code error;
		if (!folder_.empty())
			fs::remove_all(folder_, error);
	}

	std::string GamePlayer::GameName(const fs::path& map)
	{
		auto name = TextOf(map.stem());
		std::ranges::transform(name, name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c == ' ' || c == ';' || c == '"' ? '_' : c; });
		return name;
	}

	fs::path GamePlayer::PlaceOf(const fs::path& map) const
	{
		const auto name = PathOf(GameName(map) + ".bsp");
		const auto own = Whole(game_) / "garrysmod";
		std::error_code error;
		for (fs::directory_iterator addon(own / "addons", error), last; !error && addon != last; addon.increment(error))
		{
			std::error_code none;
			if (auto file = addon->path() / "maps" / name; fs::exists(file, none))
				return file;
		}
		return own / "maps" / name;
	}

	QString GamePlayer::Doing() const
	{
		if (!busy_)
			return {};
		const auto seconds = since_.elapsed() / 1000;
		return QString("%1 \"%2\" %3").arg(step_, Q(TextOf(order_.map.stem())), QString::fromStdString(std::format("{}:{:02}", seconds / 60, seconds % 60)));
	}

	void GamePlayer::Start(Order order)
	{
		if (busy_)
			return;
		order_ = std::move(order);
		busy_ = true;
		stopped_ = closing_ = false;
		tries_ = 0;
		last_.clear();
		step_ = "Compiling";
		since_.start();
		second_->start();
		// beside where it goes, under its own name: what's packed in it has that in it
		const auto place = PlaceOf(order_.map);
		folder_ = place.parent_path() / "gmx_editor";
		std::error_code error;
		fs::create_directories(folder_, error);
		if (error)
			return End(Q(TextOf(folder_)));
		QStringList arguments{"-game", game_ + "/garrysmod"};
		if (order_.fast)
			arguments << "-gmxfast";
		arguments << "-out" << Shown(folder_ / place.filename()) << Shown(order_.map);
		process_->setArguments(arguments);
		process_->start();
		changed();
	}

	void GamePlayer::Stop()
	{
		if (!busy_)
			return;
		stopped_ = true;
		if (process_->state() != QProcess::NotRunning)
			process_->kill();
		else
			End();
	}

	void GamePlayer::Finish(bool right)
	{
		if (!busy_)
			return;
		if (stopped_ || !right)
			return End(stopped_ ? QString() : Q(last_));
		step_ = "Opening";
		Place();
	}

	void GamePlayer::Place()
	{
		if (stopped_)
			return;
		const auto place = PlaceOf(order_.map);
		std::error_code error;
		fs::rename(folder_ / place.filename(), place, error);
		if (!error)
		{
			made(place);
			return order_.play ? Play() : End();
		}
		// a game that's on the map keeps it
		if (++tries_ > 60 || (!GameRuns() && tries_ > 4))
			return End(Q(error.message()));
		const auto again = [this] { QTimer::singleShot(250, this, [this] { Place(); }); };
		if (!GameRuns() || std::exchange(closing_, true))
			return again();
		Tell("disconnect", [this, again](bool taken) {
			if (!taken)
				return End("Garry's Mod has the map open");
			again();
		});
	}

	void GamePlayer::Play()
	{
		const auto name = GameName(order_.map);
		const auto spot = Whole(game_) / "garrysmod/data/gmx_play.txt";
		std::error_code error;
		fs::remove(spot, error);
		if (order_.camera)
		{
			const auto at = order_.camera->Position();
			fs::create_directories(spot.parent_path(), error);
			std::ofstream(spot) << std::format("{} {:.3f} {:.3f} {:.3f} {:.2f} {:.2f}\n", name, at.x, at.y, at.z, order_.camera->pitch, order_.camera->yaw);
		}
		if (GameRuns())
		{
			return Tell("map " + Q(name), [this](bool taken) {
				if (taken)
					ShowGame();
				End(taken ? QString() : "Garry's Mod isn't running GMX");
			});
		}
		QStringList arguments{"-gmx", "+maxplayers", "1", "+map", Q(name)};
		if (background)
			arguments << "-gmx_background" << "-noaddons" << "-noworkshop" << "-nosound";
		const bool started = QProcess::startDetached(game_ + "/" + Program, arguments, game_);
		End(started ? QString() : QString("%1 doesn't start").arg(Program));
	}

	void GamePlayer::End(const QString& error)
	{
		busy_ = false;
		second_->stop();
		std::error_code left;
		fs::remove_all(folder_, left);
		folder_.clear();
		changed();
		if (!error.isEmpty())
			failed(error);
	}

	bool GamePlayer::GameRuns() const
	{
#ifdef Q_OS_WIN
		return !GameProcesses().empty();
#else
		return false;
#endif
	}

	void GamePlayer::Tell(const QString& lines, std::function<void(bool)> then)
	{
		// GMX reads it between two frames and removes it (client/frame_requests.h)
		const auto request = Whole(game_) / "bin/win64/gmx_command.request";
		auto written = request;
		written += ".new";
		std::ofstream(written) << lines.toStdString() << "\n";
		std::error_code error;
		fs::rename(written, request, error);
		if (error)
			return then(false);
		auto* look = new QTimer(this);
		connect(look, &QTimer::timeout, this, [this, look, request, then = std::move(then), left = 60]() mutable {
			std::error_code none;
			const bool taken = !fs::exists(request, none);
			if (!taken && busy_ && --left > 0)
				return;
			if (!taken)
				fs::remove(request, none);
			look->stop();
			look->deleteLater();
			if (busy_)
				then(taken);
		});
		look->start(100);
	}

	void GamePlayer::ShowGame() const
	{
#ifdef Q_OS_WIN
		if (background)
			return;
		const auto processes = GameProcesses();
		EnumWindows(
			[](HWND window, LPARAM given) -> BOOL {
				DWORD process = 0;
				GetWindowThreadProcessId(window, &process);
				wchar_t name[32] = {};
				GetClassNameW(window, name, 32);
				if (!std::ranges::contains(*reinterpret_cast<const std::vector<DWORD>*>(given), process) || std::wstring_view(name) != L"Valve001")
					return TRUE;
				if (IsIconic(window))
					ShowWindow(window, SW_RESTORE);
				SetForegroundWindow(window);
				return FALSE;
			},
			reinterpret_cast<LPARAM>(&processes));
#endif
	}
}

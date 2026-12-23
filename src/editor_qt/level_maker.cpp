#include "editor_qt/level_maker.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTimer>

#include <utility>

namespace gmx::editor
{
	std::unique_ptr<LevelMaker> LevelMaker::Make(Editor& editor, const QString& game)
	{
		const auto program = QCoreApplication::applicationDirPath() + "/gmxbsp.exe";
		return QFile::exists(program) ? std::unique_ptr<LevelMaker>(new LevelMaker(editor, game, program)) : nullptr;
	}

	LevelMaker::LevelMaker(Editor& editor, const QString& game, const QString& program)
		: editor_(editor), game_(game), program_(program), wait_(new QTimer(this)), process_(new QProcess(this))
	{
		// what editors that stopped left
		const auto all = QDir(QDir::tempPath() + "/gmx_editor");
		for (const auto& name : all.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
		{
			QDir left(all.filePath(name));
			if (left.remove("open") || !left.exists("open"))
				left.removeRecursively();
		}
		const auto folder = all.filePath(QString::number(QCoreApplication::applicationPid()));
		QDir().mkpath(folder);
		folder_ = std::filesystem::path(folder.toStdU16String());
		// stays open, so another editor can't remove it
		auto* open = new QFile(folder + "/open", this);
		(void)open->open(QIODevice::WriteOnly);

		wait_->setSingleShot(true);
		connect(wait_, &QTimer::timeout, this, [this] { Start(); });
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
		connect(process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) { Finish(status == QProcess::NormalExit && code == 0); });
		connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart)
				Finish(false);
		});
	}

	LevelMaker::~LevelMaker()
	{
		process_->disconnect(this);
		process_->kill();
		process_->waitForFinished(2000);
		if (saving_.valid())
			saving_.wait();
	}

	bool LevelMaker::Want()
	{
		if (editor_.ObjectCount() > MostObjects)
		{
			wait_->stop();
			again_ = false;
			return false;
		}
		// after the last of several quick changes, but a long drag is seen on its way
		if (busy_)
			again_ = true;
		else if (!wait_->isActive())
			wait_->start(120);
		return true;
	}

	void LevelMaker::Start()
	{
		busy_ = true;
		again_ = false;
		if (!copy_)
			copy_ = std::make_unique<MapFile>(folder_ / "map.gmxmap");
		objects_ = editor_.Map().Objects();
		// only what changed is written
		saving_ = std::async(std::launch::async, [this, objects = objects_, settings = editor_.File() ? editor_.File()->Settings() : Section()] {
			const auto saved = copy_->Save(objects, settings);
			QMetaObject::invokeMethod(this, [this, error = saved ? QString() : QString::fromStdString(saved.error())] {
				if (error.isEmpty())
					return Compile();
				copy_.reset();
				busy_ = false;
				failed(error);
			}, Qt::QueuedConnection);
		});
	}

	void LevelMaker::Compile()
	{
		// another name each time: what's packed in a map has its name in it, and the game's renderer keeps what it has loaded
		const auto file = folder_ / ("view" + std::to_string(++count_) + ".bsp");
		auto path = [](const std::filesystem::path& from) { return QString::fromStdU16String(from.u16string()); };
		process_->setArguments({"-game", game_ + "/garrysmod", "-gmxfast", "-gmxnomeshes", "-out", path(file), path(folder_ / "map.gmxmap")});
		process_->start();
	}

	void LevelMaker::Finish(bool right)
	{
		busy_ = false;
		const auto said = QString::fromLocal8Bit(process_->readAll()).split('\n', Qt::SkipEmptyParts);
		const auto name = "view" + std::to_string(count_);
		for (const char* left : {".log", ".lin"})
		{
			std::error_code error;
			std::filesystem::remove(folder_ / (name + left), error);
		}
		if (right)
			made(folder_ / (name + ".bsp"));
		else
			failed(said.empty() ? process_->errorString() : said.last().trimmed());
		if (again_)
			wait_->start(0);
	}
}

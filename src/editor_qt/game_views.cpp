#include "editor_qt/game_views.h"

#include "editor_view/view_api.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLibrary>
#include <QRegularExpression>
#include <QSettings>
#include <QWindow>

#include <utility>

namespace gmx::editor
{
	namespace
	{
		void Copy(const math::Vector3d& from, double (&to)[3])
		{
			for (std::size_t i = 0; i < 3; ++i)
				to[i] = from[i];
		}

		std::vector<editor_view::Line> LinesOf(const std::vector<ShapeLine>& lines)
		{
			std::vector<editor_view::Line> out(lines.size());
			for (std::size_t i = 0; i < lines.size(); ++i)
			{
				Copy(lines[i].from, out[i].from);
				Copy(lines[i].to, out[i].to);
				out[i].color = lines[i].color;
				out[i].width = lines[i].width;
			}
			return out;
		}

		class GamePicture final : public ViewPicture
		{
		public:
			GamePicture(editor_view::Renderer& renderer, std::shared_ptr<bool> level) : renderer_(renderer), level_(std::move(level)) {}
			~GamePicture() override
			{
				if (window_)
					renderer_.RemoveView(window_);
			}

			bool HasLevel() const override { return *level_; }

			bool Draw(const ViewFrame& frame) override
			{
				if (frame.width < 1 || frame.height < 1)
					return false;
				// Qt can make a widget's window again
				if (window_ != frame.window)
				{
					if (window_)
						renderer_.RemoveView(window_);
					window_ = frame.window;
					renderer_.AddView(window_);
				}
				const auto& camera = frame.camera;
				const auto& shapes = *frame.shapes;
				editor_view::Frame out{};
				out.width = frame.width;
				out.height = frame.height;
				out.pitch = camera.pitch;
				out.yaw = camera.yaw;
				out.fov = camera.fov;
				if (camera.orthographic)
				{
					// from far behind it on, or from where it's cut
					constexpr double Behind = 400000.0;
					Copy(camera.target, out.eye);
					out.halfHeight = camera.UnitsPerPixel(frame.height) * frame.height * 0.5;
					out.nearest = camera.cut.value_or(-Behind);
				}
				else
				{
					Copy(camera.Position(), out.eye);
					out.nearest = 3.0;
				}
				constexpr editor_view::Look looks[] = {editor_view::Look::Lines, editor_view::Look::Clay, editor_view::Look::Textured, editor_view::Look::Lit};
				out.look = shapes.level ? looks[static_cast<int>(*shapes.level)] : editor_view::Look::None;
				out.plain = shapes.plain;
				out.back = shapes.back;
				std::vector<editor_view::Triangle> triangles(shapes.triangles.size());
				for (std::size_t i = 0; i < triangles.size(); ++i)
				{
					for (int corner = 0; corner < 3; ++corner)
						Copy(shapes.triangles[i].corners[corner], triangles[i].corners[corner]);
					triangles[i].color = shapes.triangles[i].color;
				}
				const auto lines = LinesOf(shapes.lines), over = LinesOf(shapes.over);
				out.triangles = triangles.data();
				out.triangleCount = static_cast<int>(triangles.size());
				out.lines = lines.data();
				out.lineCount = static_cast<int>(lines.size());
				out.linesOver = over.data();
				out.lineOverCount = static_cast<int>(over.size());
				out.overlay = frame.overlay;
				out.overlayVersion = frame.overlayVersion;
				out.picture = frame.picture;
				renderer_.Draw(window_, out);
				return renderer_.Loading();
			}

		private:
			editor_view::Renderer& renderer_;
			std::shared_ptr<bool> level_;
			void* window_ = nullptr;
		};
	}

	QString GameViews::FindGame()
	{
		const auto steam = QSettings("HKEY_CURRENT_USER\\Software\\Valve\\Steam", QSettings::NativeFormat).value("SteamPath").toString();
		if (steam.isEmpty())
			return {};
		QStringList libraries{steam};
		QFile list(steam + "/steamapps/libraryfolders.vdf");
		if (list.open(QIODevice::ReadOnly))
		{
			static const QRegularExpression path("\"path\"\\s+\"([^\"]*)\"");
			for (auto found = path.globalMatch(QString::fromUtf8(list.readAll())); found.hasNext();)
				libraries.push_back(found.next().captured(1).replace("\\\\", "/"));
		}
		for (const auto& library : libraries)
		{
			const auto game = library + "/steamapps/common/GarrysMod";
			if (QFile::exists(game + "/bin/win64/materialsystem.dll"))
				return game;
		}
		return {};
	}

	std::unique_ptr<GameViews> GameViews::Start(const QString& game, const QString& log, QString& error)
	{
		// the game's DLLs find each other there
		const auto folders = QDir::toNativeSeparators(QString("%1;%2/bin/win64;%2/garrysmod/bin/win64;").arg(QCoreApplication::applicationDirPath(), game));
		qputenv("PATH", folders.toLocal8Bit() + qgetenv("PATH"));
		QLibrary library(QCoreApplication::applicationDirPath() + "/gmx_editor_view");
		const auto get = reinterpret_cast<editor_view::GetRendererFn>(library.resolve(editor_view::GetRendererName));
		auto* renderer = get ? get(editor_view::Version) : nullptr;
		if (!renderer)
		{
			error = get ? QString("gmx_editor_view.dll is from another version") : library.errorString();
			return nullptr;
		}
		std::unique_ptr<GameViews> views(new GameViews(*renderer));
		if (!renderer->Start(reinterpret_cast<void*>(views->window_->winId()), game.toUtf8().constData(), log.toUtf8().constData()))
		{
			error = QString::fromUtf8(renderer->Error());
			return nullptr;
		}
		return views;
	}

	GameViews::GameViews(editor_view::Renderer& renderer) : renderer_(renderer), window_(std::make_unique<QWindow>()), level_(std::make_shared<bool>(false))
	{
		window_->setSurfaceType(QSurface::VulkanSurface);
		window_->resize(64, 64);
		window_->create();
	}

	GameViews::~GameViews() = default;

	std::unique_ptr<ViewPicture> GameViews::Make()
	{
		return std::make_unique<GamePicture>(renderer_, level_);
	}

	void GameViews::SetLevel(const std::filesystem::path& file)
	{
		*level_ = !file.empty();
		renderer_.LoadLevel(file.empty() ? nullptr : file.wstring().c_str());
	}
}

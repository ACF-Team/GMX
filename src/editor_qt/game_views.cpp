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
			explicit GamePicture(editor_view::Renderer& renderer) : renderer_(renderer) {}
			~GamePicture() override
			{
				if (window_)
					renderer_.RemoveView(window_);
			}

			bool HasLevel() const override { return renderer_.HasLevel(); }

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
				out.look = shapes.level || shapes.meshes ? looks[static_cast<int>(shapes.level.value_or(Shading::Lit))] : editor_view::Look::None;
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
				std::vector<editor_view::MarkLook> marks;
				for (const auto& each : shapes.marks)
					marks.push_back({each.layers, each.size, each.fade, each.over, each.nearer});
				out.marks = marks.data();
				out.markCount = static_cast<int>(marks.size());
				out.meshes = shapes.meshes;
				out.overlay = frame.overlay;
				out.overlayVersion = frame.overlayVersion;
				out.picture = frame.picture;
				renderer_.Draw(window_, out);
				return renderer_.Loading();
			}

		private:
			editor_view::Renderer& renderer_;
			void* window_ = nullptr;
		};
	}

	class GameViews::Target final : public MeshTarget
	{
	public:
		explicit Target(editor_view::Renderer& renderer) : renderer_(renderer) {}

		int MakePlace(const math::Matrix3x4d& matrix) override { return renderer_.MakePlace(Rows(matrix)); }
		void SetPlace(int place, const math::Matrix3x4d& matrix) override { renderer_.SetPlace(place, Rows(matrix)); }
		void FreePlace(int place) override { renderer_.FreePlace(place); }
		int MakeMesh(int place, const math::Vector3d& corner, const std::string& material, const SurfacePart& part) override
		{
			static_assert(sizeof(SurfaceVertex) == sizeof(editor_view::MeshVertex) && offsetof(SurfaceVertex, texel) == offsetof(editor_view::MeshVertex, texel) &&
				offsetof(SurfaceVertex, blend) == offsetof(editor_view::MeshVertex, blend));
			double at[3];
			Copy(corner, at);
			return renderer_.MakeMesh(place, at, material.c_str(), reinterpret_cast<const editor_view::MeshVertex*>(part.vertices.data()), static_cast<int>(part.vertices.size()),
				part.indices.data(), static_cast<int>(part.indices.size()));
		}
		void FreeMesh(int mesh) override { renderer_.FreeMesh(mesh); }
		int MakeMarks(int place, const math::Vector3d& corner, MarkKind kind, MarkLayer layer, std::span<const MeshMark> marks) override
		{
			static_assert(sizeof(MeshMark) == sizeof(editor_view::Mark));
			double at[3];
			Copy(corner, at);
			return renderer_.MakeMarks(place, at, static_cast<editor_view::MarkKind>(kind), static_cast<int>(layer), reinterpret_cast<const editor_view::Mark*>(marks.data()),
				static_cast<int>(marks.size()));
		}
		void FreeMarks(int marks) override { renderer_.FreeMarks(marks); }

		int MakeGround(int place, const math::Vector3d& corner, const math::Vector3d& start, const std::vector<std::string>& materials, const std::vector<int>& numbers, const SurfacePart& part) override
		{
			double at[3], from[3];
			Copy(corner, at);
			Copy(start, from);
			std::vector<const char*> names;
			for (const auto& material : materials)
				names.push_back(material.c_str());
			return renderer_.MakeGround(place, at, from, names.data(), numbers.data(), static_cast<int>(names.size()), reinterpret_cast<const editor_view::MeshVertex*>(part.vertices.data()),
				static_cast<int>(part.vertices.size()), part.indices.data(), static_cast<int>(part.indices.size()));
		}
		std::vector<std::uint8_t> LevelGround(const GroundPlace& ground) override
		{
			double start[3];
			Copy(ground.start, start);
			// a chunk is 32 cells or more
			std::vector<std::uint8_t> chunks((static_cast<std::size_t>(ground.pointsX) / 32 + 1) * (static_cast<std::size_t>(ground.pointsY) / 32 + 1));
			chunks.resize(static_cast<std::size_t>(renderer_.GroundChunks(start, ground.pointsX, ground.pointsY, chunks.data(), static_cast<int>(chunks.size()))));
			return chunks;
		}
		std::vector<float> LevelHeights(const GroundPlace& ground, int chunk) override
		{
			double start[3];
			Copy(ground.start, start);
			std::vector<float> heights(257 * 257);
			heights.resize(static_cast<std::size_t>(renderer_.GroundHeights(start, ground.pointsX, ground.pointsY, chunk, heights.data(), static_cast<int>(heights.size()))));
			return heights;
		}
		void HideGround(const GroundPlace& ground, std::span<const std::uint8_t> shown) override
		{
			double start[3];
			Copy(ground.start, start);
			renderer_.ShowGroundChunks(start, ground.pointsX, ground.pointsY, shown.data(), static_cast<int>(shown.size()));
		}

	private:
		static const double (&Rows(const math::Matrix3x4d& matrix))[12] { return *reinterpret_cast<const double(*)[12]>(matrix.m); }

		editor_view::Renderer& renderer_;
	};

	std::pair<int, int> GameViews::MaterialSize(const std::string& material)
	{
		const auto [found, added] = sizes_.try_emplace(material);
		if (added)
		{
			int size[2] = {};
			renderer_.MaterialSize(material.c_str(), size);
			found->second = {size[0], size[1]};
		}
		return found->second;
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

	GameViews::GameViews(editor_view::Renderer& renderer) : renderer_(renderer), window_(std::make_unique<QWindow>())
	{
		window_->setSurfaceType(QSurface::VulkanSurface);
		window_->resize(64, 64);
		window_->create();
		meshes_ = std::make_unique<Target>(renderer);
	}

	GameViews::~GameViews() = default;

	MeshTarget& GameViews::Meshes()
	{
		return *meshes_;
	}

	std::unique_ptr<ViewPicture> GameViews::Make()
	{
		return std::make_unique<GamePicture>(renderer_);
	}

	int GameViews::LevelNumber() const
	{
		return renderer_.LevelNumber();
	}

	void GameViews::SetEntities(const std::string& text)
	{
		renderer_.SetEntities(text.c_str());
	}

	void GameViews::SetLevel(const std::filesystem::path& file, bool ours)
	{
		renderer_.LoadLevel(file.empty() ? nullptr : file.wstring().c_str(), ours);
	}
}

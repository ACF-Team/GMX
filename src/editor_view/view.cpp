#include "editor_view/materials.h"
#include "editor_view/view_api.h"

#include "editor/files.h"
#include "editor/game_places.h"
#include "gmx/client/air.h"
#include "gmx/client/level_renderer.h"
#include "gmx/client/level_view.h"
#include "gmx/client/live_meshes.h"
#include "gmx/client/render_thread.h"
#include "gmx/level/level_file.h"
#include "gmx/log.h"
#include "gmx/world/heavens.h"
#include "gmx/world/keyvalue_text.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace gmx::editor_view
{
	namespace
	{
		using math::Vector3d;

		class Host final : public client::DrawHost
		{
		public:
			std::shared_ptr<const level::Level> level;
			std::optional<Vector3d> sun;
			world::Heavens heavens;
			/// The view being drawn shows shapes only
			bool plain = false;

			std::shared_ptr<const level::Level> Level() override { return level; }
			void* Materials() override { return MaterialSystem(); }
			void* HardwareConfig() override { return editor_view::HardwareConfig(); }
			IGmxShaderApi* ShaderApi() override { return static_cast<IGmxShaderApi*>(editor_view::ShaderApi()); }
			std::optional<std::vector<std::uint8_t>> ReadFile(const std::string& name) override
			{
				std::vector<std::uint8_t> bytes;
				if (!ReadGameFile(name, bytes))
					return std::nullopt;
				return bytes;
			}
			std::optional<Vector3d> EnvSun() override { return sun; }
			const world::Heavens& Heavens() override { return heavens; }
			int SunQuality() override { return plain ? 0 : DrawHost::SunQuality(); }
			float DetailDistance() override { return plain ? 0.0f : DrawHost::DetailDistance(); }
		};

		class Sink final : public LogSink
		{
		public:
			void Write(LogLevel, std::string_view line) override { WriteLog(std::string(line)); }
		};

		template <std::size_t N>
		void TakeNumbers(const world::KeyValues& entity, std::string_view key, float (&out)[N])
		{
			const auto text = entity.Get(key);
			const auto numbers = text ? world::NumbersIn(*text) : std::vector<double>();
			for (std::size_t i = 0; i < N && numbers.size() == N; ++i)
				out[i] = static_cast<float>(numbers[i]);
		}
		void TakeNumber(const world::KeyValues& entity, std::string_view key, float& out)
		{
			if (const auto number = entity.Number(key))
				out = static_cast<float>(*number);
		}

		struct Sky
		{
			std::string name;
			SkyPaint paint;
			std::optional<Vector3d> sun;
		};

		/// From the level's entities
		Sky SkyOf(const std::string& entities)
		{
			Sky sky;
			for (const auto& entity : world::ParseKeyValueBlocks(entities))
			{
				const auto classname = entity.Get("classname").value_or("");
				if (classname == "worldspawn")
					sky.name = entity.Get("skyname").value_or("");
				else if (classname == "env_sun" && !sky.sun)
				{
					const auto text = entity.Get("angles");
					const auto angles = text ? world::NumbersIn(*text) : std::vector<double>();
					const double pitch = entity.Number("pitch").value_or(angles.size() == 3 ? angles[0] : 0.0) * std::numbers::pi / 180.0;
					const double yaw = (angles.size() == 3 ? angles[1] : 0.0) * std::numbers::pi / 180.0;
					// the light goes down along them, the sun is the other way
					sky.sun = Vector3d{-std::cos(yaw) * std::cos(pitch), -std::sin(yaw) * std::cos(pitch), -std::sin(pitch)};
				}
				else if (classname == "env_skypaint")
				{
					auto& paint = sky.paint;
					TakeNumbers(entity, "topcolor", paint.top);
					TakeNumbers(entity, "bottomcolor", paint.bottom);
					TakeNumbers(entity, "duskcolor", paint.dusk);
					TakeNumbers(entity, "sunnormal", paint.sunNormal);
					TakeNumbers(entity, "suncolor", paint.sunColor);
					TakeNumber(entity, "duskscale", paint.duskScale);
					TakeNumber(entity, "duskintensity", paint.duskIntensity);
					TakeNumber(entity, "fadebias", paint.fadeBias);
					TakeNumber(entity, "hdrscale", paint.hdrScale);
					TakeNumber(entity, "sunsize", paint.sunSize);
					TakeNumber(entity, "starscale", paint.starScale);
					TakeNumber(entity, "starfade", paint.starFade);
					paint.stars = entity.Number("drawstars").value_or(1.0) != 0.0;
					paint.starLayers = static_cast<int>(entity.Number("starlayers").value_or(1.0));
					if (const auto texture = entity.Get("startexture"))
						paint.starTexture = *texture;
				}
			}
			if (sky.sun)
			{
				for (std::size_t i = 0; i < 3; ++i)
					sky.paint.sunNormal[i] = static_cast<float>((*sky.sun)[i]);
			}
			return sky;
		}

		/// Nothing but the light gmxbsp gives a map with these entities
		std::shared_ptr<const level::Level> LitLevel(const std::string& entities)
		{
			auto level = std::make_shared<level::Level>();
			for (const auto& entity : world::ParseKeyValueBlocks(entities))
			{
				if (entity.Get("classname") != "light_environment")
					continue;
				auto light = [&](std::string_view key) -> std::optional<std::array<float, 3>> {
					const auto text = entity.Get(key);
					const auto n = text ? world::NumbersIn(*text) : std::vector<double>();
					if (n.empty())
						return std::nullopt;
					std::array<float, 3> out{};
					for (std::size_t i = 0; i < 3; ++i)
						out[i] = static_cast<float>(std::pow(std::max(n[n.size() >= 3 ? i : 0], 0.0) / 255.0, 2.2) * (n.size() >= 4 ? n[3] / 255.0 : 1.0));
					return out;
				};
				const auto sun = light("_light").value_or(std::array<float, 3>{});
				const auto sky = light("_ambient").value_or(std::array{sun[0] * 0.5f, sun[1] * 0.5f, sun[2] * 0.5f});
				const auto star = world::SunOfMap(std::array{entity});
				constexpr int SkyLight = 3, SkyAmbient = 5;
				gmxmap::WorldLight added{};
				for (std::size_t i = 0; i < 3; ++i)
				{
					added.intensity[i] = sun[i];
					added.normal[i] = star ? static_cast<float>(-star->direction[i]) : i == 2 ? -1.0f : 0.0f;
				}
				added.type = SkyLight;
				level->light.worldLights.push_back(added);
				std::ranges::copy(sky, added.intensity);
				std::ranges::fill(added.normal, 0.0f);
				added.type = SkyAmbient;
				level->light.worldLights.push_back(added);
				break;
			}
			if (!level->light.worldLights.empty())
			{
				level->world.lighting = gmxmap::Realtime;
				level->light.live = true;
			}
			return level;
		}

		bool SameLight(const level::Level& a, const level::Level& b)
		{
			return std::ranges::equal(a.light.worldLights, b.light.worldLights, [](const gmxmap::WorldLight& x, const gmxmap::WorldLight& y) { return !std::memcmp(&x, &y, sizeof(x)); });
		}

		/// Lines and triangles into a camera's space
		class Shapes
		{
		public:
			Shapes(const client::LevelSpace& space, const Frame& frame) : space_(space), height_(frame.height), flat_(frame.halfHeight > 0.0)
			{
				for (std::size_t row = 0; row < 3; ++row)
					axes_[row] = {space.view[row * 4], space.view[row * 4 + 1], space.view[row * 4 + 2]};
				size_ = {1.0 / space.projection[0], 1.0 / space.projection[5]};
			}

			void Add(const Triangle& triangle)
			{
				for (const auto& corner : triangle.corners)
				{
					const auto at = Vector3d{corner[0], corner[1], corner[2]} - space_.frame;
					corners.push_back({{static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)}, triangle.color});
				}
			}

			/// A strip as wide as the line, facing the eye. nearer brings it before the surface it's on
			void Add(const Line& line, bool nearer)
			{
				auto a = Seen(line.from), b = Seen(line.to);
				if (!flat_)
				{
					// behind the eye
					const double da = -a.z - Near, db = -b.z - Near;
					if (da < 0.0 && db < 0.0)
						return;
					if (da < 0.0)
						a = a + (b - a) * (da / (da - db));
					else if (db < 0.0)
						b = b + (a - b) * (db / (db - da));
				}
				// across the picture
				const double ax = flat_ ? a.x : a.x / -a.z, ay = flat_ ? a.y : a.y / -a.z, bx = flat_ ? b.x : b.x / -b.z, by = flat_ ? b.y : b.y / -b.z;
				double sx = ay - by, sy = bx - ax;
				const double length = std::hypot(sx, sy);
				if (length <= 0.0)
					return;
				const double half = line.width * size_[1] / height_;
				sx *= half / length;
				sy *= half / length;
				const double wa = flat_ ? 1.0 : -a.z, wb = flat_ ? 1.0 : -b.z;
				const Vector3d sideA{sx * wa, sy * wa, 0.0}, sideB{sx * wb, sy * wb, 0.0};
				const Corner strip[4] = {Put(a - sideA, nearer, line.color), Put(a + sideA, nearer, line.color), Put(b + sideB, nearer, line.color), Put(b - sideB, nearer, line.color)};
				for (int i : {0, 1, 2, 0, 2, 3})
					corners.push_back(strip[i]);
			}

			std::vector<Corner> corners;

		private:
			static constexpr double Near = 1.0;

			/// Right, up and back from the eye
			Vector3d Seen(const double (&place)[3]) const
			{
				const auto at = Vector3d{place[0], place[1], place[2]} - space_.frame - space_.eye;
				return {Dot(at, axes_[0]), Dot(at, axes_[1]), Dot(at, axes_[2])};
			}

			Corner Put(Vector3d seen, bool nearer, Color color) const
			{
				if (nearer)
				{
					if (flat_)
						seen.z += size_[1] * 0.002;
					else
						seen = seen * 0.998;
				}
				const auto at = space_.eye + axes_[0] * seen.x + axes_[1] * seen.y + axes_[2] * seen.z;
				return {{static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)}, color};
			}

			const client::LevelSpace& space_;
			double height_;
			bool flat_;
			std::array<Vector3d, 3> axes_;
			/// Half the picture's width and height, one unit away
			std::array<double, 2> size_{};
		};

		void DrawShapes(const client::LevelSpace& space, const Frame& frame)
		{
			Shapes shapes(space, frame);
			for (int i = 0; i < frame.triangleCount; ++i)
				shapes.Add(frame.triangles[i]);
			DrawTriangles(shapes.corners, ColorPass::Solid);
			shapes.corners.clear();
			for (int i = 0; i < frame.lineCount; ++i)
				shapes.Add(frame.lines[i], true);
			DrawTriangles(shapes.corners, ColorPass::Lines);
			shapes.corners.clear();
			for (int i = 0; i < frame.lineOverCount; ++i)
				shapes.Add(frame.linesOver[i], false);
			DrawTriangles(shapes.corners, ColorPass::Over);
		}

		class LevelRenderer final : public Renderer
		{
		public:
			bool Start(void* window, const char* game, const char* log) override
			{
				std::vector<std::string> places;
				for (const auto& place : editor::PlacesOf(editor::PathOf(game)))
				{
					// a pack is named without its _dir
					auto path = place.path.string();
					if (place.kind == editor::GamePlace::Kind::Vpk)
						path.erase(path.size() - std::string_view("_dir.vpk").size(), std::string_view("_dir").size());
					if (place.kind != editor::GamePlace::Kind::Gma)
						places.push_back(std::move(path));
				}
				error_ = StartMaterials(window, places, log);
				if (!error_.empty())
					return false;
				Log::AddSink(std::make_unique<Sink>());
				if (const auto started = client::StartLevelViews(host_); !started)
				{
					error_ = started.error();
					return false;
				}
				host_.level = LitLevel("");
				workshop_ = std::async(std::launch::async, [game = std::string(game)] { AddWorkshopFiles(game); }).share();
				return true;
			}

			const char* Error() override { return error_.c_str(); }

			void LoadLevel(const wchar_t* file, bool ours) override
			{
				// one it's still reading is let go of when it's read
				const int load = ++load_;
				if (!file)
				{
					Take({});
					return;
				}
				loading_ = true;
				std::thread([this, load, ours, path = std::filesystem::path(file)]() mutable {
					// what it's made of can be in one of them
					workshop_.wait();
					// the game's file system doesn't follow links, and what a map packs has its name in it
					std::error_code error;
					if (auto real = std::filesystem::canonical(path, error); !error)
						path = std::move(real);
					auto level = level::LoadFile(path, level::CurrentLightRange());
					if (!level)
						Log::Error("{}: {}", path.string(), level.error());
					std::scoped_lock lock(mutex_);
					if (load != load_)
					{
						if (ours)
							spent_.push_back(path);
						return;
					}
					// one that never got drawn
					if (loaded_ && loaded_->ours)
						spent_.push_back(loaded_->file);
					loaded_ = Loaded{level ? *level : nullptr, path, ours};
				}).detach();
			}

			bool Loading() override
			{
				// its ground, light and shadows come in over some pictures
				constexpr auto Settles = std::chrono::seconds(4);
				return loading_ || std::chrono::steady_clock::now() - arrived_ < Settles || client::LevelStillComing();
			}
			bool HasLevel() override { return hasLevel_; }
			int LevelNumber() override { return number_; }

			int MakePlace(const double (&matrix)[12]) override { return client::MakeLivePlace(MatrixOf(matrix)); }
			void SetPlace(int place, const double (&matrix)[12]) override { client::SetLivePlace(place, MatrixOf(matrix)); }
			void FreePlace(int place) override { client::FreeLivePlace(place); }

			int MakeMesh(int place, const double (&corner)[3], const char* material, const MeshVertex* vertices, int vertexCount, const unsigned* indices, int indexCount) override
			{
				static_assert(sizeof(MeshVertex) == sizeof(client::LiveVertex) && offsetof(MeshVertex, texel) == offsetof(client::LiveVertex, texel) &&
					offsetof(MeshVertex, blend) == offsetof(client::LiveVertex, blend));
				return client::MakeLiveMesh(place, {corner[0], corner[1], corner[2]}, material,
					{reinterpret_cast<const client::LiveVertex*>(vertices), static_cast<std::size_t>(vertexCount)}, {indices, static_cast<std::size_t>(indexCount)});
			}
			void FreeMesh(int mesh) override { client::FreeLiveMesh(mesh); }

			int MakeGround(int place, const double (&corner)[3], const double (&start)[3], const char* const* materials, const int* slots, int count, const MeshVertex* vertices, int vertexCount,
				const unsigned* indices, int indexCount) override
			{
				const std::vector<std::string> names(materials, materials + count);
				client::LiveGround ground{{start[0], start[1], start[2]}, names, {slots, static_cast<std::size_t>(count)}, BlendMaterial(names)};
				return client::MakeLiveGround(place, {corner[0], corner[1], corner[2]}, ground, {reinterpret_cast<const client::LiveVertex*>(vertices), static_cast<std::size_t>(vertexCount)},
					{indices, static_cast<std::size_t>(indexCount)});
			}

			int GroundChunks(const double (&start)[3], int pointsX, int pointsY, unsigned char* chunks, int most) override
			{
				auto has = client::LevelGroundChunks({{start[0], start[1], start[2]}, pointsX, pointsY});
				// ours leave out what's drawn here instead. A whole map has none only where there's another over it
				if (!shown_.ours)
					std::ranges::fill(has, std::uint8_t{1});
				if (has.size() > static_cast<std::size_t>(most))
					return 0;
				std::ranges::copy(has, chunks);
				return static_cast<int>(has.size());
			}
			int GroundHeights(const double (&start)[3], int pointsX, int pointsY, int chunk, float* heights, int most) override
			{
				const auto has = client::LevelGroundHeights({{start[0], start[1], start[2]}, pointsX, pointsY}, chunk);
				if (has.size() > static_cast<std::size_t>(most))
					return 0;
				std::ranges::copy(has, heights);
				return static_cast<int>(has.size());
			}
			void ShowGroundChunks(const double (&start)[3], int pointsX, int pointsY, const unsigned char* chunks, int count) override
			{
				client::ShowLevelGround({{start[0], start[1], start[2]}, pointsX, pointsY}, {chunks, static_cast<std::size_t>(count)});
			}

			int MakeMarks(int place, const double (&corner)[3], MarkKind kind, int layer, const Mark* marks, int count) override
			{
				static_assert(sizeof(Mark) == sizeof(client::LiveMark));
				return client::MakeLiveMarks(place, {corner[0], corner[1], corner[2]}, static_cast<client::LiveMarkKind>(kind), layer,
					{reinterpret_cast<const client::LiveMark*>(marks), static_cast<std::size_t>(count)});
			}
			void FreeMarks(int marks) override { client::FreeLiveMarks(marks); }

			void SetEntities(const char* text) override
			{
				entities_ = text ? std::optional<std::string>(text) : std::nullopt;
				TakeEntities();
			}

			void MaterialSize(const char* material, int (&size)[2]) override { editor_view::MaterialSize(material, size); }

			void AddView(void* window) override
			{
				AddWindow(window);
				views_[window];
			}

			void RemoveView(void* window) override
			{
				views_.erase(window);
				RemoveWindow(window);
			}

			void Draw(void* window, const Frame& frame) override
			{
				TakeLoaded();
				client::UpdateLevelRenderer();
				number_ = taken_;
				BeginPicture(window, frame.width, frame.height, frame.back);
				client::LevelCamera camera;
				camera.eye = {frame.eye[0], frame.eye[1], frame.eye[2]};
				camera.angles = {frame.pitch, frame.yaw, 0.0};
				camera.aspect = static_cast<double>(frame.width) / frame.height;
				camera.fov = std::atan(std::tan(frame.fov * std::numbers::pi / 360.0) * camera.aspect) * 360.0 / std::numbers::pi;
				camera.halfHeight = frame.halfHeight;
				camera.zNear = frame.nearest;
				// as far as the game sees, from high up there's no less
				if (client::HasAir())
					camera.zFar = 1 << 30;
				// depths near enough each other for clay's light
				if (frame.halfHeight > 0.0 && frame.look == Look::Clay)
				{
					const double reach = std::clamp(frame.halfHeight * 256.0, 65536.0, 400000.0);
					camera.zNear = std::max(camera.zNear, -reach);
					camera.zFar = reach;
				}
				auto over = [&](const client::LevelSpace& space) {
					for (int i = 0; i < frame.markCount; ++i)
					{
						const auto& marks = frame.marks[i];
						client::DrawLiveMarks(space, {marks.layers, marks.size, marks.fade, marks.over, marks.nearer});
					}
					DrawShapes(space, frame);
				};
				client::ShowLiveMeshes(frame.meshes);
				const auto space = client::SpaceOf(camera);
				if (frame.look != Look::None && host_.level)
				{
					const bool plain = frame.look == Look::Lines || frame.look == Look::Clay;
					if (!plain && frame.halfHeight <= 0.0 && !sky_.name.empty() && !client::HasAir())
						DrawSky(sky_.name, sky_.paint, Rows(space.view), Rows(space.projection));
					auto& view = views_[window];
					if (!view)
						view = std::make_unique<client::LevelView>();
					if (plain)
						SetPlain(frame, camera, space);
					host_.plain = plain;
					view->Draw(camera, [&](const client::LevelSpace& drawn) {
						if (plain)
							client::QueueOnRenderThread([this] { host_.ShaderApi()->SetPlainLook(nullptr); });
						over(drawn);
					});
				}
				else
				{
					PushSpace(Rows(space.view), Rows(space.projection));
					over(space);
					PopSpace();
				}
				if (frame.overlay)
					DrawOverlay(window, frame.overlay, frame.width, frame.height, frame.overlayVersion);
				EndPicture(window, frame.width, frame.height, frame.picture);
			}

		private:
			struct Loaded
			{
				std::shared_ptr<const level::Level> level;
				std::filesystem::path file;
				bool ours = false;
			};

			static math::Matrix3x4d MatrixOf(const double (&rows)[12])
			{
				math::Matrix3x4d matrix;
				for (int i = 0; i < 12; ++i)
					matrix.m[i / 4][i % 4] = rows[i];
				return matrix;
			}

			static const double (&Rows(const client::LevelMatrix& matrix))[16] { return *reinterpret_cast<const double(*)[16]>(matrix.data()); }

			void SetPlain(const Frame& frame, const client::LevelCamera& camera, const client::LevelSpace& space)
			{
				GmxPlainLook look{};
				look.lines = frame.look == Look::Lines;
				for (int i = 0; i < 3; ++i)
					look.color[i] = static_cast<float>((frame.plain >> (16 - i * 8)) & 255) / 255.0f;
				look.color[3] = 1.0f;
				look.halfSize[0] = static_cast<float>(1.0 / space.projection[0]);
				look.halfSize[1] = static_cast<float>(1.0 / space.projection[5]);
				look.range = frame.halfHeight > 0.0 ? static_cast<float>(camera.zFar - camera.zNear) : 0.0f;
				client::QueueOnRenderThread([this, look] { host_.ShaderApi()->SetPlainLook(&look); });
			}

			void TakeLoaded()
			{
				std::optional<Loaded> loaded;
				{
					std::scoped_lock lock(mutex_);
					loaded = std::exchange(loaded_, std::nullopt);
				}
				if (loaded)
					Take(std::move(*loaded));
			}

			void TakeEntities()
			{
				const auto& text = entities_ ? *entities_ : host_.level->entities;
				if (!hasLevel_)
				{
					// lit from the start, not only once it's compiled
					auto level = LitLevel(text);
					if (!SameLight(*level, *host_.level))
						host_.level = std::move(level);
				}
				sky_ = SkyOf(text);
				// the map's own settings aren't among them
				if (sky_.name.empty() && entities_)
					sky_.name = SkyOf(host_.level->entities).name;
				host_.sun = sky_.sun;
				// its day stands still
				host_.heavens = world::MapHeavens(world::ParseKeyValueBlocks(text), 0.0);
			}

			void Take(Loaded next)
			{
				loading_ = false;
				arrived_ = std::chrono::steady_clock::now();
				if (!shown_.file.empty())
					RemoveFiles(shown_.file.string());
				// what's packed in the map
				if (next.level)
					AddFiles(next.file.string());
				hasLevel_ = next.level != nullptr;
				++taken_;
				// meshes are drawn without one too
				host_.level = next.level ? next.level : LitLevel("");
				for (const auto& body : host_.level->liquidBodies)
				{
					for (const auto material : {body.material, body.under})
					{
						if (material >= 0)
							MakeWaterCheap(host_.level->MaterialName(static_cast<std::uint32_t>(material)));
					}
				}
				TakeEntities();
				std::scoped_lock lock(mutex_);
				if (shown_.ours)
					spent_.push_back(shown_.file);
				shown_ = std::move(next);
				// one is still read for as long as anything has its level
				std::erase_if(spent_, [](const std::filesystem::path& file) {
					std::error_code error;
					std::filesystem::remove(file, error);
					return !error;
				});
			}

			std::string error_;
			std::optional<std::string> entities_;
			Host host_;
			Sky sky_;
			std::map<void*, std::unique_ptr<client::LevelView>> views_;
			std::shared_future<void> workshop_;
			bool hasLevel_ = false;
			int number_ = 0;
			/// One more with each level, and the one the pictures have
			int taken_ = 0;
			std::atomic<int> load_ = 0;
			std::atomic<bool> loading_ = false;
			std::chrono::steady_clock::time_point arrived_;
			std::mutex mutex_;
			std::optional<Loaded> loaded_;
			Loaded shown_;
			/// Ours, to be removed
			std::vector<std::filesystem::path> spent_;
		};
	}
}

extern "C" __declspec(dllexport) gmx::editor_view::Renderer* GmxEditorRenderer(int version)
{
	// lives as long as the program: it may still be reading a level when that ends
	static auto* const renderer = new gmx::editor_view::LevelRenderer();
	return version == gmx::editor_view::Version ? renderer : nullptr;
}

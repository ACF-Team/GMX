#include "gmx/vphysics/level_physics.h"

#include "gmx/engine/double_queries.h"
#include "gmx/engine/game_files.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/memory/code.h"
#include "gmx/platform/process.h"
#include "gmx/vphysics/client_world.h"
#include "gmx/vphysics/collide_maker.h"
#include "gmx/vphysics/constraint_frames.h"
#include "gmx/vphysics/ivp.h"
#include "gmx/vphysics/ivp_sites.h"
#include "gmx/vphysics/level_physics_sites.h"
#include "gmx/vphysics/liquid_fluids.h"
#include "gmx/vphysics/shadow_sites.h"
#include "gmx/vphysics/physics_object_double.h"
#include "gmx/vphysics/placement_cells.h"
#include "gmx/vphysics/polysoup.h"
#include "gmx/vphysics/static_objects.h"
#include "gmx/vphysics/vphysics_patch.h"
#include "gmx/world/vmt.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <chrono>
#include <cmath>
#include <deque>
#include <format>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <memory>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <type_traits>
#include <vector>

namespace gmx::vphysics
{
	namespace
	{
		/// How far under a sea a heightmap chunk's top is when its physics is coarse
		constexpr double DeepSeaFloor = 512.0;
		/// fluid_t: index, surfaceprop[512], then fluidparams_t from its surface plane on, 8-byte aligned
		constexpr std::size_t FluidSize = 0x400;

		/// sites:: interface slots and layouts, read once
		struct Slots
		{
			int convexFromVerts = 0;
			int convertConvexToCollide = 0;
			int traceBox = 0;
			int vcollideLoad = 0;
			int vcollideUnload = 0;
			std::ptrdiff_t collideSolids = 0;
			std::ptrdiff_t collideKeyValues = 0;
			int isCollisionModelUsed = 0;
			int getPerformanceSettings = 0;
			int setPerformanceSettings = 0;
			int blockName = 0;
			int finished = 0;
			int parseFluid = 0;
			int skipBlock = 0;
			std::ptrdiff_t fluidParams = 0;
		};

		/// Null, with the reason logged once, where this build's aren't known. Everything below the entry points runs only
		/// once they have them
		const Slots* KnownSlots()
		{
			static const std::optional<Slots> known = []() -> std::optional<Slots> {
				std::optional<std::string> error;
				auto get = [&](const auto& value) {
					auto got = value.Get();
					if (!got && !error)
						error = got.error();
					return got ? *got : std::remove_cvref_t<decltype(*got)>{};
				};
				Slots slots{
					.convexFromVerts = get(sites::ConvexFromVertsSlot),
					.convertConvexToCollide = get(sites::ConvertConvexToCollideSlot),
					.traceBox = get(sites::TraceBoxSlot),
					.vcollideLoad = get(sites::VCollideLoadSlot),
					.vcollideUnload = get(sites::VCollideUnloadSlot),
					.collideSolids = get(sites::CollideSolids),
					.collideKeyValues = get(sites::CollideKeyValues),
					.isCollisionModelUsed = get(sites::IsCollisionModelUsedSlot),
					.getPerformanceSettings = get(sites::GetPerformanceSettingsSlot),
					.setPerformanceSettings = get(sites::SetPerformanceSettingsSlot),
					.blockName = get(sites::BlockNameSlot),
					.finished = get(sites::FinishedSlot),
					.parseFluid = get(sites::ParseFluidSlot),
					.skipBlock = get(sites::SkipBlockSlot),
					.fluidParams = get(sites::FluidParams),
				};
				if (error)
				{
					Log::Error("level physics: {}", *error);
					return std::nullopt;
				}
				return slots;
			}();
			return known ? &*known : nullptr;
		}

		/// A tile's colliding meshes are made into objects by the squares this wide their middles are in
		constexpr double MeshPiece = 2048.0;

		/// A sea's physics is cut into boxes this wide at most, a stock map's extent
		constexpr double SeaPiece = 32768.0;
		constexpr int MaxSeaBoxes = 65536;
		/// And a river's into pieces this wide, each with a plane of its own
		constexpr double RiverPiece = 1024.0;

		/// A sweep cell's triangles become placements a square this wide at a time as something comes near, a quarter of that
		/// where there are more than SweepSquareTriangles, down to SweepSquareLeast: each is made in a few milliseconds
		constexpr double SweepSquare = 4096.0;
		constexpr double SweepSquareLeast = 1024.0;
		constexpr std::size_t SweepSquareTriangles = 1000;
		/// Nothing is made for players and objects all this far over it
		constexpr double HighOver = 8192.0;
		/// Sweep cells being cut into squares at once
		constexpr std::size_t SweepJobs = 3;

		/// Solid instances become placements a square this wide at a time, as something comes near
		constexpr double InstancePiece = 32768.0;

		using GetCallbackFlagsFn = unsigned short (*)(void* object);
		using SetCallbackFlagsFn = void (*)(void* object, unsigned short flags);
		using SetContentsFn = void (*)(void* object, unsigned int contents);
		using IsCollisionModelUsedFn = bool (*)(void* environment, void* collide);

		/// How near the player a client keeps the map's objects, on either axis, and how far the player goes before they're placed again
		constexpr double ClientReach = 65536.0;
		constexpr double ClientReplace = 8192.0;
		/// How long a frame spends placing them again, one at least
		constexpr auto ClientPlaceTime = std::chrono::milliseconds(2);
		/// How often the client's moving objects are looked at for any out of reach
		constexpr auto ClientSleepCheck = std::chrono::seconds(1);

		/// The map's objects are made around players and awake objects, in square cells this wide: those
		/// within ReachCells of theirs, a few a tick, and lets go of those past KeepCells
		constexpr double CellSize = 4096.0;
		constexpr int ReachCells = 4;
		constexpr int KeepCells = 6;
		/// Before each step, what an awake object can reach in it is made at once if it isn't yet: its radius, twice what
		/// its speed carries it, and GuardMargin. GuardReach where its size and speed can't be read, at most MaxGuardReach
		constexpr double GuardMargin = 128.0;
		constexpr double GuardReach = 4096.0;
		constexpr double MaxGuardReach = 65536.0;
		constexpr auto ServerPlaceTime = std::chrono::milliseconds(2);
		/// About how much collision a server keeps for objects it let go, in triangles. The longest let go is freed first
		constexpr std::size_t IdleBudget = 1'000'000;
		/// The environment's delete queue may still have an object let go this recently
		constexpr auto IdleAtLeast = std::chrono::seconds(2);
		constexpr int FreesPerFrame = 32;
		/// Pending placements the workers haven't made yet that a frame looks past for ones it can place
		constexpr std::size_t MostWaiting = 256;
		/// How far into DestroyObject sites::SilentDelete is looked for
		constexpr std::size_t DestroyObjectReach = 0x100;

		using Clock = std::chrono::steady_clock;

		/// A static object of the map's, made while it's in reach
		struct Placement
		{
			/// An instance's collide, its shapes' own
			void* shape = nullptr;
			/// Any other's
			CollideMaker::Handle made;
			/// Makes one when it's placed without: the first time, and after it was let go
			CollideMaker::Make make;
			/// Where make can run on a worker: what it makes one of, the same for the server and the client
			std::optional<CollideKey> key;
			/// There's nothing to place, or vphysics didn't make its object
			bool nothing = false;
			/// Its collide's, while it's idle
			std::size_t cost = 0;
			int surface = 0;
			/// Without, it keeps vphysics' own, as the engine leaves a world fluid's
			std::optional<unsigned> contents;
			math::Vector3d corner;
			math::Vector3f turned;
			const char* name = "";
			/// Its extent on x and y, in the world
			double min[2]{};
			double max[2]{};
			/// On z, where it's known
			double low = -1e300;
			double high = 1e300;
			/// A liquid's: where its surface is, normal . place = distance, and Level::liquidBodies'
			struct Liquid
			{
				math::Vector3d normal;
				double distance;
				std::uint32_t contents, body;
			};
			std::optional<Liquid> liquid;
			void* object = nullptr;
			void* fluid = nullptr;
			/// The cells it's in
			CellRange cells;
			/// When the server let it go, keeping its collide
			std::optional<Clock::time_point> idleSince;
		};

		/// A liquid stays once it's made: vphysics tells the game what floated in it left with its fluid controller already gone
		bool Releasable(const Placement& placement)
		{
			return placement.object && !placement.liquid;
		}

		/// Placed, or with nothing to place
		bool Done(const Placement& placement)
		{
			return placement.object || placement.nothing;
		}

		std::int32_t CellIndex(double coordinate)
		{
			return static_cast<std::int32_t>(std::clamp(std::floor(coordinate / CellSize), -1073741824.0, 1073741823.0));
		}

		/// CPhysicsObject's silent delete flag (sites::SilentDelete)
		struct SilentFlag
		{
			std::ptrdiff_t offset = 0;
			std::uint8_t bit = 0;
		};

		/// An instance's collide, its shapes kept until the environment's dead objects no longer use it
		struct Retired
		{
			void* collide = nullptr;
			std::shared_ptr<const InstanceShapes> shapes;
		};

		/// Some of a sweep cell's triangles: those of a surface whose middles are in a square of its own, from its corner
		struct SweepPiece
		{
			int surface = 0;
			double size = 0.0;
			int x = 0;
			int y = 0;
			/// In the world
			partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};

			bool Has(const Vector3f& a, const Vector3f& b, const Vector3f& c) const
			{
				return static_cast<int>(std::floor((a.x + b.x + c.x) / 3.0 / size)) == x && static_cast<int>(std::floor((a.y + b.y + c.y) / 3.0 / size)) == y;
			}
		};

		/// A cell something is over, and how high that is in HighOver / 2 steps
		struct Centre
		{
			CellKey cell;
			std::int32_t height = 0;
			auto operator<=>(const Centre&) const = default;
		};

		struct State
		{
			/// The client's, else the server's
			bool client = false;
			void* environment = nullptr;
			void* worldEntity = nullptr;
			std::shared_ptr<const level::Level> level;
			std::shared_ptr<const InstanceShapes> shapes;
			std::vector<Placement> placements;
			std::vector<Retired> retired;
			/// The seas' water, made a SeaPiece square at a time as something comes near (SeasAround): each sea cut to
			/// around what the map has, and the squares made of each so far
			std::vector<liquid::Area> seas;
			std::set<std::tuple<std::size_t, std::int64_t, std::int64_t>> seaPieces;
			/// The same of the rivers
			std::set<std::tuple<const liquid::Surface*, std::int64_t, std::int64_t>> riverPieces;
			std::shared_ptr<LiquidFluids> fluids;
			/// liquid::Moves' EmptyChanges its fluids are as of
			std::uint32_t emptyChanges = 0;
			/// Its Changes when what sleeps in its liquids was last looked at, how each stood then, and when
			std::uint32_t moveChanges = 0;
			std::vector<double> rises;
			std::chrono::steady_clock::time_point movesLooked;
			int waterSurface = 0;
			/// The InstancePiece squares whose solid instances are placements
			std::set<std::pair<std::int64_t, std::int64_t>> instancePieces;
			/// The player's place they were last placed for
			std::optional<math::Vector3d> placedAround;
			bool placed = false;
			/// Placements still to make or let go for that place, the next at the back
			std::vector<std::size_t> pending;
			/// The workers have pending as it is
			bool asked = false;
			std::chrono::steady_clock::time_point sleepChecked;

			/// Unless -gmx_all_collision: placed around players (a client's own) and awake objects, by cell
			bool aroundActivity = false;
			const SilentFlag* silent = nullptr;
			PlacementCells cells;
			/// Cells to place, by how many cells from the nearest player or awake object they are
			std::unordered_map<CellKey, int, CellHash> wanted;
			/// How many placements there were when wanted was made: a sea's squares are added as something nears them
			std::size_t wantedOf = 0;
			/// Cells whose placements stay
			std::unordered_set<CellKey, CellHash> kept;
			/// The players' and awake objects' cells they're for
			std::vector<Centre> centres;
			/// By wanted cell, how low the lowest of those it's for is
			std::unordered_map<CellKey, double, CellHash> lowest;
			/// Placements that are wanted but for being too far down
			std::vector<std::size_t> below;
			/// The sweep cells by the cells they're in, those cut into placements, and those being
			PlacementCells sweepCells;
			std::unordered_set<std::uint32_t> sweepsCut;
			std::map<std::uint32_t, std::future<std::vector<SweepPiece>>> sweepsCutting;
			/// To cut, the next at the back
			std::vector<std::uint32_t> sweepsQueued;
			/// Placements to let go, before pending is placed
			std::vector<std::size_t> going;
			/// Cells placed at once before a step
			std::vector<CellKey> forced;
			/// Placements let go with their collides kept, the first let go first
			std::deque<std::size_t> idle;
			std::size_t idleCost = 0;
			std::vector<void*> active;
		};

		/// One per environment: the game's own server has its own beside its client's. Never destroyed: vphysics may be
		/// unloaded by then
		State& Current(bool client)
		{
			static auto* states = new State[2]{State{.client = false}, State{.client = true}};
			return states[client ? 1 : 0];
		}

		std::atomic<void* const*> clientEnvironmentGlobal = nullptr;

		/// Null until a GMX map needs it. Never deleted: its threads can't be joined while the game's DLLs unload
		CollideMaker* maker = nullptr;

		void StartMaker(std::size_t workers)
		{
			auto* collision = PhysicsInterfaces().collision;
			// vphysics keeps a template from its first triangle (polysoup.h), before there's a worker
			{
				Polysoup soup(collision);
				soup.Add({0.0f, 0.0f, 0.0f}, {0.0f, 64.0f, 0.0f}, {64.0f, 0.0f, 0.0f});
			}
			CollideMaker::Host host;
			host.used = [](void* collide) {
				auto* physics = PhysicsInterfaces().physics;
				for (int i = 0;; ++i)
				{
					auto* environment = Virtual<GetEnvironmentFn>(physics, PhysicsSlots().getActiveEnvironmentByIndex)(physics, i);
					if (!environment)
						return false;
					if (Virtual<IsCollisionModelUsedFn>(environment, KnownSlots()->isCollisionModelUsed)(environment, collide))
						return true;
				}
			};
			host.destroy = [collision](void* collide) { Virtual<void (*)(void*, void*)>(collision, PhysicsSlots().destroyCollide)(collision, collide); };
			maker = new CollideMaker(std::move(host), workers);
		}

		CollideMaker& Maker()
		{
			if (!maker)
				StartMaker(platform::HasLaunchOption(AllCollisionOption) ? 0 : CollisionThreads(platform::LaunchOptionValue(CollisionThreadsOption)));
			return *maker;
		}

		std::size_t SideOf(const State& state)
		{
			return state.client ? 1 : 0;
		}

		/// IPhysicsFluidController::GetSurfacePlane(Vector* normal, float* dist)
		using GetSurfacePlaneFn = void (*)(void* fluid, float* normal, float* dist);
		constexpr int GetSurfacePlaneSlot = 3;

		/// The client's seas' fluids, whose surface planes go back relative to the client frame
		struct ClientFluids
		{
			std::mutex mutex;
			std::unordered_set<const void*> fluids;
			std::optional<Detour> detour;
			GetSurfacePlaneFn original = nullptr;
			bool tried = false;
		};

		ClientFluids& Fluids()
		{
			static ClientFluids fluids;
			return fluids;
		}

		void GetSurfacePlaneHook(void* fluid, float* normal, float* dist)
		{
			auto& fluids = Fluids();
			fluids.original(fluid, normal, dist);
			auto frame = ClientWorldFrame();
			if (!frame || !normal || !dist)
				return;
			{
				std::scoped_lock lock(fluids.mutex);
				if (!fluids.fluids.contains(fluid))
					return;
			}
			*dist = static_cast<float>(*dist - (normal[0] * frame->x + normal[1] * frame->y + normal[2] * frame->z));
		}

		/// A client's liquid's fluid. The first hooks GetSurfacePlane if the slot gives its plane
		void AddClientFluid(void* fluid, const Placement::Liquid& its)
		{
			auto& fluids = Fluids();
			std::scoped_lock lock(fluids.mutex);
			fluids.fluids.insert(fluid);
			if (fluids.tried)
				return;
			fluids.tried = true;
			auto* function = (*static_cast<void* const* const*>(fluid))[GetSurfacePlaneSlot];
			float normal[3] = {}, dist = 0.0f;
			reinterpret_cast<GetSurfacePlaneFn>(function)(fluid, normal, &dist);
			if (std::abs(normal[0] - its.normal.x) > 1e-3 || std::abs(normal[1] - its.normal.y) > 1e-3 || std::abs(normal[2] - its.normal.z) > 1e-3 || std::abs(dist - its.distance) > 1.0)
			{
				Log::Warning("client physics: IPhysicsFluidController slot {} isn't GetSurfacePlane, splashes far up are off", GetSurfacePlaneSlot);
				return;
			}
			// out of GMX's switch, as the client's fluids come and go with its levels
			Detour::SwitchRole role(false);
			auto detour = Detour::Create(function, reinterpret_cast<void*>(&GetSurfacePlaneHook));
			if (!detour)
				return Log::Warning("client physics: {}", detour.error());
			fluids.original = detour->Original<GetSurfacePlaneFn>();
			if (auto enabled = detour->Enable(); !enabled)
				return Log::Warning("client physics: {}", enabled.error());
			fluids.detour.emplace(std::move(*detour));
		}

		void RemoveClientFluid(const void* fluid)
		{
			auto& fluids = Fluids();
			std::scoped_lock lock(fluids.mutex);
			fluids.fluids.erase(fluid);
		}

		int SurfaceOf(const level::Level& level, std::uint32_t material)
		{
			return material < level.surfaceIndices.size() ? level.surfaceIndices[material] : 0;
		}

		void* HullsCollide(void* collision, const level::Level& level, const std::vector<std::uint32_t>& hulls, std::size_t& cost)
		{
			const auto& slots = *KnownSlots();
			std::vector<void*> convexes;
			std::vector<Vector3f> points;
			std::vector<Vector3f*> pointers;
			for (auto index : hulls)
			{
				const auto& hull = level.hulls[index];
				points.clear();
				for (std::uint32_t v = 0; v < hull.vertexCount; ++v)
				{
					const auto& p = level.hullData.vertices[hull.vertexFirst + v].position;
					points.push_back({p[0], p[1], p[2]});
				}
				pointers.clear();
				for (auto& point : points)
					pointers.push_back(&point);
				if (pointers.size() < 4)
					continue;
				cost += pointers.size();
				auto* convex = Virtual<void* (*)(void*, Vector3f**, int)>(collision, slots.convexFromVerts)(collision, pointers.data(),
					static_cast<int>(pointers.size()));
				if (convex)
					convexes.push_back(convex);
			}
			if (convexes.empty())
				return nullptr;
			// it frees the convexes
			return Virtual<void* (*)(void*, void**, int)>(collision, slots.convertConvexToCollide)(collision, convexes.data(),
				static_cast<int>(convexes.size()));
		}

		/// Whether a triangle is too thin for vphysics, which reports each one it's given: a point twice, or all three
		/// nearly in a line
		bool Sliver(const Vector3f& a, const Vector3f& b, const Vector3f& c)
		{
			const double ab[3] = {double(b.x) - a.x, double(b.y) - a.y, double(b.z) - a.z};
			const double ac[3] = {double(c.x) - a.x, double(c.y) - a.y, double(c.z) - a.z};
			const double bc[3] = {double(c.x) - b.x, double(c.y) - b.y, double(c.z) - b.z};
			const double cross[3] = {ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
			auto squared = [](const double v[3]) { return v[0] * v[0] + v[1] * v[1] + v[2] * v[2]; };
			const double longest = std::max({squared(ab), squared(ac), squared(bc)});
			// its height over its longest side
			constexpr double Thinnest = 0.05;
			return longest <= 0.0 || squared(cross) < Thinnest * Thinnest * longest;
		}

		/// Pieces of an area from 0 up to height, around x and y
		void* PiecesCollide(void* collision, const std::vector<liquid::Piece>& pieces, double x, double y, double height)
		{
			const auto& slots = *KnownSlots();
			std::vector<void*> convexes;
			for (const auto& piece : pieces)
			{
				Vector3f points[8];
				Vector3f* pointers[8];
				for (std::size_t i = 0; i < 8; ++i)
				{
					points[i] = {static_cast<float>(piece[i % 4][0] - x), static_cast<float>(piece[i % 4][1] - y), i < 4 ? 0.0f : static_cast<float>(height)};
					pointers[i] = &points[i];
				}
				// one that's too thin has none
				if (auto* convex = Virtual<void* (*)(void*, Vector3f**, int)>(collision, slots.convexFromVerts)(collision, pointers, 8))
					convexes.push_back(convex);
			}
			if (convexes.empty())
				return nullptr;
			return Virtual<void* (*)(void*, void**, int)>(collision, slots.convertConvexToCollide)(collision, convexes.data(), static_cast<int>(convexes.size()));
		}

		void* ChunkCollide(void* collision, const level::Level& level, const level::Chunk& chunk, const math::Vector3d& corner,
			std::size_t& cost)
		{
			Polysoup soup(collision);
			auto last = level.ChunkSide(chunk) - 1;
			const bool holes = (level.HeightmapOf(chunk).record.flags & gmxmap::HeightmapHolesCollide) != 0;
			// deep under a sea, every few points: a soup costs vphysics about 150 bytes a triangle
			std::uint32_t step = level::Submerged(level, chunk, DeepSeaFloor) ? std::max(last / 2, 1u) : 1u;
			auto local = [&](std::uint32_t i, std::uint32_t j) {
				auto p = level.PointWorld(chunk, i, j) - corner;
				return Vector3f{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)};
			};
			for (std::uint32_t j = 0; j < last; j += step)
			{
				for (std::uint32_t i = 0; i < last; i += step)
				{
					if (holes && level.IsHole(chunk, i, j))
						continue;
					auto i1 = std::min(i + step, last), j1 = std::min(j + step, last);
					auto p00 = local(i, j), p10 = local(i1, j), p11 = local(i1, j1), p01 = local(i, j1);
					// clockwise from above, as vphysics wants its triangles' fronts
					for (const auto& triangle : {std::array{p00, p11, p10}, std::array{p00, p01, p11}})
						soup.Add(triangle[0], triangle[1], triangle[2]);
				}
			}
			cost = soup.Triangles();
			return soup.Collide();
		}

		/// Colliding meshes' triangles, relative to their tile's corner
		void* MeshesCollide(void* collision, const level::Level& level, const std::vector<std::uint32_t>& meshes, std::size_t& cost)
		{
			Polysoup soup(collision);
			for (auto index : meshes)
			{
				const auto& mesh = level.meshes[index];
				auto point = [&](std::uint32_t i) {
					const auto shape = level.Shape(mesh.vertexFirst + level.indices[mesh.indexFirst + i]);
					return Vector3f{shape.position[0], shape.position[1], shape.position[2]};
				};
				for (std::uint32_t t = 0; t + 2 < mesh.indexCount; t += 3)
				{
					if (!Sliver(point(t), point(t + 1), point(t + 2)))
						soup.Add(point(t), point(t + 1), point(t + 2));
				}
			}
			cost = soup.Triangles();
			return soup.Collide();
		}

		/// A sweep cell's colliding triangles of one surface, relative to its corner. piece: only its own
		void* SweepsCollide(void* collision, const level::Level& level, std::uint32_t cell, int surface, const SweepPiece* piece, std::size_t& cost)
		{
			Polysoup soup(collision);
			auto built = level.sweeps.Built(cell);
			for (const auto& part : built->parts)
			{
				if (!part.collides || SurfaceOf(level, part.material) != surface)
					continue;
				auto point = [&](std::size_t i) {
					const auto& position = built->vertices[part.indices[i]].position;
					return Vector3f{position[0], position[1], position[2]};
				};
				for (std::size_t t = 0; t + 2 < part.indices.size(); t += 3)
				{
					auto a = point(t), b = point(t + 1), c = point(t + 2);
					if (!Sliver(a, b, c) && (!piece || piece->Has(a, b, c)))
						soup.Add(a, b, c);
				}
			}
			cost = soup.Triangles();
			return soup.Collide();
		}

		/// A sweep cell's colliding triangles in squares. Any thread
		std::vector<SweepPiece> CutSweeps(const level::Level& level, std::uint32_t cell)
		{
			auto built = level.sweeps.Built(cell);
			const auto corner = level.sweeps.CornerOf(cell);
			using Triangle = std::array<Vector3f, 3>;
			std::map<std::tuple<int, int, int>, std::vector<Triangle>> squares;
			auto square = [](const Triangle& t, double size) {
				return std::pair{static_cast<int>(std::floor((t[0].x + t[1].x + t[2].x) / 3.0 / size)),
					static_cast<int>(std::floor((t[0].y + t[1].y + t[2].y) / 3.0 / size))};
			};
			for (const auto& part : built->parts)
			{
				if (!part.collides)
					continue;
				const int surface = SurfaceOf(level, part.material);
				for (std::size_t t = 0; t + 2 < part.indices.size(); t += 3)
				{
					Triangle triangle;
					for (std::size_t k = 0; k < 3; ++k)
					{
						const auto& position = built->vertices[part.indices[t + k]].position;
						triangle[k] = {position[0], position[1], position[2]};
					}
					if (Sliver(triangle[0], triangle[1], triangle[2]))
						continue;
					auto [x, y] = square(triangle, SweepSquare);
					squares[{surface, x, y}].push_back(triangle);
				}
			}
			std::vector<SweepPiece> pieces;
			auto cut = [&](auto& self, int surface, double size, int x, int y, const std::vector<Triangle>& triangles) -> void {
				if (triangles.size() > SweepSquareTriangles && size > SweepSquareLeast)
				{
					std::map<std::pair<int, int>, std::vector<Triangle>> quarters;
					for (const auto& triangle : triangles)
						quarters[square(triangle, size * 0.5)].push_back(triangle);
					for (const auto& [at, own] : quarters)
						self(self, surface, size * 0.5, at.first, at.second, own);
					return;
				}
				SweepPiece piece{surface, size, x, y};
				for (const auto& triangle : triangles)
				{
					for (const auto& point : triangle)
					{
						auto at = corner + math::Vector3d(math::Vector3f{point.x, point.y, point.z});
						piece.bounds.min = {std::min(piece.bounds.min.x, at.x), std::min(piece.bounds.min.y, at.y), std::min(piece.bounds.min.z, at.z)};
						piece.bounds.max = {std::max(piece.bounds.max.x, at.x), std::max(piece.bounds.max.y, at.y), std::max(piece.bounds.max.z, at.z)};
					}
				}
				pieces.push_back(piece);
			};
			for (const auto& [key, triangles] : squares)
				cut(cut, std::get<0>(key), SweepSquare, std::get<1>(key), std::get<2>(key), triangles);
			return pieces;
		}

		/// A liquid's fluid as vbsp writes a water volume's (water surface, damping 0.01, no current), filled in by vphysics' own
		/// parser. False if it won't parse
		bool FluidOf(void* collision, const Placement::Liquid& its, double distance, std::byte* fluid)
		{
			const auto& slots = *KnownSlots();
			auto text = std::format("fluid\n{{\n\"index\" \"1\"\n\"surfaceprop\" \"water\"\n\"damping\" \"0.01\"\n\"contents\" \"{}\"\n"
				"\"surfaceplane\" \"{} {} {} {}\"\n\"currentvelocity\" \"0 0 0\"\n}}\n", its.contents, its.normal.x, its.normal.y, its.normal.z, distance);
			auto* parser = Virtual<void* (*)(void*, const char*)>(collision, PhysicsSlots().keyParserCreate)(collision, text.c_str());
			if (!parser)
				return false;
			bool parsed = false;
			while (!Virtual<bool (*)(void*)>(parser, slots.finished)(parser))
			{
				std::string_view block = Virtual<const char* (*)(void*)>(parser, slots.blockName)(parser);
				if (block == "fluid" && !parsed)
				{
					Virtual<void (*)(void*, void*, void*)>(parser, slots.parseFluid)(parser, fluid, nullptr);
					parsed = true;
				}
				else
					Virtual<void (*)(void*)>(parser, slots.skipBlock)(parser);
			}
			Virtual<void (*)(void*, void*)>(collision, PhysicsSlots().keyParserDestroy)(collision, parser);
			return parsed;
		}

		/// Its collide, which waits to be made unless the other side has it
		void AskFor(Placement& placement)
		{
			if (placement.made || !placement.make)
				return;
			auto& from = Maker();
			placement.made = placement.key && from.HasWorkers() ? from.Get(*placement.key, placement.make) : from.Get(placement.make);
		}

		/// A placement's static object, the world entity's, and a sea's fluid with its surface where the physics has it
		void Place(State& state, Placement& placement)
		{
			const auto& slots = *KnownSlots();
			auto* environment = state.environment;
			if (placement.nothing)
				return;
			AskFor(placement);
			if (placement.made)
				Maker().Need(placement.made);
			auto* collide = placement.made ? placement.made->Get() : placement.shape;
			if (!collide)
			{
				placement.nothing = true;
				placement.made.reset();
				return;
			}
			auto origin = placement.corner;
			Vector3f position{static_cast<float>(origin.x), static_cast<float>(origin.y), static_cast<float>(origin.z)};
			Vector3f angles{placement.turned.x, placement.turned.y, placement.turned.z};
			// as PhysCreateWorld_Shared makes the world's, from g_PhysDefaultObjectParams
			ObjectParams params;
			params.damping = 0.1f;
			params.rotDamping = 0.1f;
			params.rotInertiaLimit = 0.05f;
			params.name = placement.name;
			params.gameData = state.worldEntity;
			WorldPlacement world;
			auto* object = Virtual<CreatePolyObjectFn>(environment, PhysicsSlots().createPolyObjectStatic)(environment, collide,
				placement.surface, &position, &angles, &params);
			if (!object)
			{
				placement.nothing = true;
				return;
			}
			auto flags = Virtual<GetCallbackFlagsFn>(object, PhysicsSlots().getCallbackFlags)(object);
			Virtual<SetCallbackFlagsFn>(object, PhysicsSlots().setCallbackFlags)(object, static_cast<unsigned short>(flags | FluidTouchCallback));
			if (placement.contents)
				Virtual<SetContentsFn>(object, PhysicsSlots().setContents)(object, *placement.contents);
			// made through float metres: far out it goes where the double says
			if (DoublePhysicsObjects() && IsFar(origin))
				DoublePhysicsObjects()->SetPosition(static_cast<GamePhysicsObject*>(object), origin,
					{placement.turned.x, placement.turned.y, placement.turned.z}, true);
			placement.object = object;
			if (!placement.liquid)
				return;
			const auto& liquid = *placement.liquid;
			alignas(16) std::byte fluid[FluidSize]{};
			// vphysics keeps the plane against the object, worked out in float: far out both relative to it
			std::optional<engine::QueryFrame> frame;
			double distance = liquid.distance;
			if (!state.client && IsFar(origin))
			{
				frame.emplace(origin);
				distance -= math::Dot(liquid.normal, origin);
			}
			if (!FluidOf(PhysicsInterfaces().collision, liquid, distance, fluid))
				return;
			placement.fluid = Virtual<void* (*)(void*, void*, void*)>(environment, PhysicsSlots().createFluidController)(environment, object,
				fluid + slots.fluidParams);
			if (placement.fluid && state.client)
				AddClientFluid(placement.fluid, liquid);
			if (placement.fluid && state.fluids)
				state.fluids->Take(placement.fluid, object, liquid.body);
			if (state.level->Gone(liquid.body))
				Virtual<void (*)(void*, bool)>(object, PhysicsSlots().enableCollisions)(object, false);
		}

		void Unplace(State& state, Placement& placement)
		{
			// what lies on it stays asleep
			if (placement.object && state.silent)
				*(static_cast<std::uint8_t*>(placement.object) + state.silent->offset) |= state.silent->bit;
			// the fluid before its object
			if (placement.fluid)
			{
				RemoveClientFluid(placement.fluid);
				Virtual<void (*)(void*, void*)>(state.environment, PhysicsSlots().destroyFluidController)(state.environment, placement.fluid);
			}
			if (placement.object)
				Virtual<DestroyObjectFn>(state.environment, PhysicsSlots().destroyObject)(state.environment, placement.object);
			placement.fluid = nullptr;
			placement.object = nullptr;
		}

		/// Whether it's in reach of a player there, or of none
		bool Wanted(const Placement& placement, const std::optional<math::Vector3d>& around)
		{
			return !around || (placement.max[0] > around->x - ClientReach && placement.min[0] < around->x + ClientReach &&
				placement.max[1] > around->y - ClientReach && placement.min[1] < around->y + ClientReach);
		}

		/// The client's moving objects out of its placements' reach go to sleep, before what holds them up is let go: there's
		/// nothing out there for them to land on. They wake when something touches them again
		void SleepOutOfReach(State& state)
		{
			state.sleepChecked = std::chrono::steady_clock::now();
			auto objects = DoublePhysicsObjects();
			const auto& around = state.placedAround;
			if (!state.client || !around || !objects)
				return;
			const auto& slots = PhysicsSlots();
			int count = 0;
			auto* const* list = Virtual<GetObjectListFn>(state.environment, slots.getObjectList)(state.environment, &count);
			for (int i = 0; list && i < count; ++i)
			{
				auto* object = list[i];
				if (Virtual<IsStaticFn>(object, slots.isStatic)(object) || Virtual<bool (*)(const void*)>(object, slots.isAsleep)(object))
					continue;
				auto at = objects->GetPosition(static_cast<GamePhysicsObject*>(object)).position;
				if (std::abs(at.x - around->x) < ClientReach && std::abs(at.y - around->y) < ClientReach)
					continue;
				Virtual<void (*)(void*)>(object, slots.sleep)(object);
			}
		}

		/// A client in a game makes the placements in reach of its player and lets the rest go, a server makes them all. The
		/// first time all at once, after that a few a frame: what's out of reach goes first, then the nearest are made
		int SeasAround(State& state, const level::Level& level, const std::optional<partition::Bounds>& box);

		void PlaceInReach(State& state, const std::optional<math::Vector3d>& player)
		{
			bool reaching = state.client && player;
			bool first = !state.placed;
			bool moved = reaching && (!state.placedAround || std::abs(player->x - state.placedAround->x) >= ClientReplace ||
				std::abs(player->y - state.placedAround->y) >= ClientReplace);
			if (first || moved)
			{
				state.placed = true;
				state.placedAround = reaching ? player : std::nullopt;
				const auto& around = state.placedAround;
				if (around)
					SeasAround(state, *state.level, partition::Bounds{{around->x - ClientReach, around->y - ClientReach, 0.0}, {around->x + ClientReach, around->y + ClientReach, 0.0}});
				else if (!state.client)
					SeasAround(state, *state.level, std::nullopt);
				std::vector<std::pair<double, std::size_t>> making;
				std::vector<std::size_t> going;
				for (std::size_t i = 0; i < state.placements.size(); ++i)
				{
					const auto& placement = state.placements[i];
					bool wanted = Wanted(placement, around);
					if (!wanted && Releasable(placement))
						going.push_back(i);
					else if (wanted && !placement.object)
					{
						double dx = around ? std::max({placement.min[0] - around->x, 0.0, around->x - placement.max[0]}) : 0.0;
						double dy = around ? std::max({placement.min[1] - around->y, 0.0, around->y - placement.max[1]}) : 0.0;
						making.emplace_back(dx * dx + dy * dy, i);
					}
				}
				std::ranges::sort(making, std::greater{});
				SleepOutOfReach(state);
				state.pending.clear();
				for (const auto& [distance, index] : making)
					state.pending.push_back(index);
				state.pending.insert(state.pending.end(), going.begin(), going.end());
			}
			auto started = std::chrono::steady_clock::now();
			bool unplaced = false;
			for (int done = 0; !state.pending.empty(); ++done)
			{
				if (!first && done > 0 && std::chrono::steady_clock::now() - started > ClientPlaceTime)
					break;
				auto& placement = state.placements[state.pending.back()];
				state.pending.pop_back();
				bool wanted = Wanted(placement, state.placedAround);
				if (Releasable(placement) && !wanted)
				{
					Unplace(state, placement);
					unplaced = true;
				}
				else if (!placement.object && wanted)
					Place(state, placement);
			}
			// what was let go woke what lay on it, before the next step can move it
			if (reaching && (unplaced || started - state.sleepChecked >= ClientSleepCheck))
				SleepOutOfReach(state);
		}

		Placement& Add(State& state, int surface, std::optional<unsigned> contents, const math::Vector3d& corner, double x0, double y0,
			double x1, double y1, const char* name)
		{
			auto& placement = state.placements.emplace_back();
			placement.surface = surface;
			placement.contents = contents;
			placement.corner = corner;
			placement.name = name;
			placement.min[0] = x0;
			placement.min[1] = y0;
			placement.max[0] = x1;
			placement.max[1] = y1;
			return placement;
		}

		/// As Add, the collide a soup make makes, on a worker where there is one. which: CollideKey's
		Placement& AddSoup(State& state, CollideKey::Kind kind, const std::array<std::int64_t, 5>& which, CollideMaker::Make make, int surface,
			const math::Vector3d& corner, double x0, double y0, double x1, double y1, const char* name)
		{
			auto& placement = Add(state, surface, gmxmap::ContentsSolid, corner, x0, y0, x1, y1, name);
			placement.make = std::move(make);
			placement.key = {state.level, kind, which};
			return placement;
		}

		void IndexPlacement(State& state, std::size_t index);

		/// What a liquid that moves does to what's there: nothing's in an empty one, and what sleeps wakes when one rises to it or
		/// goes from under it, as with a brush that moves
		void FollowLiquids(State& state)
		{
			constexpr auto Often = std::chrono::milliseconds(200);
			const auto* moves = state.level ? state.level->liquidMoves.get() : nullptr;
			if (!moves)
				return;
			const auto& slots = PhysicsSlots();
			if (const auto changes = moves->EmptyChanges(); changes != state.emptyChanges)
			{
				// its fluids stay for when it isn't
				state.emptyChanges = changes;
				for (const auto& placement : state.placements)
				{
					if (placement.object && placement.liquid)
						Virtual<void (*)(void*, bool)>(placement.object, slots.enableCollisions)(placement.object, !state.level->Gone(placement.liquid->body));
				}
			}
			const auto now = std::chrono::steady_clock::now();
			const auto changes = moves->Changes();
			auto objects = DoublePhysicsObjects();
			if (changes == state.moveChanges || now - state.movesLooked < Often || !objects)
				return;
			state.moveChanges = changes;
			state.movesLooked = now;
			const auto& level = *state.level;
			auto before = std::exchange(state.rises, {});
			before.resize(level.liquidBodies.size());
			for (std::uint32_t body = 0; body < level.liquidBodies.size(); ++body)
				state.rises.push_back(moves->Rise(body));
			int count = 0;
			auto* const* list = Virtual<GetObjectListFn>(state.environment, slots.getObjectList)(state.environment, &count);
			for (int i = 0; list && i < count; ++i)
			{
				auto* object = list[i];
				if (Virtual<IsStaticFn>(object, slots.isStatic)(object) || !Virtual<bool (*)(const void*)>(object, slots.isAsleep)(object))
					continue;
				constexpr double Near = 64.0;
				const auto at = objects->GetPosition(static_cast<GamePhysicsObject*>(object)).position;
				liquid::Place place;
				const bool found = level.LiquidAt(at.x, at.y, at.z, place);
				if (found && state.rises[place.body] != before[place.body] && at.z - Near < std::max(place.surface, place.surface + before[place.body] - state.rises[place.body]))
					Virtual<void (*)(void*)>(object, slots.wake)(object);
			}
		}

		/// How far over where it's drawn a liquid can stand
		double HighestOf(const level::Level& level, std::uint32_t body)
		{
			return body < level.liquidBodies.size() ? level.liquidBodies[body].high : 0.0;
		}

		/// The seas, each cut to around what the map has, a SeaPiece further at most: a sea can reach far past the map. Their
		/// water is made later (SeasAround). The number of seas
		int MakeSeas(State& state, const level::Level& level)
		{
			const auto& interfaces = PhysicsInterfaces();
			state.waterSurface = interfaces.surfaceProps ? std::max(Virtual<GetSurfaceIndexFn>(interfaces.surfaceProps, PhysicsSlots().getSurfaceIndex)(interfaces.surfaceProps, "water"), 0) : 0;
			state.seas.clear();
			state.seaPieces.clear();
			state.riverPieces.clear();
			state.fluids = std::make_shared<LiquidFluids>(state.level);
			state.emptyChanges = state.level->liquidMoves ? state.level->liquidMoves->EmptyChanges() : 0;
			state.moveChanges = 0;
			state.rises.clear();
			double extentMin[2] = {1e300, 1e300}, extentMax[2] = {-1e300, -1e300};
			auto grow = [&](double x0, double y0, double x1, double y1) {
				extentMin[0] = std::min(extentMin[0], x0);
				extentMin[1] = std::min(extentMin[1], y0);
				extentMax[0] = std::max(extentMax[0], x1);
				extentMax[1] = std::max(extentMax[1], y1);
			};
			for (const auto& chunk : level.chunks)
			{
				if (!(chunk.record.flags & gmxmap::ChunkEmpty))
					grow(chunk.bounds.min.x, chunk.bounds.min.y, chunk.bounds.max.x, chunk.bounds.max.y);
			}
			for (const auto& tile : level.tiles)
			{
				auto bounds = level.BoundsOf(tile);
				grow(bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y);
			}
			for (auto sea : level.liquids)
			{
				// as high as it can be raised
				sea.surface += HighestOf(level, sea.body);
				sea.areaMin[0] = std::max(sea.areaMin[0], extentMin[0] - SeaPiece);
				sea.areaMin[1] = std::max(sea.areaMin[1], extentMin[1] - SeaPiece);
				sea.areaMax[0] = std::min(sea.areaMax[0], extentMax[0] + SeaPiece);
				sea.areaMax[1] = std::min(sea.areaMax[1], extentMax[1] + SeaPiece);
				if (!(sea.areaMax[0] > sea.areaMin[0] && sea.areaMax[1] > sea.areaMin[1] && sea.surface > sea.bottom))
					sea.surface = sea.bottom = 0.0;
				state.seas.push_back(sea);
			}
			return static_cast<int>(level.liquids.size());
		}

		/// The same of the rivers: under each triangle of their surfaces a prism as deep as they are, RiverPiece squares of them at
		/// a time, each with the plane that fits its triangles
		int RiversAround(State& state, const level::Level& level, const std::optional<partition::Bounds>& box)
		{
			static constexpr double Far = std::numeric_limits<double>::infinity();
			auto* collision = PhysicsInterfaces().collision;
			const auto& slots = *KnownSlots();
			int made = 0;
			const auto around = [&](const liquid::Surface& surface) {
				const auto& bounds = surface.Bounds();
				const auto& mesh = surface.Made();
				const auto& corner = surface.Corner();
				double low[2] = {bounds.min[0], bounds.min[1]}, high[2] = {bounds.max[0], bounds.max[1]};
				if (box)
				{
					low[0] = std::max(low[0], box->min.x);
					low[1] = std::max(low[1], box->min.y);
					high[0] = std::min(high[0], box->max.x);
					high[1] = std::min(high[1], box->max.y);
				}
				std::vector<std::uint32_t> near_;
				for (auto py = static_cast<std::int64_t>(std::floor(low[1] / RiverPiece)); py * RiverPiece < high[1]; ++py)
				{
					for (auto px = static_cast<std::int64_t>(std::floor(low[0] / RiverPiece)); px * RiverPiece < high[0]; ++px)
					{
						if (!state.riverPieces.insert({&surface, px, py}).second)
							continue;
						const double x0 = px * RiverPiece, y0 = py * RiverPiece;
						surface.Near(x0, y0, x0 + RiverPiece, y0 + RiverPiece, near_);
						struct Piece
						{
							std::vector<void*> convexes;
							math::Vector3d normal, middle;
							double count = 0.0;
							double min[3]{Far, Far, Far}, max[3]{-Far, -Far, -Far};
							std::vector<std::array<math::Vector3d, 6>> prisms;
						};
						std::map<std::uint32_t, Piece> pieces;
						for (const auto t : near_)
						{
							const auto& triangle = mesh.triangles[t];
							std::array<math::Vector3d, 6> prism;
							math::Vector3d middle{};
							double depth = 0.0;
							bool dry = true;
							for (int k = 0; k < 3; ++k)
							{
								const auto& c = mesh.corners[triangle.corners[k]];
								prism[static_cast<std::size_t>(k)] = {corner[0] + c.x, corner[1] + c.y, corner[2] + c.z};
								depth = std::max(depth, double{c.depth});
								middle = middle + prism[static_cast<std::size_t>(k)] * (1.0 / 3.0);
							}
							// it's another square's otherwise
							if (middle.x < x0 || middle.x >= x0 + RiverPiece || middle.y < y0 || middle.y >= y0 + RiverPiece)
								continue;
							for (const auto& at : {prism[0], prism[1], prism[2], middle})
							{
								const auto ground = level.GroundHeightNear(at.x, at.y, at.z);
								dry = dry && ground && *ground > at.z;
							}
							if (dry)
								continue;
							auto& piece = pieces[triangle.body];
							piece.normal = piece.normal + math::Cross(prism[1] - prism[0], prism[2] - prism[0]);
							for (std::size_t k = 0; k < 3; ++k)
							{
								prism[k + 3] = prism[k] - math::Vector3d{0.0, 0.0, depth};
								prism[k].z += HighestOf(level, triangle.body);
							}
							piece.middle = piece.middle + middle;
							++piece.count;
							for (const auto& at : prism)
							{
								const double values[3]{at.x, at.y, at.z};
								for (int axis = 0; axis < 3; ++axis)
								{
									piece.min[axis] = std::min(piece.min[axis], values[axis]);
									piece.max[axis] = std::max(piece.max[axis], values[axis]);
								}
							}
							piece.prisms.push_back(prism);
						}
						for (auto& [body, piece] : pieces)
						{
							const math::Vector3d from{x0 + RiverPiece * 0.5, y0 + RiverPiece * 0.5, piece.min[2]};
							for (const auto& prism : piece.prisms)
							{
								Vector3f points[6];
								Vector3f* pointers[6];
								for (std::size_t i = 0; i < 6; ++i)
								{
									const auto at = prism[i] - from;
									points[i] = {static_cast<float>(at.x), static_cast<float>(at.y), static_cast<float>(at.z)};
									pointers[i] = &points[i];
								}
								// one that's too thin has none
								if (auto* convex = Virtual<void* (*)(void*, Vector3f**, int)>(collision, slots.convexFromVerts)(collision, pointers, 6))
									piece.convexes.push_back(convex);
							}
							if (piece.convexes.empty())
								continue;
							auto* collide = Virtual<void* (*)(void*, void**, int)>(collision, slots.convertConvexToCollide)(collision, piece.convexes.data(), static_cast<int>(piece.convexes.size()));
							if (!collide)
								continue;
							const auto normal = piece.normal * (1.0 / std::sqrt(math::Dot(piece.normal, piece.normal)));
							auto& placement = Add(state, state.waterSurface, std::nullopt, from, piece.min[0], piece.min[1], piece.max[0], piece.max[1], "gmx river");
							placement.made = Maker().Keep(collide);
							placement.liquid = Placement::Liquid{normal, math::Dot(normal, piece.middle * (1.0 / piece.count)), level.liquidBodies[body].contents, body};
							if (state.aroundActivity)
								IndexPlacement(state, state.placements.size() - 1);
							++made;
						}
					}
				}
			};
			if (box)
				level.rivers.Near({{box->min.x, box->min.y, -Far}, {box->max.x, box->max.y, Far}}, around);
			else
			{
				for (const auto& surface : level.rivers.All())
					around(*surface);
			}
			return made;
		}

		/// The seas' water over a box seen from above, where it isn't made yet: a box of water from a sea's bottom to its
		/// surface on each SeaPiece square where the ground dips under it, floating what's in it. All of it without a box,
		/// up to MaxSeaBoxes. The number of boxes made
		int SeasAround(State& state, const level::Level& level, const std::optional<partition::Bounds>& box)
		{
			auto* collision = PhysicsInterfaces().collision;
			int made = RiversAround(state, level, box);
			// whether water's over the ground anywhere in a square: a chunk there dips under the surface, or there's none
			auto wet = [&](const gmxmap::Sea& sea, double x0, double y0, double x1, double y1) {
				bool any = false, under = false;
				level.ForEachChunkTouching(partition::Bounds{{x0, y0, -1e300}, {x1, y1, 1e300}}, [&](const level::Chunk& chunk) {
					any = true;
					under = under || chunk.bounds.min.z < sea.surface;
				});
				return !any || under;
			};
			for (std::size_t s = 0; s < state.seas.size(); ++s)
			{
				const auto& sea = state.seas[s];
				if (!(sea.surface > sea.bottom))
					continue;
				double low[2] = {sea.areaMin[0], sea.areaMin[1]}, high[2] = {sea.areaMax[0], sea.areaMax[1]};
				if (box)
				{
					low[0] = std::max(low[0], box->min.x);
					low[1] = std::max(low[1], box->min.y);
					high[0] = std::min(high[0], box->max.x);
					high[1] = std::min(high[1], box->max.y);
				}
				if (!(high[0] > low[0] && high[1] > low[1]))
					continue;
				for (auto py = static_cast<std::int64_t>(std::floor(low[1] / SeaPiece)); py * SeaPiece < high[1]; ++py)
				{
					for (auto px = static_cast<std::int64_t>(std::floor(low[0] / SeaPiece)); px * SeaPiece < high[0]; ++px)
					{
						if (!state.seaPieces.insert({s, px, py}).second)
							continue;
						double x0 = std::max(px * SeaPiece, sea.areaMin[0]), x1 = std::min((px + 1) * SeaPiece, sea.areaMax[0]);
						double y0 = std::max(py * SeaPiece, sea.areaMin[1]), y1 = std::min((py + 1) * SeaPiece, sea.areaMax[1]);
						if (x1 <= x0 || y1 <= y0 || !wet(sea, x0, y0, x1, y1))
							continue;
						if (!box && made >= MaxSeaBoxes)
						{
							Log::Warning("map {}: its seas need more than {} boxes, the rest has no water physics", level.name, MaxSeaBoxes);
							return made;
						}
						const auto pieces = sea.In(x0, y0, x1, y1);
						if (pieces.empty())
							continue;
						double halfX = (x1 - x0) * 0.5, halfY = (y1 - y0) * 0.5;
						void* collide = nullptr;
						if (sea.Over(x0, y0, x1, y1) == liquid::Area::Cover::All)
						{
							Vector3f mins{static_cast<float>(-halfX), static_cast<float>(-halfY), 0.0f};
							Vector3f maxs{static_cast<float>(halfX), static_cast<float>(halfY), static_cast<float>(sea.surface - sea.bottom)};
							collide = Virtual<void* (*)(void*, const Vector3f*, const Vector3f*)>(collision, PhysicsSlots().bBoxToCollide)(collision, &mins, &maxs);
						}
						else
							collide = PiecesCollide(collision, pieces, x0 + halfX, y0 + halfY, sea.surface - sea.bottom);
						if (!collide)
							continue;
						auto& placement = Add(state, state.waterSurface, std::nullopt, {x0 + halfX, y0 + halfY, sea.bottom}, x0, y0, x1, y1, "gmx sea");
						placement.made = Maker().Keep(collide);
						placement.liquid = Placement::Liquid{{0.0, 0.0, 1.0}, sea.surface - HighestOf(level, sea.body), sea.contents, sea.body};
						if (state.aroundActivity)
							IndexPlacement(state, state.placements.size() - 1);
						++made;
					}
				}
			}
			return made;
		}

		/// All the sweep cells' triangles, an object per surface each has
		void MakeSweeps(State& state, const level::Level& level)
		{
			for (std::uint32_t cell = 0; cell < level.sweeps.CellCount(); ++cell)
			{
				std::vector<int> surfaces;
				auto add = [&](std::uint32_t material) {
					auto surface = SurfaceOf(level, material);
					if (std::ranges::find(surfaces, surface) == surfaces.end())
						surfaces.push_back(surface);
				};
				for (const auto& [material, collides] : level.sweeps.MaterialsOf(cell))
				{
					if (collides)
						add(material);
				}
				// what recipes make is only known once it's made: any of theirs, those it hasn't come to nothing
				for (auto material : level.sweeps.recipes.Materials())
					add(material);
				const auto& bounds = level.sweeps.BoundsOf(cell);
				auto corner = level.sweeps.CornerOf(cell);
				for (auto surface : surfaces)
				{
					AddSoup(state, CollideKey::Kind::Sweep, {cell, surface},
						[level = state.level, cell, surface](std::size_t& cost) { return SweepsCollide(PhysicsInterfaces().collision, *level, cell, surface, nullptr, cost); },
						surface, corner, bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y, "gmx sweep");
				}
			}
		}

		void Make(State& state, const level::Level& level)
		{
			auto start = std::chrono::steady_clock::now();
			int hullCount = 0, meshCount = 0;
			for (const auto& tile : level.tiles)
			{
				// one object per contents and surface
				std::map<std::tuple<std::uint32_t, int>, std::vector<std::uint32_t>> groups;
				for (std::uint32_t p = 0; p < tile.pieceCount; ++p)
				{
					auto index = level.pieces[tile.pieceFirst + p].hull;
					const auto& hull = level.hulls[index];
					groups[{hull.contents, SurfaceOf(level, hull.material)}].push_back(index);
				}
				auto corner = level.Corner(tile);
				auto bounds = level.BoundsOf(tile);
				for (const auto& [key, hulls] : groups)
				{
					auto [contents, surface] = key;
					// never on a worker: vphysics' hulls come from qhull, which isn't thread safe
					Add(state, surface, contents, corner, bounds.min.x, bounds.min.y, bounds.max.x, bounds.max.y, "gmx world").make =
						[level = state.level, hulls](std::size_t& cost) { return HullsCollide(PhysicsInterfaces().collision, *level, hulls, cost); };
					hullCount += static_cast<int>(hulls.size());
				}
				// one object per surface and MeshPiece square of the tile its meshes' middles are in, over what they cover: a
				// body that lands somewhere needs only those near it made at once
				struct MeshGroup
				{
					std::vector<std::uint32_t> meshes;
					partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
				};
				std::map<std::tuple<int, std::int64_t, std::int64_t>, MeshGroup> colliding;
				for (std::uint32_t m = 0; m < tile.meshCount; ++m)
				{
					auto index = tile.meshFirst + m;
					const auto& mesh = level.meshes[index];
					if (!(mesh.flags & gmxmap::MeshCollides))
						continue;
					const auto& local = level.meshBounds[index];
					auto square = [](double low, double high) { return static_cast<std::int64_t>(std::floor((low + high) * 0.5 / MeshPiece)); };
					auto& group = colliding[{SurfaceOf(level, mesh.material), square(local.min.x, local.max.x), square(local.min.y, local.max.y)}];
					group.meshes.push_back(index);
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						group.bounds.min[axis] = std::min(group.bounds.min[axis], local.min[axis]);
						group.bounds.max[axis] = std::max(group.bounds.max[axis], local.max[axis]);
					}
				}
				for (const auto& [key, group] : colliding)
				{
					auto low = corner + group.bounds.min;
					auto high = corner + group.bounds.max;
					auto [surface, x, y] = key;
					AddSoup(state, CollideKey::Kind::Mesh, {tile.meshFirst, surface, x, y},
						[level = state.level, meshes = group.meshes](std::size_t& cost) { return MeshesCollide(PhysicsInterfaces().collision, *level, meshes, cost); },
						surface, corner, low.x, low.y, high.x, high.y, "gmx mesh");
					meshCount += static_cast<int>(group.meshes.size());
				}
			}
			int chunks = 0;
			for (const auto& chunk : level.chunks)
			{
				if (chunk.record.flags & gmxmap::ChunkEmpty)
					continue;
				const auto& b = chunk.bounds;
				math::Vector3d corner{b.min.x, b.min.y, 0.0};
				const auto& heightmap = level.HeightmapOf(chunk);
				AddSoup(state, CollideKey::Kind::Ground, {&chunk - level.chunks.data()},
					[level = state.level, &chunk, corner](std::size_t& cost) { return ChunkCollide(PhysicsInterfaces().collision, *level, chunk, corner, cost); },
					SurfaceOf(level, heightmap.slots[chunk.view.slots[0]]), corner, b.min.x, b.min.y, b.max.x, b.max.y,
					"gmx ground");
				++chunks;
			}
			state.instancePieces.clear();
			int seas = MakeSeas(state, level);
			Log::Info("map {}: {} hulls, {} meshes, {} ground chunks and {} seas in {} static objects, in {:.0f} ms",
				level.name, hullCount, meshCount, chunks, seas, state.placements.size(),
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
		}

		/// The environment's awake objects, into objects
		void ActiveObjects(void* environment, std::vector<void*>& objects)
		{
			const auto& slots = PhysicsSlots();
			auto count = Virtual<GetActiveObjectCountFn>(environment, slots.getActiveObjectCount)(environment);
			objects.resize(static_cast<std::size_t>(std::max(count, 0)));
			if (count > 0)
				Virtual<GetActiveObjectsFn>(environment, slots.getActiveObjects)(environment, objects.data());
		}

		/// Null where this build's isn't known
		const SilentFlag* FindSilentFlag(void* environment)
		{
			static const std::optional<SilentFlag> flag = [environment]() -> std::optional<SilentFlag> {
				const auto* function =
					static_cast<const std::byte*>((*static_cast<void* const* const*>(environment))[PhysicsSlots().destroyObject]);
				auto found = sites::SilentDelete.ResolveIn({function, DestroyObjectReach});
				if (!found)
				{
					Log::Warning("level physics: {}", found.error());
					return std::nullopt;
				}
				auto offset = found->Capture<std::int8_t>("flags");
				auto bit = found->Capture<std::uint8_t>("bit");
				if (!offset || !bit)
				{
					Log::Warning("level physics: {}", !offset ? offset.error() : bit.error());
					return std::nullopt;
				}
				return SilentFlag{*offset, *bit};
			}();
			return flag ? &*flag : nullptr;
		}

		template <class Cells>
		bool InAny(const Placement& placement, const Cells& cells)
		{
			return placement.cells.AnyOf(cells, [](const auto&) { return true; });
		}

		void IndexPlacement(State& state, std::size_t index)
		{
			auto& placement = state.placements[index];
			placement.cells = {{CellIndex(placement.min[0]), CellIndex(placement.min[1])}, {CellIndex(placement.max[0]), CellIndex(placement.max[1])}};
			state.cells.Add(static_cast<std::uint32_t>(index), placement.cells);
		}

		void IndexCells(State& state)
		{
			for (std::size_t i = 0; i < state.placements.size(); ++i)
				IndexPlacement(state, i);
		}

		void PlaceTracked(State& state, std::size_t index)
		{
			auto& placement = state.placements[index];
			if (Done(placement))
				return;
			if (placement.idleSince)
			{
				state.idleCost -= placement.cost;
				placement.idleSince.reset();
			}
			Place(state, placement);
		}

		/// A collide without an object is kept for a while. One that isn't made yet isn't
		void KeepIdle(State& state, std::size_t index)
		{
			auto& placement = state.placements[index];
			if (!placement.make || !placement.made || placement.idleSince)
				return;
			if (!placement.made->Made())
			{
				placement.made.reset();
				return;
			}
			placement.idleSince = Clock::now();
			placement.cost = placement.made->Cost();
			state.idle.push_back(index);
			state.idleCost += placement.cost;
		}

		void UnplaceTracked(State& state, std::size_t index)
		{
			auto& placement = state.placements[index];
			if (!placement.object)
				return;
			Unplace(state, placement);
			KeepIdle(state, index);
		}

		/// The collides of what was let go longest ago, while what was let go keeps more than IdleBudget
		void FreeIdle(State& state)
		{
			auto now = Clock::now();
			for (int freed = 0; state.idleCost > IdleBudget && !state.idle.empty() && freed < FreesPerFrame;)
			{
				auto& placement = state.placements[state.idle.front()];
				if (!placement.idleSince || placement.object)
				{
					state.idle.pop_front();
					continue;
				}
				if (now - *placement.idleSince < IdleAtLeast)
					return;
				placement.made.reset();
				placement.idleSince.reset();
				state.idleCost -= placement.cost;
				state.idle.pop_front();
				++freed;
			}
		}

		void AddInstance(State& state, const InstanceShapes::Solid& solid)
		{
			math::Vector3d origin{solid.origin[0], solid.origin[1], solid.origin[2]};
			double radius = solid.radius;
			auto& placement = Add(state, state.shapes->Surface(solid.model), gmxmap::ContentsSolid, origin, origin.x - radius, origin.y - radius,
				origin.x + radius, origin.y + radius, "gmx instance");
			placement.shape = const_cast<void*>(state.shapes->Collide(solid.model));
			placement.turned = solid.angles;
		}

		/// The solid instances of the squares a box is in, as placements
		void InstancesAround(State& state, const partition::Bounds& box)
		{
			if (!state.shapes)
				return;
			auto square = [](double at) { return static_cast<std::int64_t>(std::floor(at / InstancePiece)); };
			// one can reach in from the next square
			constexpr double Beside = 1024.0;
			for (auto y = square(box.min.y - Beside); y <= square(box.max.y + Beside); ++y)
			{
				for (auto x = square(box.min.x - Beside); x <= square(box.max.x + Beside); ++x)
				{
					if (!state.instancePieces.emplace(x, y).second)
						continue;
					state.shapes->ForEachSolidNear(
						partition::Bounds{{x * InstancePiece, y * InstancePiece, -1e300}, {(x + 1) * InstancePiece, (y + 1) * InstancePiece, 1e300}},
						[&](const InstanceShapes::Solid& solid) {
							if (square(solid.origin[0]) != x || square(solid.origin[1]) != y)
								return;
							AddInstance(state, solid);
							IndexPlacement(state, state.placements.size() - 1);
						});
				}
			}
		}

		/// Starts cutting a sweep cell on a worker
		std::future<std::vector<SweepPiece>> StartCut(State& state, std::uint32_t cell)
		{
			return std::async(std::launch::async, [level = state.level, cell] { return CutSweeps(*level, cell); });
		}

		/// A cut cell's squares as placements, queued where they're wanted
		void AddCut(State& state, std::uint32_t cell, const std::vector<SweepPiece>& pieces)
		{
			state.sweepsCut.insert(cell);
			const auto& level = *state.level;
			const bool all = state.wantedOf == state.placements.size();
			for (const auto& piece : pieces)
			{
				const auto& b = piece.bounds;
				auto& placement = AddSoup(state, CollideKey::Kind::Sweep, {cell, piece.surface, static_cast<std::int64_t>(piece.size), piece.x, piece.y},
					[level = state.level, cell, piece](std::size_t& cost) { return SweepsCollide(PhysicsInterfaces().collision, *level, cell, piece.surface, &piece, cost); },
					piece.surface, level.sweeps.CornerOf(cell), b.min.x, b.min.y, b.max.x, b.max.y, "gmx sweep");
				placement.low = b.min.z;
				placement.high = b.max.z;
				IndexPlacement(state, state.placements.size() - 1);
				if (InAny(placement, state.wanted))
					state.pending.push_back(state.placements.size() - 1);
			}
			state.asked = false;
			if (all)
				state.wantedOf = state.placements.size();
		}

		/// Every sweep cell a box is in cut by the time it's back
		void CutSweepsNow(State& state, const partition::Bounds& box)
		{
			for (auto y = CellIndex(box.min.y); y <= CellIndex(box.max.y); ++y)
			{
				for (auto x = CellIndex(box.min.x); x <= CellIndex(box.max.x); ++x)
				{
					std::vector<std::uint32_t> cells;
					state.sweepCells.AnyAt({x, y}, [&](std::uint32_t cell) {
						if (!state.sweepsCut.contains(cell))
							cells.push_back(cell);
						return false;
					});
					for (auto cell : cells)
					{
						auto cutting = state.sweepsCutting.find(cell);
						auto pieces = cutting != state.sweepsCutting.end() ? cutting->second.get() : StartCut(state, cell).get();
						if (cutting != state.sweepsCutting.end())
							state.sweepsCutting.erase(cutting);
						AddCut(state, cell, pieces);
					}
				}
			}
		}

		/// Puts the queue in order, nearest last, and what's too far down aside
		void SortPending(State& state)
		{
			state.pending.insert(state.pending.end(), state.below.begin(), state.below.end());
			state.below.clear();
			std::ranges::sort(state.pending);
			auto [from, to] = std::ranges::unique(state.pending);
			state.pending.erase(from, to);
			std::vector<std::pair<int, std::size_t>> queued;
			for (auto index : state.pending)
			{
				const auto& placement = state.placements[index];
				int nearest = std::numeric_limits<int>::max();
				double lowest = 1e300;
				placement.cells.AnyOf(state.wanted, [&](const auto& entry) {
					nearest = std::min(nearest, entry.second);
					if (auto low = state.lowest.find(entry.first); low != state.lowest.end())
						lowest = std::min(lowest, low->second);
					return false;
				});
				if (Done(placement))
					continue;
				if (nearest == std::numeric_limits<int>::max())
				{
					KeepIdle(state, index);
					continue;
				}
				if (lowest > placement.high + HighOver)
					state.below.push_back(index);
				else
					queued.emplace_back(nearest, index);
			}
			std::ranges::sort(queued, std::greater{});
			state.pending.clear();
			for (const auto& [distance, index] : queued)
				state.pending.push_back(index);
			state.asked = false;
		}

		/// Has the workers make what's pending, in its order. first: from the far end, this thread takes the near one
		void AskWorkers(State& state, bool first)
		{
			state.asked = true;
			if (!Maker().HasWorkers())
				return;
			std::vector<CollideMaker::Handle> order;
			for (auto index : state.pending)
			{
				auto& placement = state.placements[index];
				if (!placement.key || Done(placement))
					continue;
				AskFor(placement);
				if (!placement.made->Made())
					order.push_back(placement.made);
			}
			if (first)
				std::ranges::reverse(order);
			Maker().Want(SideOf(state), std::move(order));
		}

		/// The players' cells and the awake objects', each once
		std::vector<Centre> Centres(State& state, std::span<const math::Vector3d> players)
		{
			std::vector<Centre> centres;
			auto add = [&](const math::Vector3d& at) {
				if (std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z))
					centres.push_back({{CellIndex(at.x), CellIndex(at.y)}, static_cast<std::int32_t>(std::clamp(std::floor(at.z / (HighOver * 0.5)), -1e8, 1e8))});
			};
			for (const auto& player : players)
				add(player);
			ActiveObjects(state.environment, state.active);
			auto* objects = DoublePhysicsObjects();
			for (auto* object : state.active)
				add(objects->GetPosition(static_cast<GamePhysicsObject*>(object)).position);
			std::ranges::sort(centres);
			auto [from, to] = std::ranges::unique(centres);
			centres.erase(from, to);
			return centres;
		}

		/// The cells to place and keep around centres: what comes into reach is queued, nearest last, and what goes out of
		/// keeping is let go
		void Reach(State& state, std::vector<Centre> centres)
		{
			state.sweepsQueued.clear();
			std::map<std::uint32_t, int> cutting;
			for (const auto& [centre, height] : centres)
			{
				double low[2] = {(centre.x - KeepCells) * CellSize, (centre.y - KeepCells) * CellSize};
				double high[2] = {(centre.x + KeepCells + 1) * CellSize, (centre.y + KeepCells + 1) * CellSize};
				partition::Bounds box{{low[0], low[1], 0.0}, {high[0], high[1], 0.0}};
				SeasAround(state, *state.level, box);
				InstancesAround(state, box);
			}
			std::unordered_map<CellKey, int, CellHash> wanted;
			std::unordered_set<CellKey, CellHash> kept;
			std::unordered_map<CellKey, double, CellHash> lowest;
			for (const auto& [centre, height] : centres)
			{
				for (int dy = -KeepCells; dy <= KeepCells; ++dy)
				{
					for (int dx = -KeepCells; dx <= KeepCells; ++dx)
					{
						CellKey key{centre.x + dx, centre.y + dy};
						const int away = std::max(std::abs(dx), std::abs(dy));
						if (away <= ReachCells)
						{
							auto [low, first] = lowest.try_emplace(key, height * HighOver * 0.5);
							low->second = std::min(low->second, height * HighOver * 0.5);
							state.sweepCells.AnyAt(key, [&](std::uint32_t cell) {
								if (!state.sweepsCut.contains(cell) && !state.sweepsCutting.contains(cell) &&
									height * HighOver * 0.5 <= state.level->sweeps.BoundsOf(cell).max.z + HighOver)
								{
									auto [at, added] = cutting.try_emplace(cell, away);
									at->second = std::min(at->second, away);
								}
								return false;
							});
						}
						if (!state.cells.AnyAt(key, [](std::uint32_t) { return true; }))
							continue;
						kept.insert(key);
						if (away > ReachCells)
							continue;
						auto [at, added] = wanted.try_emplace(key, away);
						if (!added)
							at->second = std::min(at->second, away);
					}
				}
			}
			for (const auto& [key, distance] : wanted)
			{
				if (state.wanted.contains(key))
					continue;
				state.cells.AnyAt(key, [&](std::uint32_t index) {
					if (!Done(state.placements[index]))
						state.pending.push_back(index);
					return false;
				});
			}
			auto leave = [&](const CellKey& key) {
				state.cells.AnyAt(key, [&](std::uint32_t index) {
					const auto& placement = state.placements[index];
					if (Releasable(placement) && !InAny(placement, kept))
						state.going.push_back(index);
					return false;
				});
			};
			for (const auto& key : state.kept)
			{
				if (!kept.contains(key))
					leave(key);
			}
			for (const auto& key : state.forced)
			{
				if (!kept.contains(key))
					leave(key);
			}
			state.forced.clear();
			state.wanted = std::move(wanted);
			state.wantedOf = state.placements.size();
			state.kept = std::move(kept);
			state.centres = std::move(centres);
			state.lowest = std::move(lowest);
			SortPending(state);
			std::vector<std::pair<int, std::uint32_t>> order;
			for (const auto& [cell, away] : cutting)
				order.emplace_back(away, cell);
			std::ranges::sort(order, std::greater{});
			for (const auto& [away, cell] : order)
				state.sweepsQueued.push_back(cell);
		}

		/// Sweep cells to be cut started, and those that are done taken in. first: all of them now
		void UpdateCuts(State& state, bool first)
		{
			bool added = false;
			do
			{
				while (!state.sweepsQueued.empty() && (first || state.sweepsCutting.size() < SweepJobs))
				{
					auto cell = state.sweepsQueued.back();
					state.sweepsQueued.pop_back();
					if (!state.sweepsCut.contains(cell) && !state.sweepsCutting.contains(cell))
						state.sweepsCutting.emplace(cell, StartCut(state, cell));
				}
				for (auto it = state.sweepsCutting.begin(); it != state.sweepsCutting.end();)
				{
					if (!first && it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
					{
						++it;
						continue;
					}
					AddCut(state, it->first, it->second.get());
					it = state.sweepsCutting.erase(it);
					added = true;
				}
			} while (first && !state.sweepsQueued.empty());
			if (added)
				SortPending(state);
		}

		/// Placements around players and awake objects, a few a tick or frame. The first time all at once
		void PlaceAroundActivity(State& state, std::span<const math::Vector3d> players)
		{
			bool first = !state.placed;
			state.placed = true;
			auto centres = Centres(state, players);
			if (first || centres != state.centres || !state.forced.empty())
				Reach(state, std::move(centres));
			UpdateCuts(state, first);
			auto started = Clock::now();
			int done = 0;
			auto inTime = [&] { return first || done == 0 || Clock::now() - started < ServerPlaceTime; };
			if (!state.going.empty())
			{
				// what touches them stays asleep, and nothing near is awake
				ActiveObjects(state.environment, state.active);
				auto before = state.active;
				std::ranges::sort(before);
				while (!state.going.empty() && inTime())
				{
					auto index = state.going.back();
					state.going.pop_back();
					const auto& placement = state.placements[index];
					if (Releasable(placement) && !InAny(placement, state.kept))
					{
						UnplaceTracked(state, index);
						++done;
					}
				}
				ActiveObjects(state.environment, state.active);
				for (auto* object : state.active)
				{
					if (!std::ranges::binary_search(before, object))
						Virtual<void (*)(void*)>(object, PhysicsSlots().sleep)(object);
				}
			}
			if (!state.asked)
				AskWorkers(state, first);
			const bool workers = Maker().HasWorkers() && !first;
			constexpr auto Seen = std::numeric_limits<std::size_t>::max();
			std::size_t waiting = 0;
			bool seen = false;
			for (auto i = state.pending.size(); i-- > 0 && waiting < MostWaiting && inTime();)
			{
				const auto index = state.pending[i];
				const auto& placement = state.placements[index];
				const bool wanted = !Done(placement) && InAny(placement, state.wanted);
				if (wanted && workers && placement.key && !(placement.made && placement.made->Made()))
				{
					// what was idle can have been let go since they were asked
					state.asked = state.asked && placement.made;
					++waiting;
					continue;
				}
				if (wanted)
				{
					PlaceTracked(state, index);
					++done;
				}
				else if (!placement.object)
					KeepIdle(state, index);
				state.pending[i] = Seen;
				seen = true;
			}
			if (seen)
				std::erase(state.pending, Seen);
			FreeIdle(state);
		}

		/// CPhysicsObject's IVP object, its core, and the core's radius and speed
		struct CoreLayout
		{
			std::ptrdiff_t objectIvp = 0;
			std::ptrdiff_t ivpCore = 0;
			std::ptrdiff_t radius = 0;
			std::ptrdiff_t speed = 0;
		};

		/// Null where this build's aren't known
		const CoreLayout* KnownCoreLayout()
		{
			static const std::optional<CoreLayout> known = []() -> std::optional<CoreLayout> {
				auto objectIvp = sites::PhysicsObjectIvp.Get();
				auto ivpCore = sites::IvpObjectCore.Get();
				auto radius = sites::IvpCoreRadius.Get();
				auto speed = sites::IvpCoreSpeed.Get();
				if (!objectIvp || !ivpCore || !radius || !speed)
				{
					Log::Warning("level physics: an awake object's size isn't known, what's made around it is {} wide", GuardReach * 2);
					return std::nullopt;
				}
				return CoreLayout{*objectIvp, *ivpCore, *radius, *speed};
			}();
			return known ? &*known : nullptr;
		}

		/// How far from its centre an object can reach by the end of a step this long
		double StepReach(const void* object, float seconds)
		{
			const auto* layout = KnownCoreLayout();
			if (!layout)
				return GuardReach;
			auto ivp = ReadAt<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(object) + layout->objectIvp);
			auto core = ivp ? ReadAt<std::uintptr_t>(ivp + layout->ivpCore) : 0;
			if (!core)
				return GuardReach;
			auto radius = ReadAt<float>(core + layout->radius);
			auto speed = ReadAt<math::Vector3f>(core + layout->speed);
			double metres = radius + math::Length(math::Vector3d(speed)) * std::max(seconds, 0.0f) * 2.0;
			double reach = metres * InchesPerMetre + GuardMargin;
			// a body gone NaN, or one bigger than a map: what it was before
			if (!std::isfinite(reach))
				return GuardReach;
			return std::min(reach, MaxGuardReach);
		}

		/// Before a step: what each awake object can reach in it is placed, at once where it isn't yet, so nothing
		/// moves where the map isn't. The rest of its cells comes with the others, nearest first
		void PlaceAroundAwake(State& state, float seconds)
		{
			auto* objects = DoublePhysicsObjects();
			ActiveObjects(state.environment, state.active);
			std::optional<Clock::time_point> started;
			int placed = 0;
			for (auto* object : state.active)
			{
				auto at = objects->GetPosition(static_cast<GamePhysicsObject*>(object)).position;
				if (!std::isfinite(at.x) || !std::isfinite(at.y))
					continue;
				double reach = StepReach(object, seconds);
				double low[2] = {at.x - reach, at.y - reach};
				double high[2] = {at.x + reach, at.y + reach};
				partition::Bounds box{{low[0], low[1], 0.0}, {high[0], high[1], 0.0}};
				SeasAround(state, *state.level, box);
				InstancesAround(state, box);
				CutSweepsNow(state, box);
				// well before it gets there: vphysics can miss what's made right in front of a fast one
				const double ahead = std::max(HighOver, reach * 16.0);
				for (auto y = CellIndex(low[1]); y <= CellIndex(high[1]); ++y)
				{
					for (auto x = CellIndex(low[0]); x <= CellIndex(high[0]); ++x)
					{
						// all it has is placed
						if (state.pending.empty() && state.below.empty() && state.wantedOf == state.placements.size() && state.wanted.contains({x, y}))
							continue;
						bool any = false;
						state.cells.AnyAt({x, y}, [&](std::uint32_t index) {
							const auto& placement = state.placements[index];
							if (Done(placement) || placement.max[0] < low[0] || placement.min[0] > high[0] || placement.max[1] < low[1] ||
								placement.min[1] > high[1] || placement.high < at.z - ahead || placement.low > at.z + ahead)
								return false;
							if (!started)
								started = Clock::now();
							PlaceTracked(state, index);
							++placed;
							any = true;
							return false;
						});
						if (any)
							state.forced.push_back({x, y});
					}
				}
			}
			if (!started)
				return;
			auto took = std::chrono::duration<double, std::milli>(Clock::now() - *started).count();
			if (took >= 4.0)
				Log::Info("level physics: {} objects made at once around awake objects, in {:.1f} ms", placed, took);
		}

		using SimulateFn = void (*)(void* environment, float deltaTime);

		struct SimulateHook
		{
			std::optional<Detour> detour;
			SimulateFn original = nullptr;
			bool tried = false;
		};

		SimulateHook& Simulating()
		{
			static SimulateHook hook;
			return hook;
		}

		/// IPhysicsEnvironment::Simulate
		void SimulateDetour(void* environment, float deltaTime)
		{
			for (bool client : {false, true})
			{
				auto& state = Current(client);
				if (state.aroundActivity && environment == state.environment && state.level && state.level == level::CurrentLevel())
					PlaceAroundAwake(state, deltaTime);
			}
			Simulating().original(environment, deltaTime);
		}

		bool HookSimulate(void* environment)
		{
			auto& hook = Simulating();
			if (hook.tried)
				return hook.detour.has_value();
			hook.tried = true;
			auto* function = (*static_cast<void* const* const*>(environment))[PhysicsSlots().simulate];
			// out of GMX's switch, as the server's environments come and go with its levels
			Detour::SwitchRole role(false);
			auto detour = Detour::Create(function, reinterpret_cast<void*>(&SimulateDetour));
			if (!detour)
			{
				Log::Warning("level physics: {}", detour.error());
				return false;
			}
			hook.original = detour->Original<SimulateFn>();
			if (auto enabled = detour->Enable(); !enabled)
			{
				Log::Warning("level physics: {}", enabled.error());
				return false;
			}
			hook.detour.emplace(std::move(*detour));
			return true;
		}

		void ForgetActivity(State& state)
		{
			state.aroundActivity = false;
			state.silent = nullptr;
			state.cells.Clear();
			state.wanted.clear();
			state.wantedOf = 0;
			state.kept.clear();
			state.centres.clear();
			state.going.clear();
			state.forced.clear();
			state.idle.clear();
			state.idleCost = 0;
			state.lowest.clear();
			state.below.clear();
			state.sweepCells.Clear();
			state.sweepsCut.clear();
			state.sweepsQueued.clear();
			state.sweepsCutting.clear();
			state.asked = false;
			if (!maker)
				return;
			maker->Cancel(SideOf(state));
			auto milliseconds = [](Clock::duration time) { return std::chrono::duration<double, std::milli>(time).count(); };
			if (auto counts = maker->TakeCounts(); counts.byWorkers)
				Log::Info("level physics: {} collides made by workers, {} at once in {:.0f} ms, {} waited for in {:.0f} ms", counts.byWorkers,
					counts.here, milliseconds(counts.hereTime), counts.waits, milliseconds(counts.waitTime));
		}

		/// Places around players and awake objects unless -gmx_all_collision, or where this build's vphysics
		/// isn't known well enough
		void StartAroundActivity(State& state)
		{
			ForgetActivity(state);
			if (platform::HasLaunchOption(AllCollisionOption) || !DoublePhysicsObjects())
				return;
			state.silent = FindSilentFlag(state.environment);
			if (!state.silent || !HookSimulate(state.environment))
			{
				state.silent = nullptr;
				return;
			}
			IndexCells(state);
			for (std::uint32_t cell = 0; cell < state.level->sweeps.CellCount(); ++cell)
			{
				const auto& b = state.level->sweeps.BoundsOf(cell);
				state.sweepCells.Add(cell, {{CellIndex(b.min.x), CellIndex(b.min.y)}, {CellIndex(b.max.x), CellIndex(b.max.y)}});
			}
			state.aroundActivity = true;
			Log::Info("map {}: the {}'s objects are made around players and awake objects, in {} cells", state.level->name,
				state.client ? "client" : "server", state.cells.CellCount());
		}
	}

	namespace
	{
		/// Whether an environment is still one of vphysics' own
		bool Active(void* physics, void* environment)
		{
			for (int i = 0;; ++i)
			{
				auto* active = Virtual<GetEnvironmentFn>(physics, PhysicsSlots().getActiveEnvironmentByIndex)(physics, i);
				if (!active)
					return false;
				if (active == environment)
					return true;
			}
		}

		/// Lets go of what was made in the state's environment. gone: vphysics destroyed it
		void ForgetEnvironment(State& state, bool gone)
		{
			ForgetActivity(state);
			if (gone)
			{
				for (const auto& placement : state.placements)
				{
					if (placement.fluid)
						RemoveClientFluid(placement.fluid);
				}
				state.shapes.reset();
			}
			state.placements.clear();
			// it took its objects with it, not the collides they were made from
			if (maker && gone)
				maker->FreeUnused();
			state.placed = false;
			state.pending.clear();
			state.retired.clear();
			state.fluids.reset();
			state.level.reset();
			state.worldEntity = nullptr;
			state.environment = nullptr;
		}

		using DestroyEnvironmentFn = void (*)(void* physics, void* environment);

		struct DestroyEnvironmentHook
		{
			std::optional<Detour> detour;
			DestroyEnvironmentFn original = nullptr;
			bool tried = false;
		};

		DestroyEnvironmentHook& DestroyingEnvironments()
		{
			static DestroyEnvironmentHook hook;
			return hook;
		}

		/// IPhysics::DestroyEnvironment. The next environment can be made at the same address
		void DestroyEnvironmentDetour(void* physics, void* environment)
		{
			DestroyingEnvironments().original(physics, environment);
			for (bool client : {false, true})
			{
				auto& state = Current(client);
				if (!environment || environment != state.environment)
					continue;
				ForgetEnvironment(state, true);
				if (client)
					TrackClientEnvironment(nullptr);
			}
		}

		void HookDestroyEnvironment(void* physics)
		{
			auto& hook = DestroyingEnvironments();
			if (hook.tried)
				return;
			hook.tried = true;
			auto* function = (*static_cast<void* const* const*>(physics))[PhysicsSlots().destroyEnvironment];
			// out of GMX's switch: a level's environment can go after GMX is off
			Detour::SwitchRole role(false);
			auto detour = Detour::Create(function, reinterpret_cast<void*>(&DestroyEnvironmentDetour));
			if (!detour)
				return Log::Warning("level physics: {}", detour.error());
			hook.original = detour->Original<DestroyEnvironmentFn>();
			if (auto enabled = detour->Enable(); !enabled)
				return Log::Warning("level physics: {}", enabled.error());
			hook.detour.emplace(std::move(*detour));
		}
	}

	void SetCollisionWorkers(std::size_t workers)
	{
		delete maker;
		StartMaker(workers);
	}

	void SetClientEnvironment(void* const* global)
	{
		clientEnvironmentGlobal = global;
	}

	namespace
	{
		/// physics_performanceparams_t
		struct PerformanceSettings
		{
			int collisionsPerTimestep;
			int collisionChecksPerTimestep;
			/// in/s
			float maxVelocity;
			/// deg/s
			float maxAngularVelocity;
			float lookAheadWorld;
			float lookAheadObject;
			float minFrictionMass;
			float maxFrictionMass;
		};
		/// The server's, and the client's own
		constexpr float StockMaxVelocity = 4000.0f, StockClientMaxVelocity = 2000.0f;
		constexpr float LevelMaxVelocity = 1000000.0f;
		/// Set as 7200 and 3600 with a step of 1/66 s, and kept by the step, which is 0.015 s from then on
		constexpr float StockMaxAngularVelocity = 7200.0f / 66.0f / 0.015f, StockClientMaxAngularVelocity = 3600.0f / 66.0f / 0.015f;
		/// Past about 100,000 vphysics' drag stops a spinning object dead
		constexpr float LevelMaxAngularVelocity = 36000.0f;

		/// GMX maps are too big for the game's own limits. One a server has set itself stays
		void RaiseSpeedLimits(void* environment, bool client)
		{
			const auto& slots = *KnownSlots();
			PerformanceSettings settings{};
			Virtual<void (*)(void*, PerformanceSettings*)>(environment, slots.getPerformanceSettings)(environment, &settings);
			if (std::abs(settings.maxVelocity - (client ? StockClientMaxVelocity : StockMaxVelocity)) < 1.0f)
				settings.maxVelocity = LevelMaxVelocity;
			if (std::abs(settings.maxAngularVelocity - (client ? StockClientMaxAngularVelocity : StockMaxAngularVelocity)) < 1.0f)
				settings.maxAngularVelocity = LevelMaxAngularVelocity;
			Virtual<void (*)(void*, const PerformanceSettings*)>(environment, slots.setPerformanceSettings)(environment, &settings);
		}
	}

	void UpdateLevelPhysics(bool client, const std::optional<math::Vector3d>& player, std::span<const math::Vector3d> players)
	{
		auto& state = Current(client);
		auto near = client && player ? std::span(&*player, 1) : players;
		const auto& interfaces = PhysicsInterfaces();
		const auto* known = KnownSlots();
		if (!interfaces.physics || !known)
			return;
		const auto& slots = *known;
		HookDestroyEnvironment(interfaces.physics);
		auto* global = clientEnvironmentGlobal.load();
		auto* clientEnvironment = global ? *global : nullptr;
		void* environment = nullptr;
		if (client)
			environment = clientEnvironment;
		else
		{
			// the first that isn't the client's
			for (int i = 0;; ++i)
			{
				auto* active = Virtual<GetEnvironmentFn>(interfaces.physics, PhysicsSlots().getActiveEnvironmentByIndex)(interfaces.physics, i);
				if (!active || active != clientEnvironment)
				{
					environment = active;
					break;
				}
			}
		}
		if (environment != state.environment)
		{
			ForgetEnvironment(state, state.environment && !Active(interfaces.physics, state.environment));
			state.environment = environment;
			if (client)
				TrackClientEnvironment(environment);
		}
		if (!environment)
			return;
		// with the delete queue on (the server's), a destroyed object stays in the world until the queue is cleaned up
		FollowLiquids(state);
		std::erase_if(state.retired, [&](const Retired& retired) {
			return !Virtual<IsCollisionModelUsedFn>(environment, slots.isCollisionModelUsed)(environment, retired.collide);
		});
		if (maker)
			maker->FreeUnused();

		auto level = level::CurrentLevel();
		if (level == state.level)
		{
			if (level && state.aroundActivity)
				PlaceAroundActivity(state, near);
			else if (level)
				PlaceInReach(state, player);
			return;
		}
		for (auto& placement : state.placements)
		{
			Unplace(state, placement);
			if (placement.shape)
				state.retired.push_back({placement.shape, state.shapes});
		}
		ForgetActivity(state);
		state.placements.clear();
		state.placed = false;
		state.pending.clear();
		state.level.reset();
		state.shapes.reset();
		if (!level)
			return;
		if (!state.worldEntity)
		{
			int count = 0;
			auto* const* objects = Virtual<GetObjectListFn>(environment, PhysicsSlots().getObjectList)(environment, &count);
			state.worldEntity = FindWorldEntity(objects, count);
			if (!state.worldEntity)
				return;
		}
		state.level = level;
		RaiseSpeedLimits(environment, client);
		state.shapes = LevelInstanceShapes();
		// what the environment has before the map's are made
		if (client)
			TrackClientEnvironment(environment);
		Make(state, *level);
		StartAroundActivity(state);
		if (state.aroundActivity)
			PlaceAroundActivity(state, near);
		else
		{
			MakeSweeps(state, *level);
			for (const auto& instance : level->instances)
			{
				if (state.shapes && (instance.flags & gmxmap::InstanceSolid) && state.shapes->Collide(instance.model))
				{
					AddInstance(state, {{instance.origin[0], instance.origin[1], instance.origin[2]}, static_cast<float>(level::InstanceRadius(*level, instance)),
										   instance.model, level::InstanceAngles(instance)});
				}
			}
			PlaceInReach(state, player);
		}
	}

	void UpdateLevelPhysics(std::span<const math::Vector3d> players)
	{
		UpdateLevelPhysics(false, std::nullopt, players);
	}

	void UpdateClientLevelPhysics(const std::optional<math::Vector3d>& player)
	{
		UpdateLevelPhysics(true, player, {});
	}

	InstanceShapes::~InstanceShapes()
	{
		auto* collision = PhysicsInterfaces().collision;
		const auto* slots = KnownSlots();
		for (auto& model : models_)
		{
			if (model.collide && collision && slots)
				Virtual<void (*)(void*, void*)>(collision, slots->vcollideUnload)(collision, model.vcollide);
		}
	}

	void InstanceShapes::IndexSolids(const level::Level& level)
	{
		std::vector<float> reach;
		for (const auto& plant : level.foliageModels)
		{
			const auto& model = level.models[plant.model];
			// a trunk's model has the crown in its bounds, but isn't higher than them
			bool solid = (plant.flags & gmxmap::InstanceSolid) && Collide(plant.model);
			reach.push_back(solid ? std::max(model.boundsMax[2], 64.0f) : 0.0f);
		}
		plants_.Index(level, std::move(reach));
		for (std::uint32_t i = 0; i < level.instances.size(); ++i)
		{
			const auto& instance = level.instances[i];
			if (!(instance.flags & gmxmap::InstanceSolid) || !Collide(instance.model))
				continue;
			auto radius = std::nextafter(static_cast<float>(level::InstanceRadius(level, instance)), std::numeric_limits<float>::infinity());
			solids_.push_back({{instance.origin[0], instance.origin[1], instance.origin[2]}, radius, i});
		}
		solids_.shrink_to_fit();
		std::vector<std::pair<std::uint64_t, std::uint32_t>> entries;
		entries.reserve(solids_.size() * 2);
		for (std::uint32_t s = 0; s < solids_.size(); ++s)
		{
			const auto& solid = solids_[s];
			for (auto y = CellOf(solid.origin[1] - solid.radius); y <= CellOf(solid.origin[1] + solid.radius); ++y)
				for (auto x = CellOf(solid.origin[0] - solid.radius); x <= CellOf(solid.origin[0] + solid.radius); ++x)
					entries.emplace_back(CellKey(x, y), s);
		}
		std::sort(entries.begin(), entries.end());
		cellSolids_.resize(entries.size());
		for (std::size_t i = 0; i < entries.size(); ++i)
		{
			const auto& [key, s] = entries[i];
			if (cells_.empty() || cells_.back().key != key)
				cells_.push_back({key, static_cast<std::uint32_t>(i), 0});
			++cells_.back().count;
			cellSolids_[i] = s;
		}
		cells_.shrink_to_fit();
		cellGrid_.Index(cells_);
	}

	InstanceShapes::Solid InstanceShapes::SolidOf(const Kept& kept) const
	{
		const auto& instance = level_->instances[kept.instance];
		return {{kept.origin[0], kept.origin[1], kept.origin[2]}, kept.radius, instance.model, level::InstanceAngles(instance)};
	}

	void InstanceShapes::PlantsNear(const partition::Bounds& box, const std::function<void(const Solid&)>& fn) const
	{
		plants_.ForEachNear(*level_, box, [&](const gmxmap::FoliageCell& cell, const gmxmap::Foliage& plant, float reach) {
			Solid solid{};
			gmxmap::FoliageOrigin(cell, plant, solid.origin);
			solid.radius = reach;
			solid.model = level_->foliageModels[plant.model].model;
			solid.angles = {0.0f, gmxmap::FoliageYaw(plant), 0.0f};
			fn(solid);
		});
	}

	std::shared_ptr<const InstanceShapes> LevelInstanceShapes()
	{
		static std::mutex mutex;
		// never destroyed, as the states
		static auto& loaded = *new std::atomic<std::shared_ptr<const InstanceShapes>>;
		auto level = level::CurrentLevel();
		auto current = [&] {
			auto shapes = loaded.load();
			// the same address and still alive: the same level
			return shapes && shapes->level_ == level.get() && !shapes->loadedFor_.expired() ? shapes : nullptr;
		};
		if (level)
		{
			if (auto shapes = current())
				return shapes;
		}
		std::scoped_lock lock(mutex);
		if (!level)
		{
			loaded.store(nullptr);
			return nullptr;
		}
		if (auto shapes = current())
			return shapes;
		const auto& interfaces = PhysicsInterfaces();
		const auto* known = KnownSlots();
		if (!interfaces.collision || !interfaces.surfaceProps || !known)
			return nullptr;
		const auto& slots = *known;
		auto started = std::chrono::steady_clock::now();
		auto shapes = std::make_shared<InstanceShapes>();
		shapes->models_.resize(level->models.size());
		std::vector<bool> wanted(level->models.size());
		for (const auto& instance : level->instances)
		{
			if (instance.flags & gmxmap::InstanceSolid)
				wanted[instance.model] = true;
		}
		for (const auto& plant : level->foliageModels)
		{
			if (plant.flags & gmxmap::InstanceSolid)
				wanted[plant.model] = true;
		}
		int loadedCount = 0;
		for (std::size_t m = 0; m < level->models.size(); ++m)
		{
			const auto& record = level->models[m];
			if (!wanted[m] || record.kind != gmxmap::StudioModel)
				continue;
			auto path = world::Normalized(level->String(record.name));
			if (path.ends_with(".mdl"))
				path.resize(path.size() - 4);
			auto bytes = engine::ReadGameFile(path + ".phy");
			// phyheader_t: its size, id, solid count and checksum
			if (!bytes || bytes->size() < 16)
				continue;
			std::int32_t headerSize = 0, solidCount = 0;
			std::memcpy(&headerSize, bytes->data(), 4);
			std::memcpy(&solidCount, bytes->data() + 8, 4);
			if (headerSize < 16 || static_cast<std::size_t>(headerSize) >= bytes->size() || solidCount < 1)
				continue;
			auto& model = shapes->models_[m];
			Virtual<void (*)(void*, void*, int, const char*, int, bool)>(interfaces.collision, slots.vcollideLoad)(interfaces.collision,
				model.vcollide, solidCount, reinterpret_cast<const char*>(bytes->data() + headerSize),
				static_cast<int>(bytes->size() - static_cast<std::size_t>(headerSize)), false);
			void** solids = nullptr;
			std::memcpy(&solids, model.vcollide + slots.collideSolids, sizeof(solids));
			std::uint16_t count = 0;
			std::memcpy(&count, model.vcollide, sizeof(count));
			if (!solids || (count & 0x7fff) == 0)
				continue;
			model.collide = solids[0];
			// the solid's surfaceprop, as the model's $surfaceprop names it
			const char* keys = nullptr;
			std::memcpy(&keys, model.vcollide + slots.collideKeyValues, sizeof(keys));
			std::string surface = "default";
			if (keys)
			{
				std::string_view text(keys);
				if (auto at = text.find("\"surfaceprop\""); at != std::string_view::npos)
				{
					auto open = text.find('"', at + 13);
					auto close = open == std::string_view::npos ? open : text.find('"', open + 1);
					if (close != std::string_view::npos)
						surface = std::string(text.substr(open + 1, close - open - 1));
				}
			}
			model.surface = std::max(0, Virtual<GetSurfaceIndexFn>(interfaces.surfaceProps, PhysicsSlots().getSurfaceIndex)(interfaces.surfaceProps,
				surface.c_str()));
			++loadedCount;
		}
		shapes->level_ = level.get();
		shapes->IndexSolids(*level);
		shapes->loadedFor_ = level;
		auto indexBytes = shapes->solids_.capacity() * sizeof(InstanceShapes::Kept) + shapes->cells_.capacity() * sizeof(InstanceShapes::Cell) +
			shapes->cellGrid_.Bytes() + shapes->cellSolids_.capacity() * sizeof(std::uint32_t) + shapes->plants_.Bytes();
		Log::Info("map {}: {} instance models' collision loaded, {} solid instances in {} cells ({:.1f} MB), in {:.0f} ms", level->name,
			loadedCount, shapes->solids_.size(), shapes->cells_.size(), indexBytes / 1048576.0,
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
		loaded.store(shapes);
		return shapes;
	}

	void TraceCollide(const std::byte* ray, const void* collide, const math::Vector3f& angles, std::byte* trace)
	{
		auto* collision = PhysicsInterfaces().collision;
		const auto* slots = KnownSlots();
		if (!collision || !collide || !slots)
			return;
		Vector3f origin{0.0f, 0.0f, 0.0f};
		Vector3f turned{angles.x, angles.y, angles.z};
		Virtual<void (*)(void*, const std::byte*, const void*, const Vector3f*, const Vector3f*, std::byte*)>(collision, slots->traceBox)(
			collision, ray, collide, &origin, &turned, trace);
	}
}

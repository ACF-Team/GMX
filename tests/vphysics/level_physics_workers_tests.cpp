#include "gmx/vphysics/level_physics.h"

#include "gmx/level/level.h"
#include "gmx/vphysics/static_objects.h"
#include "gmx/vphysics/vphysics_patch.h"
#include "level/test_level.h"
#include "vphysics/game_vphysics.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

// The world's collision made on workers against the same made on the main thread, in environments of the game's own
// vphysics.dll: what ends up in them, where bodies come to rest, and maps coming and going meanwhile

using namespace gmx;
using namespace gmx::vphysics;
using namespace gmx::vphysics::test;

namespace
{
	constexpr double TileSize = 4096.0;
	/// Half as far as the town goes
	constexpr double Half = TileSize * 7;
	constexpr double RoadHeight = 260.0;

	/// The ground's height, between 0 and 200
	double Ground(double x, double y)
	{
		return 100.0 + 50.0 * std::sin(x / 700.0) + 50.0 * std::cos(y / 900.0);
	}

	/// Bumpy ground of colliding meshes, a hull on each tile, roads over it, and the small test map's flat ground and sea below
	std::shared_ptr<const level::Level> Town(int tilesAcross = 14)
	{
		auto level = level::test::MakeLevel();
		level->name = "town";
		level->world.tileSize = TileSize;
		level->tiles.clear();
		constexpr int MeshesAcross = 4, CellsAcross = 8;
		constexpr double MeshSize = TileSize / MeshesAcross, CellSize = MeshSize / CellsAcross;
		for (int ty = -tilesAcross / 2; ty < tilesAcross / 2; ++ty)
		{
			for (int tx = -tilesAcross / 2; tx < tilesAcross / 2; ++tx)
			{
				gmxmap::Tile tile{};
				tile.index[0] = tx;
				tile.index[1] = ty;
				tile.lodNode = gmxmap::NoIndex;
				tile.meshFirst = static_cast<std::uint32_t>(level->meshes.size());
				tile.pieceCount = 1;
				tile.boundsMax[0] = tile.boundsMax[1] = static_cast<float>(TileSize);
				tile.boundsMax[2] = 200.0f;
				for (int m = 0; m < MeshesAcross * MeshesAcross; ++m)
				{
					const double x0 = m % MeshesAcross * MeshSize, y0 = m / MeshesAcross * MeshSize;
					gmxmap::Mesh mesh{};
					mesh.vertexFirst = static_cast<std::uint32_t>(level->shapeVertices.size());
					mesh.indexFirst = static_cast<std::uint32_t>(level->indices.size());
					mesh.flags = gmxmap::MeshCollides;
					for (int j = 0; j <= CellsAcross; ++j)
					{
						for (int i = 0; i <= CellsAcross; ++i)
						{
							const double x = x0 + i * CellSize, y = y0 + j * CellSize;
							level->shapeVertices.push_back({{static_cast<float>(x), static_cast<float>(y),
								static_cast<float>(Ground(tx * TileSize + x, ty * TileSize + y))}, 0});
						}
					}
					auto point = [](int i, int j) { return static_cast<std::uint16_t>(j * (CellsAcross + 1) + i); };
					for (int j = 0; j < CellsAcross; ++j)
					{
						for (int i = 0; i < CellsAcross; ++i)
						{
							for (auto index : {point(i, j), point(i + 1, j + 1), point(i + 1, j), point(i, j), point(i, j + 1), point(i + 1, j + 1)})
								level->indices.push_back(index);
						}
					}
					mesh.vertexCount = (CellsAcross + 1) * (CellsAcross + 1);
					mesh.indexCount = CellsAcross * CellsAcross * 6;
					level->meshes.push_back(mesh);
					level->meshBounds.push_back({{x0, y0, 0.0}, {x0 + MeshSize, y0 + MeshSize, 200.0}});
				}
				tile.meshCount = MeshesAcross * MeshesAcross;
				level->tiles.push_back(tile);
			}
		}

		gmxsweep::Data roads;
		roads.profiles.push_back({0, 1});
		roads.sections.push_back({gmxmap::NoIndex, 0, 2, 0});
		roads.points.push_back({50.0f, 0.0f});
		roads.points.push_back({-50.0f, 0.0f});
		const int reach = static_cast<int>(TileSize * tilesAcross / 2 / gmxmap::SweepCellSize);
		for (int cy = -reach; cy < reach; ++cy)
		{
			for (int cx = -reach; cx < reach; ++cx)
			{
				gmxmap::SweepCell cell{};
				cell.index[0] = cx;
				cell.index[1] = cy;
				cell.sweepFirst = static_cast<std::uint32_t>(roads.sweeps.size());
				const auto side = static_cast<float>(gmxmap::SweepCellSize);
				for (float x = 500.0f; x < side; x += 1000.0f)
				{
					gmxmap::Sweep sweep{};
					sweep.rowFirst = static_cast<std::uint32_t>(roads.rows.size());
					sweep.flags = gmxmap::SweepCollides;
					sweep.scale[0] = sweep.scale[1] = 0.25f;
					for (float y = 0.0f; y <= side; y += side / 32.0f)
					{
						gmxmap::SweepRow row{};
						row.position[0] = x;
						row.position[1] = y;
						row.position[2] = static_cast<float>(RoadHeight);
						row.right[0] = 32767;
						row.up[2] = 32767;
						row.radius = 1.0f;
						row.along = y;
						roads.rows.push_back(row);
						++sweep.rowCount;
					}
					roads.sweeps.push_back(sweep);
					++cell.sweepCount;
				}
				cell.boundsMax[0] = cell.boundsMax[1] = side;
				cell.boundsMax[2] = static_cast<float>(RoadHeight);
				roads.cells.push_back(cell);
			}
		}
		std::string error;
		EXPECT_TRUE(level->sweeps.Load(std::move(roads), 1, error)) << error;
		return level;
	}

	constexpr int CreatePolyObjectSlot = 7, SetGravitySlot = 3, WakeSlot = 24, SetVelocitySlot = 49, GetVelocitySlot = 51, GetCollideSlot = 73, GetNameSlot = 74;

	/// A server and its client with their environments
	class LevelPhysicsWorkers : public testing::Test
	{
	protected:
		void SetUp() override
		{
			if (!LoadGameVphysics())
				GTEST_SKIP() << "no vphysics.dll";
			SetClientEnvironment(&client_);
			patched_.emplace();
			box_ = BoxCollide(16.0f);
			seed_ = RandomSeed();
			ASSERT_TRUE(seed_);
		}

		void TearDown() override
		{
			if (!seed_)
				return;
			Stop();
			SetClientEnvironment(nullptr);
			DestroyCollide(box_);
		}

		void MakeServer()
		{
			server_ = CreateEnvironment();
			Prepare(server_, false);
		}

		void MakeClient()
		{
			client_ = CreateEnvironment();
			Prepare(client_, true);
		}

		static void Prepare(void* environment, bool client)
		{
			const Vector3f gravity{0.0f, 0.0f, -600.0f};
			Virtual<void (*)(void*, const Vector3f&)>(environment, SetGravitySlot)(environment, gravity);
			// the game's own limits
			constexpr int GetPerformanceSettingsSlot = 58, SetPerformanceSettingsSlot = 59, MaxVelocity = 2;
			std::array<float, 16> settings{};
			Virtual<void (*)(void*, void*)>(environment, GetPerformanceSettingsSlot)(environment, settings.data());
			settings[MaxVelocity] = client ? 2000.0f : 4000.0f;
			Virtual<void (*)(void*, const void*)>(environment, SetPerformanceSettingsSlot)(environment, settings.data());
			AddWorld(environment, client);
		}

		void DropServer()
		{
			if (auto* environment = std::exchange(server_, nullptr))
				DestroyEnvironment(environment);
		}

		void DropClient()
		{
			if (auto* environment = client_)
				DestroyEnvironment(environment);
			client_ = nullptr;
		}

		void Start(std::size_t workers, const std::shared_ptr<const level::Level>& level)
		{
			Stop();
			SetCollisionWorkers(workers);
			*seed_ = 1;
			// the client's exists first, as the server's is the first that isn't it
			MakeClient();
			MakeServer();
			level::SetCurrentLevel(level);
		}

		void Stop()
		{
			level::SetCurrentLevel(nullptr);
			DropServer();
			DropClient();
			Update({});
		}

		static void Update(const math::Vector3d& player)
		{
			UpdateLevelPhysics({&player, 1});
			UpdateClientLevelPhysics(player);
		}

		void Simulate() const
		{
			for (auto* environment : {server_, client_})
				Virtual<void (*)(void*, float)>(environment, PhysicsSlots().simulate)(environment, 0.015f);
		}

		/// Updates until everything there is around the player is placed
		void Settle(const math::Vector3d& player) const
		{
			// a worker can be kept waiting for a while on a busy computer
			constexpr auto Quiet = std::chrono::milliseconds(200);
			auto changed = std::chrono::steady_clock::now();
			std::size_t before = 0;
			for (int same = 0; same < 30 || std::chrono::steady_clock::now() - changed < Quiet;)
			{
				Update(player);
				auto now = ObjectsIn(server_).size() + ObjectsIn(client_).size();
				same = now == before ? same + 1 : 0;
				if (now != before)
					changed = std::chrono::steady_clock::now();
				before = now;
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		}

		static math::Vector3d PlaceOf(void* object)
		{
			return DoublePhysicsObjects()->GetPosition(static_cast<GamePhysicsObject*>(object)).position;
		}

		using Static = std::tuple<std::string, double, double, double, std::vector<char>>;

		/// The world's objects, each with its name, place and collide
		static std::vector<Static> StaticsIn(void* environment)
		{
			std::vector<Static> statics;
			for (auto* object : ObjectsIn(environment))
			{
				if (!Virtual<IsStaticFn>(object, PhysicsSlots().isStatic)(object))
					continue;
				auto at = PlaceOf(object);
				statics.emplace_back(Virtual<const char* (*)(void*)>(object, GetNameSlot)(object), at.x, at.y, at.z,
					BytesOf(Virtual<void* (*)(void*)>(object, GetCollideSlot)(object)));
			}
			std::ranges::sort(statics);
			return statics;
		}

		/// Collides of the world's objects, each once
		static std::set<void*> CollidesIn(void* environment)
		{
			std::set<void*> collides;
			for (auto* object : ObjectsIn(environment))
			{
				if (Virtual<IsStaticFn>(object, PhysicsSlots().isStatic)(object) &&
					std::string_view(Virtual<const char* (*)(void*)>(object, GetNameSlot)(object)) != "gmx world")
					collides.insert(Virtual<void* (*)(void*)>(object, GetCollideSlot)(object));
			}
			return collides;
		}

		void* Drop(void* environment, const math::Vector3d& from, const Vector3f& velocity) const
		{
			const Vector3f at{static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)}, zero{};
			ObjectParams params;
			params.mass = 50.0f;
			params.name = "body";
			auto* object = Virtual<CreatePolyObjectFn>(environment, CreatePolyObjectSlot)(environment, box_, 0, &at, &zero, &params);
			Virtual<void (*)(void*)>(object, WakeSlot)(object);
			Virtual<void (*)(void*, const Vector3f*, const Vector3f*)>(object, SetVelocitySlot)(object, &velocity, &zero);
			Vector3f given{};
			Virtual<void (*)(void*, Vector3f*, Vector3f*)>(object, GetVelocitySlot)(object, &given, nullptr);
			EXPECT_NEAR(given.z, velocity.z, 1.0f + std::abs(velocity.z) * 0.01f);
			return object;
		}

		void* server_ = nullptr;
		void* client_ = nullptr;
		void* box_ = nullptr;
		std::uint32_t* seed_ = nullptr;
		std::optional<PatchedPolysoups> patched_;
	};
}

TEST_F(LevelPhysicsWorkers, TheSameWorld)
{
	const auto town = Town();
	std::vector<std::vector<Static>> want;
	for (std::size_t workers : {0, 1, 3})
	{
		Start(workers, town);
		std::vector<std::vector<Static>> got;
		// near, along, far, back, and where there's nothing
		for (const auto& player : {math::Vector3d{100, 100, 400}, {5000, 100, 400}, {-20000, 18000, 400}, {100, 100, 400}, {500000, 0, 400}})
		{
			Settle(player);
			got.push_back(StaticsIn(server_));
			got.push_back(StaticsIn(client_));
			EXPECT_EQ(got.back(), got[got.size() - 2]) << "the sides differ";
		}
		EXPECT_GT(got[0].size(), 200u);
		EXPECT_EQ(std::get<0>(got[0].back()), "gmx world");
		if (want.empty())
			want = got;
		for (std::size_t i = 0; i < got.size(); ++i)
			EXPECT_TRUE(got[i] == want[i]) << workers << " workers, " << i << ": " << got[i].size() << " objects, not the same " << want[i].size();
	}
}

/// A soup is made once for both sides, and outlives the side that goes first
TEST_F(LevelPhysicsWorkers, TheSidesShare)
{
	const auto town = Town();
	const math::Vector3d player{100, 100, 400};
	for (std::size_t workers : {0, 2})
	{
		Start(workers, town);
		Settle(player);
		const auto server = CollidesIn(server_), client = CollidesIn(client_);
		std::vector<void*> shared;
		std::ranges::set_intersection(server, client, std::back_inserter(shared));
		EXPECT_EQ(server.size(), client.size());
		// vphysics gives everyone the same collide for a box: the world's own and the sea's
		if (workers == 0)
			EXPECT_LE(shared.size(), 2u);
		else
			EXPECT_EQ(shared.size(), server.size());
		const auto before = StaticsIn(client_);
		DropServer();
		Update(player);
		EXPECT_TRUE(StaticsIn(client_) == before);
		MakeServer();
		Settle(player);
		EXPECT_TRUE(StaticsIn(server_) == before);
	}
}

TEST_F(LevelPhysicsWorkers, TheSameFall)
{
	const auto town = Town();
	const math::Vector3d player{100, 100, 400};
	std::vector<math::Vector3d> want;
	for (std::size_t workers : {0, 0, 1, 3})
	{
		Start(workers, town);
		Settle(player);
		*seed_ = 1;
		std::vector<void*> bodies;
		for (int i = 0; i < 60; ++i)
			bodies.push_back(Drop(i % 2 ? server_ : client_, {i % 8 * 230.0 - 900.0, i / 8 * 210.0 - 800.0, 600.0 + i * 7.0}, {i * 10.0f, -200.0f, -300.0f}));
		std::vector<math::Vector3d> got;
		for (int i = 0; i < 400; ++i)
		{
			Update(player);
			Simulate();
			for (auto* body : bodies)
				got.push_back(PlaceOf(body));
		}
		if (want.empty())
			want = got;
		double most = 0.0;
		for (std::size_t i = 0; i < got.size(); ++i)
			most = std::max(most, math::Length(got[i] - want[i]));
		EXPECT_EQ(most, 0.0) << workers << " workers";
	}
}

/// Bodies thrown about at speed over ground that's only made as they get to it, the player jumping around
TEST_F(LevelPhysicsWorkers, NothingFallsThrough)
{
	const auto town = Town();
	for (std::size_t workers : {0, 1, 3})
	{
		int through = 0, thrown = 0;
		for (unsigned seed = 0; seed < 2; ++seed)
		{
			std::mt19937 random(seed);
			std::uniform_real_distribution<double> unit(-1.0, 1.0);
			Start(workers, town);
			std::vector<void*> bodies;
			math::Vector3d player{0, 0, 400};
			std::map<void*, bool> gone;
			Update(player);
			for (int step = 0; step < 1500; ++step)
			{
				if (step % 300 == 0)
					player = {unit(random) * Half * 0.7, unit(random) * Half * 0.7, 400.0};
				if (step % 10 == 0 && step < 1000)
				{
					const double speed = std::pow(10.0, 2.0 + (unit(random) + 1.0) * 1.15);
					const double turn = unit(random) * 3.14159;
					bodies.push_back(Drop(step % 20 ? server_ : client_, {unit(random) * Half * 0.7, unit(random) * Half * 0.7, 600.0 + (unit(random) + 1.0) * 1500.0},
						{static_cast<float>(std::cos(turn) * speed * 0.5), static_cast<float>(std::sin(turn) * speed * 0.5), static_cast<float>(-speed)}));
					++thrown;
				}
				Update(player);
				Simulate();
				for (auto* body : bodies)
				{
					const auto at = PlaceOf(body);
					if (std::abs(at.x) < Half && std::abs(at.y) < Half && at.z < Ground(at.x, at.y) - 24.0 && !std::exchange(gone[body], true))
						++through;
				}
			}
		}
		EXPECT_EQ(through, 0) << "of " << thrown << " with " << workers << " workers";
	}
}

/// Maps and environments coming and going at any moment, in any order
TEST_F(LevelPhysicsWorkers, ComesAndGoes)
{
	std::vector<std::shared_ptr<const level::Level>> towns{Town(8), Town(8)};
	for (std::size_t workers : {1, 2, 5})
	{
		std::mt19937 random(static_cast<unsigned>(workers));
		std::uniform_real_distribution<double> unit(-1.0, 1.0);
		Stop();
		SetCollisionWorkers(workers);
		math::Vector3d player{};
		std::vector<void*> bodies;
		for (int turn = 0; turn < 400; ++turn)
		{
			switch (random() % 40)
			{
			case 0:
				DropServer();
				bodies.clear();
				break;
			case 1:
				DropClient();
				break;
			case 2:
				level::SetCurrentLevel(nullptr);
				break;
			case 3:
				level::SetCurrentLevel(towns[random() % 2]);
				break;
			case 4:
				// one nobody else keeps
				towns[0].reset();
				towns[0] = Town(8);
				break;
			case 5:
			case 6:
			case 7:
				player = {unit(random) * Half * 0.6, unit(random) * Half * 0.6, 400.0};
				break;
			case 8:
				if (server_)
					bodies.push_back(Drop(server_, player, {0.0f, 0.0f, -2000.0f}));
				break;
			default:
				if (!client_ && random() % 4 == 0)
					MakeClient();
				if (!server_ && client_ && random() % 4 == 0)
					MakeServer();
				Update(player);
				if (server_ && client_)
					Simulate();
				break;
			}
			for (auto* body : bodies)
				ASSERT_TRUE(std::isfinite(PlaceOf(body).z));
		}
		Stop();
	}
	for (auto& town : towns)
		EXPECT_EQ(town.use_count(), 1) << "a job still has it";
}

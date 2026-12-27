#include "gmx/vphysics/level_physics.h"

#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/vphysics/static_objects.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <vector>
#include <windows.h>

// The world's physics objects in environments of the game's own vphysics.dll, run in the test process

using namespace gmx;

/// The names FindWorldEntity looks for
class CWorld
{
public:
	virtual ~CWorld() = default;
};
class C_World
{
public:
	virtual ~C_World() = default;
};

namespace
{
	constexpr int CreateEnvironmentSlot = 5;
	constexpr int DestroyEnvironmentSlot = 6;
	constexpr int ParseSurfaceDataSlot = 1;

	/// Of the client's, else the server's
	class LevelPhysics : public testing::TestWithParam<bool>
	{
	protected:
		void SetUp() override
		{
			auto bin = std::filesystem::absolute(GMX_GAME_BIN_DIR);
			if (!std::filesystem::exists(bin / "vphysics.dll"))
				GTEST_SKIP() << bin << " has no vphysics.dll";
			// as GMX does at startup, before any detour
			Detour::FollowSwitch(true);
			SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
			AddDllDirectory(bin.c_str());
			ASSERT_TRUE(LoadLibraryExW((bin / "vphysics.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS | LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR));
			const auto& interfaces = vphysics::PhysicsInterfaces();
			ASSERT_TRUE(interfaces.physics);
			vphysics::SetClientEnvironment(&clientEnvironment_);
			vphysics::Virtual<int (*)(void*, const char*, const char*)>(interfaces.surfaceProps, ParseSurfaceDataSlot)(interfaces.surfaceProps, "test",
				"\"default\" { \"density\" \"2000\" \"elasticity\" \"0.25\" \"friction\" \"0.8\" }");
		}

		void TearDown() override
		{
			level::SetCurrentLevel(nullptr);
			for (auto* environment : environments_)
				DestroyEnvironment(environment);
			clientEnvironment_ = nullptr;
			if (vphysics::PhysicsInterfaces().physics)
				Update();
			vphysics::SetClientEnvironment(nullptr);
		}

		static void Update()
		{
			if (GetParam())
				vphysics::UpdateClientLevelPhysics();
			else
				vphysics::UpdateLevelPhysics({});
		}

		void* CreateEnvironment()
		{
			auto* physics = vphysics::PhysicsInterfaces().physics;
			return vphysics::Virtual<void* (*)(void*)>(physics, CreateEnvironmentSlot)(physics);
		}

		void DestroyEnvironment(void* environment)
		{
			auto* physics = vphysics::PhysicsInterfaces().physics;
			vphysics::Virtual<void (*)(void*, void*)>(physics, DestroyEnvironmentSlot)(physics, environment);
		}

		/// As the game makes its world's before anything else
		void AddWorld(void* environment)
		{
			const auto& interfaces = vphysics::PhysicsInterfaces();
			const vphysics::Vector3f mins{-8.0f, -8.0f, -8.0f}, maxs{8.0f, 8.0f, 8.0f}, zero{};
			if (!box_)
				box_ = vphysics::Virtual<void* (*)(void*, const vphysics::Vector3f*, const vphysics::Vector3f*)>(interfaces.collision,
					vphysics::PhysicsSlots().bBoxToCollide)(interfaces.collision, &mins, &maxs);
			vphysics::ObjectParams params;
			params.gameData = GetParam() ? static_cast<void*>(&clientWorld_) : &world_;
			ASSERT_TRUE(vphysics::Virtual<vphysics::CreatePolyObjectFn>(environment, vphysics::PhysicsSlots().createPolyObjectStatic)(environment, box_, 0,
				&zero, &zero, &params));
		}

		static int ObjectsIn(void* environment)
		{
			int count = 0;
			vphysics::Virtual<vphysics::GetObjectListFn>(environment, vphysics::PhysicsSlots().getObjectList)(environment, &count);
			return count;
		}

		/// A row of cubes, one a tile
		static std::shared_ptr<const level::Level> Cubes(std::uint32_t count)
		{
			auto level = std::make_shared<level::Level>();
			level->name = "cubes";
			level->world.tileSize = 1024.0;
			for (int i = 0; i < 8; ++i)
				level->hullData.vertices.push_back({{i & 1 ? 64.0f : 0.0f, i & 2 ? 64.0f : 0.0f, i & 4 ? 64.0f : 0.0f}});
			level->hulls.push_back({.vertexFirst = 0, .vertexCount = 8, .contents = 1});
			level->pieces.push_back({.hull = 0});
			for (std::uint32_t i = 0; i < count; ++i)
			{
				gmxmap::Tile tile{};
				tile.index[0] = static_cast<std::int32_t>(i);
				tile.pieceCount = 1;
				std::ranges::fill(tile.boundsMax, 64.0f);
				level->tiles.push_back(tile);
			}
			return level;
		}

		/// Loads a map again, its environment where the last one's was
		void Reload(const std::shared_ptr<const level::Level>& next)
		{
			auto* old = CreateEnvironment();
			if (GetParam())
				clientEnvironment_ = old;
			AddWorld(old);
			level::SetCurrentLevel(Cubes(3));
			Update();
			EXPECT_EQ(ObjectsIn(old), 1 + 3);
			auto level = next ? next : level::CurrentLevel();
			DestroyEnvironment(old);

			void* fresh = nullptr;
			for (int tries = 0; tries < 256 && fresh != old; ++tries)
			{
				fresh = CreateEnvironment();
				environments_.push_back(fresh);
			}
			if (fresh != old)
				GTEST_SKIP() << "no environment was made where the last one was";
			// the first that isn't the client's is the server's
			while (environments_.size() > 1)
			{
				DestroyEnvironment(environments_.front());
				environments_.erase(environments_.begin());
			}
			AddWorld(fresh);
			level::SetCurrentLevel(level);
			Update();
			EXPECT_EQ(ObjectsIn(fresh), 1 + static_cast<int>(level->tiles.size()));
		}

		CWorld world_;
		C_World clientWorld_;
		void* clientEnvironment_ = nullptr;
		void* box_ = nullptr;
		std::vector<void*> environments_;
	};

	TEST_P(LevelPhysics, AnotherMapWhereTheLastEnvironmentWas)
	{
		Reload(Cubes(5));
	}

	TEST_P(LevelPhysics, TheSameMapWhereTheLastEnvironmentWas)
	{
		Reload(nullptr);
	}

	INSTANTIATE_TEST_SUITE_P(Sides, LevelPhysics, testing::Bool(), [](const auto& side) { return side.param ? "Client" : "Server"; });
}

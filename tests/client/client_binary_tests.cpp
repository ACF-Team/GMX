#include "gmx/client/client_binary.h"
#include "gmx/client/client_frame_patch.h"
#include "gmx/client/entity_lists_sites.h"
#include "gmx/client/model_lighting_sites.h"
#include "gmx/client/sun_shadow_sites.h"
#include "gmx/lua/networked_vectors_patch.h"
#include "gmx/platform/windows/pe_image.h"
#include "gmx/server/movement_patch.h"
#include "gmx/server/movement_sites.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <windows.h>

// Maps the game's own client.dll and engine.dll without running them, then finds what GMX uses in them

namespace
{
	class ShippedModule : public testing::Test
	{
	protected:
		explicit ShippedModule(std::filesystem::path path) : path_(std::move(path)) {}

		void SetUp() override
		{
			const auto& path = path_;
			if (!std::filesystem::exists(path))
				GTEST_SKIP() << path << " not found";

			module_ = LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
			ASSERT_NE(module_, nullptr);
			image_ = gmx::platform::windows::ImageFromBase(module_, path.filename().string());
		}

		void TearDown() override
		{
			if (module_)
				FreeLibrary(module_);
		}

		std::uintptr_t Rva(std::uintptr_t address) const { return address - image_.base; }

		std::filesystem::path path_;
		HMODULE module_ = nullptr;
		gmx::ModuleImage image_;
	};

	class ShippedClient : public ShippedModule
	{
	protected:
		ShippedClient() : ShippedModule(std::filesystem::path(GMX_CLIENT_GAME_BIN_DIR) / "client.dll") {}
	};

	class ShippedClientEngine : public ShippedModule
	{
	protected:
		ShippedClientEngine() : ShippedModule(std::filesystem::path(GMX_CLIENT_GAME_BIN_DIR) / "../../../bin/win64/engine.dll") {}
	};
}

TEST_F(ShippedClient, FindsWhereItRunsMovement)
{
	const auto processMovement = gmx::server::sites::ProcessMovement.Resolve(image_);
	ASSERT_TRUE(processMovement) << processMovement.error();
	const auto origin = gmx::server::FindMoveOrigin(image_);
	ASSERT_TRUE(origin) << origin.error();
	EXPECT_EQ(*origin, 0x98);
	const auto fields = gmx::engine::PlayerMoveFields::Locate(image_);
	ASSERT_TRUE(fields) << fields.error();
	EXPECT_EQ(fields->baseVelocity, 0x1D8);
	EXPECT_EQ(fields->flags, 0x450);
	EXPECT_EQ(fields->waterLevel, 0x200);
}

TEST_F(ShippedClient, FindsHowNetworkedVarsAreRead)
{
	auto sites = gmx::lua::NetworkedVarClientSites::Locate(image_);
	ASSERT_TRUE(sites) << sites.error();
	EXPECT_EQ(Rva(sites->handler), 0x9F580u);
	EXPECT_EQ(Rva(sites->readVector), 0x524C70u);
	EXPECT_EQ(Rva(sites->pushVector), 0x14F880u);
}

TEST_F(ShippedClient, FindsWhereOpaqueEntitiesAreDrawn)
{
	auto range = gmx::client::sites::DrawOpaqueRange.Resolve(image_);
	ASSERT_TRUE(range) << range.error();
	EXPECT_EQ(Rva(range->Address()), 0x30CD30u);
}

TEST_F(ShippedClient, FindsWhatCastsAShadow)
{
	auto blend = gmx::client::sites::FxBlend.Resolve(image_);
	ASSERT_TRUE(blend) << blend.error();
	EXPECT_EQ(Rva(blend->Address()), 0x1B4810u);
	auto castType = gmx::client::sites::EntityShadowCastType.Resolve(image_);
	ASSERT_TRUE(castType) << castType.error();
	EXPECT_EQ(Rva(castType->Address()), 0x1BBA80u);
	EXPECT_EQ(castType->Capture<std::int32_t>("effects"), 0xBC);
}

TEST_F(ShippedClient, FindsWhatIsInEachLeaf)
{
	using namespace gmx::client::sites;
	const std::pair<const gmx::Site*, std::uintptr_t> functions[] = {{&LeafProjectShadow, 0x213D70u}, {&LeafProjectFlashlight, 0x213C90u}, {&AddRenderableToLeaf, 0x20FD90u},
		{&AddShadowToRenderable, 0x210140u}, {&RemoveFromTree, 0x214830u}, {&LeafSystemShutdown, 0x2131A0u}, {&SortEntities, 0x214CE0u}};
	for (const auto& [site, rva] : functions)
	{
		const auto found = site->Resolve(image_);
		ASSERT_TRUE(found) << found.error();
		EXPECT_EQ(Rva(found->Address()), rva) << site->Name();
	}
	const auto project = LeafProjectShadow.Resolve(image_), leaf = LeafProjectShadowIntoLeaf.Resolve(image_), add = AddRenderableToLeaf.Resolve(image_),
			   shadow = AddShadowToRenderable.Resolve(image_), remove = RemoveFromTree.Resolve(image_);
	ASSERT_TRUE(leaf) << leaf.error();
	EXPECT_EQ(project->Capture<int>("shadowsInLeaf"), 0x108);
	EXPECT_EQ(project->Capture<int>("shadowsOnRenderable"), 0x178);
	EXPECT_EQ(project->Capture<int>("shadowEnum"), 0x22C);
	EXPECT_EQ(Rva(*project->Capture<std::uintptr_t>("outOfLeaves")), 0x2144D0u);
	EXPECT_EQ(Rva(*project->Capture<std::uintptr_t>("offRenderables")), 0x214330u);
	EXPECT_EQ(Rva(*leaf->Capture<std::uintptr_t>("intoLeaf")), 0x20FA40u);
	EXPECT_EQ(leaf->Capture<int>("renderables"), 0x38);
	EXPECT_EQ(leaf->Capture<int>("seen"), 0x10);
	EXPECT_EQ(leaf->Capture<int>("flags"), 0x20);
	EXPECT_EQ(add->Capture<int>("renderablesInLeaf"), 0x98);
	EXPECT_EQ(Rva(*add->Capture<std::uintptr_t>("intoLeaf")), 0x20FBC0u);
	EXPECT_EQ(shadow->Capture<int>("shadows"), 0x68);
	EXPECT_EQ(Rva(*remove->Capture<std::uintptr_t>("outOfLeaves")), 0x214690u);
}

TEST_F(ShippedClientEngine, FindsWhereAPropsVerticesAreLit)
{
	auto lighting = gmx::client::sites::ComputeVertexLighting.Resolve(image_);
	ASSERT_TRUE(lighting) << lighting.error();
	EXPECT_EQ(Rva(lighting->Address()), 0x108F10u);
}

TEST_F(ShippedClient, FindsTheEntityLayout)
{
	auto binary = gmx::client::ClientBinary::Find(image_);
	ASSERT_TRUE(binary) << binary.error();
	EXPECT_EQ(Rva(binary->frameStageNotify), 0x206C20u);
	EXPECT_EQ(Rva(binary->levelInitPreEntity), 0x2085D0u);
	EXPECT_EQ(Rva(binary->setLocalOrigin), 0x1BAF20u);
	EXPECT_EQ(Rva(binary->getLocalPlayer), 0x1C8B10u);
	EXPECT_EQ(binary->localOrigin, 0x34C);
	EXPECT_EQ(binary->absOrigin, 0x31C);
	EXPECT_EQ(binary->moveParent, 0x20C);
	EXPECT_EQ(binary->renderOriginSet, 0x980);
	EXPECT_EQ(binary->renderOrigin, 0x984);
	EXPECT_EQ(binary->originalData, 0x728);
	EXPECT_EQ(Rva(binary->initLuaClasses), 0xAB300u);
	EXPECT_EQ(Rva(binary->coordinateLimit), 0x87AF78u);
	EXPECT_EQ(binary->intermediateData, 0x458);
	EXPECT_EQ(Rva(reinterpret_cast<std::uintptr_t>(binary->vectorHistoryVTable)), 0x6983E0u);
}

namespace
{
	using gmx::math::Vector3d;
	using Map = std::optional<std::pair<Vector3d, Vector3d>>;
	const Map Flatgrass = std::pair{Vector3d{-16384, -16384, -16384}, Vector3d{16384, 16384, 16384}};
}

TEST(ClientFrame, StaysAtTheOriginNearTheMap)
{
	EXPECT_EQ(gmx::client::FrameFor({100, 200, 300}, {}, Flatgrass), Vector3d{});
	EXPECT_EQ(gmx::client::FrameFor({16384 + 8000, 0, 0}, {}, Flatgrass), Vector3d{});
}

TEST(ClientFrame, FollowsAFarPlayerInSteps)
{
	Vector3d player{8589934592.0 + 777, -4294967296.0 + 333, 3000};
	auto frame = gmx::client::FrameFor(player, {}, Flatgrass);
	Vector3d expected{8589934592.0, -4294967296.0, 4096};
	EXPECT_EQ(frame, expected);
	// a step's walk doesn't move it
	auto walked = gmx::client::FrameFor(player + Vector3d{5000, 0, 0}, frame, Flatgrass);
	EXPECT_EQ(walked, frame);
	// past its reach it moves to the player
	auto moved = gmx::client::FrameFor(player + Vector3d{9000, 0, 0}, frame, Flatgrass);
	Vector3d next{8589934592.0 + 8192, -4294967296.0, 4096};
	EXPECT_EQ(moved, next);
}

TEST(ClientFrame, ComesBackToTheOriginFurtherIn)
{
	Vector3d frame{16384 + 8192 + 4096, 0, 0};
	auto outside = gmx::client::FrameFor({16384 + 7000, 0, 0}, frame, Flatgrass);
	EXPECT_EQ(outside, frame);
	auto inside = gmx::client::FrameFor({16384 + 5000, 0, 0}, frame, Flatgrass);
	EXPECT_EQ(inside, Vector3d{});
}

TEST(ClientFrame, WaitsForTheMap)
{
	EXPECT_EQ(gmx::client::FrameFor({1e9, 0, 0}, {}, std::nullopt), Vector3d{});
}

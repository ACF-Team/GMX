#include "gmx/client/world_objects.h"

#include "gmx/engine/double_queries.h"
#include "gmx/lua/userdata.h"
#include "gmx/lua/vector_library.h"

#include "lua/lua_harness.h"

#include <gtest/gtest.h>

#include <cstring>
#include <initializer_list>
#include <utility>

// Lua's audio channels in a real LuaJIT state from the game's lua_shared.dll. BASS has a channel where the listener
// is, in the client's frame, and Lua has it in world space

using gmx::tests::LuaHarness;
namespace lua = gmx::lua;
namespace math = gmx::math;

namespace
{
	/// Where the client's frame is, far past the map
	constexpr math::Vector3d Frame{1024000.0, -409600.0, 8192.0};
	/// One step of it along x
	constexpr math::Vector3d NextFrame{1028096.0, -409600.0, 8192.0};

	/// What BASS has of a channel
	struct Channel
	{
		math::Vector3f position;
		math::Vector3f direction;
		bool valid = true;
		int placed = 0;
	};

	Channel* ChannelOf(lua::lua_State* L)
	{
		return static_cast<Channel*>(lua::ValueAt(*lua::LoadedApi(), L, 1, lua::TypeSoundHandle));
	}

	int NullChannel(lua::lua_State* L)
	{
		const auto& api = *lua::LoadedApi();
		api.pushstring(L, "Tried to use a NULL IGModAudioChannel!");
		return api.error(L);
	}

	/// The stock IGModAudioChannel:SetPos(position, direction = Vector(0, 0, 0)): the floats, as the game reads them
	int StockSetPos(lua::lua_State* L)
	{
		const auto& api = *lua::LoadedApi();
		auto* channel = ChannelOf(L);
		auto position = lua::VectorRef::At(api, L, 2);
		if (!channel || !channel->valid || !position)
			return NullChannel(L);
		auto direction = lua::VectorRef::At(api, L, 3);
		channel->position = position->Floats();
		channel->direction = direction ? direction->Floats() : math::Vector3f{};
		++channel->placed;
		return 0;
	}

	/// The stock IGModAudioChannel:GetPos(): a stock-sized Vector of BASS's floats
	int StockGetPos(lua::lua_State* L)
	{
		const auto& api = *lua::LoadedApi();
		auto* channel = ChannelOf(L);
		if (!channel || !channel->valid)
			return NullChannel(L);
		auto userdata = static_cast<std::byte*>(api.newuserdata(L, lua::StockVectorSize));
		auto inlineValue = userdata + lua::InlineValueOffset;
		std::memcpy(userdata + lua::ValueOffset, &inlineValue, sizeof(inlineValue));
		userdata[lua::TypeOffset] = static_cast<std::byte>(lua::TypeVector);
		std::memcpy(inlineValue, &channel->position, sizeof(channel->position));
		api.getfield(L, lua::RegistryIndex, "Vector");
		api.setmetatable(L, -2);
		return 1;
	}

	int StockIsValid(lua::lua_State* L)
	{
		auto* channel = ChannelOf(L);
		lua::LoadedApi()->pushboolean(L, channel && channel->valid ? 1 : 0);
		return 1;
	}

	int Nothing(lua::lua_State*)
	{
		return 0;
	}

	/// A metatable in the registry with these C functions, which finds its methods in itself
	void AddClass(const lua::Api& api, lua::lua_State* L, const char* name, std::uint8_t type,
		std::initializer_list<std::pair<const char*, lua::CFunction>> methods)
	{
		api.createtable(L, 0, 8);
		api.pushnumber(L, type);
		api.setfield(L, -2, "MetaID");
		for (const auto& [field, function] : methods)
		{
			api.pushcclosure(L, function, 0);
			api.setfield(L, -2, field);
		}
		api.pushvalue(L, -1);
		api.setfield(L, -2, "__index");
		api.setfield(L, lua::RegistryIndex, name);
	}

	/// A global IGModAudioChannel laid out like GMod's: value pointer, then type
	void SetChannel(const lua::Api& api, lua::lua_State* L, const char* name, Channel* channel)
	{
		auto userdata = static_cast<std::byte*>(api.newuserdata(L, 16));
		std::memset(userdata, 0, 16);
		std::memcpy(userdata + lua::ValueOffset, &channel, sizeof(channel));
		userdata[lua::TypeOffset] = static_cast<std::byte>(lua::TypeSoundHandle);
		api.getfield(L, lua::RegistryIndex, "IGModAudioChannel");
		api.setmetatable(L, -2);
		api.setfield(L, lua::GlobalsIndex, name);
	}

	class AudioChannels : public testing::Test
	{
	protected:
		void SetUp() override
		{
			auto harness = LuaHarness::Create();
			if (!harness)
				GTEST_SKIP() << "the game's lua_shared.dll isn't there";
			harness_.emplace(std::move(*harness));
			ASSERT_EQ(harness_->SetupError(), "");

			const auto& api = harness_->Api();
			auto* L = harness_->State();
			auto vectors = lua::InstallVectorLibrary(api, L);
			ASSERT_TRUE(vectors) << vectors.error();
			AddClass(api, L, "IGModAudioChannel", lua::TypeSoundHandle,
				{{"SetPos", &StockSetPos}, {"GetPos", &StockGetPos}, {"IsValid", &StockIsValid}});
			// the others InstallWorldObjects wraps
			AddClass(api, L, "ProjectedTexture", 41, {{"SetPos", &Nothing}});
			AddClass(api, L, "dlight_t", lua::TypeDLight, {{"__newindex", &Nothing}});

			gmx::engine::SetClientFrame(Frame);
			auto installed = gmx::client::InstallWorldObjects(api, L);
			ASSERT_TRUE(installed) << installed.error();
			SetChannel(api, L, "channel", &channel_);
		}

		void TearDown() override
		{
			gmx::engine::SetClientFrame(std::nullopt);
		}

		void Expect(const char* code)
		{
			EXPECT_EQ(harness_->Run(code), "") << code;
		}

		/// The frame steps, and what GMX does once it has
		void MoveFrame(const math::Vector3d& to)
		{
			gmx::engine::SetClientFrame(to);
			gmx::client::PlaceAudioChannels(harness_->State());
		}

		std::optional<LuaHarness> harness_;
		Channel channel_;
	};
}

TEST_F(AudioChannels, GoesInFromTheFrame)
{
	Expect("channel:SetPos(Vector(1024100.5, -409500.25, 8256))");
	EXPECT_EQ(channel_.position, (math::Vector3f{100.5f, 99.75f, 64.0f}));
	EXPECT_EQ(channel_.direction, math::Vector3f{});
	EXPECT_EQ(channel_.placed, 1);
}

TEST_F(AudioChannels, ComesBackOutInWorldSpace)
{
	// not a float this far out, and not one from the frame either
	Expect("channel:SetPos(Vector(1024100.3, -409500.7, 8256.1)) local p = channel:GetPos() "
		   "assert(p.x == 1024100.3 and p.y == -409500.7 and p.z == 8256.1, string.format('%.17g %.17g %.17g', p.x, p.y, p.z))");
	// one Lua never placed is where BASS has it
	Channel other;
	other.position = {1.0f, 2.0f, 3.0f};
	SetChannel(harness_->Api(), harness_->State(), "other", &other);
	Expect("local p = other:GetPos() assert(p.x == 1024001 and p.y == -409598 and p.z == 8195)");
	Expect("other = nil collectgarbage()");
}

TEST_F(AudioChannels, WhatBassHasWinsOverWhatWasKept)
{
	Expect("channel:SetPos(Vector(1024100.5, -409500.25, 8256))");
	channel_.position = {7.0f, 8.0f, 9.0f};
	Expect("local p = channel:GetPos() assert(p.x == 1024007 and p.y == -409592 and p.z == 8201)");
}

TEST_F(AudioChannels, FollowsTheFrame)
{
	Expect("channel:SetPos(Vector(1024100.5, -409500.25, 8256), Vector(0, 1, 0))");
	EXPECT_EQ(channel_.direction, (math::Vector3f{0.0f, 1.0f, 0.0f}));

	MoveFrame(NextFrame);
	EXPECT_EQ(channel_.position, (math::Vector3f{-3995.5f, 99.75f, 64.0f}));
	EXPECT_EQ(channel_.direction, (math::Vector3f{0.0f, 1.0f, 0.0f}));
	EXPECT_EQ(channel_.placed, 2);
	Expect("local p = channel:GetPos() assert(p.x == 1024100.5 and p.y == -409500.25 and p.z == 8256)");

	// back to the origin, near the map: stock's own floats
	MoveFrame({});
	EXPECT_EQ(channel_.position, (math::Vector3f{1024100.5f, -409500.25f, 8256.0f}));
	EXPECT_EQ(channel_.placed, 3);
}

TEST_F(AudioChannels, DirectionGoesWhenItIsLeftOut)
{
	Expect("channel:SetPos(Vector(1024100.5, -409500.25, 8256), Vector(0, 1, 0)) "
		   "channel:SetPos(Vector(1024100.5, -409500.25, 8256))");
	EXPECT_EQ(channel_.direction, math::Vector3f{});
	channel_.direction = {9.0f, 9.0f, 9.0f};
	MoveFrame(NextFrame);
	EXPECT_EQ(channel_.direction, math::Vector3f{});
}

TEST_F(AudioChannels, CallersVectorIsItsOwn)
{
	Expect("v = Vector(1024100.5, -409500.25, 8256) channel:SetPos(v) "
		   "assert(v.x == 1024100.5 and v.y == -409500.25 and v.z == 8256) v.x = 0");
	MoveFrame(NextFrame);
	EXPECT_EQ(channel_.position, (math::Vector3f{-3995.5f, 99.75f, 64.0f}));
}

TEST_F(AudioChannels, StoppedIsForgotten)
{
	Expect("channel:SetPos(Vector(1024100.5, -409500.25, 8256))");
	channel_.valid = false;
	MoveFrame(NextFrame);
	EXPECT_EQ(channel_.placed, 1);
	channel_.valid = true;
	MoveFrame(Frame);
	EXPECT_EQ(channel_.placed, 1);
}

TEST_F(AudioChannels, CollectedIsGone)
{
	Expect("channel:SetPos(Vector(1024100.5, -409500.25, 8256))");
	Expect("channel = nil");
	Expect("collectgarbage() collectgarbage()");
	MoveFrame(NextFrame);
	EXPECT_EQ(channel_.placed, 1);
}

TEST_F(AudioChannels, AnotherSelfIsStocks)
{
	Expect("local ok, message = pcall(channel.SetPos, {}, Vector(1, 2, 3)) "
		   "assert(not ok and message:find('NULL IGModAudioChannel'), message)");
	Expect("local ok = pcall(channel.GetPos, {}) assert(not ok)");
	MoveFrame(NextFrame);
	EXPECT_EQ(channel_.placed, 0);
}

TEST_F(AudioChannels, StockOffGmxServers)
{
	gmx::engine::SetClientFrame(std::nullopt);
	Expect("channel:SetPos(Vector(100.5, 99.75, 64)) local p = channel:GetPos() "
		   "assert(p.x == 100.5 and p.y == 99.75 and p.z == 64)");
	EXPECT_EQ(channel_.position, (math::Vector3f{100.5f, 99.75f, 64.0f}));
	gmx::client::PlaceAudioChannels(harness_->State());
	EXPECT_EQ(channel_.placed, 1);
}

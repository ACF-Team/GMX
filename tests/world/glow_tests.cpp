#include "gmx/world/glow.h"

#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace gmx::world;

namespace
{
	Vmt Material(const std::string& keys)
	{
		return ParseVmt("\"LightmappedGeneric\"\n{\n" + keys + "\n}\n").value();
	}

	/// A square .vtf of 8-bit texels, blue first, whose mips are texel's at their size
	std::vector<std::uint8_t> Vtf(int size, const std::function<std::array<std::uint8_t, 4>(int size, int x, int y)>& texel)
	{
		std::vector<std::uint8_t> out(80);
		auto put = [&](std::size_t at, auto value) { std::memcpy(out.data() + at, &value, sizeof(value)); };
		std::memcpy(out.data(), "VTF", 4);
		put(4, std::uint32_t{7});
		put(8, std::uint32_t{2});
		put(12, std::uint32_t{80});
		put(16, static_cast<std::uint16_t>(size));
		put(18, static_cast<std::uint16_t>(size));
		put(24, std::uint16_t{1});
		constexpr std::uint32_t Bgra8888 = 12;
		put(52, Bgra8888);
		int mips = 1;
		while (size >> mips)
			++mips;
		put(56, static_cast<std::uint8_t>(mips));
		put(57, std::uint32_t{0xffffffff});
		put(63, std::uint16_t{1});
		for (int side = 1; side <= size; side *= 2)
		{
			for (int y = 0; y < side; ++y)
			{
				for (int x = 0; x < side; ++x)
				{
					const auto t = texel(side, x, y);
					out.insert(out.end(), t.begin(), t.end());
				}
			}
		}
		return out;
	}
}

TEST(Glow, ReadsItsKeys)
{
	const auto glow = ReadGlow(Material("\"$selfillummask\" \"materials\\City\\Flats_Glow.vtf\"\n\"$selfillumtint\" \"{255 0 51}\"\n\"$gmx_glow\" \"4\"\n\"$gmx_glowfar\" \"0.4\"\n"
										"\"$gmx_glowlight\" \"400\"\n\"$gmx_glowgroup\" \"Windows\""));
	ASSERT_TRUE(glow);
	EXPECT_EQ(glow->mask, "city/flats_glow");
	EXPECT_FLOAT_EQ(glow->tint[0], 1.0f);
	EXPECT_FLOAT_EQ(glow->tint[2], 0.2f);
	EXPECT_FLOAT_EQ(glow->brightness, 4.0f);
	EXPECT_FLOAT_EQ(glow->farShare, 0.4f);
	EXPECT_FLOAT_EQ(glow->light, 400.0f);
	EXPECT_EQ(glow->group, "windows");
}

TEST(Glow, NeedsOnlyAMask)
{
	EXPECT_FALSE(ReadGlow(Material("\"$gmx_glow\" \"4\"\n\"$selfillum\" \"1\"")));
	const auto glow = ReadGlow(Material("\"$selfillummask\" \"a/b\""));
	ASSERT_TRUE(glow);
	EXPECT_EQ(glow->mask, "a/b");
	EXPECT_EQ(glow->tint, (std::array{1.0f, 1.0f, 1.0f}));
	EXPECT_FLOAT_EQ(glow->brightness, 1.0f);
	EXPECT_FLOAT_EQ(glow->farShare, 1.0f);
	EXPECT_FLOAT_EQ(glow->light, 0.0f);
	EXPECT_EQ(glow->group, "");
}

TEST(Glow, MeasuresItsMask)
{
	// 4 windows across and 2 down, half of each cell red, and a mip that's all its mean
	const auto vtf = Vtf(64, [](int size, int x, int y) -> std::array<std::uint8_t, 4> {
		if (size <= 16)
			return {0, 0, 188, 0};
		const int column = x * 4 / size, row = y * 2 / size;
		return {0, 0, static_cast<std::uint8_t>(x * 8 / size % 2 ? 255 : 0), static_cast<std::uint8_t>(row * 4 + column)};
	});
	const auto mask = MeasureGlowMask(vtf);
	ASSERT_TRUE(mask) << mask.error();
	EXPECT_NEAR(mask->mean[0], 0.5f, 0.005f);
	EXPECT_FLOAT_EQ(mask->mean[1], 0.0f);
	EXPECT_FLOAT_EQ(mask->windows[0], 4.0f);
	EXPECT_FLOAT_EQ(mask->windows[1], 2.0f);
	EXPECT_EQ(mask->squares, (std::array{4, 2}));
	EXPECT_EQ(mask->alphas, (std::vector<std::uint8_t>{0, 1, 2, 3, 4, 5, 6, 7}));
	// one number is one window
	const auto whole = MeasureGlowMask(Vtf(32, [](int, int, int) -> std::array<std::uint8_t, 4> { return {255, 255, 255, 255}; }));
	ASSERT_TRUE(whole);
	EXPECT_FLOAT_EQ(whole->windows[0], 1.0f);
	EXPECT_FLOAT_EQ(whole->mean[2], 1.0f);
	EXPECT_EQ(whole->squares, (std::array{1, 1}));
	// ones too small or crooked for squares are left in the mask
	const auto crooked = MeasureGlowMask(Vtf(64, [](int, int x, int y) -> std::array<std::uint8_t, 4> { return {255, 255, 255, static_cast<std::uint8_t>(x > y)}; }));
	ASSERT_TRUE(crooked);
	EXPECT_EQ(crooked->squares, (std::array{0, 0}));
	EXPECT_TRUE(crooked->alphas.empty());
	EXPECT_FALSE(MeasureGlowMask(std::vector<std::uint8_t>(100)));
}

TEST(Glow, NumbersStayTheSame)
{
	// what's lit on a map can't change with a version
	EXPECT_FLOAT_EQ(GlowNumber(0, 0, 0, 0), 0.0f);
	EXPECT_NEAR(GlowNumber(3, -2, 17, 200), 0.9448721f, 1e-6f);
	EXPECT_NEAR(GlowNumber(-1, 0, 255, 255), 0.0816985f, 1e-6f);
}

TEST(Glow, AsManyAreLitAsAsked)
{
	for (const float amount : {0.1f, 0.3f, 0.6f, 0.9f})
	{
		int lit = 0, both = 0, pairs = 0, same = 0;
		for (int wall = 0; wall < 256; ++wall)
		{
			for (int y = -3; y < 5; ++y)
			{
				for (int x = -4; x < 4; ++x)
				{
					for (std::uint32_t window = 0; window < 16; ++window)
					{
						const auto on = [&](int at, std::uint32_t of) { return GlowNumber(at, y, window * 17, of) < amount; };
						lit += on(x, static_cast<std::uint32_t>(wall));
						both += on(x, static_cast<std::uint32_t>(wall)) && on(x + 1, static_cast<std::uint32_t>(wall));
						same += on(x, static_cast<std::uint32_t>(wall)) && on(x, static_cast<std::uint32_t>(wall ^ 1));
						++pairs;
					}
				}
			}
		}
		EXPECT_NEAR(static_cast<double>(lit) / pairs, amount, 0.005);
		// the next repeat's and another wall's have nothing to do with it
		EXPECT_NEAR(static_cast<double>(both) / pairs, amount * amount, 0.005);
		EXPECT_NEAR(static_cast<double>(same) / pairs, amount * amount, 0.005);
	}
}

TEST(Glow, FarBoxesGlowLikeTheirWalls)
{
	const float none[2] = {0.0f, 0.0f};
	EXPECT_EQ(ReadFarGlow(none, 0xffffffff).materials[0], -1);
	// material 6 with 2's ground floor, a fifth of it
	const float texel[2] = {7.0f + 3.0f * 4096.0f, 0.75f};
	const auto wall = ReadFarGlow(texel, 51u << 24 | 0x808080u);
	EXPECT_EQ(wall.materials, (std::array{6, 2}));
	EXPECT_NEAR(wall.shares[0], 0.6f, 1e-6f);
	EXPECT_NEAR(wall.shares[1], 0.15f, 1e-6f);
	EXPECT_EQ(wall.above, 0);
	const float brighter[2] = {7.0f, 0.75f + 2.0f * 12.0f};
	EXPECT_EQ(ReadFarGlow(brighter, 0).above, 12);
	EXPECT_NEAR(ReadFarGlow(brighter, 0).shares[0], 0.75f, 1e-5f);
	const float alone[2] = {7.0f, 1.0f};
	EXPECT_EQ(ReadFarGlow(alone, 0).materials[1], -1);
	for (const int glow : {0, 1, FarGlows - 1})
	{
		for (const float share : {0.0f, 0.01f, 0.5f, 1.0f, 30.0f, 256.0f})
		{
			const auto packed = FarGlowTexel(glow, share);
			EXPECT_EQ(static_cast<int>(packed), glow);
			EXPECT_NEAR(FarGlowShare(packed), share, 0.001f + share * 0.001f);
			// as it comes out of the GPU's interpolation
			EXPECT_EQ(static_cast<int>(packed * (1.0f - 1e-6f)), glow);
		}
	}
}

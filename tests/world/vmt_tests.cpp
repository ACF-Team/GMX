#include "gmx/world/vmt.h"

#include <gtest/gtest.h>

namespace world = gmx::world;

namespace
{
	TEST(Vmt, TakesTheBlocksForItsDirectX)
	{
		auto vmt = world::ParseVmt(R"("Water"
{
	"$refractamount" "1"
	">=dx90"
	{
		"$ReflectTexture" "_rt_WaterReflection"
		"$refractamount" "2.1"
	}
	"<dx90" { "$forcecheap" "1" }
	">=dx98" { "$xbox" "1" }
	"Water_DX80" { "$refractamount" ".6" }
	"Proxies" { "TextureScroll" { "texturescrollvar" "$bumptransform" } }
})");
		ASSERT_TRUE(vmt) << vmt.error();
		EXPECT_EQ(vmt->Get("$reflecttexture"), "_rt_WaterReflection");
		EXPECT_EQ(vmt->Number("$refractamount"), 2.1);
		EXPECT_FALSE(vmt->Get("$forcecheap"));
		EXPECT_FALSE(vmt->Get("$xbox"));
		EXPECT_FALSE(vmt->Get("texturescrollvar"));
		EXPECT_TRUE(vmt->proxies);
	}
}

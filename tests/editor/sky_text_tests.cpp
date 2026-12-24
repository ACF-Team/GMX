#include "editor_qt/logic/sky_text.h"
#include "gmx/world/heavens.h"
#include "gmx/world/keyvalue_text.h"

#include <gtest/gtest.h>

using namespace gmx;
using namespace gmx::editor;

namespace
{
	ObjectPtr Point(Id id, const char* classname, math::Vector3d at, Settings settings = {})
	{
		Object object;
		object.id = id;
		object.placement.origin = at;
		object.entity = std::make_shared<const Entity>(Entity{classname, std::move(settings), {}});
		return std::make_shared<const Object>(std::move(object));
	}
}

TEST(SkyText, HasWhatTheSkyComesFrom)
{
	Table objects;
	const auto sun = Id::New(), air = Id::New(), prop = Id::New(), sign = Id::New();
	objects.Put(Point(sun, "light_environment", {}, {{"_light", "255 255 255 255"}, {"pitch", "-30"}}));
	objects.Put(Point(air, "gmx_atmosphere", {0.0, 0.0, 64.0}, {{"karmanline", "5000"}}));
	objects.Put(Point(prop, "prop_physics", {}));
	objects.Put(Point(sign, "gmx_sign", {}, {{"text", "54th Street"}}));
	SkyText sky;
	const auto text = sky.Update(objects);
	ASSERT_TRUE(text);
	EXPECT_EQ(text->find("prop_physics"), text->npos);
	EXPECT_EQ(text->find("gmx_sign"), text->npos);
	const auto heavens = world::MapHeavens(world::ParseKeyValueBlocks(*text), 0.0);
	ASSERT_EQ(heavens.atmospheres.size(), 1u);
	EXPECT_EQ(heavens.atmospheres[0].top, 5000.0);
	EXPECT_EQ(heavens.atmospheres[0].place.Origin().z, 64.0);
	ASSERT_EQ(heavens.stars.size(), 1u);
	EXPECT_NEAR(heavens.stars[0].direction.z, 0.5, 1e-6);

	// nothing of the sky's changed
	EXPECT_FALSE(sky.Update(objects));
	objects.Put(Point(prop, "prop_physics", {1.0, 0.0, 0.0}));
	EXPECT_FALSE(sky.Update(objects));
	objects.Put(Point(air, "gmx_atmosphere", {0.0, 0.0, 64.0}, {{"karmanline", "6000"}}));
	EXPECT_TRUE(sky.Update(objects));
	objects.Take(air);
	const auto without = sky.Update(objects);
	ASSERT_TRUE(without);
	EXPECT_EQ(without->find("gmx_atmosphere"), without->npos);
}

#include "gmx/server/lua_json.h"

#include <gtest/gtest.h>

using gmx::math::Vector3d;
using gmx::server::JsonVector;
using gmx::server::MarkedJsonVector;
using gmx::server::MarkJsonVectors;

TEST(LuaJson, VectorsKeepTheirDigits)
{
	EXPECT_EQ(JsonVector({8589934592.625, -2.0, 0.1}), "[8589934592.625 -2 0.1]");
	EXPECT_EQ(JsonVector({10000000000.0, 0.0, 0.0}), "[10000000000 0 0]");
}

TEST(LuaJson, MarksOnlyFarVectors)
{
	Vector3d far{8589934592.625, 100.25, -3.5};
	auto text = R"({"Pos":")" + JsonVector(far) + R"(","Near":"[1.5 2 3]","Angle":"{0 90 0}","Name":"[a b c]"})";
	auto marked = MarkJsonVectors(text);
	ASSERT_TRUE(marked);
	auto at = marked->find("@gmx");
	ASSERT_NE(at, std::string::npos);
	EXPECT_EQ(marked->find("@gmx", at + 1), std::string::npos);
	auto value = MarkedJsonVector(std::string_view(*marked).substr(at, marked->find('"', at) - at));
	ASSERT_TRUE(value);
	EXPECT_EQ(*value, far);
}

TEST(LuaJson, LeavesKeysAlone)
{
	EXPECT_FALSE(MarkJsonVectors(R"({"[8589934592.625 1 2]" : 1})"));
	auto marked = MarkJsonVectors(R"({"[8589934592.625 1 2]":"[8589934592.625 1 2]"})");
	ASSERT_TRUE(marked);
	EXPECT_EQ(*marked, R"({"[8589934592.625 1 2]":"@gmx[8589934592.625 1 2]"})");
}

TEST(LuaJson, LeavesOtherTextAlone)
{
	EXPECT_FALSE(MarkJsonVectors(R"({"Pos":"[1 2 3]","List":["[","]"]})"));
	EXPECT_FALSE(MarkJsonVectors(R"({"Pos":"[8589934592 0 0]"})"));
	EXPECT_FALSE(MarkJsonVectors("\"["));
	EXPECT_FALSE(MarkedJsonVector("[8589934592.625 0 0]"));
}

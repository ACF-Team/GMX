#include "editor/shared_text.h"

#include <gtest/gtest.h>

#include <thread>
#include <vector>

using gmx::editor::SharedText;

TEST(EditorSharedText, KeptOnce)
{
	SharedText a = "highway=residential", b = std::string("highway=") + "residential";
	EXPECT_EQ(a, b);
	EXPECT_EQ(&a.Str(), &b.Str());
	EXPECT_NE(a, SharedText("highway=primary"));
	EXPECT_EQ(a, "highway=residential");
	EXPECT_TRUE(SharedText().empty());
	EXPECT_EQ(SharedText(), SharedText(""));
	EXPECT_EQ(SharedText(std::string_view("a\0b", 3)).size(), 3u);
}

TEST(EditorSharedText, ManyThreads)
{
	constexpr int Count = 20000;
	std::vector<std::vector<const std::string*>> seen(8);
	{
		std::vector<std::jthread> threads;
		for (auto& list : seen)
		{
			threads.emplace_back([&] {
				for (int i = 0; i < Count; ++i)
					list.push_back(&SharedText(std::to_string(i * 7)).Str());
			});
		}
	}
	for (int i = 0; i < Count; ++i)
		EXPECT_EQ(*seen[0][i], std::to_string(i * 7));
	for (const auto& list : seen)
		EXPECT_EQ(list, seen[0]);
}

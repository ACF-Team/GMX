#include "editor/session.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <map>
#include <random>
#include <thread>

using namespace gmx::editor;
namespace fs = std::filesystem;

namespace
{
	class EditorSession : public testing::Test
	{
	protected:
		EditorSession() : folder(fs::temp_directory_path() / ("gmx_session_" + Id::New().Text())), path(folder / "town.gmxmap") { fs::create_directories(folder); }
		~EditorSession() override
		{
			beforeFileChange = nullptr;
			std::error_code ignored;
			fs::remove_all(folder, ignored);
		}

		static Id Add(Session& session, std::string_view name)
		{
			auto id = Id::New();
			session.Map().Do("Add", [&](auto& draft) {
				Object object;
				object.id = id;
				object.name = name;
				draft.Put(std::move(object));
			});
			return id;
		}

		static std::map<Id, std::string> NamesOf(Session& session)
		{
			std::map<Id, std::string> names;
			session.Map().Objects().ForEach([&](const ObjectPtr& object) { names[object->id] = object->name.Str(); });
			return names;
		}

		std::unique_ptr<Session> Open() const
		{
			auto session = Session::Open(path);
			if (!session)
				throw std::runtime_error(session.error());
			return std::move(*session);
		}

		fs::path folder;
		fs::path path;
	};
}

TEST_F(EditorSession, ChangedFollowsUndo)
{
	Session session;
	EXPECT_FALSE(session.Changed());
	Add(session, "a");
	EXPECT_TRUE(session.Changed());
	session.Map().Undo();
	EXPECT_FALSE(session.Changed());
	session.Map().Redo();
	session.Save(path, nullptr);
	EXPECT_FALSE(session.Changed());
	session.Map().Undo();
	EXPECT_TRUE(session.Changed());
	Add(session, "b");
	EXPECT_TRUE(session.Changed());
	session.Map().Undo();
	EXPECT_TRUE(session.Changed());
	session.Settings().values.emplace_back("skyname", "sky_day02_01");
	EXPECT_TRUE(session.Changed());
}

TEST_F(EditorSession, WhatWasNeverSavedComesBack)
{
	std::map<Id, std::string> names;
	{
		Session session;
		Add(session, "saved");
		session.Save(path, [](const auto& saved) { EXPECT_TRUE(saved); });
		for (int i = 0; i < 50; ++i)
			Add(session, std::to_string(i));
		session.Map().Undo();
		names = NamesOf(session);
	}
	auto session = Open();
	EXPECT_GE(session->Recovered(), 1u);
	EXPECT_TRUE(session->Changed());
	EXPECT_EQ(NamesOf(*session), names);
	session->Save(nullptr);
	session->Wait();
	session.reset();
	session = Open();
	EXPECT_EQ(session->Recovered(), 0u);
	EXPECT_FALSE(session->Changed());
	EXPECT_EQ(NamesOf(*session), names);
}

// Edits go on while saves are made. What's on disk after is all of them, whenever they were
TEST_F(EditorSession, EditingWhileItSaves)
{
	std::mt19937 random(1);
	std::map<Id, std::string> names;
	std::atomic<int> saves = 0;
	{
		Session session;
		session.Map().Do("Add", [](auto& draft) {
			for (int i = 0; i < 5000; ++i)
			{
				Object object;
				object.name = "box";
				draft.Put(std::move(object));
			}
		});
		for (int i = 0; i < 300; ++i)
		{
			Add(session, std::to_string(i));
			if (random() % 5 == 0)
				session.Map().Undo();
			if (random() % 40 == 0)
				session.Save(path, [&](const auto& saved) { saves += saved.has_value(); });
		}
		names = NamesOf(session);
	}
	EXPECT_GT(saves, 2);
	EXPECT_EQ(NamesOf(*Open()), names);
}

TEST_F(EditorSession, ASaveThatFailsIsToldAndNothingIsLost)
{
	Session session;
	Add(session, "a");
	bool failed = false;
	session.Save(folder / "town.txt", [&](const auto& saved) { failed = !saved; });
	session.Wait();
	EXPECT_TRUE(failed);
	EXPECT_TRUE(session.Changed());
	session.Save(path, [&](const auto& saved) { failed = !saved; });
	session.Wait();
	EXPECT_FALSE(failed);
	EXPECT_FALSE(session.Changed());
	const auto names = NamesOf(session);
	session.Close();
	EXPECT_EQ(NamesOf(*Open()), names);
}

TEST_F(EditorSession, AMapNeverSavedComesBack)
{
	const auto unsaved = folder / "unsaved";
	EXPECT_EQ(Session::Recover(unsaved), nullptr);
	std::map<Id, std::string> first, second;
	{
		Session session(unsaved);
		EXPECT_FALSE(fs::exists(unsaved));
		Add(session, "a");
		first = NamesOf(session);
		session.Wait();
		// open still
		EXPECT_EQ(Session::Recover(unsaved), nullptr);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		Session other(unsaved);
		Add(other, "b");
		second = NamesOf(other);
	}
	{
		// the newest one first, the others stay
		auto session = Session::Recover(unsaved);
		ASSERT_TRUE(session);
		EXPECT_EQ(session->Recovered(), 1u);
		EXPECT_TRUE(session->Changed());
		EXPECT_TRUE(session->Path().empty());
		EXPECT_EQ(NamesOf(*session), second);
		Add(*session, "c");
		second = NamesOf(*session);
	}
	{
		auto session = Session::Recover(unsaved);
		ASSERT_TRUE(session);
		EXPECT_EQ(NamesOf(*session), second);
		session->Save(path, [](const auto& saved) { EXPECT_TRUE(saved) << saved.error(); });
		session->Wait();
		EXPECT_EQ(session->Path(), path);
	}
	EXPECT_EQ(NamesOf(*Open()), second);
	{
		auto session = Session::Recover(unsaved);
		ASSERT_TRUE(session);
		EXPECT_EQ(NamesOf(*session), first);
		session->Forget();
	}
	EXPECT_EQ(Session::Recover(unsaved), nullptr);
	EXPECT_TRUE(fs::is_empty(unsaved));
}

TEST_F(EditorSession, UndoneToTheLastSaveLeavesNothing)
{
	const auto unsaved = folder / "unsaved";
	{
		Session session(unsaved);
		Add(session, "a");
		session.Wait();
		session.Map().Undo();
	}
	EXPECT_TRUE(fs::is_empty(unsaved));
	{
		Session session(unsaved);
		Add(session, "a");
		session.Save(path, nullptr);
		session.Wait();
		Add(session, "b");
		session.Wait();
		EXPECT_TRUE(fs::exists(folder / "town" / "autosave"));
		session.Map().Undo();
	}
	auto session = Open();
	EXPECT_EQ(session->Recovered(), 0u);
	EXPECT_FALSE(session->Changed());
	Add(*session, "b");
	session.reset();
	// and what came back
	session = Open();
	EXPECT_EQ(session->Recovered(), 1u);
	session->Map().Undo();
	EXPECT_FALSE(session->Changed());
	session.reset();
	EXPECT_EQ(Open()->Recovered(), 0u);
}

TEST_F(EditorSession, SaveAsLeavesTheOldOneAsItWasSaved)
{
	std::map<Id, std::string> old, now;
	{
		Session session;
		Add(session, "a");
		old = NamesOf(session);
		session.Save(path, nullptr);
		Add(session, "b");
		session.Wait();
		session.Save(folder / "city.gmxmap", nullptr);
		EXPECT_EQ(session.Path(), folder / "city.gmxmap");
		Add(session, "c");
		now = NamesOf(session);
	}
	auto session = Open();
	EXPECT_EQ(session->Recovered(), 0u);
	EXPECT_EQ(NamesOf(*session), old);
	path = folder / "city.gmxmap";
	EXPECT_EQ(NamesOf(*Open()), now);
}

TEST_F(EditorSession, AFailedSaveAsStaysWhereItWas)
{
	std::map<Id, std::string> names;
	{
		Session session;
		Add(session, "a");
		session.Save(path, nullptr);
		Add(session, "b");
		std::string error;
		// a file where the folder would be
		std::ofstream(folder / "nowhere") << "taken";
		session.Save(folder / "nowhere" / "city.gmxmap", [&](const auto& saved) { error = saved ? "" : saved.error(); });
		session.Wait();
		EXPECT_FALSE(error.empty());
		EXPECT_EQ(session.Path(), path);
		EXPECT_TRUE(session.Changed());
		EXPECT_FALSE(session.AutosaveFails());
		Add(session, "c");
		names = NamesOf(session);
	}
	EXPECT_EQ(NamesOf(*Open()), names);
}

// A save that fails wherever it does, with more done after it
TEST_F(EditorSession, NothingIsLostToAFailedSave)
{
	bool reached = true;
	for (int at = 0; reached; ++at)
	{
		std::map<Id, std::string> names;
		std::error_code ignored;
		fs::remove_all(folder / "town", ignored);
		fs::remove(path, ignored);
		{
			Session session;
			Add(session, "a");
			session.Save(path, nullptr);
			Add(session, "b");
			session.Wait();
			std::atomic<int> count = 0;
			beforeFileChange = [&](const fs::path& file) {
				if (count++ == at)
					throw FileProblem(file, "can't be written");
			};
			bool saved = false;
			session.Save([&](const auto& result) { saved = result.has_value(); });
			session.Wait();
			beforeFileChange = nullptr;
			reached = count > at;
			EXPECT_EQ(session.Changed(), !saved);
			Add(session, "c");
			names = NamesOf(session);
		}
		auto session = Open();
		EXPECT_EQ(NamesOf(*session), names) << at;
		EXPECT_TRUE(session->Changed());
	}
}

TEST_F(EditorSession, AutosaveSaysWhenItFails)
{
	std::map<Id, std::string> names;
	{
		Session session(folder / "unsaved");
		std::atomic<int> told = 0;
		session.Watch([&] { ++told; });
		beforeFileChange = [](const fs::path& file) { throw FileProblem(file, "can't be written"); };
		Add(session, "a");
		Add(session, "b");
		session.Wait();
		EXPECT_TRUE(session.AutosaveFails());
		EXPECT_EQ(told, 1);
		beforeFileChange = nullptr;
		names = NamesOf(session);
		// on its own, in a while
		for (int i = 0; i < 100 && session.AutosaveFails(); ++i)
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		EXPECT_FALSE(session.AutosaveFails());
		EXPECT_EQ(told, 2);
	}
	auto session = Session::Recover(folder / "unsaved");
	ASSERT_TRUE(session);
	EXPECT_EQ(NamesOf(*session), names);
}

TEST_F(EditorSession, OpenedAgainOverItself)
{
	auto first = std::make_unique<Session>();
	Add(*first, "a");
	const auto names = NamesOf(*first);
	first->Save(path, nullptr);
	Add(*first, "b");
	first->Wait();
	EXPECT_FALSE(Session::Open(path));
	auto second = Session::Open(path, first->Lock());
	ASSERT_TRUE(second) << second.error();
	EXPECT_EQ(NamesOf(**second), names);
	EXPECT_FALSE((*second)->Changed());
	std::promise<void> gone;
	(*second)->After(gone.get_future().share());
	Add(**second, "c");
	const auto now = NamesOf(**second);
	first->Forget();
	first.reset();
	gone.set_value();
	EXPECT_FALSE(Session::Open(path));
	second->reset();
	EXPECT_EQ(NamesOf(*Open()), now);
}

// Edits, undos and saves until the program stops at one of the changes to its files. All that was on disk by then comes
// back
TEST_F(EditorSession, ACrashAnywhere)
{
	int recovered = 0;
	for (unsigned seed = 0; seed < 50; ++seed)
	{
		std::mt19937 random(seed);
		const auto place = folder / std::to_string(seed), unsaved = place / "unsaved";
		fs::create_directories(place);
		const fs::path maps[] = {place / "town.gmxmap", place / "city.gmxmap"};
		std::atomic<int> left = static_cast<int>(random() % 120);
		std::atomic<bool> crashed = false;
		// what it can come back as
		std::vector<std::map<Id, std::string>> states{{}};
		{
			Session session(unsaved);
			beforeFileChange = [&](const fs::path& file) {
				if (left-- <= 0)
				{
					if (!crashed.exchange(true) && file.extension() == ".new")
						std::ofstream(file, std::ios::binary) << "obj";
					throw FileProblem(file, "can't be written");
				}
			};
			for (int i = 0; i < 200 && !crashed; ++i)
			{
				switch (random() % 8)
				{
				case 0: session.Map().Undo(); break;
				case 1: session.Map().Redo(); break;
				case 2: session.Save(maps[random() % 2], nullptr); break;
				default: Add(session, std::to_string(i));
				}
				states.push_back(NamesOf(session));
				session.Wait();
				if (!crashed)
					states.erase(states.begin(), states.end() - 1);
			}
		}
		beforeFileChange = nullptr;
		std::vector<std::map<Id, std::string>> found;
		for (const auto& map : maps)
		{
			if (fs::exists(map))
			{
				auto session = Session::Open(map);
				ASSERT_TRUE(session) << seed << ": " << session.error();
				found.push_back(NamesOf(**session));
			}
		}
		if (auto session = Session::Recover(unsaved))
			found.push_back(NamesOf(*session));
		if (found.empty())
			found.emplace_back();
		const bool right = std::ranges::any_of(found, [&](const auto& names) { return std::ranges::contains(states, names); });
		EXPECT_TRUE(right) << seed;
		recovered += crashed;
	}
	EXPECT_GT(recovered, 20);
}

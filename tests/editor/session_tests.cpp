#include "editor/session.h"

#include <gtest/gtest.h>

#include <atomic>
#include <map>
#include <random>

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
	EXPECT_EQ(NamesOf(*Open()), NamesOf(session));
}

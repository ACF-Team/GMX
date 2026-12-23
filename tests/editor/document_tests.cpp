#include "editor/document.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <stdexcept>

using namespace gmx::editor;

namespace
{
	Object Named(std::string name, Id id = {})
	{
		Object object;
		object.id = id;
		object.name = name;
		return object;
	}

	std::map<Id, std::string> NamesOf(const Table& objects)
	{
		std::map<Id, std::string> names;
		objects.ForEach([&](const ObjectPtr& object) { names[object->id] = object->name.Str(); });
		return names;
	}

	Object Grid(int side)
	{
		hammermesh::MeshData mesh;
		for (int y = 0; y < side; ++y)
		{
			for (int x = 0; x < side; ++x)
				mesh.positions.push_back({double(x), double(y), 0.0});
		}
		auto object = Named("grid");
		object.shape = std::make_shared<const hammermesh::MeshData>(std::move(mesh));
		return object;
	}
}

TEST(EditorId, TextRoundTrips)
{
	for (int i = 0; i < 100; ++i)
	{
		auto id = Id::New();
		EXPECT_TRUE(id);
		EXPECT_EQ(Id::Parse(id.Text()), id);
	}
	EXPECT_EQ(Id{0xab}.Text(), "00000000000000ab");
	for (auto text : {"", "0000000000000000", "00000000000000a", "00000000000000abc", "00000000000000ag", "+0000000000000ab"})
		EXPECT_FALSE(Id::Parse(text)) << text;
}

TEST(EditorDocument, UndoAndRedo)
{
	Document document;
	auto id = Id::New();
	EXPECT_TRUE(document.Do("Add", [&](auto& draft) { draft.Put(Named("box", id)); }));
	EXPECT_TRUE(document.Do("Rename", [&](auto& draft) { draft.Put(Named("crate", id)); }));
	EXPECT_TRUE(document.Do("Delete", [&](auto& draft) { draft.Remove(id); }));
	EXPECT_EQ(document.Objects().Size(), 0u);
	EXPECT_EQ(document.NextUndo()->name, "Delete");

	EXPECT_TRUE(document.Undo());
	EXPECT_EQ(document.Objects().Find(id)->name, "crate");
	EXPECT_TRUE(document.Undo());
	EXPECT_EQ(document.Objects().Find(id)->name, "box");
	EXPECT_EQ(document.NextRedo()->name, "Rename");
	EXPECT_TRUE(document.Redo());
	EXPECT_EQ(document.Objects().Find(id)->name, "crate");

	// something new drops what was undone
	EXPECT_TRUE(document.Do("Rename", [&](auto& draft) { draft.Put(Named("barrel", id)); }));
	EXPECT_FALSE(document.Redo());
	EXPECT_EQ(document.UndoBytes() > 0, true);
}

TEST(EditorDocument, NothingDoneIsNoEdit)
{
	Document document;
	EXPECT_FALSE(document.Do("Nothing", [](auto&) {}));
	EXPECT_FALSE(document.Do("Made and removed", [](auto& draft) {
		auto id = Id::New();
		draft.Put(Named("box", id));
		draft.Remove(id);
	}));
	EXPECT_FALSE(document.Do("Not there", [](auto& draft) { draft.Remove(Id::New()); }));
	EXPECT_EQ(document.NextUndo(), nullptr);
}

TEST(EditorDocument, AFailedEditLeavesTheMap)
{
	Document document;
	auto id = Id::New();
	document.Do("Add", [&](auto& draft) { draft.Put(Named("box", id)); });
	EXPECT_THROW(document.Do("Fail", [&](auto& draft) {
		draft.Remove(id);
		throw std::runtime_error("no");
	}), std::runtime_error);
	EXPECT_TRUE(document.Objects().Find(id));
	EXPECT_EQ(document.NextUndo()->name, "Add");
}

TEST(EditorDocument, AgainStartsFromBefore)
{
	Document document;
	auto id = Id::New();
	document.Do("Add", [&](auto& draft) { draft.Put(Named("a", id)); });
	auto lengthen = [&](int times) {
		return [&, times](Document::Draft& draft) {
			auto object = *draft.Find(id);
			object.name = object.name.Str() + std::string(times, 'b');
			draft.Put(std::move(object));
		};
	};
	document.Do("Lengthen", lengthen(1));
	EXPECT_TRUE(document.Again(lengthen(3)));
	EXPECT_EQ(document.Objects().Find(id)->name, "abbb");
	document.Undo();
	EXPECT_EQ(document.Objects().Find(id)->name, "a");
}

TEST(EditorDocument, ManyAtOnceAsOneByOne)
{
	Document document;
	Table each;
	std::vector<Id> ids;
	document.Do("Add", [&](auto& draft) {
		for (int i = 0; i < 20000; ++i)
		{
			ids.push_back(Id::New());
			draft.Put(Named("box", ids.back()));
		}
	});
	document.Objects().ForEach([&](const ObjectPtr& object) { each.Put(object); });
	const auto before = document.Objects();
	std::vector<Change> changes;
	for (std::size_t i = 0; i < 15000; ++i)
	{
		const auto& was = before.Find(ids[i]);
		changes.push_back({was, i % 3 == 0 ? nullptr : std::make_shared<const Object>(Named("crate", ids[i]))});
		if (i % 5 == 0)
			changes.push_back({nullptr, std::make_shared<const Object>(Named("new", Id::New()))});
	}
	for (const auto& change : changes)
	{
		if (change.after)
			each.Put(change.after);
		else
			each.Take(change.before->id);
	}
	EXPECT_TRUE(document.Do("Change", changes));
	auto same = [](const Table& a, const Table& b) {
		if (a.Size() != b.Size())
			return false;
		for (std::size_t bucket = 0; bucket < Table::BucketCount; ++bucket)
		{
			if (a.At(bucket) != b.At(bucket))
				return false;
		}
		return true;
	};
	EXPECT_TRUE(same(document.Objects(), each));
	EXPECT_EQ(before.Size(), 20000u);
	document.Undo();
	EXPECT_TRUE(same(document.Objects(), before));
	EXPECT_FALSE(document.Do("Nothing", std::vector<Change>{{before.Find(ids[0]), before.Find(ids[0])}}));
}

TEST(EditorDocument, BackAsItWasIsNoEdit)
{
	Document document;
	auto id = Id::New();
	auto object = Named("door", id);
	object.entity = std::make_shared<const Entity>(Entity{"func_door", {{"speed", "100"}}, {}});
	document.Do("Add", [&](auto& draft) { draft.Put(object); });
	auto speed = [&](const char* to) {
		return [&, to](Document::Draft& draft) {
			auto changed = *draft.Find(id);
			auto entity = *changed.entity;
			entity.settings[0].second = to;
			changed.entity = std::make_shared<const Entity>(std::move(entity));
			draft.Put(std::move(changed));
		};
	};
	EXPECT_FALSE(document.Do("Speed", speed("100")));
	EXPECT_TRUE(document.Do("Speed", speed("150")));
	EXPECT_FALSE(document.Again(speed("100")));
	EXPECT_EQ(document.Objects().Find(id)->entity->settings[0].second, "100");
	EXPECT_EQ(document.NextUndo()->name, "Add");
	EXPECT_EQ(document.NextRedo(), nullptr);
}

TEST(EditorDocument, ACopyOfTheObjectsStays)
{
	Document document;
	std::vector<Id> ids;
	document.Do("Add", [&](auto& draft) {
		for (int i = 0; i < 20000; ++i)
		{
			ids.push_back(Id::New());
			draft.Put(Named("box", ids.back()));
		}
	});
	auto copy = document.Objects();
	document.Do("Change", [&](auto& draft) {
		draft.Put(Named("crate", ids[0]));
		draft.Remove(ids[1]);
	});
	EXPECT_EQ(copy.Size(), 20000u);
	EXPECT_EQ(copy.Find(ids[0])->name, "box");
	EXPECT_TRUE(copy.Find(ids[1]));
	std::size_t apart = 0;
	for (std::size_t i = 0; i < Table::BucketCount; ++i)
		apart += !copy.Shares(document.Objects(), i);
	EXPECT_LE(apart, 2u);
}

// Random edits against plain maps kept beside them, undone and redone all the way
TEST(EditorDocument, RandomEdits)
{
	std::mt19937 random(5);
	Document document;
	std::vector<std::map<Id, std::string>> states{{}};
	std::vector<Id> ids;
	int seen = 0;
	document.Watch([&](const Edit& edit) {
		for (const auto& change : edit.changes)
		{
			const auto& now = document.Objects().Find(change.Of());
			EXPECT_EQ(now, change.after);
		}
		++seen;
	});
	int calls = 0;
	for (int step = 0; step < 300; ++step)
	{
		calls += document.Do("Step", [&](auto& draft) {
			for (int i = static_cast<int>(random() % 8); i >= 0; --i)
			{
				auto known = ids.empty() ? Id{} : ids[random() % ids.size()];
				if (random() % 3 == 0 && known)
					draft.Remove(known);
				else if (random() % 2 && known)
					draft.Put(Named(std::to_string(random()), known));
				else
				{
					ids.push_back(Id::New());
					draft.Put(Named(std::to_string(random()), ids.back()));
				}
			}
		});
		if (states.back() != NamesOf(document.Objects()))
			states.push_back(NamesOf(document.Objects()));
		// off along another way now and then
		while (random() % 7 == 0 && states.size() > 1)
		{
			EXPECT_TRUE(document.Undo());
			++calls;
			states.pop_back();
			EXPECT_EQ(NamesOf(document.Objects()), states.back());
		}
	}
	for (std::size_t i = states.size(); i-- > 1; ++calls)
	{
		EXPECT_EQ(NamesOf(document.Objects()), states[i]);
		EXPECT_TRUE(document.Undo());
	}
	EXPECT_FALSE(document.Undo());
	EXPECT_EQ(document.Objects().Size(), 0u);
	EXPECT_EQ(document.UndoBytes(), 0u);
	for (std::size_t i = 1; i < states.size(); ++i, ++calls)
	{
		EXPECT_TRUE(document.Redo());
		EXPECT_EQ(NamesOf(document.Objects()), states[i]);
	}
	EXPECT_EQ(seen, calls);
}

TEST(EditorDocument, UndoKeepsOnlyWhatChangedInAMesh)
{
	Document document;
	auto grid = Grid(1000);
	grid.id = Id::New();
	document.Do("Add", [&](auto& draft) { draft.Put(grid); });
	auto bytes = document.UndoBytes();
	document.Do("Move a vertex", [&](auto& draft) {
		auto object = *draft.Find(grid.id);
		auto mesh = *std::get<MeshPtr>(object.shape);
		mesh.positions.Set(5, {1.0, 2.0, 3.0});
		object.shape = std::make_shared<const hammermesh::MeshData>(std::move(mesh));
		draft.Put(std::move(object));
	});
	// one page of 24 MB of positions
	EXPECT_LT(document.UndoBytes() - bytes, 500000u);
	EXPECT_GT(document.UndoBytes() - bytes, 100000u);
	document.Undo();
	EXPECT_EQ(std::get<MeshPtr>(document.Objects().Find(grid.id)->shape)->positions[5].x, 5.0);
}

TEST(EditorDocument, UndoStaysUnderItsLimit)
{
	Document document;
	document.SetUndoLimit(1000000);
	auto id = Id::New();
	for (int i = 0; i < 50; ++i)
		document.Do("Change", [&](auto& draft) {
			auto object = Grid(64);
			object.id = id;
			draft.Put(std::move(object));
		});
	EXPECT_LE(document.UndoBytes(), 1000000u);
	int steps = 0;
	while (document.Undo())
		++steps;
	EXPECT_GE(steps, 8);
	EXPECT_LE(steps, 10);
	EXPECT_TRUE(document.Objects().Find(id));
}

TEST(EditorHeightTile, WhatItGivesComesBackTheSame)
{
	std::mt19937 random(7);
	for (int round = 0; round < 200; ++round)
	{
		std::vector<float> values;
		const float middle = std::ldexp(1.0f, static_cast<int>(random() % 24)), size = std::ldexp(1.0f, static_cast<int>(random() % 30) - 12);
		for (int i = 0; i < 300; ++i)
			values.push_back(middle + size * (static_cast<float>(random()) / 4294967296.0f - 0.5f));
		auto tile = HeightTile::Of(1, 2, 0, values);
		const auto step = std::max(tile.step, std::ldexp(1.0f, -40));
		std::vector<float> again;
		for (std::size_t i = 0; i < tile.Size(); ++i)
		{
			EXPECT_NEAR(tile[i], values[i], step);
			again.push_back(tile[i]);
		}
		auto second = HeightTile::Of(1, 2, 0, again);
		for (std::size_t i = 0; i < tile.Size(); ++i)
			ASSERT_EQ(second[i], tile[i]);
	}
	const std::vector<float> flat(9, -3.5f);
	EXPECT_EQ(HeightTile::Of(0, 0, 0, flat)[8], -3.5f);
}

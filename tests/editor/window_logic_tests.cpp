#include "editor/terrain.h"
#include "editor_qt/logic/areas.h"
#include "editor_qt/logic/fly.h"
#include "editor_qt/logic/menus.h"
#include "editor_qt/logic/navigate.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/pages.h"
#include "editor_qt/logic/sample.h"
#include "editor_qt/logic/settings.h"
#include "editor_qt/logic/store.h"
#include "editor_qt/logic/theme.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>

using namespace gmx::editor;
using gmx::math::Vector3d;

namespace
{
	void Near(const Vector3d& a, const Vector3d& b, double by = 1e-6)
	{
		EXPECT_NEAR(a.x, b.x, by);
		EXPECT_NEAR(a.y, b.y, by);
		EXPECT_NEAR(a.z, b.z, by);
	}

	std::vector<std::string> RowNames(const ObjectTree& tree)
	{
		std::vector<std::string> names;
		tree.Visit(0, tree.RowCount(), [&](std::size_t row, const ObjectTree::Row& at) {
			EXPECT_EQ(row, names.size());
			names.push_back(std::string(static_cast<std::size_t>(at.depth), ' ') + at.object->name.Str());
		});
		return names;
	}

	Object Made(std::string name, Id folder, bool isFolder)
	{
		Object object;
		object.id = Id::New();
		object.name = std::move(name);
		object.folder = folder;
		if (!isFolder)
			object.entity = std::make_shared<const Entity>(Entity{"light", {}, {}});
		return object;
	}
}

TEST(EditorKeys, TextRoundTrips)
{
	for (auto text : {"A", "Ctrl Z", "Ctrl Shift Z", "Shift Alt Numpad 1", "Ctrl ,", "Page Down", "Shift Tab"})
	{
		auto key = Key::Parse(text);
		ASSERT_TRUE(key) << text;
		EXPECT_EQ(key->Text(), text);
	}
	EXPECT_FALSE(Key::Parse(""));
	EXPECT_FALSE(Key::Parse("Ctrl "));
	EXPECT_EQ(ParseKeys("X, Delete").size(), 2u);
	EXPECT_EQ(KeysText(ParseKeys("Ctrl ,, Shift X")), "Ctrl ,, Shift X");
	EXPECT_TRUE(ParseKeys("").empty());
}

TEST(EditorCommands, RunsOnlyWhatCanRun)
{
	Commands commands;
	int runs = 0;
	bool can = false;
	commands.Add({"a", "A", "Window", ParseKeys("A"), {}, [&] { ++runs; }, [&] { return can; }});
	commands.Add({"b", "B", "Window", {}, {}, nullptr});
	EXPECT_FALSE(commands.Run("a"));
	EXPECT_FALSE(commands.Run("b"));
	EXPECT_FALSE(commands.Run("c"));
	can = true;
	EXPECT_TRUE(commands.Run("a"));
	EXPECT_EQ(runs, 1);
}

TEST(EditorCommands, KeymapFindsByPlace)
{
	Commands commands;
	bool inView = true;
	commands.Add({"global", "Global", "Window", ParseKeys("A"), {}, [] {}});
	commands.Add({"view", "View", "3D View", ParseKeys("A, Home"), {}, [] {}, [&] { return inView; }});
	Keymap keymap(commands);
	constexpr std::array<std::string_view, 2> places{"3D View", "Window"};
	EXPECT_EQ(keymap.Find(*Key::Parse("A"), places)->id, "view");
	inView = false;
	EXPECT_EQ(keymap.Find(*Key::Parse("A"), places)->id, "global");
	EXPECT_EQ(keymap.Find(*Key::Parse("Home"), places), nullptr);

	EXPECT_TRUE(keymap.Has(*Key::Parse("Home"), places));
	EXPECT_FALSE(keymap.Has(*Key::Parse("End"), places));
	ASSERT_EQ(keymap.Clashes("global", *Key::Parse("A")).size(), 1u);
	EXPECT_EQ(keymap.Clashes("global", *Key::Parse("A"))[0]->id, "view");
	EXPECT_TRUE(keymap.Clashes("global", *Key::Parse("Home")).size() == 1 && keymap.Clashes("view", *Key::Parse("Home")).empty());

	keymap.Set("global", ParseKeys("Ctrl K"));
	EXPECT_EQ(keymap.Find(*Key::Parse("A"), places), nullptr);
	EXPECT_EQ(keymap.Find(*Key::Parse("Ctrl K"), places)->id, "global");
	Keymap other(commands);
	other.Read(keymap.Text());
	EXPECT_EQ(other.Text(), keymap.Text());
	EXPECT_TRUE(other.Changed("global"));
	keymap.Set("global", ParseKeys("A"));
	EXPECT_FALSE(keymap.Changed("global"));
}

TEST(EditorCommands, DefaultsDontClash)
{
	Editor editor;
	for (const auto& command : editor.commands.All())
	{
		EXPECT_FALSE(command.text.empty()) << command.id;
		for (const auto& key : command.keys)
		{
			for (const auto* other : editor.keymap.Clashes(command.id, key))
				ADD_FAILURE() << command.id << " and " << other->id << " are both " << key.Text();
		}
	}
}

TEST(EditorCommands, MenusHaveOnlyRealOnes)
{
	Editor editor;
	std::function<void(const Menu&)> check = [&](const Menu& menu) {
		for (const auto& item : menu)
		{
			if (!item.command.empty())
			{
				EXPECT_NE(editor.commands.Find(item.command), nullptr) << item.command;
			}
			check(item.items);
		}
	};
	check(WindowMenus(editor));
	check(AreaMenu());
	check(ModeMenu());
	for (auto mode : {Mode::Object, Mode::Edit, Mode::Sculpt})
	{
		check(ViewMenus(mode));
		check(ObjectMenu(mode));
		for (const auto& group : Tools(mode))
		{
			for (const auto& tool : group)
				EXPECT_NE(editor.commands.Find(tool), nullptr) << tool;
		}
	}
	for (const auto& group : TopBar())
	{
		for (const auto& command : group)
			EXPECT_NE(editor.commands.Find(command), nullptr) << command;
	}
}

TEST(EditorNumbers, Arithmetic)
{
	EXPECT_EQ(Evaluate("12"), 12.0);
	EXPECT_EQ(Evaluate(" 1 + 2 * 3 "), 7.0);
	EXPECT_EQ(Evaluate("(1+2)*3"), 9.0);
	EXPECT_EQ(Evaluate("-2^2"), -4.0);
	EXPECT_EQ(Evaluate("2**-1"), 0.5);
	EXPECT_EQ(Evaluate("10/4-1"), 1.5);
	EXPECT_EQ(Evaluate("--3"), 3.0);
	EXPECT_EQ(Evaluate(".5"), 0.5);
	EXPECT_EQ(Evaluate("45\u00b0"), 45.0);
	EXPECT_NEAR(*Evaluate("sin(30)"), 0.5, 1e-12);
	EXPECT_NEAR(*Evaluate("sqrt(16)*pi"), 12.566370614359172, 1e-12);
	for (auto text : {"", " ", "1+", "a", "1 2", "(1", "1/0", "sqrt(-1)", "nan", "inf", "sin 3"})
		EXPECT_FALSE(Evaluate(text)) << text;
	EXPECT_FALSE(Evaluate(std::string(100000, '(')));
	EXPECT_FALSE(Evaluate(std::string(100000, '-')));
}

TEST(EditorNumbers, Text)
{
	EXPECT_EQ(NumberText(12.0), "12");
	EXPECT_EQ(NumberText(0.25), "0.25");
	EXPECT_EQ(NumberText(-0.000001), "0");
	EXPECT_EQ(NumberText(1200.0), "1200");
	EXPECT_EQ(NumberText(1.23456, 2), "1.23");
	EXPECT_EQ(ParseNumber("12x"), std::nullopt);
	EXPECT_EQ(ParseNumber("-1.5"), -1.5);
}

TEST(EditorCamera, SidesHaveBlendersAxes)
{
	Camera camera;
	struct Way
	{
		Viewpoint side;
		Vector3d right, up;
		const char* name;
	};
	for (const auto& way : {Way{Viewpoint::Front, {1, 0, 0}, {0, 0, 1}, "Front Orthographic"}, Way{Viewpoint::Back, {-1, 0, 0}, {0, 0, 1}, "Back Orthographic"},
			 Way{Viewpoint::Right, {0, 1, 0}, {0, 0, 1}, "Right Orthographic"}, Way{Viewpoint::Left, {0, -1, 0}, {0, 0, 1}, "Left Orthographic"},
			 Way{Viewpoint::Top, {1, 0, 0}, {0, 1, 0}, "Top Orthographic"}, Way{Viewpoint::Bottom, {1, 0, 0}, {0, -1, 0}, "Bottom Orthographic"}})
	{
		camera.LookFrom(way.side);
		EXPECT_EQ(camera.Right(), way.right) << way.name;
		EXPECT_EQ(camera.Up(), way.up) << way.name;
		EXPECT_EQ(camera.Name(), way.name);
		EXPECT_EQ(camera.LooksFrom(), way.side);
	}
	camera.Turn(10.0, 0.0);
	EXPECT_EQ(camera.Name(), "User Orthographic");
	camera.orthographic = false;
	EXPECT_EQ(camera.Name(), "User Perspective");
}

TEST(EditorCamera, ZoomKeepsWhatsUnderTheMouse)
{
	for (bool orthographic : {false, true})
	{
		Camera camera{{100, 200, 300}, 512.0, 20.0, 33.0, orthographic, 50.0, {}};
		const auto ray = camera.RayAt(120.0, -80.0, 700);
		// the point under the mouse at the target's distance
		const auto forward = camera.Forward();
		const auto point = ray.from + ray.along * (Dot(camera.target - ray.from, forward) / Dot(ray.along, forward));
		camera.Zoom(0.6, 120.0, -80.0, 700);
		const auto seen = camera.See(point, 700);
		EXPECT_NEAR(seen.x, 120.0, 1e-6);
		EXPECT_NEAR(seen.y, -80.0, 1e-6);
	}
}

TEST(EditorCamera, PanAndTurn)
{
	Camera camera{{0, 0, 0}, 512.0, 0.0, 90.0, true, 50.0, {}};
	const auto before = camera.See({10, 20, 30}, 600);
	camera.Pan(15.0, -7.0, 600);
	const auto after = camera.See({10, 20, 30}, 600);
	EXPECT_NEAR(after.x - before.x, 15.0, 1e-9);
	EXPECT_NEAR(after.y - before.y, -7.0, 1e-9);

	// what's near follows the mouse
	camera = {{0, 0, 0}, 512.0, 0.0, 90.0, false, 50.0, {}};
	const Vector3d near{0, -50, 0};
	camera.Turn(10.0, 5.0);
	EXPECT_GT(camera.See(near, 600).x, 0.0);
	EXPECT_GT(camera.See(near, 600).y, 0.0);
	camera.Turn(0.0, 100000.0);
	EXPECT_EQ(camera.pitch, 90.0);
}

TEST(EditorCamera, FarFromTheMiddleStaysExact)
{
	Camera camera{{1.0e7, -1.0e7, 100}, 256.0, 30.0, 45.0, false, 50.0, {}};
	const auto a = camera.See({1.0e7 + 1.0, -1.0e7, 100}, 1000), b = camera.See({1.0e7 + 1.001, -1.0e7, 100}, 1000);
	Camera middle = camera;
	middle.target = {0, 0, 100};
	const auto c = middle.See({1.0, 0, 100}, 1000), d = middle.See({1.001, 0, 100}, 1000);
	EXPECT_NEAR(b.x - a.x, d.x - c.x, 1e-4);
}

TEST(EditorCamera, FrameFitsTheBox)
{
	const Box box{{-100, -50, 0}, {300, 80, 90}};
	for (bool orthographic : {false, true})
	{
		Camera camera{{}, 1.0, 35.0, 20.0, orthographic, 50.0, {}};
		camera.Frame(box, 300, 700);
		for (int corner = 0; corner < 8; ++corner)
		{
			const auto seen = camera.See(box.Corner(corner), 700);
			EXPECT_LT(std::abs(seen.x), 150.0);
			EXPECT_LT(std::abs(seen.y), 350.0);
			EXPECT_GT(seen.depth, 0.0);
		}
	}
}

TEST(EditorCamera, MovesThroughTheMap)
{
	// from X 500 to -300, seen from the right
	Camera camera;
	camera.target = {3, 5, 7};
	camera.distance = 100.0;
	camera.LookFrom(Viewpoint::Right);
	auto move = [&](int steps) { camera.MoveThrough(steps, 8.0, -500.0, 300.0, 600); };
	EXPECT_EQ(camera.CutName(), "");
	move(1);
	EXPECT_EQ(camera.CutName(), "X 496");
	// what's before the cut is left out
	EXPECT_NEAR((camera.target + camera.Forward() * *camera.cut).x, 496.0, 1e-9);
	move(-1);
	EXPECT_FALSE(camera.cut);
	int steps = 0;
	for (std::string was = "none"; was != camera.CutName(); ++steps)
	{
		was = camera.CutName();
		move(1);
	}
	// at the end there's still something left
	EXPECT_LE(steps, 66);
	EXPECT_GT((camera.target + camera.Forward() * *camera.cut).x, -300.0);
	EXPECT_LT((camera.target + camera.Forward() * *camera.cut).x, -270.0);
	move(-1000);
	EXPECT_FALSE(camera.cut);

	move(3);
	camera.Turn(20.0, 10.0);
	EXPECT_TRUE(camera.CutName().starts_with("Clip Start ")) << camera.CutName();
	camera.orthographic = false;
	camera.cut.reset();
	move(4);
	EXPECT_FALSE(camera.cut);
}

TEST(EditorCamera, ReachLeavesThePictureAlone)
{
	for (bool orthographic : {false, true})
	{
		Camera camera{{100, 200, 300}, 512.0, 20.0, 33.0, orthographic, 50.0, {}};
		if (orthographic)
			camera.cut = 40.0;
		const Vector3d point{400, 250, 120};
		const auto before = camera.See(point, 700);
		const auto plane = camera.target + camera.Forward() * camera.cut.value_or(0.0);
		camera.Reach(77.0);
		const auto after = camera.See(point, 700);
		EXPECT_NEAR(after.x, before.x, 1e-9);
		EXPECT_NEAR(after.y, before.y, 1e-9);
		if (orthographic)
			Near(camera.target + camera.Forward() * *camera.cut, plane);
	}
}

TEST(EditorCamera, TextRoundTrips)
{
	Camera camera{{1.5, -2.25, 1.0e7}, 300.0, 12.5, -170.0, true, 40.0, -33.0};
	EXPECT_EQ(Camera::Parse(camera.Text()), camera);
	camera.cut.reset();
	EXPECT_EQ(Camera::Parse(camera.Text()), camera);
	for (auto text : {"", "1 2 3", "a b c d e f g h", "1 2 3 -5 0 0 0 50", "1 2 3 4 5 6 7 50 9 10", "nan 0 0 1 0 0 0 50"})
		EXPECT_FALSE(Camera::Parse(text)) << text;
	EXPECT_EQ(Between(camera, Camera{}, 1.0), Camera{});
}

namespace
{
	/// An editor with boxes in it, and a view of them
	struct Boxes
	{
		Editor editor;
		ViewState view;

		Boxes()
		{
			view.width = 1000;
			view.height = 600;
			view.shading = Shading::Solid;
			view.camera = {{0, 0, 0}, 1000.0, 0.0, 0.0, false, 50.0, {}};
		}

		Id Add(std::string name, Vector3d low, Vector3d high, const char* classname = nullptr, Id folder = {})
		{
			Object object;
			object.id = Id::New();
			object.name = std::move(name);
			object.folder = folder;
			object.placement.origin = (low + high) * 0.5;
			object.shape = BoxMesh((low - high) * 0.5, (high - low) * 0.5, {"dev/dev_measuregeneric01"});
			if (classname)
				object.entity = std::make_shared<const Entity>(Entity{classname, {}, {}});
			editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(object); });
			return object.id;
		}

		void Click(double x, double y, bool add = false) { editor.Click(view, view.camera, x, y, add); }
		std::string Active() const { return editor.Active() ? editor.Active()->name.Str() : std::string(); }
	};
}

TEST(EditorNavigation, ZoomStopsInFrontOfTheFloor)
{
	Boxes boxes;
	boxes.Add("Road", {-4000, -4000, -8}, {4000, 4000, 0});
	auto& camera = boxes.view.camera;
	camera.pitch = 35.0;
	camera.target = {0, 0, -300};
	for (int i = 0; i < 200; ++i)
	{
		const auto ray = camera.RayAt(120.0, 60.0, 600);
		const auto under = ray.At(ray.from.z / -ray.along.z);
		const double high = camera.Position().z;
		ZoomAt(boxes.editor, boxes.view, 1.0 / 1.2, 120.0, 60.0);
		EXPECT_GT(camera.Position().z, 0.0) << i;
		EXPECT_LE(camera.Position().z, high);
		const auto seen = camera.See(under, 600);
		EXPECT_NEAR(seen.x, 120.0, 1e-3);
		EXPECT_NEAR(seen.y, 60.0, 1e-3);
	}
	EXPECT_LT(camera.Position().z, 5.0);
	// it still pans and comes out
	const auto was = camera.Position();
	ReachAt(boxes.editor, boxes.view, 0.0, 0.0);
	camera.Pan(100.0, 0.0, 600);
	EXPECT_GT(Length(camera.Position() - was), 4.0);
	for (int i = 0; i < 40; ++i)
		ZoomAt(boxes.editor, boxes.view, 1.2, 120.0, 60.0);
	EXPECT_GT(camera.Position().z, 1000.0);
}

TEST(EditorNavigation, ZoomGoesThroughAWallToWhatsBehind)
{
	Boxes boxes;
	boxes.Add("Wall", {0, -500, -500}, {16, 500, 500});
	boxes.Add("Back", {600, -500, -500}, {616, 500, 500});
	auto& camera = boxes.view.camera;
	for (int i = 0; i < 200; ++i)
		ZoomAt(boxes.editor, boxes.view, 1.0 / 1.2, 0.0, 0.0);
	EXPECT_NEAR(camera.Position().x, 600.0 - Camera::Nearest, 0.1);
}

TEST(EditorNavigation, NothingThereIsNoDeadEnd)
{
	Boxes boxes;
	auto& camera = boxes.view.camera;
	camera.pitch = -30.0;
	for (bool full : {false, true})
	{
		if (full)
		{
			boxes.Add("Crate", {-16, -16, 0}, {16, 16, 32});
			camera.target = {0, 0, 200};
		}
		for (int i = 0; i < 300; ++i)
		{
			const auto was = camera.Position();
			ZoomAt(boxes.editor, boxes.view, 1.0 / 1.2, 10.0, -20.0);
			ASSERT_GT(Length(camera.Position() - was), 5.0) << i;
		}
		// nor is it thrown farther each time
		EXPECT_LT(Length(camera.Position()), 20000.0);
		const auto was = camera.Position();
		ReachAt(boxes.editor, boxes.view, 0.0, 0.0);
		camera.Pan(50.0, 0.0, 600);
		EXPECT_GT(Length(camera.Position() - was), 2.0);
	}
}

TEST(EditorNavigation, TurnsAroundWhatsInTheMiddle)
{
	Boxes boxes;
	const auto crate = boxes.Add("Crate", {-50, -50, -50}, {50, 50, 50});
	auto& view = boxes.view;
	view.camera.Reach(4.0);
	ReachMiddle(boxes.editor, view);
	Near(view.camera.target, {-50, 0, 0});
	// a framed one turns around its own middle
	view.camera.Frame(boxes.editor.Places().BoundsOf(crate), 1000, 600);
	ReachMiddle(boxes.editor, view);
	Near(view.camera.target, {0, 0, 0});
	// low over the ground, the horizon is no place to turn around
	boxes.Add("Ground", {-1e6, -1e6, -1000}, {1e6, 1e6, -900});
	view.camera = {{0, 0, -836}, 1.0, 0.1, 0.0, false, 50.0, {}};
	ReachMiddle(boxes.editor, view);
	EXPECT_LT(view.camera.distance, 1100.0);
}

TEST(EditorNavigation, HugeGroundIsNoDeadEnd)
{
	// flat, a planet wide
	Boxes boxes;
	auto ground = MakeGround(1.0e9, 5.0e8, 1.0e6, std::vector<std::string>{"a"});
	boxes.editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(ground); });
	auto& view = boxes.view;
	auto& camera = view.camera;
	const auto look = [&](const Vector3d& eye, double pitch, double distance) {
		camera = {eye, distance, pitch, 30.0, false, 50.0, {}};
		camera.target += camera.Forward() * distance;
	};
	auto gone = [&](auto&& move) {
		const auto was = camera.Position();
		move();
		return Length(camera.Position() - was);
	};
	for (const Vector3d place : {Vector3d{0, 0, 0}, Vector3d{4.0e8, -2.0e8, 0}})
	{
		// over it and under it, by the sky and by nothing, with the target right in front or far off
		for (double high : {100.0, 10000.0, 1.0e6, -10000.0})
		{
			for (double distance : {4.0, 1.0e8})
			{
				look(place + Vector3d{0, 0, high}, high > 0.0 ? -20.0 : 20.0, distance);
				EXPECT_GT(gone([&] { ReachAt(boxes.editor, view, 0.0, 0.0); camera.Pan(300.0, 0.0, 600); }), std::abs(high)) << high;
				look(place + Vector3d{0, 0, high}, high > 0.0 ? -20.0 : 20.0, distance);
				EXPECT_GT(gone([&] { ZoomAt(boxes.editor, view, 1.2, 0.0, 0.0); }), std::abs(high) * 0.25);
				look(place + Vector3d{0, 0, high}, high > 0.0 ? -20.0 : 20.0, distance);
				ReachMiddle(boxes.editor, view);
				const double around = gone([&] { camera.Turn(100.0, 0.0); });
				EXPECT_GT(around, 32.0);
				EXPECT_LT(around, std::abs(high) * 16.0);
			}
		}
		// just under the horizon it isn't thrown
		look(place + Vector3d{0, 0, 100}, 0.001, 100.0);
		EXPECT_LT(gone([&] { ReachAt(boxes.editor, view, 0.0, 0.0); camera.Pan(300.0, 0.0, 600); }), 2000.0);
	}
	camera.Frame(boxes.editor.Places().Bounds(), 1000, 600);
	EXPECT_GT(camera.distance, 5.0e8);
}

TEST(EditorNavigation, StaysOutOfTheGround)
{
	Boxes boxes;
	auto ground = MakeGround(65536.0, 65536.0, 256.0, std::vector<std::string>{"a"});
	boxes.editor.Map().Do("Add", [&](Document::Draft& draft) { draft.Put(ground); });
	Camera from{{0, 0, 0}, 1000.0, 20.0, 0.0, false, 50.0, {}};
	auto to = from;
	EXPECT_EQ(LiftOut(boxes.editor, from, to), 0.0);
	// turned up to the sky
	to.pitch = -40.0;
	ASSERT_LT(to.Position().z, -500.0);
	to.target.z += LiftOut(boxes.editor, from, to);
	EXPECT_NEAR(to.Position().z, Camera::Nearest, 1e-6);
	// from under it, it goes where it likes
	auto under = from;
	under.target.z = -5000.0;
	to = under;
	to.pitch = -40.0;
	EXPECT_EQ(LiftOut(boxes.editor, under, to), 0.0);
	// past its edge too
	to = from;
	to.target = {90000, 0, -4000};
	EXPECT_EQ(LiftOut(boxes.editor, from, to), 0.0);
}

TEST(EditorNavigation, CentersWhatsUnderTheMouse)
{
	Boxes boxes;
	boxes.Add("Road", {-40000, -40000, -8}, {40000, 40000, 0});
	auto& camera = boxes.view.camera;
	camera = {{0, 0, 200}, 1000.0, 30.0, 0.0, false, 50.0, {}};
	const auto ray = camera.RayAt(150.0, 80.0, 600);
	const auto under = ray.At(ray.from.z / -ray.along.z);
	CenterAt(boxes.editor, boxes.view, 150.0, 80.0);
	Near(camera.target, under, 1e-6);
	EXPECT_EQ(camera.distance, 1000.0);
}

TEST(EditorNavigation, CutsWhatsInTheView)
{
	Boxes boxes;
	boxes.Add("Far away", {-90000, 60000, 0}, {-80000, 70000, 100});
	boxes.Add("House", {-200, -200, 0}, {200, 200, 300});
	boxes.view.camera = {{0, 0, 100}, 400.0, 0.0, 0.0, true, 50.0, {}};
	boxes.view.camera.LookFrom(Viewpoint::Right);
	CutThrough(boxes.editor, boxes.view, 1);
	EXPECT_EQ(boxes.view.camera.CutName(), "X 192");
	int steps = 1;
	for (; boxes.view.camera.CutName() != "X 0" && steps < 100; ++steps)
		CutThrough(boxes.editor, boxes.view, 1);
	EXPECT_LE(steps, 12);
	CutThrough(boxes.editor, boxes.view, 1000);
	EXPECT_EQ(boxes.view.camera.CutName(), "X -192");
}

TEST(EditorNavigation, AMapOpensWithSomethingToSee)
{
	const Camera moved{{5000, 6000, 7000}, 3.0, -80.0, 10.0, false, 50.0, {}};
	Editor editor;
	EXPECT_EQ(StartOf(editor, moved), Camera{});
	OpenSample(editor);
	Near(StartOf(editor, moved).target, {-420, -420, 8});
	// a view from the top stays one
	auto top = moved;
	top.LookFrom(Viewpoint::Top);
	EXPECT_EQ(StartOf(editor, top).Name(), "Top Orthographic");

	Boxes boxes;
	boxes.Add("Crate", {9000, 9000, 0}, {9100, 9100, 100});
	Near(StartOf(boxes.editor, moved).target, {9050, 9050, 50});
	// far apart, one near the middle
	boxes.Add("Crate", {200000, 0, 0}, {200100, 100, 100});
	boxes.Add("Crate", {100000, 0, 0}, {100100, 100, 100});
	Near(StartOf(boxes.editor, moved).target, {100050, 50, 50});
}

TEST(EditorFly, TheSameAtAnyFrameRate)
{
	const Camera from{{100, 200, 300}, 512.0, 0.0, 0.0, false, 50.0, {}};
	for (int frames : {1, 7, 240})
	{
		Fly fly(from);
		EXPECT_FALSE(fly.Moving());
		fly.Hold(Fly::Forward, true);
		fly.Hold(Fly::Up, true);
		EXPECT_TRUE(fly.Moving());
		for (int i = 0; i < frames; ++i)
			fly.Move(0.5 / frames, 1000.0, false);
		const double each = 500.0 / std::sqrt(2.0);
		Near(fly.Now().Position(), from.Position() + Vector3d{each, 0.0, each});
	}
	Fly fly(from);
	fly.Hold(Fly::Left, true);
	fly.Move(0.5, 1000.0, true);
	Near(fly.Now().Position(), from.Position() + Vector3d{0.0, 500.0 * Fly::FastTimes, 0.0});
	fly.Hold(Fly::Right, true);
	EXPECT_FALSE(fly.Moving());
	fly.LetGo();
	EXPECT_FALSE(fly.Moving());
}

TEST(EditorFly, LooksAroundFromWhereItIs)
{
	Camera from{{100, 200, 300}, 512.0, 10.0, 40.0, true, 50.0, 30.0};
	Fly fly(from);
	EXPECT_FALSE(fly.Now().orthographic);
	EXPECT_FALSE(fly.Now().cut);
	fly.Look(200.0, -70.0);
	Near(fly.Now().Position(), from.Position());
	EXPECT_LT(fly.Now().yaw, from.yaw);
	EXPECT_LT(fly.Now().pitch, from.pitch);
	EXPECT_EQ(fly.Before(), from);
	// up is the map's, however it looks
	fly.Hold(Fly::Up, true);
	fly.Move(1.0, 100.0, false);
	Near(fly.Now().Position(), from.Position() + Vector3d{0, 0, 100});
}

TEST(EditorSelection, IdsLikeASet)
{
	std::mt19937_64 random(3);
	IdSet set;
	std::set<std::uint64_t> right;
	for (int i = 0; i < 60000; ++i)
	{
		// far more taken out at times
		const Id id{1 + random() % 3000};
		if (random() % 100 < (i / 10000 % 2 ? 90u : 30u))
			EXPECT_EQ(set.erase(id), right.erase(id.value) == 1);
		else
			EXPECT_EQ(set.insert(id), right.insert(id.value).second);
		ASSERT_EQ(set.size(), right.size());
	}
	std::set<std::uint64_t> has;
	for (auto id : set)
		has.insert(id.value);
	EXPECT_EQ(has, right);
	for (std::uint64_t i = 1; i <= 3000; ++i)
		EXPECT_EQ(set.contains({i}), right.contains(i));
	EXPECT_FALSE(set.insert({}));
	EXPECT_FALSE(set.contains({}));
}

TEST(EditorSelection, ClicksCycleThroughWhatsBehind)
{
	Boxes boxes;
	boxes.Add("Back", {500, -100, -100}, {600, 100, 100});
	boxes.Add("Front", {0, -100, -100}, {10, 100, 100});
	boxes.Add("Beside", {0, 200, -100}, {10, 400, 100});
	boxes.Click(0, 0);
	EXPECT_EQ(boxes.Active(), "Front");
	boxes.Click(1, 1);
	EXPECT_EQ(boxes.Active(), "Back");
	boxes.Click(0, 0);
	EXPECT_EQ(boxes.Active(), "Front");
	// somewhere else or with the view moved it's the first again
	boxes.Click(30, 0);
	EXPECT_EQ(boxes.Active(), "Front");
	boxes.view.camera.Turn(1.0, 0.0);
	boxes.Click(30, 0);
	EXPECT_EQ(boxes.Active(), "Front");
	boxes.Click(0, 280);
	EXPECT_TRUE(boxes.editor.selection.Empty());

	// Shift adds, then makes it active, then takes it out
	boxes.view.camera = {{0, 0, 0}, 1000.0, 0.0, 0.0, false, 50.0, {}};
	boxes.Click(0, 0);
	boxes.Click(-190, 0, true);
	EXPECT_EQ(boxes.Active(), "Beside");
	EXPECT_EQ(boxes.editor.selection.Size(), 2u);
	boxes.Click(0, 0, true);
	EXPECT_EQ(boxes.Active(), "Front");
	EXPECT_EQ(boxes.editor.selection.Size(), 2u);
	boxes.Click(0, 0, true);
	EXPECT_EQ(boxes.Active(), "Beside");
	EXPECT_EQ(boxes.editor.selection.Size(), 1u);
}

TEST(EditorSelection, LinesAreClickedOnTheLines)
{
	Boxes boxes;
	boxes.Add("Trigger", {-100, -100, -100}, {0, 100, 100}, "trigger_multiple");
	boxes.Add("Wall", {500, -900, -900}, {600, 900, 900});
	const auto edge = boxes.view.camera.See({-100, -100, 50}, 600);
	boxes.Click(edge.x + 2.0, edge.y);
	EXPECT_EQ(boxes.Active(), "Trigger");
	boxes.Click(0, 0);
	EXPECT_EQ(boxes.Active(), "Wall");
	boxes.Click(0, 0);
	EXPECT_EQ(boxes.Active(), "Trigger");
	boxes.view.shading = Shading::Wireframe;
	const auto corner = boxes.view.camera.See({500, 900, 0}, 600);
	boxes.Click(corner.x, corner.y);
	EXPECT_EQ(boxes.Active(), "Wall");
}

TEST(EditorSelection, AMenuIsForWhatsUnderIt)
{
	Boxes boxes;
	const auto back = boxes.Add("Back", {500, -100, -100}, {600, 100, 100});
	boxes.Add("Front", {0, -100, -100}, {10, 100, 100});
	auto click = [&](double x) { boxes.editor.ClickForMenu(boxes.view, boxes.view.camera, x, 0.0); };
	click(400);
	EXPECT_TRUE(boxes.editor.selection.Empty());
	click(0);
	EXPECT_EQ(boxes.Active(), "Front");
	boxes.editor.Select(back, false);
	click(0);
	EXPECT_EQ(boxes.Active(), "Back");
	click(400);
	EXPECT_EQ(boxes.Active(), "Back");
}

TEST(EditorSelection, ThereIsAlwaysAnActiveOne)
{
	Editor editor;
	OpenSample(editor);
	const auto door = editor.selection.Active();
	editor.commands.Run("select.invert");
	EXPECT_EQ(editor.selection.Size(), 225u);
	ASSERT_TRUE(editor.Active());
	EXPECT_NE(editor.selection.Active(), door);
	editor.commands.Run("select.none");
	EXPECT_FALSE(editor.Active());
	editor.commands.Run("select.all");
	ASSERT_TRUE(editor.Active());
	// taken out, active or not
	editor.Select(door, false);
	const auto walls = editor.Tree().At(*editor.Tree().RowOf(door) + 1).object->id;
	editor.Select(walls, true);
	editor.Select(door, true);
	EXPECT_EQ(editor.selection.Size(), 1u);
	EXPECT_EQ(editor.selection.Active(), walls);
	editor.Select(door, true);
	editor.Select(door, true);
	EXPECT_EQ(editor.selection.Active(), walls);
}

TEST(EditorSelection, AFolderIsWhatsInIt)
{
	Editor editor;
	OpenSample(editor);
	const auto door = editor.selection.Active(), warehouse = editor.Active()->folder;
	editor.Select(warehouse, false);
	EXPECT_EQ(editor.SelectedObjects(), 6u);
	EXPECT_TRUE(editor.IsSelected(*editor.Map().Objects().Find(door)));
	editor.Select(door, true);
	EXPECT_EQ(editor.SelectedObjects(), 6u);
	const auto at = editor.Active()->placement.origin;
	editor.Select(warehouse, false);
	editor.MoveSelected({0, 0, 8}, false);
	Near(editor.Map().Objects().Find(door)->placement.origin, at + Vector3d{0, 0, 8});
	editor.commands.Run("select.invert");
	EXPECT_EQ(editor.SelectedObjects(), 220u);
}

TEST(EditorSelection, UndoGivesItBack)
{
	Editor editor;
	OpenSample(editor);
	const auto door = editor.selection.Active(), warehouse = editor.Active()->folder;
	auto& commands = editor.commands;
	commands.Run("object.delete");
	EXPECT_TRUE(editor.selection.Empty());
	commands.Run("edit.undo");
	EXPECT_EQ(editor.selection.Active(), door);
	commands.Run("edit.redo");
	EXPECT_TRUE(editor.selection.Empty());
	commands.Run("edit.undo");

	commands.Run("object.duplicate");
	const auto copy = editor.selection.Active();
	EXPECT_NE(copy, door);
	editor.Select(warehouse, false);
	commands.Run("object.hide");
	commands.Run("edit.undo");
	EXPECT_EQ(editor.selection.Active(), warehouse);
	commands.Run("edit.undo");
	EXPECT_EQ(editor.selection.Active(), door);
	commands.Run("edit.redo");
	EXPECT_TRUE(editor.Active());
	for (auto id : editor.selection.Ids())
		EXPECT_TRUE(editor.Map().Objects().Find(id));
}

TEST(EditorSelection, EditModeStaysOnItsMesh)
{
	Editor editor;
	OpenSample(editor);
	auto& commands = editor.commands;
	const auto door = editor.selection.Active();
	ASSERT_TRUE(commands.Run("mode.edit"));
	for (auto command : {"edit.cut", "edit.copy", "object.delete", "object.duplicate", "object.group", "object.ungroup", "object.hide", "object.hide_unselected"})
		EXPECT_FALSE(commands.CanRun(command)) << command;
	ViewState view;
	view.width = view.height = 500;
	editor.Click(view, view.camera, 0.0, 0.0, false);
	EXPECT_EQ(editor.selection.Active(), door);
	EXPECT_EQ(editor.mode, Mode::Edit);
	editor.Select(editor.Tree().At(*editor.Tree().RowOf(door) + 1).object->id, false);
	EXPECT_EQ(editor.mode, Mode::Object);
}

TEST(EditorState, KnowsWhatsConnected)
{
	Editor editor;
	OpenSample(editor);
	const auto door = editor.selection.Active();
	auto names = [&](const char* to) {
		std::vector<std::string> found;
		for (const auto& object : editor.SendersTo(to))
			found.push_back(object->name.Str());
		return found;
	};
	EXPECT_EQ(names("warehouse_door"), std::vector<std::string>{"Door trigger"});
	EXPECT_EQ(names("awning_light"), std::vector<std::string>{"Roll-up door"});
	EXPECT_TRUE(names("nothing").empty());
	editor.ChangeObject("Outputs", false, door, [](Object& object) {
		auto entity = *object.entity;
		entity.outputs[1].target = "warehouse_door";
		object.entity = std::make_shared<const Entity>(std::move(entity));
	});
	EXPECT_EQ(names("warehouse_door").size(), 2u);
	EXPECT_EQ(names("awning_light").size(), 1u);
	editor.commands.Run("object.delete");
	EXPECT_EQ(names("warehouse_door").size(), 1u);
	EXPECT_TRUE(names("awning_light").empty());
	editor.commands.Run("edit.undo");
	editor.commands.Run("edit.undo");
	EXPECT_EQ(names("warehouse_door").size(), 1u);
	EXPECT_EQ(names("awning_light").size(), 1u);
}

TEST(EditorAreas, SplitCloseAndSwap)
{
	Areas areas("view", "a");
	const Rect all{0, 0, 1004, 504};
	const auto first = areas.Place(all).front().id;
	const auto right = areas.Split(first, true, 0.5);
	const auto below = areas.Split(right, false, 0.5);
	auto placed = areas.Place(all);
	ASSERT_EQ(placed.size(), 3u);
	EXPECT_EQ(placed[0].rect, (Rect{0, 0, 500, 504}));
	EXPECT_EQ(placed[1].rect, (Rect{504, 0, 500, 250}));
	EXPECT_EQ(placed[2].rect, (Rect{504, 254, 500, 250}));
	EXPECT_EQ(areas.Find(below)->state, "a");

	areas.Find(below)->kind = "objects";
	areas.Swap(first, below);
	EXPECT_EQ(areas.Place(all)[0].id, below);
	EXPECT_EQ(areas.Find(below)->kind, "objects");
	EXPECT_TRUE(areas.Close(below));
	EXPECT_EQ(areas.Place(all).size(), 2u);
	EXPECT_TRUE(areas.Close(right));
	EXPECT_FALSE(areas.Close(first));
	EXPECT_EQ(areas.Place(all).front().rect, all);
}

TEST(EditorAreas, AlwaysFillTheWindow)
{
	std::mt19937 random(5);
	for (int run = 0; run < 50; ++run)
	{
		Areas areas;
		const Rect all{10, 20, 1500, 900};
		for (int step = 0; step < 60; ++step)
		{
			auto placed = areas.Place(all);
			const auto pick = [&] { return placed[random() % placed.size()].id; };
			const auto edges = areas.Edges(all);
			// as the window, which doesn't split what's too small for two
			const auto where = std::ranges::find(placed, pick(), &Areas::Placed::id);
			const bool roomy = where->rect.width > 300 && where->rect.height > 200;
			switch (random() % 7)
			{
			case 5:
			{
				// joining never makes an area, but what's left of the one that's taken
				const auto count = placed.size();
				if (areas.Join(pick(), pick(), all))
				{
					EXPECT_LE(areas.Count(), count + 1);
				}
				break;
			}
			case 0:
			case 1:
				if (roomy)
					areas.Split(where->id, random() % 2 == 0, 0.2 + (random() % 60) * 0.01);
				break;
			case 2:
				areas.Close(pick());
				break;
			case 3:
				areas.Swap(pick(), pick());
				break;
			case 4:
				if (roomy)
					areas.Move(pick(), where->id, static_cast<Areas::Where>(random() % 5));
				break;
			default:
				if (!edges.empty())
					areas.Drag(edges[random() % edges.size()], static_cast<int>(random() % 1500), all);
			}
			placed = areas.Place(all);
			long long covered = 0;
			std::set<int> ids;
			for (const auto& area : placed)
			{
				EXPECT_GE(area.rect.width, 0);
				EXPECT_GE(area.rect.height, 0);
				EXPECT_GE(area.rect.x, all.x);
				EXPECT_LE(area.rect.Right(), all.Right());
				EXPECT_LE(area.rect.Bottom(), all.Bottom());
				covered += static_cast<long long>(area.rect.width) * area.rect.height;
				ids.insert(area.id);
				for (const auto& other : placed)
				{
					if (other.id == area.id || area.rect.width == 0 || area.rect.height == 0 || other.rect.width == 0 || other.rect.height == 0)
						continue;
					EXPECT_TRUE(area.rect.Right() + Areas::Gap <= other.rect.x || other.rect.Right() + Areas::Gap <= area.rect.x ||
						area.rect.Bottom() + Areas::Gap <= other.rect.y || other.rect.Bottom() + Areas::Gap <= area.rect.y);
				}
			}
			for (const auto& edge : areas.Edges(all))
				covered += static_cast<long long>(edge.rect.width) * edge.rect.height;
			EXPECT_EQ(covered, 1500ll * 900);
			EXPECT_EQ(ids.size(), placed.size());
			const auto text = areas.Text();
			auto parsed = Areas::Parse(text);
			ASSERT_TRUE(parsed) << text;
			EXPECT_EQ(parsed->Count(), placed.size());
		}
	}
}

TEST(EditorAreas, JoinGrowsIntoTheNextOne)
{
	const Rect all{0, 0, 1000, 1000};
	auto joined = [&](const char* text, const char* id, const char* over) {
		auto areas = *Areas::Parse(text);
		int from = 0, to = 0;
		for (const auto& each : areas.Place(all))
		{
			from = areas.Find(each.id)->kind == id ? each.id : from;
			to = areas.Find(each.id)->kind == over ? each.id : to;
		}
		const auto before = areas.Text();
		if (!areas.Join(from, to, all))
		{
			EXPECT_EQ(areas.Text(), before);
			return std::string("no");
		}
		EXPECT_EQ(areas.Find(from)->kind, id);
		return areas.Text();
	};
	// the others stay where they are
	EXPECT_EQ(joined("row(0.25 a{} 0.25 b{} 0.5 c{})", "b", "c"), "row(0.25 a{} 0.75 b{})");
	EXPECT_EQ(joined("row(0.25 a{} 0.25 b{} 0.5 c{})", "b", "a"), "row(0.5 b{} 0.5 c{})");
	EXPECT_EQ(joined("row(0.25 a{} 0.25 b{} 0.5 c{})", "a", "c"), "no");
	EXPECT_EQ(joined("row(0.25 a{} 0.75 b{})", "a", "a"), "no");
	// four of them
	EXPECT_EQ(joined("row(0.5 column(0.5 a{} 0.5 b{}) 0.5 column(0.5 c{} 0.5 d{}))", "a", "c"), "column(0.5 a{} 0.5 row(0.5 b{} 0.5 d{}))");
	EXPECT_EQ(joined("row(0.5 column(0.5 a{} 0.5 b{}) 0.5 column(0.503 c{} 0.497 d{}))", "a", "c"), "column(0.5 a{} 0.5 row(0.5 b{} 0.5 d{}))");
	// over a longer one, which keeps the rest
	EXPECT_EQ(joined("row(0.5 column(0.25 a{} 0.75 b{}) 0.5 c{})", "a", "c"), "column(0.25 a{} 0.75 row(0.5 b{} 0.5 c{}))");
	EXPECT_EQ(joined("row(0.5 column(0.25 a{} 0.5 b{} 0.25 c{}) 0.5 d{})", "b", "d"), "column(0.25 row(0.5 a{} 0.5 d{}) 0.5 b{} 0.25 row(0.5 c{} 0.5 d{}))");
	// over a shorter one, its own rest goes to the next
	EXPECT_EQ(joined("row(0.25 a{} 0.75 column(0.25 b{} 0.75 c{}))", "a", "b"), "column(0.25 a{} 0.75 c{})");
	EXPECT_EQ(joined("row(0.5 column(0.75 a{} 0.25 b{}) 0.5 column(0.25 c{} 0.75 d{}))", "a", "c"), "column(0.25 a{} 0.75 row(0.5 b{} 0.5 d{}))");
}

TEST(EditorAreas, AnotherKindAndBackKeepsItsState)
{
	auto areas = *Areas::Parse("row(0.5 view{the camera} 0.5 view{})");
	const auto id = areas.Place({0, 0, 100, 100}).front().id;
	areas.SetKind(id, "browser");
	EXPECT_EQ(areas.Find(id)->state, "");
	areas.Find(id)->state = "0 All";
	areas.SetFull(id);
	EXPECT_EQ(areas.Text(), "row(0.5 browser!{0 All}view{the camera} 0.5 view{})");
	auto parsed = Areas::Parse(areas.Text());
	ASSERT_TRUE(parsed);
	EXPECT_EQ(parsed->Text(), areas.Text());
	const auto same = parsed->Full();
	ASSERT_NE(same, 0);
	parsed->SetKind(same, "view");
	EXPECT_EQ(parsed->Find(same)->state, "the camera");
	parsed->Close(same);
	EXPECT_EQ(parsed->Full(), 0);
}

TEST(EditorAreas, EdgesInLineMoveTogether)
{
	auto areas = *Areas::Parse("column(0.5 row(0.5 view{} 0.5 view{}) 0.5 row(0.5 view{} 0.5 view{}))");
	const Rect all{0, 0, 1004, 504};
	const auto edges = areas.Edges(all);
	const auto edge = std::ranges::find_if(edges, [](const Areas::Edge& e) { return !e.sideways; });
	EXPECT_EQ(areas.Drag(*edge, 300, all), 300);
	const auto placed = areas.Place(all);
	EXPECT_EQ(placed[0].rect.width, 300);
	EXPECT_EQ(placed[2].rect.width, 300);
}

TEST(EditorAreas, DraggingAnEdgeLeavesTheOthers)
{
	auto areas = *Areas::Parse("row(0.5 column(0.5 row(0.5 view{} 0.5 view{}) 0.5 view{}) 0.5 objects{})");
	const Rect all{0, 0, 1004, 504};
	auto edges = areas.Edges(all);
	const auto outer = std::ranges::find_if(edges, [](const Areas::Edge& e) { return !e.sideways && e.rect.height == 504; });
	const auto inner = areas.Place(all)[0].rect;
	areas.Drag(*outer, 700, all);
	EXPECT_EQ(areas.Place(all)[0].rect, inner);
	EXPECT_EQ(areas.Place(all)[1].rect.Right(), 700);
	// it stops before anything's gone
	edges = areas.Edges(all);
	const auto again = std::ranges::find_if(edges, [](const Areas::Edge& e) { return !e.sideways && e.rect.height == 504; });
	areas.Drag(*again, -500, all);
	for (const auto& area : areas.Place(all))
		EXPECT_GE(area.rect.width, Areas::MinWidth);
}

TEST(EditorAreas, GroupsOfViews)
{
	auto count = [](const char* text) {
		std::vector<std::size_t> sizes;
		for (const auto& group : Areas::Parse(text)->Groups("view"))
			sizes.push_back(group.size());
		return sizes;
	};
	using Sizes = std::vector<std::size_t>;
	EXPECT_EQ(count("view{}"), Sizes{1});
	EXPECT_EQ(count("row(1 view{} 1 view{} 1 objects{})"), Sizes{2});
	EXPECT_EQ(count("row(1 view{} 1 objects{} 1 view{})"), (Sizes{1, 1}));
	EXPECT_EQ(count("row(3 column(3 column(1 row(1 view{} 1 view{}) 1 row(1 view{} 1 view{})) 1 browser{}) 1 objects{})"), Sizes{4});
	EXPECT_EQ(count("column(1 row(1 view{} 1 objects{}) 1 row(1 view{} 1 view{}))"), (Sizes{1, 2}));
}

TEST(EditorAreas, TextRoundTrips)
{
	Areas areas("view", "odd } \\ {(\nstate");
	areas.Split(areas.Place({0, 0, 100, 100}).front().id, true, 0.25);
	auto parsed = Areas::Parse(areas.Text());
	ASSERT_TRUE(parsed);
	EXPECT_EQ(parsed->Text(), areas.Text());
	EXPECT_EQ(parsed->Find(parsed->Place({0, 0, 100, 100}).front().id)->state, "odd } \\ {(\nstate");
	for (auto text : {"", "view", "view{", "row()", "row(1 view{})", "row(1 view{} 1 view{}", "row(0 view{} 1 view{})", "row(1 view{} 1 view{})x", "pile(1 view{} 1 view{})"})
		EXPECT_FALSE(Areas::Parse(text)) << text;
	std::string deep;
	for (int i = 0; i < 10000; ++i)
		deep += i % 2 ? "row(1 view{} 1 " : "column(1 view{} 1 ";
	EXPECT_FALSE(Areas::Parse(deep));
}

TEST(EditorObjectTree, FoldersFirstThenNames)
{
	Document document;
	auto folder = Made("things", {}, true), inner = Made("inner", folder.id, true), empty = Made("Apples", {}, true);
	document.Do("Add", [&](auto& draft) {
		for (const auto& object : {folder, inner, empty, Made("crate10", folder.id, false), Made("crate2", folder.id, false), Made("Crate1", folder.id, false), Made("top", {}, false),
				 Made("deep", inner.id, false), Made("lost", Id::New(), false)})
			draft.Put(object);
	});
	ObjectTree tree(document.Objects());
	EXPECT_EQ(RowNames(tree), (std::vector<std::string>{"Apples", "things", "lost", "top"}));
	EXPECT_EQ(tree.At(1).inside, 4u);
	tree.SetOpen(folder.id, true);
	EXPECT_EQ(RowNames(tree), (std::vector<std::string>{"Apples", "things", " inner", " Crate1", " crate2", " crate10", "lost", "top"}));
	EXPECT_EQ(tree.RowOf(inner.id), 2u);
	tree.Search("DEEP");
	EXPECT_EQ(RowNames(tree), (std::vector<std::string>{"things", " inner", "  deep"}));
	tree.Search("light");
	EXPECT_EQ(tree.RowCount(), 8u);
	tree.Search("nothing has this");
	EXPECT_EQ(tree.RowCount(), 0u);
	tree.Search("");
	EXPECT_EQ(tree.RowCount(), 8u);
}

// any run of edits, undone and redone, leaves the rows a new tree would have
TEST(EditorObjectTree, FollowsEdits)
{
	std::mt19937 random(11);
	for (int run = 0; run < 30; ++run)
	{
		Document document;
		std::unique_ptr<ObjectTree> tree = std::make_unique<ObjectTree>(document.Objects());
		std::vector<Id> open;
		document.Watch([&](const Edit& edit) { tree->Apply(edit); });
		if (run % 3 == 0)
			tree->Search("1");
		auto pickFrom = [&](bool folders) {
			std::vector<Id> ids;
			document.Objects().ForEach([&](const ObjectPtr& object) {
				if (IsFolder(*object) == folders)
					ids.push_back(object->id);
			});
			return ids.empty() ? Id{} : ids[random() % ids.size()];
		};
		for (int step = 0; step < 120; ++step)
		{
			const auto what = random() % 9;
			if (what == 7)
				document.Undo();
			else if (what == 8)
				document.Redo();
			else
			{
				document.Do("Edit", [&](Document::Draft& draft) {
					for (auto count = 1 + random() % 6; count > 0; --count)
					{
						const auto folder = random() % 4 ? pickFrom(true) : Id{};
						if (what < 3)
							draft.Put(Made("item" + std::to_string(random() % 30), folder, random() % 4 == 0));
						else if (const auto id = pickFrom(random() % 3 == 0); id && draft.Find(id))
						{
							auto object = *draft.Find(id);
							if (what == 3)
								draft.Remove(id);
							else
							{
								if (what == 4)
									object.name = "item" + std::to_string(random() % 30);
								else if (what == 5)
								{
									// not into itself
									bool inside = false;
									for (auto at = folder; at && !inside; at = draft.Find(at) ? draft.Find(at)->folder : Id{})
										inside = at == id;
									if (!inside)
										object.folder = folder;
								}
								else
									object.hidden = !object.hidden;
								draft.Put(object);
							}
						}
					}
				});
			}
			if (const auto id = pickFrom(true); id && random() % 2 && !tree->Searching())
				tree->SetOpen(id, random() % 3 != 0);

			ObjectTree fresh(document.Objects());
			if (tree->Searching())
				fresh.Search("1");
			else
			{
				document.Objects().ForEach([&](const ObjectPtr& object) {
					if (IsFolder(*object))
						fresh.SetOpen(object->id, tree->IsOpen(object->id));
				});
			}
			const auto rows = RowNames(*tree);
			ASSERT_EQ(rows, RowNames(fresh)) << "run " << run << " step " << step;
			ASSERT_EQ(tree->RowCount(), rows.size());
			for (std::size_t row = 0; row < rows.size(); ++row)
			{
				const auto at = tree->At(row), other = fresh.At(row);
				ASSERT_EQ(at.object, document.Objects().Find(at.object->id).get());
				ASSERT_EQ(at.object, other.object);
				ASSERT_EQ(at.inside, other.inside);
				ASSERT_EQ(at.hidden, other.hidden);
				ASSERT_EQ(tree->RowOf(at.object->id), row);
			}
		}
	}
}

TEST(EditorObjectTree, FoldersInEachOtherStillShow)
{
	Document document;
	auto a = Made("a", {}, true), b = Made("b", a.id, true);
	a.folder = b.id;
	document.Do("Add", [&](auto& draft) { draft.Put(a); draft.Put(b); });
	ObjectTree tree(document.Objects());
	EXPECT_EQ(tree.RowCount(), 1u);
}

// prints how long things take with a million crates
TEST(EditorObjectTree, DISABLED_Million)
{
	auto last = std::chrono::steady_clock::now();
	auto took = [&](const char* what) {
		const auto now = std::chrono::steady_clock::now();
		printf("%s: %.2f ms\n", what, std::chrono::duration<double, std::milli>(now - last).count());
		last = std::chrono::steady_clock::now();
	};
	auto map = SampleMap(1000000);
	took("sample");
	ObjectTree tree(map->Objects());
	took("made");
	std::vector<Id> crates;
	Id folder;
	map->Objects().ForEach([&](const ObjectPtr& object) {
		if (object->name == "Crates")
			folder = object->id;
		if (object->name.Str().starts_with("crate_"))
			crates.push_back(object->id);
	});
	tree.SetOpen(folder, true);
	std::string doing;
	auto run = [&](const char* what, std::size_t count, const std::function<void(Object&)>& fn) {
		doing = what;
		last = std::chrono::steady_clock::now();
		map->Do("Change", [&](Document::Draft& draft) {
			for (std::size_t i = 0; i < count; ++i)
			{
				auto object = *draft.Find(crates[i]);
				fn(object);
				draft.Put(std::move(object));
			}
		});
	};
	map->Watch([&](const Edit& edit) {
		took((doing + ", the map").c_str());
		tree.Apply(edit);
		tree.At(tree.RowCount() / 2);
		took("    the list");
	});
	run("move 1", 1, [](Object& object) { object.placement.origin.x += 8.0; });
	run("rename 1", 1, [](Object& object) { object.name = "a new name"; });
	run("rename 1000", 1000, [](Object& object) { object.name = object.name.Str() + "x"; });
	run("move 100000", 100000, [](Object& object) { object.placement.origin.x += 8.0; });
	run("rename 100000", 100000, [](Object& object) { object.name = object.name.Str() + "y"; });
	doing = "undo";
	last = std::chrono::steady_clock::now();
	map->Undo();
	last = std::chrono::steady_clock::now();
	tree.RowOf(crates[500000]);
	took("row of one");
	for (auto text : {"crate_77", "nothing", "c"})
	{
		tree.Search(text);
		const auto rows = tree.RowCount();
		took(("search " + std::string(text) + ", " + std::to_string(rows)).c_str());
	}
	tree.Search("");
	last = std::chrono::steady_clock::now();
	std::size_t seen = 0;
	for (std::size_t i = 0; i < 1000; ++i)
		tree.Visit(i * 499, 50, [&](std::size_t, const ObjectTree::Row&) { ++seen; });
	took("50 rows, 1000 times");
	EXPECT_EQ(seen, 50000u);
}

TEST(EditorState, MoveCanBeChanged)
{
	Editor editor;
	OpenSample(editor);
	const auto id = editor.selection.Active();
	const auto from = editor.Active()->placement.origin;
	EXPECT_FALSE(LastOperation(editor));
	editor.MoveSelected({0, 0, 48}, false);
	auto panel = LastOperation(editor);
	ASSERT_TRUE(panel);
	panel->rows[2].fields[0].set(64.0, false);
	Near(editor.Active()->placement.origin, from + Vector3d{0, 0, 64});
	// to nothing and back
	LastOperation(editor)->rows[2].fields[0].set(0.0, false);
	Near(editor.Active()->placement.origin, from);
	LastOperation(editor)->rows[0].fields[0].set(16.0, true);
	Near(editor.Active()->placement.origin, from + Vector3d{16, 0, 0});
	editor.commands.Run("edit.undo");
	Near(editor.Active()->placement.origin, from);
	EXPECT_FALSE(LastOperation(editor));
	EXPECT_FALSE(editor.commands.CanRun("edit.undo"));

	editor.MoveSelected({0, 0, 48}, false);
	editor.MoveSelected({0, 0, 48}, false);
	Near(editor.Map().Objects().Find(id)->placement.origin, from + Vector3d{0, 0, 96});
	editor.commands.Run("edit.undo");
	Near(editor.Active()->placement.origin, from + Vector3d{0, 0, 48});
}

TEST(EditorState, ADragIsOneUndo)
{
	Editor editor;
	OpenSample(editor);
	ViewState view;
	const auto from = editor.Active()->placement.origin.x;
	for (int i = 0; i < 10; ++i)
		SidebarPanels(editor, view, 0)[0].rows[0].fields[0].set(from + i, i > 0);
	EXPECT_EQ(editor.Active()->placement.origin.x, from + 9);
	EXPECT_TRUE(editor.commands.Run("edit.undo"));
	EXPECT_EQ(editor.Active()->placement.origin.x, from);
	EXPECT_FALSE(editor.commands.CanRun("edit.undo"));

	auto dimensions = SidebarPanels(editor, view, 0)[0].rows[2];
	EXPECT_EQ(dimensions.fields[0].Number(), 160.0);
	dimensions.fields[0].set(320.0, false);
	EXPECT_EQ(editor.Active()->placement.scale.x, 2.0);
}

TEST(EditorState, ADragPutBackIsNoUndo)
{
	Editor editor;
	OpenSample(editor);
	ViewState view;
	const auto origin = SidebarPanels(editor, view, 0)[0].rows[0].fields[0];
	EXPECT_EQ(origin.max, FarthestPlace);
	EXPECT_EQ(origin.min, -FarthestPlace);
	origin.set(origin.Number() + 8.0, false);
	origin.set(origin.Number(), true);
	EXPECT_FALSE(editor.commands.CanRun("edit.undo"));
	EXPECT_FALSE(editor.commands.CanRun("edit.redo"));

	const auto page = PageFor(editor, Tab::Material);
	for (const auto& row : page.panels[0].rows)
	{
		// each face has another shift
		if (row.label != "Scale" && row.label != "Rotation")
			continue;
		const auto& field = row.fields[0];
		field.set(field.Number() + 5.0, false);
		EXPECT_TRUE(editor.commands.CanRun("edit.undo")) << row.label;
		field.set(field.Number(), true);
		EXPECT_FALSE(editor.commands.CanRun("edit.undo")) << row.label;
	}
}

TEST(EditorState, GroupHideCopyAndDelete)
{
	Editor editor;
	OpenSample(editor);
	auto& commands = editor.commands;
	const auto count = editor.ObjectCount();
	EXPECT_EQ(count, 226u);
	const auto door = editor.selection.Active();
	const auto warehouse = editor.Active()->folder;

	EXPECT_TRUE(commands.Run("object.group"));
	const auto group = editor.selection.Active();
	EXPECT_EQ(editor.Active()->folder, warehouse);
	EXPECT_EQ(editor.Map().Objects().Find(door)->folder, group);
	EXPECT_TRUE(commands.Run("object.ungroup"));
	EXPECT_EQ(editor.Map().Objects().Find(door)->folder, warehouse);
	EXPECT_EQ(editor.Map().Objects().Find(group), nullptr);

	editor.Select(warehouse, false);
	EXPECT_TRUE(commands.Run("edit.copy"));
	EXPECT_TRUE(commands.Run("edit.paste"));
	EXPECT_EQ(editor.ObjectCount(), count + 6);
	EXPECT_EQ(editor.selection.Size(), 1u);
	EXPECT_TRUE(commands.Run("object.delete"));
	EXPECT_EQ(editor.ObjectCount(), count);

	editor.Select(warehouse, false);
	EXPECT_TRUE(commands.Run("object.hide_unselected"));
	EXPECT_FALSE(editor.IsHidden(*editor.Map().Objects().Find(door)));
	EXPECT_TRUE(commands.Run("select.all"));
	EXPECT_EQ(editor.SelectedObjects(), 6u);
	editor.Select(warehouse, false);
	EXPECT_TRUE(commands.Run("object.hide"));
	EXPECT_TRUE(editor.IsHidden(*editor.Map().Objects().Find(door)));
	EXPECT_TRUE(commands.Run("object.show_hidden"));
	EXPECT_FALSE(editor.IsHidden(*editor.Map().Objects().Find(door)));
	EXPECT_TRUE(editor.selection.Empty());
}

TEST(EditorState, EntitySettings)
{
	Editor editor;
	OpenSample(editor);
	auto page = PageFor(editor, Tab::Entity);
	ASSERT_EQ(page.panels.size(), 4u);
	EXPECT_EQ(page.panels[0].rows[1].label, "Speed");
	EXPECT_EQ(page.panels[0].rows[1].fields[0].Number(), 100.0);
	page.panels[0].rows[1].fields[0].set(250.0, false);
	EXPECT_EQ(editor.Active()->entity->settings[1].second, "250");
	EXPECT_EQ(std::get<bool>(page.panels[1].rows[2].fields[0].value), true);
	page.panels[1].rows[0].fields[0].set(true, false);
	EXPECT_EQ(editor.Active()->entity->settings[7].second, "33");
	page.panels[2].add();
	EXPECT_EQ(editor.Active()->entity->outputs.size(), 3u);
	const auto inputs = page.panels[3].fill();
	ASSERT_EQ(inputs.size(), 1u);
	EXPECT_EQ(inputs[0].lines[0][0], "Door trigger");

	// a class without a description keeps and shows everything
	page.top[0].fields[0].set(std::string("my_door"), false);
	page = PageFor(editor, Tab::Entity);
	EXPECT_EQ(page.panels[0].rows.size(), 8u);
	EXPECT_EQ(page.panels[0].rows[0].label, "targetname");
	EXPECT_EQ(Search(page.panels, "LIP")[0].rows.size(), 1u);
}

TEST(EditorState, NoTabWithNothingInIt)
{
	Editor editor;
	OpenSample(editor);
	int objects = 0;
	editor.Map().Objects().ForEach([&](const ObjectPtr& object) {
		editor.selection.Only(object->id);
		++objects;
		for (const auto& tab : TabsFor(editor))
		{
			const auto page = PageFor(editor, tab.tab);
			EXPECT_FALSE(page.top.empty() && page.panels.empty()) << tab.name << " of " << object->name.Str();
		}
	});
	EXPECT_GT(objects, 0);
	editor.selection.Clear();
	EXPECT_TRUE(TabsFor(editor).empty());
}

TEST(EditorState, ViewStateText)
{
	ViewState view;
	view.shading = Shading::Wireframe;
	view.sidebar = false;
	view.camera.LookFrom(Viewpoint::Top);
	const auto read = ViewState::Parse(view.Text());
	EXPECT_EQ(read.camera, view.camera);
	EXPECT_EQ(read.shading, view.shading);
	EXPECT_EQ(read.sidebar, false);
	EXPECT_EQ(ViewState::Parse("nonsense").camera, Camera{});
}

TEST(EditorStore, TextRoundTrips)
{
	Store store;
	store.Set("theme", "Dark");
	store.Set("layout.Layout", "row(1 view{a\\b}\n 1 x{})");
	store.Set("scale", 1.25);
	const auto read = Store::Parse(store.Text());
	EXPECT_EQ(read.Text(), store.Text());
	EXPECT_EQ(read.Get("layout.Layout"), "row(1 view{a\\b}\n 1 x{})");
	EXPECT_EQ(read.Number("scale", 1.0), 1.25);
	EXPECT_EQ(read.Number("theme", 3.0), 3.0);
}

TEST(EditorStore, NamesWithSpaces)
{
	Store store;
	store.Set("favorite.my models/a \\ b.mdl", "1");
	store.Set("windows.0", "1 2 3");
	store.Set("windows.1", "4");
	store.Set("windowsill", "5");
	const auto parsed = Store::Parse(store.Text());
	EXPECT_EQ(parsed.Get("favorite.my models/a \\ b.mdl"), "1");
	EXPECT_EQ(parsed.Get("windows.0"), "1 2 3");
	EXPECT_EQ(parsed.Under("windows."), (std::vector<std::string>{"0", "1"}));
}

TEST(EditorStore, SettingsComeBack)
{
	Store store;
	{
		Editor editor;
		editor.fgds = {{"a.fgd", "A", true}, {"b.fgd", "B", true}};
		editor.commands.Run("tool.tweak");
		editor.commands.Run("snap.toggle");
		editor.commands.Run("texture.lock");
		editor.SetGrid(32.0);
		editor.SetSpeed(500.0);
		SetFgd(editor, store, 1, false);
		AddFgd(editor, store, "/my files/c.fgd");
		KeepSettings(editor, store);
	}
	store = Store::Parse(store.Text());
	Editor editor;
	TakeSettings(editor, store);
	EXPECT_EQ(editor.tool, "tool.tweak");
	EXPECT_FALSE(editor.snap);
	EXPECT_FALSE(editor.textureLock);
	EXPECT_EQ(editor.grid, 32.0);
	EXPECT_EQ(editor.speed, 500.0);
	editor.fgds = {{"a.fgd", "A", true}, {"b.fgd", "B", true}};
	TakeFgds(editor, store);
	TakeFgds(editor, store);
	ASSERT_EQ(editor.fgds.size(), 3u);
	EXPECT_TRUE(editor.fgds[0].on);
	EXPECT_FALSE(editor.fgds[1].on);
	EXPECT_EQ(editor.fgds[2].file, "/my files/c.fgd");
	// one that can't be used stays unpicked
	store.Set("tool", "tool.gone");
	TakeSettings(editor, store);
	EXPECT_EQ(editor.tool, "tool.tweak");
}

TEST(EditorTheme, FilesHaveEveryColor)
{
	for (auto name : {"light", "dark"})
	{
		std::ifstream file(std::string(GMX_EDITOR_THEMES_DIR) + "/" + name + ".theme");
		std::stringstream text;
		text << file.rdbuf();
		auto theme = Theme::Parse(text.str());
		ASSERT_TRUE(theme) << name;
		EXPECT_EQ(theme->dark, std::string_view(name) == "dark");
		// one made before there was a color has it from one like it
		const auto half = text.str().substr(0, text.str().rfind('\n', text.str().size() / 2));
		EXPECT_FALSE(Theme::Parse(half));
		const auto filled = Theme::Parse(half, std::span(&*theme, 1));
		ASSERT_TRUE(filled);
		EXPECT_EQ(filled->colors.back(), theme->colors.back());
	}
	EXPECT_EQ(Rgba::Parse("#ff8000"), (Rgba{255, 128, 0, 255}));
	EXPECT_FALSE(Rgba::Parse("ff8000"));
	EXPECT_FALSE(Rgba::Parse("#ff80zz"));
}

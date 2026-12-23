#include "editor/sculpt.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>

using namespace gmx::editor;
using gmx::math::Vector3d;
using hammermesh::MeshData;

namespace
{
	Vector3d At(const MeshData& mesh, std::uint32_t v)
	{
		const auto& p = mesh.positions[v];
		return {p.x, p.y, p.z};
	}

	void AddFace(MeshData& mesh, std::initializer_list<std::uint32_t> corners)
	{
		mesh.faceFirst.push_back(mesh.CornerCount());
		mesh.faceSize.push_back(static_cast<std::uint32_t>(corners.size()));
		for (const auto v : corners)
			mesh.cornerVerts.push_back(v);
	}

	/// Squares in the plane at 0, facing up, its middle at from
	MeshData Sheet(int side, double size, const Vector3d& from = {})
	{
		MeshData mesh;
		for (int y = 0; y <= side; ++y)
		{
			for (int x = 0; x <= side; ++x)
				mesh.positions.push_back({from.x + (x - side / 2) * size, from.y + (y - side / 2) * size, from.z});
		}
		for (int y = 0; y < side; ++y)
		{
			for (int x = 0; x < side; ++x)
			{
				const auto v = static_cast<std::uint32_t>(y * (side + 1) + x), across = static_cast<std::uint32_t>(side + 1);
				AddFace(mesh, {v, v + across, v + across + 1, v + 1});
			}
		}
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}

	/// A cube around the middle, its sides cut in squares
	MeshData Block(int side, double size)
	{
		MeshData mesh;
		std::map<std::array<int, 3>, std::uint32_t> places;
		const auto vertex = [&](std::array<int, 3> at) {
			const auto [place, fresh] = places.try_emplace(at, mesh.VertexCount());
			if (fresh)
				mesh.positions.push_back({(at[0] - side / 2.0) * size / side, (at[1] - side / 2.0) * size / side, (at[2] - side / 2.0) * size / side});
			return place->second;
		};
		for (int axis = 0; axis < 3; ++axis)
		{
			for (const int end : {0, side})
			{
				for (int a = 0; a < side; ++a)
				{
					for (int b = 0; b < side; ++b)
					{
						const auto corner = [&](int i, int j) {
							std::array<int, 3> at{};
							at[static_cast<std::size_t>(axis)] = end;
							at[static_cast<std::size_t>((axis + 1) % 3)] = a + i;
							at[static_cast<std::size_t>((axis + 2) % 3)] = b + j;
							return vertex(at);
						};
						if (end)
							AddFace(mesh, {corner(0, 0), corner(0, 1), corner(1, 1), corner(1, 0)});
						else
							AddFace(mesh, {corner(0, 0), corner(1, 0), corner(1, 1), corner(0, 1)});
					}
				}
			}
		}
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}

	MeshPtr Shared(MeshData mesh)
	{
		return std::make_shared<const MeshData>(std::move(mesh));
	}

	Dab Touch(const Vector3d& at, double radius, const Vector3d& up = {0, 0, 1})
	{
		Dab dab;
		dab.at = at;
		dab.normal = dab.toEye = up;
		dab.radius = radius;
		dab.moved = {1, 0, 0};
		return dab;
	}

	constexpr BrushKind Kinds[] = {BrushKind::Draw, BrushKind::ClayStrips, BrushKind::Inflate, BrushKind::Crease, BrushKind::Smooth, BrushKind::Flatten, BrushKind::Grab, BrushKind::Mask};

	/// What brushes keep up as they go is what a new one makes of it
	void ExpectFresh(SculptMesh& sculpt)
	{
		const auto mesh = sculpt.Mesh();
		auto copy = std::make_shared<MeshData>(*mesh);
		copy->tree.reset();
		SculptMesh fresh(copy);
		const auto tree = TreeOf(*mesh), other = TreeOf(*copy);
		ASSERT_TRUE(tree->Fits(*mesh));
		EXPECT_EQ(tree->Bounds(), other->Bounds());
		std::mt19937 engine(4);
		const auto box = other->Bounds();
		const double size = Length(box.Size());
		std::uniform_real_distribution<double> any(-0.5, 0.5);
		for (int i = 0; i < 200; ++i)
		{
			const auto from = box.Centre() + Vector3d{any(engine), any(engine), any(engine)} * size * 2.0;
			const auto to = box.Centre() + Vector3d{any(engine), any(engine), any(engine)} * size * 0.5;
			const auto a = sculpt.Cast({from, to - from}), b = fresh.Cast({from, to - from});
			ASSERT_EQ(a.has_value(), b.has_value());
			if (!a)
				continue;
			EXPECT_EQ(a->face, b->face);
			const auto up = sculpt.NormalAt(a->point, size * 0.1, from - to), its = fresh.NormalAt(a->point, size * 0.1, from - to);
			ASSERT_EQ(up.has_value(), its.has_value());
			if (up)
				EXPECT_LT(Distance(*up, *its), 1e-6);
		}
	}
}

TEST(Sculpt, DrawRaisesUnderTheBrushOnly)
{
	for (const auto& from : {Vector3d{}, Vector3d{1000000, -1000000, 500000}})
	{
		const auto mesh = Shared(Sheet(64, 4.0, from));
		SculptMesh sculpt(mesh);
		auto brush = Brush::Of(BrushKind::Draw);
		brush.strength = 1.0;
		sculpt.Begin();
		sculpt.Do(brush, Touch(from, 32.0));
		const auto after = sculpt.Mesh();
		for (std::uint32_t v = 0; v < after->VertexCount(); ++v)
		{
			const double away = Distance(At(*mesh, v), from);
			const auto moved = At(*after, v) - At(*mesh, v);
			EXPECT_NEAR(moved.z, 32.0 * FalloffAt(Falloff::Smooth, 1.0 - away / 32.0), 1e-6);
			EXPECT_NEAR(moved.x, 0.0, 1e-9);
			if (away >= 32.0)
				EXPECT_EQ(moved, Vector3d());
		}
		ExpectFresh(sculpt);
	}
}

TEST(Sculpt, SubtractAndInvertTurnItAround)
{
	const auto mesh = Shared(Sheet(32, 4.0));
	const auto middle = mesh->VertexCount() / 2;
	auto brush = Brush::Of(BrushKind::Draw);
	auto dab = Touch({}, 40.0);
	const auto height = [&] {
		SculptMesh sculpt(mesh);
		sculpt.Do(brush, dab);
		return sculpt.Mesh()->positions[middle].z;
	};
	const double up = height();
	EXPECT_GT(up, 0.0);
	brush.subtract = true;
	EXPECT_DOUBLE_EQ(height(), -up);
	dab.invert = true;
	EXPECT_DOUBLE_EQ(height(), up);
}

TEST(Sculpt, PressureIsForWhatItsOnFor)
{
	const auto mesh = Shared(Sheet(32, 4.0));
	const auto middle = mesh->VertexCount() / 2;
	auto dab = Touch({}, 40.0);
	dab.pressure = 0.5;
	const auto made = [&](bool radius, bool strength) {
		auto brush = Brush::Of(BrushKind::Draw);
		brush.radiusPressure = radius;
		brush.strengthPressure = strength;
		SculptMesh sculpt(mesh);
		sculpt.Do(brush, dab);
		return sculpt.Mesh();
	};
	const auto full = made(false, false), weak = made(false, true), small = made(true, false);
	EXPECT_NEAR(weak->positions[middle].z * 2.0, full->positions[middle].z, 1e-9);
	EXPECT_NEAR(small->positions[middle].z * 2.0, full->positions[middle].z, 1e-9);
	EXPECT_GT(full->positions[middle + 6].z, 0.0);
	EXPECT_EQ(small->positions[middle + 6].z, 0.0);
}

TEST(Sculpt, ScaledObjectsGetARoundBrush)
{
	const auto mesh = Shared(Sheet(64, 4.0));
	SculptMesh sculpt(mesh);
	ASSERT_TRUE(sculpt.SetScale({2.0, 0.5, -3.0}));
	auto brush = Brush::Of(BrushKind::Draw);
	brush.strength = 1.0;
	sculpt.Do(brush, Touch({}, 32.0));
	const auto after = sculpt.Mesh();
	for (std::uint32_t v = 0; v < after->VertexCount(); ++v)
	{
		const auto at = At(*mesh, v);
		const double away = std::hypot(at.x * 2.0, at.y * 0.5);
		EXPECT_NEAR(std::abs(after->positions[v].z) * 3.0, 32.0 * FalloffAt(Falloff::Smooth, 1.0 - away / 32.0), 1e-6);
	}
	EXPECT_FALSE(sculpt.SetScale({1.0, 0.0, 1.0}));
}

TEST(Sculpt, MaskedAndHiddenStay)
{
	auto data = Sheet(32, 4.0);
	const auto middle = data.VertexCount() / 2;
	data.SetVertexHidden(middle + 1, true);
	auto& group = data.groups.emplace_back();
	group.name = MaskGroup;
	group.weights.resize(data.VertexCount(), 0.0f);
	group.weights.Set(middle - 1, 1.0f);
	group.weights.Set(middle - 2, 0.5f);
	const auto mesh = Shared(std::move(data));
	for (const auto kind : {BrushKind::Draw, BrushKind::Inflate, BrushKind::Grab, BrushKind::Crease})
	{
		SculptMesh sculpt(mesh);
		sculpt.Do(Brush::Of(kind), Touch({}, 40.0));
		const auto after = sculpt.Mesh();
		EXPECT_EQ(At(*after, middle + 1), At(*mesh, middle + 1));
		EXPECT_EQ(At(*after, middle - 1), At(*mesh, middle - 1));
		EXPECT_NE(At(*after, middle), At(*mesh, middle));
		EXPECT_NEAR(Distance(At(*after, middle - 2), At(*mesh, middle - 2)) * 2.0, Distance(At(*after, middle + 2), At(*mesh, middle + 2)), 1e-6);
	}
}

TEST(Sculpt, GrabGoesWithTheMouse)
{
	const auto mesh = Shared(Sheet(32, 4.0));
	const auto middle = mesh->VertexCount() / 2;
	SculptMesh sculpt(mesh);
	auto brush = Brush::Of(BrushKind::Grab);
	brush.strength = 1.0;
	sculpt.Begin();
	auto dab = Touch({}, 40.0);
	for (const auto& to : {Vector3d{0, 0, 10}, Vector3d{50, 0, 100}, Vector3d{-3, 4, 20}})
	{
		dab.moved = to;
		sculpt.Do(brush, dab);
		EXPECT_LT(Distance(At(*sculpt.Mesh(), middle), to), 1e-9);
	}
	dab.moved = {};
	sculpt.Do(brush, dab);
	EXPECT_EQ(sculpt.Mesh()->positions, mesh->positions);
	ExpectFresh(sculpt);
}

TEST(Sculpt, SmoothEvensOutAndLeavesCorners)
{
	auto data = Sheet(32, 4.0);
	const auto middle = data.VertexCount() / 2;
	data.positions.Write(middle).z = 20.0;
	const auto mesh = Shared(std::move(data));
	SculptMesh sculpt(mesh);
	auto brush = Brush::Of(BrushKind::Smooth);
	brush.strength = 1.0;
	for (int i = 0; i < 10; ++i)
		sculpt.Do(brush, Touch({}, 1000.0));
	const auto after = sculpt.Mesh();
	EXPECT_LT(after->positions[middle].z, 2.0);
	EXPECT_EQ(At(*after, 0), At(*mesh, 0));
	for (std::uint32_t v = 0; v <= 32; ++v)
		EXPECT_NEAR(after->positions[v].y, -64.0, 1e-9);

	SculptMesh sharpen(mesh);
	auto dab = Touch({}, 1000.0);
	dab.invert = true;
	sharpen.Do(brush, dab);
	EXPECT_GT(sharpen.Mesh()->positions[middle].z, 20.0);
}

TEST(Sculpt, FlattenTakesBumpsAway)
{
	auto data = Sheet(64, 4.0);
	std::mt19937 engine(1);
	for (std::uint32_t v = 0; v < data.VertexCount(); ++v)
		data.positions.Write(v).z = std::uniform_real_distribution(-3.0, 3.0)(engine);
	const auto mesh = Shared(std::move(data));
	SculptMesh sculpt(mesh);
	const auto rough = [](const MeshData& mesh) {
		double most = 0.0;
		for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
		{
			if (Length(At(mesh, v)) < 20.0)
				most = std::max(most, std::abs(mesh.positions[v].z));
		}
		return most;
	};
	auto brush = Brush::Of(BrushKind::Flatten);
	brush.strength = 1.0;
	sculpt.Begin();
	for (int i = 0; i < 12; ++i)
		sculpt.Do(brush, Touch({}, 60.0));
	EXPECT_LT(rough(*sculpt.Mesh()), 0.4 * rough(*mesh));
}

TEST(Sculpt, MirroredSidesAreTheSame)
{
	const auto mesh = Shared(Block(24, 128.0));
	for (const auto kind : Kinds)
	{
		SculptMesh sculpt(mesh);
		sculpt.Begin();
		for (int i = 0; i < 4; ++i)
		{
			auto dab = Touch({40.0 + i, 30.0, 64.0}, 24.0);
			dab.moved = {i ? 3.0 : 0.0, 1.0, 2.0};
			auto brush = Brush::Of(kind);
			brush.autoSmooth = 0.3;
			sculpt.Do(brush, dab, {true, false, true});
		}
		const auto after = sculpt.Mesh();
		const auto* mask = MaskOf(*after);
		std::map<std::array<long long, 3>, std::uint32_t> places;
		const auto key = [&](double x, double y, double z) { return std::array{std::llround(x * 1e4), std::llround(y * 1e4), std::llround(z * 1e4)}; };
		int moved = 0;
		for (std::uint32_t v = 0; v < mesh->VertexCount(); ++v)
			places[key(mesh->positions[v].x, mesh->positions[v].y, mesh->positions[v].z)] = v;
		for (std::uint32_t v = 0; v < mesh->VertexCount(); ++v)
		{
			const auto& was = mesh->positions[v];
			const auto other = places.at(key(-was.x, was.y, was.z)), under = places.at(key(was.x, was.y, -was.z));
			const auto at = At(*after, v), a = At(*after, other), b = At(*after, under);
			EXPECT_LT(Distance(at, {-a.x, a.y, a.z}), 1e-9);
			EXPECT_LT(Distance(at, {b.x, b.y, -b.z}), 1e-9);
			moved += !(at == At(*mesh, v)) || (mask && (*mask)[v] > 0.0f);
			if (mask)
				EXPECT_FLOAT_EQ((*mask)[v], (*mask)[other]);
		}
		EXPECT_GT(moved, 0) << static_cast<int>(kind);
		ExpectFresh(sculpt);
	}
}

TEST(Sculpt, UndoBringsBackTheSame)
{
	const auto mesh = Shared(Block(40, 128.0));
	SculptMesh sculpt(mesh);
	std::vector<MeshPtr> states{mesh};
	std::mt19937 engine(2);
	std::uniform_real_distribution<double> any(-64.0, 64.0);
	for (const auto kind : Kinds)
	{
		sculpt.Begin();
		for (int i = 0; i < 6; ++i)
			sculpt.Do(Brush::Of(kind), Touch({any(engine), any(engine), 64.0}, 20.0));
		states.push_back(sculpt.Mesh());
	}
	EXPECT_EQ(states[0], mesh);
	for (std::size_t i = states.size(); i-- > 0;)
	{
		ASSERT_TRUE(sculpt.Take(states[i]));
		EXPECT_EQ(sculpt.Mesh(), states[i]);
		ExpectFresh(sculpt);
	}
	EXPECT_FALSE(sculpt.Take(Shared(Block(41, 128.0))));
}

TEST(Sculpt, AnythingAtAllIsSculpted)
{
	// polygons, open and shared edges, twice the same face, no area, loose edges and vertices
	MeshData data;
	std::mt19937 engine(3);
	std::uniform_real_distribution<double> any(-100.0, 100.0);
	for (int i = 0; i < 400; ++i)
		data.positions.push_back({any(engine), any(engine), any(engine)});
	std::uniform_int_distribution<std::uint32_t> which(0, 299);
	for (int f = 0; f < 300; ++f)
	{
		std::vector<std::uint32_t> corners;
		for (int c = 0; c < 3 + f % 9; ++c)
		{
			if (const auto v = which(engine); std::ranges::find(corners, v) == corners.end())
				corners.push_back(v);
		}
		if (corners.size() < 3)
			continue;
		for (int twice = 0; twice < (f % 20 == 0 ? 2 : 1); ++twice)
		{
			data.faceFirst.push_back(data.CornerCount());
			data.faceSize.push_back(static_cast<std::uint32_t>(corners.size()));
			for (const auto v : corners)
				data.cornerVerts.push_back(v);
		}
	}
	data.positions.Write(5) = data.positions[6];
	hammermesh::RebuildEdges(data);
	for (std::uint32_t v = 300; v < 380; v += 2)
		data.edges.push_back({v, v + 1});
	for (std::uint32_t f = 0; f < 20; ++f)
		data.SetFaceHidden(f * 3, true);
	const auto mesh = Shared(std::move(data));
	for (const bool front : {false, true})
	{
		SculptMesh sculpt(mesh);
		for (const auto kind : Kinds)
		{
			sculpt.Begin();
			for (int i = 0; i < 20; ++i)
			{
				auto brush = Brush::Of(kind);
				brush.frontFaces = front;
				brush.autoSmooth = i % 2 * 0.5;
				auto dab = Touch({any(engine), any(engine), any(engine)}, i % 5 ? 50.0 : 1e-7);
				dab.invert = i % 3 == 0;
				sculpt.Do(brush, dab, {true, i % 2 == 0, false});
			}
			const auto after = sculpt.Mesh();
			for (std::uint32_t v = 0; v < after->VertexCount(); ++v)
				ASSERT_LT(Length(At(*after, v)), 1e6) << static_cast<int>(kind);
			ExpectFresh(sculpt);
		}
	}
	SculptMesh nothing(Shared({}));
	nothing.Do(Brush::Of(BrushKind::Draw), Touch({}, 10.0));
	EXPECT_EQ(nothing.Mesh()->VertexCount(), 0u);
}

TEST(Sculpt, MaskPaintsClearsAndInverts)
{
	const auto mesh = Shared(Sheet(32, 4.0));
	const auto middle = mesh->VertexCount() / 2;
	SculptMesh sculpt(mesh);
	auto brush = Brush::Of(BrushKind::Mask);
	brush.strength = 1.0;
	for (int i = 0; i < 8; ++i)
		sculpt.Do(brush, Touch({}, 40.0));
	const auto masked = sculpt.Mesh();
	EXPECT_EQ(masked->positions, mesh->positions);
	ASSERT_TRUE(MaskOf(*masked));
	EXPECT_GT((*MaskOf(*masked))[middle], 0.9f);
	EXPECT_EQ((*MaskOf(*masked))[0], 0.0f);
	const auto inverted = WithMaskInverted(masked);
	EXPECT_FLOAT_EQ((*MaskOf(*inverted))[0], 1.0f);
	EXPECT_LT((*MaskOf(*inverted))[middle], 0.1f);
	EXPECT_FALSE(MaskOf(*WithoutMask(masked)));
	EXPECT_FALSE(WithoutMask(mesh));
	EXPECT_FLOAT_EQ((*MaskOf(*WithMaskInverted(mesh)))[3], 1.0f);
	EXPECT_FALSE(MaskOf(*WithMaskInverted(WithMaskInverted(mesh))));
}

TEST(Sculpt, DISABLED_Times)
{
	const auto start = std::chrono::steady_clock::now();
	const auto now = [] { return std::chrono::steady_clock::now(); };
	const auto since = [](auto from) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count(); };
	const auto mesh = Shared(Sheet(1000, 4.0));
	TreeOf(*mesh);
	std::printf("mesh and tree %.1f ms\n", since(start));
	auto from = now();
	SculptMesh sculpt(mesh);
	std::printf("ready %.1f ms\n", since(from));
	for (const double radius : {80.0, 200.0, 800.0})
	{
		for (const auto kind : Kinds)
		{
			sculpt.Begin();
			std::vector<double> dabs, shown;
			for (int i = 0; i < 40; ++i)
			{
				from = now();
				for (int k = 0; k < 2; ++k)
				{
					const Vector3d at{i * radius * 0.4 / 40.0 * 10.0 - radius * 2.0 + k, 0, 0};
					const auto hit = sculpt.Cast({at + Vector3d{0, 0, 1000}, {0, 0, -1}}, !Brush::Of(kind).builds);
					if (hit)
						sculpt.Do(Brush::Of(kind), Touch(hit->point, radius));
				}
				dabs.push_back(since(from) / 2.0);
				from = now();
				sculpt.Mesh();
				shown.push_back(since(from));
			}
			std::ranges::sort(dabs);
			std::ranges::sort(shown);
			std::printf("radius %4.0f vertices %7.0f kind %d: a dab %.3f ms, most %.3f, taking it %.3f, most %.3f\n", radius, 3.14159 * radius * radius / 16.0, static_cast<int>(kind), dabs[20],
				dabs.back(), shown[20], shown.back());
		}
	}
}

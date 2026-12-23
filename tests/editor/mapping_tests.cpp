#include "editor/mapping.h"

#include "editor/bounds.h"
#include "editor/edge_tools.h"
#include "editor/unwrap.h"
#include "editor_qt/logic/sample.h"
#include "gmx/math/transform.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <random>

using namespace gmx::editor;
using gmx::math::Matrix3x4d;
using gmx::math::Vector3d;
using hammermesh::MeshData;

namespace
{
	using Index = std::uint32_t;

	const std::vector<Index> Six{0, 1, 2, 3, 4, 5};
	const TextureSizes Sizes = [](const std::string&) { return TextureSize{512.0, 256.0}; };

	MeshData Block(const Vector3d& half = {64, 32, 16}) { return *BoxMesh(-half, half, {"a"}); }

	struct Texel
	{
		double u, v;
	};
	/// Of a face's corner, however it's mapped
	Texel At(const MeshData& mesh, Index face, Index corner)
	{
		const auto c = mesh.FaceStart(face) + corner;
		const auto& mapping = mesh.Mapping(face);
		if (mapping.mapping == hammermesh::UvMapping)
			return {mesh.Uv(c).u, mesh.Uv(c).v};
		Texel at;
		hammermesh::BrushTexel(mapping, &mesh.positions[mesh.cornerVerts[c]].x, at.u, at.v);
		return at;
	}
	/// As far as a texture that repeats goes
	double Apart(double a, double b, double size)
	{
		return std::abs(std::remainder(a - b, size));
	}
	Vector3d CornerOf(const MeshData& mesh, const Matrix3x4d& matrix, Index face, Index corner)
	{
		const auto& p = mesh.positions[mesh.cornerVerts[mesh.FaceStart(face) + corner]];
		return gmx::math::VectorTransform(Vector3d(p.x, p.y, p.z), matrix);
	}
}

TEST(Mapping, WorldAlignedTexturesGoOnOverObjects)
{
	for (const auto& placement : {Placement{{100, -40, 7}, {}, {1, 1, 1}}, Placement{{1000000, 30, -20}, {0, 90, 0}, {1, 1, 1}}, Placement{{8, 8, 8}, {0, 90, 0}, {2, 1, -1}}})
	{
		auto mesh = Block();
		const auto matrix = MatrixOf(placement);
		AlignTextures({mesh, Six, matrix}, Alignment::World, Sizes);
		for (const auto face : Six)
		{
			EXPECT_EQ(AlignmentOf(mesh, face, matrix), Alignment::World);
			const auto shown = TextureOf(mesh.Mapping(face), matrix, Sizes(""));
			for (int side = 0; side < 2; ++side)
			{
				EXPECT_NEAR(std::abs(shown.scale[side]), 0.25 * (shown.scale[side] > 0.3 ? 2.0 : 1.0), 1e-6);
			}
		}
		// the texture comes from the place in the world alone
		ChangeTextures({mesh, Six, matrix}, Sizes, [](FaceTexture& texture) {
			texture.shift = {};
			texture.scale = {0.25, 0.25};
		});
		for (const auto face : Six)
		{
			for (Index corner = 0; corner < 4; ++corner)
			{
				const auto place = CornerOf(mesh, matrix, face, corner);
				const auto at = At(mesh, face, corner);
				const bool floor = std::abs(TextureOf(mesh.Mapping(face), matrix, Sizes("")).axes[1].z) < 0.5;
				const bool side = std::abs(TextureOf(mesh.Mapping(face), matrix, Sizes("")).axes[0].x) < 0.5;
				EXPECT_LT(Apart(at.u, (side ? place.y : place.x) * 4.0, 512.0), 0.1);
				EXPECT_LT(Apart(at.v, (floor ? -place.y : -place.z) * 4.0, 256.0), 0.1);
			}
		}
	}
}

TEST(Mapping, WhatsShownComesBack)
{
	const auto matrix = MatrixOf({{300, 700, -50}, {10, 20, 30}, {1.5, 1, 0.5}});
	auto mesh = Block();
	ChangeTextures({mesh, Six, matrix}, Sizes, [](FaceTexture& texture) {
		texture.scale = {0.5, -0.125};
		texture.shift = {33, 200};
		texture.Turn(30.0);
	});
	for (const auto face : Six)
	{
		const auto texture = TextureOf(mesh.Mapping(face), matrix, Sizes(""));
		EXPECT_NEAR(texture.scale[0], 0.5, 1e-5);
		EXPECT_NEAR(texture.scale[1], -0.125, 1e-5);
		EXPECT_NEAR(texture.shift[0], 33.0, 0.02);
		EXPECT_NEAR(texture.shift[1], 200.0, 0.02);
		EXPECT_NEAR(texture.rotation, 30.0, 1e-5);
	}
}

TEST(Mapping, JustifyAndFit)
{
	const auto matrix = MatrixOf({{1000, 0, 0}, {0, 45, 0}, {1, 1, 1}});
	auto extents = [&](const MeshData& mesh, Index face) {
		std::array<double, 4> found{1e9, -1e9, 1e9, -1e9};
		for (Index corner = 0; corner < 4; ++corner)
		{
			const auto at = At(mesh, face, corner);
			found = {std::min(found[0], at.u), std::max(found[1], at.u), std::min(found[2], at.v), std::max(found[3], at.v)};
		}
		return found;
	};
	for (const bool uvs : {false, true})
	{
		for (const auto how : {Justify::Left, Justify::Right, Justify::Top, Justify::Bottom, Justify::Center, Justify::Fit})
		{
			auto mesh = Block();
			AlignTextures({mesh, Six, matrix}, Alignment::Face, Sizes);
			if (uvs)
				AlignTextures({mesh, Six, matrix}, Alignment::Uv, Sizes);
			const std::vector<MappedFaces> on{{mesh, Six, matrix}};
			JustifyTextures(on, how, false, Sizes);
			for (const auto face : Six)
			{
				const auto [left, right, top, bottom] = extents(mesh, face);
				if (how == Justify::Left || how == Justify::Fit)
					EXPECT_LT(Apart(left, 0.0, 512.0), 0.01);
				if (how == Justify::Right || how == Justify::Fit)
					EXPECT_LT(Apart(right, 0.0, 512.0), 0.01);
				if (how == Justify::Top || how == Justify::Fit)
					EXPECT_LT(Apart(top, 0.0, 256.0), 0.01);
				if (how == Justify::Bottom || how == Justify::Fit)
					EXPECT_LT(Apart(bottom, 0.0, 256.0), 0.01);
				if (how == Justify::Center)
				{
					EXPECT_LT(Apart(left + right, 512.0, 1024.0), 0.02);
					EXPECT_LT(Apart(top + bottom, 256.0, 512.0), 0.02);
				}
				if (how == Justify::Fit)
				{
					EXPECT_NEAR(right - left, 512.0, 0.01);
					EXPECT_NEAR(bottom - top, 256.0, 0.01);
				}
			}
		}
	}

	// two boxes beside each other as one wall
	auto a = Block(), b = Block();
	const auto one = MatrixOf({{0, 0, 0}, {}, {1, 1, 1}}), other = MatrixOf({{128, 0, 0}, {}, {1, 1, 1}});
	std::vector<Index> front;
	for (const auto face : Six)
	{
		if (CornerOf(a, one, face, 0).y == -32.0 && CornerOf(a, one, face, 1).y == -32.0 && CornerOf(a, one, face, 2).y == -32.0)
			front.push_back(face);
	}
	ASSERT_EQ(front.size(), 1u);
	const std::vector<MappedFaces> wall{{a, front, one}, {b, front, other}};
	JustifyTextures(wall, Justify::Fit, true, Sizes);
	const auto left = extents(a, front[0]), right = extents(b, front[0]);
	EXPECT_NEAR(left[1] - left[0], 256.0, 0.01);
	EXPECT_LT(Apart(left[0], 0.0, 512.0), 0.01);
	EXPECT_LT(Apart(right[0], 256.0, 512.0), 0.01);
	EXPECT_NEAR(left[3] - left[2], 256.0, 0.01);
}

TEST(Mapping, BetweenBrushAndUvsNothingMoves)
{
	std::mt19937 engine(3);
	std::uniform_real_distribution<double> part(-1.0, 1.0);
	for (int round = 0; round < 200; ++round)
	{
		const auto matrix = MatrixOf({{part(engine) * 1e6, 0, 64}, {part(engine) * 180, part(engine) * 180, 0}, {1, 1.5, 1}});
		auto mesh = Block();
		AlignTextures({mesh, Six, matrix}, round % 2 ? Alignment::World : Alignment::Face, Sizes);
		ChangeTextures({mesh, Six, matrix}, Sizes, [&](FaceTexture& texture) {
			texture.scale = {0.1 + std::abs(part(engine)), part(engine) > 0.0 ? 0.3 : -0.2};
			texture.shift = {part(engine) * 500, part(engine) * 200};
			texture.Turn(part(engine) * 180);
		});
		const auto was = mesh;
		AlignTextures({mesh, Six, matrix}, Alignment::Uv, Sizes);
		const auto uvs = mesh;
		AlignTextures({mesh, Six, matrix}, Alignment::Face, Sizes);
		for (const auto face : Six)
		{
			EXPECT_EQ(AlignmentOf(uvs, face, matrix), Alignment::Uv);
			EXPECT_NE(AlignmentOf(mesh, face, matrix), Alignment::Uv);
			for (Index corner = 0; corner < 4; ++corner)
			{
				const auto a = At(was, face, corner), b = At(uvs, face, corner), c = At(mesh, face, corner);
				EXPECT_NEAR(a.u, b.u, 0.01);
				EXPECT_NEAR(a.v, b.v, 0.01);
				EXPECT_NEAR(a.u, c.u, 0.02);
				EXPECT_NEAR(a.v, c.v, 0.02);
			}
		}
	}
}

namespace
{
	double UvArea(const EditMesh& mesh, Index f)
	{
		double area = 0.0;
		for (const auto l : mesh.FaceLoops(f))
		{
			const auto a = mesh.Uv(l), b = mesh.Uv(mesh.NextLoop(l));
			area += (double(a.u) * b.v - double(a.v) * b.u) * 0.5;
		}
		return area;
	}
}

TEST(Unwrap, ABoxComesApartIntoSquares)
{
	auto mesh = EditMesh::From(Block());
	Unwrap(mesh, Six, {}, Sizes);
	double area = 0.0;
	for (const auto f : mesh.Faces())
	{
		EXPECT_EQ(mesh.Mapping(f).mapping, hammermesh::UvMapping);
		const double each = UvArea(mesh, f), ratio = each / mesh.FaceArea(f);
		EXPECT_GT(each, 0.0);
		area += each;
		EXPECT_NEAR(ratio, UvArea(mesh, 0) / mesh.FaceArea(0), ratio * 1e-3);
		for (const auto l : mesh.FaceLoops(f))
		{
			EXPECT_GE(mesh.Uv(l).u, 0.0f);
			EXPECT_LE(mesh.Uv(l).u, 512.0f);
			EXPECT_GE(mesh.Uv(l).v, 0.0f);
			EXPECT_LE(mesh.Uv(l).v, 256.0f);
		}
	}
	EXPECT_GT(area, 512.0 * 256.0 * 0.3);
}

TEST(Unwrap, GoesByTheScale)
{
	auto mesh = EditMesh::From(Block());
	Unwrap(mesh, Six, {.scale = 0.25}, Sizes);
	// four texels to a unit
	for (const auto f : mesh.Faces())
		EXPECT_NEAR(UvArea(mesh, f) / mesh.FaceArea(f), 16.0, 0.02);
}

TEST(Unwrap, RoundThingsKeepTheirAngles)
{
	for (const double angle : {0.3, 1.1519, 3.2})
	{
		auto mesh = EditMesh::From(Block({64, 64, 64}));
		std::vector<Index> edges, faces;
		for (const auto e : mesh.Edges())
			edges.push_back(e);
		Subdivide(mesh, edges, {.cuts = 5, .smoothness = 1.0});
		for (const auto f : mesh.Faces())
			faces.push_back(f);
		Unwrap(mesh, faces, {.angle = angle}, Sizes);
		std::size_t bent = 0, corners = 0;
		for (const auto f : faces)
		{
			EXPECT_GT(UvArea(mesh, f), 0.0) << angle;
			for (const auto l : mesh.FaceLoops(f))
			{
				const auto next = mesh.NextLoop(l), before = mesh.PreviousLoop(l);
				const auto at = mesh.Position(mesh.LoopVertex(l));
				const auto a = gmx::math::Normalized(mesh.Position(mesh.LoopVertex(next)) - at), b = gmx::math::Normalized(mesh.Position(mesh.LoopVertex(before)) - at);
				const auto uv = mesh.Uv(l), to = mesh.Uv(next), from = mesh.Uv(before);
				const double x1 = to.u - uv.u, y1 = to.v - uv.v, x2 = from.u - uv.u, y2 = from.v - uv.v;
				const double real = std::acos(std::clamp(Dot(a, b), -1.0, 1.0)), flat = std::acos(std::clamp((x1 * x2 + y1 * y2) / (std::hypot(x1, y1) * std::hypot(x2, y2)), -1.0, 1.0));
				bent += std::abs(real - flat) > 0.2;
				++corners;
			}
		}
		EXPECT_LT(bent, corners / 10) << angle;
	}
}

TEST(Unwrap, ManyPiecesWithALotBetweenThem)
{
	auto mesh = EditMesh::From(Block({64, 64, 64}));
	std::vector<Index> edges, faces;
	for (const auto e : mesh.Edges())
		edges.push_back(e);
	Subdivide(mesh, edges, {.cuts = 6, .smoothness = 1.0});
	for (const auto f : mesh.Faces())
		faces.push_back(f);
	Unwrap(mesh, faces, {.angle = 0.0, .margin = 0.2}, Sizes);
	for (const auto f : faces)
	{
		EXPECT_GT(UvArea(mesh, f), 1.0);
		for (const auto l : mesh.FaceLoops(f))
			EXPECT_TRUE(mesh.Uv(l).u >= 0.0f && mesh.Uv(l).u <= 512.0f && mesh.Uv(l).v >= 0.0f && mesh.Uv(l).v <= 256.0f);
	}
}

TEST(Unwrap, ProjectionsAndReset)
{
	auto mesh = EditMesh::From(Block());
	ProjectCube(mesh, Six, MatrixOf({{1000000, 0, 0}, {}, {1, 1, 1}}), 128.0, Sizes);
	for (const auto f : mesh.Faces())
	{
		double low = 1e9, high = -1e9;
		for (const auto l : mesh.FaceLoops(f))
		{
			low = std::min<double>(low, mesh.Uv(l).u);
			high = std::max<double>(high, mesh.Uv(l).u);
		}
		// 128 units along x, 64 along y
		EXPECT_TRUE(std::abs(high - low - 512.0) < 0.01 || std::abs(high - low - 256.0) < 0.01) << high - low;
		EXPECT_LT(std::abs(low), 2000.0);
	}
	ResetUvs(mesh, Six, Sizes);
	for (const auto f : mesh.Faces())
		EXPECT_NEAR(UvArea(mesh, f), 512.0 * 256.0, 1e-3);
	ProjectView(mesh, Six, [](const Vector3d& p) { return Vector3d(p.x, -p.z, p.y); }, 256.0, 128.0, true, Sizes);
	double low = 1e9, high = -1e9;
	for (const auto f : mesh.Faces())
	{
		for (const auto l : mesh.FaceLoops(f))
		{
			low = std::min<double>(low, mesh.Uv(l).v);
			high = std::max<double>(high, mesh.Uv(l).v);
		}
	}
	EXPECT_NEAR(low, 0.0, 1e-3);
	EXPECT_NEAR(high, 256.0, 1e-3);
}

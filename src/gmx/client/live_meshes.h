#pragma once

#include "gmx/client/level_view.h"
#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Meshes and marks an editor draws with the level and changes as it likes, lit and shadowed as the level's own. All of
// it on the main thread

namespace gmx::client
{
	struct LiveVertex
	{
		/// From its mesh's corner
		math::Vector3f position;
		math::Vector3f normal;
		float texel[2] = {};
		/// 0xAARRGGBB
		std::uint32_t color = 0xffffffff;
		/// A four-way blend material's weights
		std::uint32_t blend = 0;
	};

	struct LiveMark
	{
		math::Vector3f position;
		/// 0xAARRGGBB, as shown on screen
		std::uint32_t color = 0xffffffff;
	};

	enum class LiveMarkKind
	{
		Faces,
		Lines,
		Dots,
	};

	/// Where meshes and marks are together, moved with one call. Ids are from 1
	int MakeLivePlace(const math::Matrix3x4d& matrix);
	void SetLivePlace(int place, const math::Matrix3x4d& matrix);
	/// What's in it has to go first
	void FreeLivePlace(int place);

	/// Its corner is in its place. Clockwise from the front, 65536 vertices at most. 0 when it can't be made
	int MakeLiveMesh(int place, const math::Vector3d& corner, const std::string& material, std::span<const LiveVertex> vertices, std::span<const std::uint32_t> indices);
	void FreeLiveMesh(int mesh);

	/// What a piece of a heightmap is drawn with, as the level's own ground is
	struct LiveGround
	{
		/// The heightmap's first point, in the piece's place. Its materials are laid from there
		math::Vector3d start;
		/// Four at most, the first one under the others, and which of the heightmap's each is
		std::span<const std::string> materials;
		std::span<const int> slots;
		/// The IMaterial that blends them by the vertices' weights
		void* blend = nullptr;
	};
	/// Let go of as a mesh
	int MakeLiveGround(int place, const math::Vector3d& corner, const LiveGround& ground, std::span<const LiveVertex> vertices, std::span<const std::uint32_t> indices);
	/// Whether views draw them
	void ShowLiveMeshes(bool shown);

	/// A heightmap of the level's by its first point and how many it has
	struct LevelGround
	{
		math::Vector3d start;
		int pointsX = 0;
		int pointsY = 0;
	};
	/// The chunks it has ground in, row by row. Empty for none like it
	std::vector<std::uint8_t> LevelGroundChunks(const LevelGround& ground);
	/// A chunk's heights as the level has them, row by row with its last row and column. Empty for one without ground
	std::vector<float> LevelGroundHeights(const LevelGround& ground, int chunk);
	/// Only these of its chunks are drawn, until there's another level. None for an empty span
	void ShowLevelGround(const LevelGround& ground, std::span<const std::uint8_t> chunks);
	/// Different after any change to the meshes
	std::uint64_t LiveMeshChanges();

	/// layer is the caller's own number, 0 to 31
	int MakeLiveMarks(int place, const math::Vector3d& corner, LiveMarkKind kind, int layer, std::span<const LiveMark> marks);
	void FreeLiveMarks(int marks);

	struct LiveMarkLook
	{
		/// Those with their layer's bit
		std::uint32_t layers = 0;
		/// A line's or dot's, in pixels
		float size = 1.0f;
		float fade = 1.0f;
		/// Nothing is in front of them
		bool over = false;
		/// How much nearer than what they're on, in thousandths of the distance
		float nearer = 1.0f;
	};
	/// Over the level, in LevelView::Draw's over. Faces first, dots last
	void DrawLiveMarks(const LevelSpace& space, const LiveMarkLook& look);
}

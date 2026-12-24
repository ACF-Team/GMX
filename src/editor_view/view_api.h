#pragma once

#include <cstdint>

// gmx_editor_view.dll: the editor's views drawn by the game's material system with GMX's level renderer. Only plain types
// cross here, the editor has another C++ runtime

namespace gmx::editor_view
{
	/// Blue, green, red and alpha, a byte each
	using Color = std::uint32_t;

	struct Line
	{
		double from[3];
		double to[3];
		Color color;
		/// In pixels
		float width;
	};

	struct Triangle
	{
		double corners[3][3];
		Color color;
	};

	/// A corner of a mesh shown at once, from the mesh's own corner
	struct MeshVertex
	{
		float place[3];
		float normal[3];
		/// In texels
		float texel[2];
		Color color;
		/// A four-way blend material's weights
		Color blend;
	};

	/// Three for a triangle, two for a line, one for a dot, from their own corner
	struct Mark
	{
		float place[3];
		Color color;
	};
	enum class MarkKind : int
	{
		Faces,
		Lines,
		Dots,
	};

	/// How marks of some layers are drawn
	struct MarkLook
	{
		/// A bit each
		unsigned layers;
		/// A line's or dot's, in pixels
		float size;
		float fade;
		/// Nothing is in front of them
		bool over;
		/// How much nearer than what they're on, in thousandths of the distance
		float nearer;
	};

	enum class Look : int
	{
		/// Without the compiled map: only what's in the frame
		None,
		Lines,
		Clay,
		Textured,
		Lit,
	};

	struct Frame
	{
		/// In pixels
		int width;
		int height;
		double eye[3];
		/// Up and down, then around, in degrees
		double pitch;
		double yaw;
		/// Top to bottom, in degrees
		double fov;
		/// An orthographic view's from its middle to its top, 0 for perspective
		double halfHeight;
		/// Nothing nearer is drawn
		double nearest;
		/// How the compiled map is drawn
		Look look;
		/// Its edges, or what it's made of
		Color plain;
		/// Where there's nothing
		Color back;

		const Triangle* triangles;
		int triangleCount;
		const Line* lines;
		int lineCount;
		/// Never behind anything
		const Line* linesOver;
		int lineOverCount;

		/// Over the map and its meshes, in this order
		const MarkLook* marks;
		int markCount;
		/// Whether the meshes are drawn
		bool meshes;

		/// width by height, over it all, its colours multiplied by its alpha. Null for none
		const Color* overlay;
		/// Different when the overlay is
		unsigned overlayVersion;

		/// Null, or where the finished picture goes, width by height
		Color* picture;
	};

	class Renderer
	{
	public:
		/// window is one that's there as long as the renderer is, any size. game is Garry's Mod's folder, log where the material
		/// system's messages go, both UTF-8. False with why in Error
		virtual bool Start(void* window, const char* game, const char* log) = 0;
		virtual const char* Error() = 0;

		/// On another thread, the one there stays until then. Null for no level. ours: the file is removed once another level's
		/// there
		virtual void LoadLevel(const wchar_t* file, bool ours) = 0;
		virtual bool HasLevel() = 0;
		/// Different once another one's there
		virtual int LevelNumber() = 0;
		/// Whether LoadLevel is still at it, or more of the level is coming in: the next picture has more of it
		virtual bool Loading() = 0;

		// Meshes and marks drawn with the level, from their place's space to the world by rows of 3 by 4. Ids are from 1,
		// 0 for what couldn't be made. What's in a place goes before it
		virtual int MakePlace(const double (&matrix)[12]) = 0;
		virtual void SetPlace(int place, const double (&matrix)[12]) = 0;
		virtual void FreePlace(int place) = 0;
		/// Clockwise from the front, 65536 vertices at most
		virtual int MakeMesh(int place, const double (&corner)[3], const char* material, const MeshVertex* vertices, int vertexCount, const unsigned* indices, int indexCount) = 0;
		virtual void FreeMesh(int mesh) = 0;
		/// A piece of a heightmap, let go of as a mesh. start is the heightmap's first point in the place, where its materials
		/// are laid from. Four of them at most, the first one under the others, and which of the heightmap's each is
		virtual int MakeGround(int place, const double (&corner)[3], const double (&start)[3], const char* const* materials, const int* numbers, int count, const MeshVertex* vertices, int vertexCount,
			const unsigned* indices, int indexCount) = 0;
		/// The chunks a heightmap of the compiled map has ground in, a byte each, row by row, and how many there are. It's known by
		/// its first point in the world and how many it has. 0 for none like it, or more than most
		virtual int GroundChunks(const double (&start)[3], int pointsX, int pointsY, unsigned char* chunks, int most) = 0;
		/// A chunk's heights there, row by row with its last row and column, and how many. 0 for one without ground, or more than
		/// most
		virtual int GroundHeights(const double (&start)[3], int pointsX, int pointsY, int chunk, float* heights, int most) = 0;
		/// The compiled map draws only these until there's another one. None for a count of 0
		virtual void ShowGroundChunks(const double (&start)[3], int pointsX, int pointsY, const unsigned char* chunks, int count) = 0;

		/// layer is from 0 to 31
		virtual int MakeMarks(int place, const double (&corner)[3], MarkKind kind, int layer, const Mark* marks, int count) = 0;
		virtual void FreeMarks(int marks) = 0;

		/// The map's entities as they're now, for its sky and sun and what's in it, before there's a compiled one too. Null for
		/// the compiled map's own
		virtual void SetEntities(const char* text) = 0;

		virtual void AddView(void* window) = 0;
		virtual void RemoveView(void* window) = 0;
		/// Into the window, on the thread that has it
		virtual void Draw(void* window, const Frame& frame) = 0;

		/// Of its texture, in texels. 0 0 for one that isn't there
		virtual void MaterialSize(const char* material, int (&size)[2]) = 0;

	protected:
		~Renderer() = default;
	};

	/// Another number with every change here
	inline constexpr int Version = 7;
	/// gmx_editor_view.dll's export. Null for another version
	using GetRendererFn = Renderer* (*)(int version);
	inline constexpr const char* GetRendererName = "GmxEditorRenderer";
}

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
		/// Whether LoadLevel is still at it
		virtual bool Loading() = 0;

		virtual void AddView(void* window) = 0;
		virtual void RemoveView(void* window) = 0;
		/// Into the window, on the thread that has it
		virtual void Draw(void* window, const Frame& frame) = 0;

	protected:
		~Renderer() = default;
	};

	/// Another number with every change here
	inline constexpr int Version = 3;
	/// gmx_editor_view.dll's export. Null for another version
	using GetRendererFn = Renderer* (*)(int version);
	inline constexpr const char* GetRendererName = "GmxEditorRenderer";
}

#pragma once

#include "editor_qt/logic/view_shapes.h"

#include <optional>
#include <vector>

namespace gmx::editor
{
	/// What's drawn with the map, or in its place
	struct ViewShapes
	{
		struct Triangle
		{
			math::Vector3d corners[3];
			ShapeColor color = 0;
		};
		std::vector<Triangle> triangles;
		std::vector<ShapeLine> lines;
		/// Never behind anything
		std::vector<ShapeLine> over;
		/// Over the picture
		std::vector<FlatLine> flat;
		std::vector<FlatText> texts;
		/// Marks of the meshes, in this order
		struct Marks
		{
			/// A bit for each MarkLayer
			unsigned layers = 0;
			/// In pixels
			float size = 1.0f;
			float fade = 1.0f;
			bool over = false;
			float nearer = 1.0f;
		};
		std::vector<Marks> marks;
		/// Whether the meshes the editor draws are there
		bool meshes = false;
		/// The compiled map as the shading has it, or none of it
		std::optional<Shading> level;
		/// Its colour in wireframe, or solid
		ShapeColor plain = 0;
		/// Where there's nothing
		ShapeColor back = 0;
	};

	/// What a view needs drawn
	struct ViewFrame
	{
		/// The system's own handle of the window it goes in
		void* window = nullptr;
		/// In pixels
		int width = 0;
		int height = 0;
		/// With where it's cut, for an orthographic one
		Camera camera;
		const ViewShapes* shapes = nullptr;
		/// Drawn over the picture: the view's name and axes, multiplied by their alpha
		const ShapeColor* overlay = nullptr;
		/// Different when the overlay is
		unsigned overlayVersion = 0;
		/// Null, or where the finished picture goes
		ShapeColor* picture = nullptr;
	};

	/// Draws one view
	class ViewPicture
	{
	public:
		virtual ~ViewPicture() = default;
		/// Whether it should be drawn again soon, something in it isn't there yet
		virtual bool Draw(const ViewFrame& frame) = 0;
		virtual bool HasLevel() const = 0;
	};
}

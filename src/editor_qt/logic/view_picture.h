#pragma once

#include "editor_qt/logic/editor.h"

#include <cstdint>

namespace gmx::editor
{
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
		Shading shading = Shading::Lit;
		/// Drawn over the picture: the view's name and axes, blue, green, red and alpha a byte each, multiplied by alpha
		const std::uint32_t* overlay = nullptr;
		/// Different when the overlay is
		unsigned overlayVersion = 0;
	};

	/// Draws one view
	class ViewPicture
	{
	public:
		virtual ~ViewPicture() = default;
		virtual void Draw(const ViewFrame& frame) = 0;
	};
}

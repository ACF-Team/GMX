#pragma once

#include "gmx/client/draw_host.h"
#include "gmx/math/frustum.h"
#include "gmx/math/vector.h"

#include <array>
#include <expected>
#include <functional>
#include <memory>
#include <string>

// Views of a level in a program of GMX's own, any number a frame. The game has its own views and goes to DrawLevel
// (client/level_renderer.h) directly.
// A frame is UpdateLevelRenderer once, then a LevelView::Draw for each view. The render target, its clearing, the fog and
// the tone mapping scale are the program's

namespace gmx::client
{
	/// In place of SetDrawHost and StartLevelRenderer: they and what a program without the game's client needs. The material
	/// system has to be there
	std::expected<void, std::string> StartLevelViews(DrawHost& host);

	struct LevelCamera
	{
		math::Vector3d eye;
		/// Pitch, yaw and roll in degrees, as Source's
		std::array<double, 3> angles{};
		/// Across, in degrees
		double fov = 90.0;
		/// An orthographic view's from the middle to the top, in units, in place of fov. 0 for perspective
		double halfHeight = 0.0;
		/// Its width over its height
		double aspect = 1.0;
		double zNear = 3.0;
		double zFar = 1 << 20;
	};

	/// Rows, for column vectors
	using LevelMatrix = std::array<double, 16>;

	/// What a camera draws in: positions are from frame, which is near the eye
	struct LevelSpace
	{
		math::Vector3d frame;
		/// In the frame. An orthographic camera's is moved back, to where a perspective one would see as much
		math::Vector3d eye;
		LevelMatrix view{};
		LevelMatrix projection{};
		math::Frustum frustum;
	};
	LevelSpace SpaceOf(const LevelCamera& camera);

	/// A view, with what it keeps from one frame to the next: its sun's shadow maps and its detail sprites
	class LevelView
	{
	public:
		LevelView();
		~LevelView();
		LevelView(const LevelView&) = delete;
		LevelView& operator=(const LevelView&) = delete;

		/// The host's level into the render context's target and viewport. over draws more in the same space, once the level
		/// is drawn. Main thread
		void Draw(const LevelCamera& camera, const std::function<void(const LevelSpace& space)>& over = {});

	private:
		struct Kept;
		std::unique_ptr<Kept> kept_;
	};
}

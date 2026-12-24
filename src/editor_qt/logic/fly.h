#pragma once

#include "editor_qt/logic/camera.h"

#include <array>

namespace gmx::editor
{
	/// Moving a view as in the game with noclip on: looking around from where it is, and going where the held keys say
	class Fly
	{
	public:
		enum Way
		{
			Forward,
			Back,
			Left,
			Right,
			/// The map's, not the view's
			Up,
			Down,
			Ways,
		};
		static constexpr double FastTimes = 5.0;

		/// An orthographic view gets a perspective one's camera
		explicit Fly(const Camera& from);

		void Hold(Way way, bool held) { held_[way] = held; }
		void LetGo() { held_ = {}; }
		/// Whether any key that goes somewhere is held
		bool Moving() const;
		/// By a mouse's movement in pixels
		void Look(double x, double y);
		/// speed is in units a second
		void Move(double seconds, double speed, bool fast);

		void Lift(double by) { camera_.target.z += by; }

		const Camera& Now() const { return camera_; }
		/// Where it started
		const Camera& Before() const { return before_; }

	private:
		math::Vector3d Along() const;

		Camera before_;
		Camera camera_;
		std::array<bool, Ways> held_{};
	};
}

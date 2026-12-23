#include "editor_qt/logic/fly.h"

namespace gmx::editor
{
	using math::Vector3d;

	Fly::Fly(const Camera& from) : before_(from), camera_(from)
	{
		camera_.orthographic = false;
		camera_.cut.reset();
	}

	Vector3d Fly::Along() const
	{
		auto part = [&](Way a, Way b) { return static_cast<double>(held_[a]) - static_cast<double>(held_[b]); };
		return camera_.Forward() * part(Forward, Back) + camera_.Right() * part(Right, Left) + Vector3d{0.0, 0.0, part(Up, Down)};
	}

	bool Fly::Moving() const
	{
		return math::Length(Along()) > 1e-6;
	}

	void Fly::Look(double x, double y)
	{
		const auto eye = camera_.Position();
		constexpr double turned = 0.3;
		camera_.Turn(x * turned, y * turned);
		camera_.target = eye + camera_.Forward() * camera_.distance;
	}

	void Fly::Move(double seconds, double speed, bool fast)
	{
		const auto along = Along();
		if (const double length = math::Length(along); length > 1e-6)
			camera_.target += along * (speed * (fast ? FastTimes : 1.0) * seconds / length);
	}
}

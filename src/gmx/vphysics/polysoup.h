#pragma once

#include "gmx/vphysics/static_objects.h"

#include <cstddef>

// A triangle soup made into a collide through IPhysicsCollision. Its functions share nothing between threads once the
// first triangle ever is made (vphysics.dll 0x18003f5a0 in 2026.09.17 keeps a template from it), and as long as no
// triangle has no area

namespace gmx::vphysics
{
	/// Whether vphysics drops a triangle with a warning, worked out as it does: its points in float metres, and the cross
	/// product's length squared under 1e-12 (vphysics.dll 0x18003f6da in 2026.09.17)
	bool HasNoArea(const Vector3f& a, const Vector3f& b, const Vector3f& c);

	class Polysoup
	{
	public:
		explicit Polysoup(void* collision);
		~Polysoup();
		Polysoup(const Polysoup&) = delete;
		Polysoup& operator=(const Polysoup&) = delete;

		/// Clockwise from its front. One with no area is left out
		void Add(const Vector3f& a, const Vector3f& b, const Vector3f& c);
		std::size_t Triangles() const { return triangles_; }
		/// Null without triangles
		void* Collide() const;

	private:
		void* collision_;
		void* soup_ = nullptr;
		std::size_t triangles_ = 0;
	};
}

#include "gmx/vphysics/polysoup.h"

#include "gmx/log.h"
#include "gmx/vphysics/level_physics_sites.h"

#include <array>
#include <optional>

namespace gmx::vphysics
{
	namespace
	{
		struct SoupSlots
		{
			int create = 0;
			int destroy = 0;
			int addTriangle = 0;
			int convert = 0;
		};

		/// Null, with the reason logged once, where this build's aren't known
		const SoupSlots* KnownSoupSlots()
		{
			static const std::optional<SoupSlots> known = []() -> std::optional<SoupSlots> {
				auto create = sites::PolysoupCreateSlot.Get();
				auto destroy = sites::PolysoupDestroySlot.Get();
				auto addTriangle = sites::PolysoupAddTriangleSlot.Get();
				auto convert = sites::ConvertPolysoupToCollideSlot.Get();
				for (const auto* slot : {&create, &destroy, &addTriangle, &convert})
				{
					if (!*slot)
					{
						Log::Error("level physics: {}", slot->error());
						return std::nullopt;
					}
				}
				return SoupSlots{*create, *destroy, *addTriangle, *convert};
			}();
			return known ? &*known : nullptr;
		}

		/// As vphysics keeps a point: float metres, y down
		std::array<double, 3> InMetres(const Vector3f& point)
		{
			constexpr float Metres = 0.0254f;
			const float x = Metres * point.x, y = Metres * point.y, z = Metres * point.z;
			return {x, -z, y};
		}
	}

	bool HasNoArea(const Vector3f& a, const Vector3f& b, const Vector3f& c)
	{
		const auto from = InMetres(a), second = InMetres(b), third = InMetres(c);
		const double p[3] = {third[0] - from[0], third[1] - from[1], third[2] - from[2]};
		const double q[3] = {second[0] - from[0], second[1] - from[1], second[2] - from[2]};
		const double x = p[1] * q[2] - p[2] * q[1];
		const double y = p[2] * q[0] - p[0] * q[2];
		const double z = p[0] * q[1] - p[1] * q[0];
		// a NaN is dropped too
		return !(y * y + x * x + z * z >= 1e-12);
	}

	Polysoup::Polysoup(void* collision) : collision_(collision)
	{
		if (const auto* slots = KnownSoupSlots())
			soup_ = Virtual<void* (*)(void*)>(collision_, slots->create)(collision_);
	}

	Polysoup::~Polysoup()
	{
		if (soup_)
			Virtual<void (*)(void*, void*)>(collision_, KnownSoupSlots()->destroy)(collision_, soup_);
	}

	void Polysoup::Add(const Vector3f& a, const Vector3f& b, const Vector3f& c)
	{
		if (!soup_ || HasNoArea(a, b, c))
			return;
		Virtual<void (*)(void*, void*, const Vector3f&, const Vector3f&, const Vector3f&, int)>(collision_, KnownSoupSlots()->addTriangle)(
			collision_, soup_, a, b, c, 0);
		++triangles_;
	}

	void* Polysoup::Collide() const
	{
		if (!triangles_)
			return nullptr;
		return Virtual<void* (*)(void*, void*, bool)>(collision_, KnownSoupSlots()->convert)(collision_, soup_, false);
	}
}

#include "gmx/world/land_bend.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::world
{
	math::Vector3d LandBend::Of(const math::Vector3d& point) const
	{
		const auto d = point - eye;
		const double near = std::clamp((math::Length(d) / height - 0.1) / 0.4, 0.0, 1.0), part = share * near * near * (3.0 - 2.0 * near);
		if (!(part > 0.0))
			return point;
		const double r = radius + height + d.z, around = d.x / radius, up = d.y / radius;
		const double halfAround = std::sin(around * 0.5), halfUp = std::sin(up * 0.5), over = std::cos(north + up);
		const math::Vector3d round{r * over * std::sin(around), r * (std::sin(up) + over * std::sin(north) * 2.0 * halfAround * halfAround),
			d.z - r * 2.0 * (halfUp * halfUp + over * std::cos(north) * halfAround * halfAround)};
		return eye + d + (round - d) * part;
	}

	partition::Bounds LandBend::Of(const partition::Bounds& bounds) const
	{
		const auto size = bounds.max - bounds.min;
		// a point at least every eighth of the way round a radian
		const auto steps = [&](double length) { return std::clamp(static_cast<int>(std::ceil(length / radius * 8.0)), 1, 64); };
		const int across = steps(size.x), along = steps(size.y);
		partition::Bounds out{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
		for (int j = 0; j <= along; ++j)
		{
			for (int i = 0; i <= across; ++i)
			{
				for (double z : {bounds.min.z, bounds.max.z})
				{
					const auto at = Of(math::Vector3d{bounds.min.x + size.x * i / across, bounds.min.y + size.y * j / along, z});
					for (std::size_t k = 0; k < 3; ++k)
					{
						out.min[k] = std::min(out.min[k], at[k]);
						out.max[k] = std::max(out.max[k], at[k]);
					}
				}
			}
		}
		// how far it bulges in between them, and what isn't bent near the eye
		const double step = std::hypot(size.x / across, size.y / along), more = step * step / radius * 0.25 + math::Length(size) * 0.01;
		for (std::size_t k = 0; k < 3; ++k)
		{
			out.min[k] -= more;
			out.max[k] += more;
		}
		return out;
	}
}

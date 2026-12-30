#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

namespace gmx::math
{
	/// The nearest half float, or the biggest one
	inline std::uint16_t ToHalf(float value)
	{
		const auto sign = static_cast<std::uint16_t>(std::bit_cast<std::uint32_t>(value) >> 16 & 0x8000u);
		const float size = std::abs(value);
		if (!(size < 65504.0f))
			return static_cast<std::uint16_t>(sign | 0x7BFFu);
		// under this they have no exponent
		if (size < 6.103515625e-5f)
			return static_cast<std::uint16_t>(sign | static_cast<std::uint16_t>(std::lround(size * 16777216.0f)));
		int exponent = 0;
		const auto digits = static_cast<int>(std::lround(std::frexp(size, &exponent) * 2048.0f));
		return static_cast<std::uint16_t>(sign | (((exponent + 13) << 10) + digits));
	}

	inline float FromHalf(std::uint16_t half)
	{
		const int exponent = half >> 10 & 31, digits = half & 1023;
		const float size = exponent ? std::ldexp(static_cast<float>(digits + 1024), exponent - 25) : std::ldexp(static_cast<float>(digits), -24);
		return half & 0x8000 ? -size : size;
	}
}

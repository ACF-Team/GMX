#pragma once

#include "recipe/roads.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>

/// Choices from the fuzzer's bytes. All 0 once they're used up
class Choices
{
public:
	Choices(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

	bool Done() const { return at_ >= size_; }

	int Below(int count)
	{
		int value = Byte();
		if (count > 256)
			value = value * 256 + Byte();
		return count > 0 ? value % count : 0;
	}

	bool OneIn(int count) { return Below(count) == 1; }

	double Between(double low, double high)
	{
		std::uint32_t bits = 0;
		for (int i = 0; i < 4; ++i)
			bits = bits * 256 + static_cast<std::uint32_t>(Byte());
		return low + (high - low) * (bits / 4294967295.0);
	}

	/// Mostly plain, now and then what nobody expects
	double Wild()
	{
		static const double odd[] = {0.0, -0.0, 1.0, -1.0, 0.5, 2.0, 1.5, 1e-300, 1e300, -1e300, 1e9, -1e9, 1e6, 255.0, 256.0, 65535.0, 65536.0, 2147483647.0,
			-2147483648.0, 4294967295.0, 4294967296.0, 9007199254740992.0, 1.0 / 1024.0, std::numeric_limits<double>::quiet_NaN(),
			std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
		switch (Below(6))
		{
		case 1: return odd[Below(static_cast<int>(std::size(odd)))];
		case 2: return Between(-3000.0, 3000.0);
		case 3:
		{
			std::uint8_t bytes[8];
			for (auto& byte : bytes)
				byte = static_cast<std::uint8_t>(Byte());
			double value;
			std::memcpy(&value, bytes, 8);
			return value;
		}
		default: return Below(12);
		}
	}

private:
	int Byte() { return at_ < size_ ? data_[at_++] : 0; }

	const std::uint8_t* data_;
	std::size_t size_, at_ = 0;
};

/// Roads that share points, bend back, stop dead and lie on each other
inline void AddRoads(Choices& choices, TestRoads& roads, bool wild)
{
	std::vector<DVector> spots;
	const double wide = choices.OneIn(4) ? 300.0 : 3000.0;
	for (int i = 0, count = 3 + choices.Below(8); i < count; ++i)
		spots.push_back(DVector(choices.Between(-wide, wide), choices.Between(-wide, wide), choices.OneIn(3) ? choices.Between(-300.0, 300.0) : 0.0));
	for (int i = 0, count = 1 + choices.Below(9); i < count; ++i)
	{
		std::vector<DVector> points;
		for (int j = 0, corners = 2 + choices.Below(6); j < corners; ++j)
		{
			DVector p = choices.OneIn(3) ? DVector(choices.Between(-wide, wide), choices.Between(-wide, wide), 0.0) : spots[choices.Below(static_cast<int>(spots.size()))];
			if (!points.empty() && choices.OneIn(8))
				p = points.back() + DVector(choices.Between(-2.0, 2.0), choices.Between(-2.0, 2.0), 0.0);
			if (wild && choices.OneIn(6))
				p[choices.Below(3)] = choices.Wild();
			points.push_back(p);
		}
		auto& settings = roads.Add(points, wild && choices.OneIn(5) ? choices.Wild() : choices.Between(100.0, 1600.0), choices.Below(4));
		for (const char* key : {"junctions.corner", "junctions.barecorner", "junctions.slope", "junctions.taper", "junctions.longesttaper"})
		{
			if (choices.OneIn(6))
				settings.recipeValues.emplace_back(key, choices.OneIn(3) ? choices.Wild() : choices.Between(0.0, 1200.0));
		}
	}
}

/// Everything made as one number. Stops the program when it isn't sound
inline double SumOf(const std::vector<curvegeometry::CurveJoins>& joins)
{
	double sum = 0.0;
	for (const auto& curve : joins)
	{
		for (const auto& surface : curve.surfaces)
		{
			for (const DVector& v : surface.vertices)
			{
				if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
					std::abort();
				sum = std::fmod(sum * 31.0 + std::fmod(v.x * 7.0 + v.y * 3.0 + v.z, 1e6), 1e12);
			}
			for (const auto i : surface.triangles)
			{
				if (i >= surface.vertices.size())
					std::abort();
				sum = std::fmod(sum * 17.0 + i, 1e12);
			}
		}
	}
	return sum;
}

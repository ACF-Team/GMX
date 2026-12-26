#pragma once

#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"

#include <cmath>

// IVP's own types as the shipped vphysics.dll lays them out, and the HL <-> IVP conversion

namespace gmx::vphysics
{
	/// IVP_U_Point: metres, IVP axes. hesse is padding here
	struct alignas(16) IvpPoint
	{
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;
		double hesse = 0.0;
	};
	static_assert(sizeof(IvpPoint) == 32);

	struct alignas(16) IvpQuaternion
	{
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;
		double w = 1.0;
	};
	static_assert(sizeof(IvpQuaternion) == 32);

	/// IVP_U_Matrix: three rotation rows, then the origin
	struct alignas(16) IvpMatrix
	{
		IvpPoint rows[3];
		IvpPoint origin;
	};
	static_assert(sizeof(IvpMatrix) == 128);

	/// Exact, unlike the game's float 0.0254 and 39.37. A float read through either path can be one ulp apart
	inline constexpr double MetresPerInch = 0.0254;
	inline constexpr double InchesPerMetre = 1.0 / 0.0254;

	/// IVP (x, y, z) = HL (x, -z, y)
	constexpr IvpPoint ToIvpPosition(const math::Vector3d& hl)
	{
		return {.x = hl.x * MetresPerInch, .y = -hl.z * MetresPerInch, .z = hl.y * MetresPerInch};
	}

	constexpr math::Vector3d ToHlPosition(const IvpPoint& ivp)
	{
		return {ivp.x * InchesPerMetre, ivp.z * InchesPerMetre, -ivp.y * InchesPerMetre};
	}

	/// Its axes and origin the game's way round
	inline math::Matrix3x4d ToHlMatrix(const IvpMatrix& ivp)
	{
		const IvpPoint* rows = ivp.rows;
		const auto origin = ToHlPosition(ivp.origin);
		math::Matrix3x4d hl;
		const double values[3][4] = {
			{rows[0].x, rows[0].z, -rows[0].y, origin.x},
			{rows[2].x, rows[2].z, -rows[2].y, origin.y},
			{-rows[1].x, -rows[1].z, rows[1].y, origin.z},
		};
		for (int row = 0; row < 3; ++row)
		{
			for (int column = 0; column < 4; ++column)
				hl.m[row][column] = values[row][column];
		}
		return hl;
	}

	/// Metres. The stock world ends inside it (16384 in)
	inline constexpr double FarIvpDistance = 16384.0 * MetresPerInch;

	/// An IVP position (three doubles) out past the stock world
	inline bool IsFarIvp(const double* position)
	{
		return std::abs(position[0]) > FarIvpDistance || std::abs(position[1]) > FarIvpDistance ||
			std::abs(position[2]) > FarIvpDistance;
	}
}

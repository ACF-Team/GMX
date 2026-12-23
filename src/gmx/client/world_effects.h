#pragma once

#include "gmx/math/vector.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

// What's put on a level's surfaces: decals, shadows, flashlights and dynamic lights

namespace gmx::client
{
	struct WorldDecal
	{
		/// A decal index's material, by name
		std::string name;
		/// A player's spray: its own material, and the data its proxy binds with
		void* material = nullptr;
		void* proxy = nullptr;
		math::Vector3d position;
		/// Which way its texture's s runs, if the caller says
		std::optional<math::Vector3d> sAxis;
		/// 0xAARRGGBB
		std::uint32_t color = 0xffffffff;
	};

	/// A shadow or flashlight IShadowMgr has
	struct WorldShadow
	{
		void* material = nullptr;
		void* proxy = nullptr;
		bool flashlight = false;
		bool enabled = true;
		/// Goes up each time it's projected again
		std::uint64_t projections = 0;
		/// The client's frame when it was last projected: what the engine keeps for it is relative to that
		math::Vector3d frame;
		/// A flashlight's world to texture matrix as projected, rows
		std::array<float, 16> worldToTexture{};
	};

	/// ShadowInfo_t, as IShadowMgr::GetInfo gives it
	struct ShadowInfo
	{
		/// Rows: world to shadow space, x and y 0 to 1 across it, z the distance along its direction
		float worldToShadow[4][4];
		float falloffOffset;
		float maxDist;
		/// 0 to 255
		float falloffAmount;
		float texOrigin[2];
		float texSize[2];
		std::uint8_t falloffBias;
	};

	/// A dlight_t that lights the world
	struct WorldLight
	{
		math::Vector3d origin;
		double radius = 0.0;
		/// Linear
		math::Vector3f color;
		/// A spotlight's, with outerAngle above 0
		math::Vector3f direction;
		float innerAngle = 0.0f;
		float outerAngle = 0.0f;
		float minLight = 0.0f;
	};
}

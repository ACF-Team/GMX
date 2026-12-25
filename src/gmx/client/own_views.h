#pragma once

#include "gmx/lua/lua_api.h"
#include "gmx/math/vector.h"
#include "gmx/patching/patch.h"

#include <cstddef>
#include <expected>
#include <optional>
#include <string>

// 3D views Lua opens far from the client's frame: a gauge or a model panel around the world's origin while the player
// is far out, a camera somewhere else. Floats from the frame are coarse there. Such a view has an origin of its own,
// and what Lua draws in it goes in from that one. An entity is moved there while it's drawn

namespace gmx::client
{
	struct ClientBinary;

	/// How far from the frame a view's eye is when the view gets an origin of its own
	inline constexpr double OwnViewDistance = 16384.0;

	/// Where positions in a view with its eye there are measured from
	math::Vector3d ViewOrigin(const math::Vector3d& eye, const math::Vector3d& frame);

	/// Where positions drawn now are measured from: the current view's own origin, or the frame
	math::Vector3d DrawingOrigin(const math::Vector3d& frame);

	/// The frame has rendered: no view stays open
	void ForgetOwnViews();

	/// cam.Start, IMesh:Draw, Entity:DrawModel, the particle draws, and what makes client entities
	std::expected<void, std::string> InstallOwnViews(const lua::Api& api, lua::lua_State* L, const ClientBinary& binary);
}

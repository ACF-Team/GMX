#pragma once

#include "gmx/lua/lua_api.h"
#include "gmx/math/vector.h"

#include <expected>
#include <string>

// What Lua places in the world that the engine keeps relative to the frame and that isn't an entity: a
// ProjectedTexture, a DynamicLight, an IGModAudioChannel (sound.PlayURL, sound.PlayFile). One placed once and left
// would stay behind when the frame moves, so GMX remembers each one's world position. A DynamicLight moves with the
// frame. A ProjectedTexture is placed again after a frame has rendered, once the frame has moved or the player has
// moved far enough. A DynamicLight's pos also goes in from the frame, as Lua's positions do.
// An audio channel is BASS's, which pans it by where it is from the listener, and the listener is the view, in the
// frame: its position goes in from the frame, comes back out in world space, and it's placed again as the frame moves

namespace gmx::client
{
	/// Wraps every one that exists. Ones that don't are listed in the error, and the rest are still wrapped
	std::expected<void, std::string> InstallWorldObjects(const lua::Api& api, lua::lua_State* L);

	/// As the frame moves to frame
	void ShiftLights(const math::Vector3d& frame);

	/// Once the frame has moved: every audio channel Lua placed goes back where it was in the world
	void PlaceAudioChannels(lua::lua_State* L);

	/// Once a frame has rendered. player is in world space
	void PlaceProjectedTextures(lua::lua_State* L, const math::Vector3d& frame, const math::Vector3d& player);
}

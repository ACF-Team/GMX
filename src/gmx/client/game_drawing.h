#pragma once

#include <expected>
#include <string>

// The game as the program a GMX level is drawn in (client/draw_host.h): the level after each of the engine's world
// lists, in the client's frame

namespace gmx::client
{
	std::expected<void, std::string> InstallGameDrawing();

	/// Main thread, once a frame
	void UpdateGameDrawing();
}

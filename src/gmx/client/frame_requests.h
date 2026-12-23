#pragma once

// Requests from outside the game, as files beside gmx.dll that are deleted once read. gmx_profile.request starts the
// profile (client/frame_profile.h) for as many seconds as it holds, 10 when it's empty, and the words after them are its
// skips. gmx_command.request's lines go into the console's command buffer, for test runs

namespace gmx::client
{
	/// Main thread, once a frame
	void ReadFrameRequests();
}

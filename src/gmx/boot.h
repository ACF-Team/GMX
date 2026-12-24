#pragma once

#include <string>

namespace gmx
{
	/// How many patches applied and failed so far
	struct BootStatus
	{
		int applied = 0;
		int failed = 0;
		/// "client.dll 9, engine.dll 5"
		std::string where;
		/// Some of those were built after GMX
		bool gameNewer = false;
	};

	/// Sets up logging and starts patching modules as they load
	void Boot();

	BootStatus CurrentBootStatus();
}

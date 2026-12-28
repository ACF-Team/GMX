#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// To find who hears something, the engine asks the game for every player's ears. For players in seats that's most of
// the work, and what's played outside the map goes to everyone whatever the answer

namespace gmx::engine
{
	/// Asking for a player's ears refreshes their seat's bone cache. Once a server frame is enough for that
	class EarChecks
	{
	public:
		void BeginFrame()
		{
			inFrame_ = true;
			checked_ = false;
		}

		void EndFrame() { inFrame_ = false; }

		/// Everyone hears it. check: the engine's own search
		template <class Check>
		void Everyone(std::uint32_t* players, std::size_t words, Check check)
		{
			if (!players)
				return check();
			if (!inFrame_ || !checked_)
				check();
			checked_ = true;
			std::memset(players, 0xFF, words * sizeof(*players));
		}

	private:
		bool inFrame_ = false;
		bool checked_ = false;
	};
}

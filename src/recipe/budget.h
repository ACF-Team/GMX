#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>

namespace gmx::recipe
{
	/// What a recipe can use while it runs. Steps ask it as they go, from any thread
	class Budget
	{
	public:
		/// threads: how many a step can use, 0 for one a core
		explicit Budget(std::int64_t bytes, unsigned threads = 0) : most_(bytes), threads_(threads ? threads : std::max(1u, std::thread::hardware_concurrency())) {}

		unsigned Threads() const { return threads_; }

		/// More memory held for the rest of the run. False when that's over, and everything stops
		bool Take(std::uint64_t bytes)
		{
			if (bytes > static_cast<std::uint64_t>(most_) || (held_ += static_cast<std::int64_t>(bytes)) + making_ > most_)
				full_ = true;
			taken_ += bytes;
			return !full_;
		}

		/// Memory held already that's used again
		void Reuse(std::uint64_t bytes) { taken_ += bytes; }

		/// What Take took is let go
		void Give(std::uint64_t bytes) { held_ -= static_cast<std::int64_t>(bytes); }

		/// Whether enough was used since the last time to look for what's done with
		bool Sweep()
		{
			if (taken_ < static_cast<std::uint64_t>(most_) / 8)
				return false;
			taken_ = 0;
			return true;
		}

		/// Memory for what one step is making, let go when the next step starts
		bool TakeForStep(std::uint64_t bytes)
		{
			if (bytes > static_cast<std::uint64_t>(most_) || (making_ += static_cast<std::int64_t>(bytes)) + held_ > most_)
				full_ = true;
			return !full_;
		}

		std::uint64_t Most() const { return static_cast<std::uint64_t>(most_); }

		void StartStep() { making_ = 0; }

		/// Time's up
		void Stop() { late_ = true; }

		bool Stopped() const { return full_.load(std::memory_order_relaxed) || late_.load(std::memory_order_relaxed); }
		const char* Why() const { return full_ ? "out of memory" : "took too long"; }

	private:
		std::int64_t most_;
		unsigned threads_;
		std::atomic<std::int64_t> held_{0};
		std::atomic<std::int64_t> making_{0};
		std::atomic<std::uint64_t> taken_{0};
		std::atomic<bool> full_{false};
		std::atomic<bool> late_{false};
	};
}

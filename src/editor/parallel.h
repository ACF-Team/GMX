#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>

namespace gmx::editor
{
	namespace detail
	{
		/// Calls work here and on up to so many other threads, and comes back once all are out of it
		void OnThreads(std::size_t others, void (*work)(void*), void* data);
	}

	/// fn(i) for each i under count, on every core. Throws what the first fn to fail threw, once all have stopped
	template <class Fn>
	void Parallel(std::size_t count, Fn&& fn)
	{
		if (!count)
			return;
		const auto threads = std::min<std::size_t>(std::max(1u, std::thread::hardware_concurrency()), count);
		std::atomic<std::size_t> next = 0;
		std::exception_ptr failed;
		std::mutex mutex;
		auto work = [&] {
			try
			{
				for (std::size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < count;)
					fn(i);
			}
			catch (...)
			{
				std::scoped_lock lock(mutex);
				if (!failed)
					failed = std::current_exception();
				next = count;
			}
		};
		detail::OnThreads(threads - 1, [](void* data) { (*static_cast<decltype(work)*>(data))(); }, &work);
		if (failed)
			std::rethrow_exception(failed);
	}
}

#include "editor/parallel.h"

#include <condition_variable>
#include <deque>
#include <stop_token>
#include <vector>

namespace gmx::editor
{
	namespace
	{
		/// Threads that wait for something to do: starting them each time takes longer than most of it
		class Pool
		{
		public:
			void Run(std::size_t others, void (*work)(void*), void* data)
			{
				Job job{work, data, others};
				if (others)
				{
					std::scoped_lock lock(mutex_);
					while (threads_.size() < others)
						threads_.emplace_back([this](std::stop_token stop) { Work(stop); });
					jobs_.push_back(&job);
				}
				for (std::size_t i = 0; i < others; ++i)
					wake_.notify_one();
				work(data);
				if (!others)
					return;
				// those that never got to it aren't waited for
				std::unique_lock lock(mutex_);
				std::erase(jobs_, &job);
				done_.wait(lock, [&] { return job.inside == 0; });
			}

		private:
			struct Job
			{
				void (*work)(void*);
				void* data;
				std::size_t wanted;
				std::size_t inside = 0;
			};

			void Work(std::stop_token stop)
			{
				std::unique_lock lock(mutex_);
				while (wake_.wait(lock, stop, [this] { return !jobs_.empty(); }))
				{
					auto& job = *jobs_.front();
					++job.inside;
					if (--job.wanted == 0)
						jobs_.pop_front();
					lock.unlock();
					job.work(job.data);
					lock.lock();
					if (--job.inside == 0)
						done_.notify_all();
				}
			}

			std::mutex mutex_;
			std::condition_variable_any wake_;
			std::condition_variable done_;
			std::deque<Job*> jobs_;
			std::vector<std::jthread> threads_;
		};
	}

	void detail::OnThreads(std::size_t others, void (*work)(void*), void* data)
	{
		static Pool pool;
		pool.Run(others, work, data);
	}
}

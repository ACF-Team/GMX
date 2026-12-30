#include "gmx/vphysics/collide_maker.h"

#include "gmx/platform/process.h"

#include <algorithm>
#include <charconv>
#include <string>
#include <utility>
#include <xmmintrin.h>

namespace gmx::vphysics
{
	namespace
	{
		constexpr std::size_t MostWorkers = 64;

#if defined(_WIN32)
		constexpr std::size_t DefaultWorkers = 1;
#else
		// vphysics_srv.so isn't known to make them on several threads
		constexpr std::size_t DefaultWorkers = 0;
#endif
	}

	std::size_t CollisionThreads(const std::optional<std::string>& value)
	{
		if constexpr (DefaultWorkers == 0)
			return 0;
		int count = -1;
		if (value)
		{
			const auto* end = value->data() + value->size();
			auto [at, error] = std::from_chars(value->data(), end, count);
			if (error != std::errc() || at != end || count < 0)
				count = -1;
		}
		return count < 0 ? DefaultWorkers : std::min(static_cast<std::size_t>(count), MostWorkers);
	}

	std::size_t CollideMaker::KeyHash::operator()(const CollideKey& key) const
	{
		std::uint64_t hash = reinterpret_cast<std::uintptr_t>(key.level.get()) ^ static_cast<std::uint64_t>(key.kind);
		for (auto part : key.which)
		{
			hash = (hash ^ static_cast<std::uint64_t>(part)) * 0x9E3779B97F4A7C15ull;
			hash ^= hash >> 32;
		}
		return static_cast<std::size_t>(hash);
	}

	CollideMaker::Collide::~Collide()
	{
		maker_.Retire(*this);
	}

	CollideMaker::CollideMaker(Host host, std::size_t workers) : host_(std::move(host))
	{
		// a worker rounds as this thread does
		constexpr unsigned Flags = 0x3f;
		const unsigned floatControl = _mm_getcsr() & ~Flags;
		for (std::size_t i = 0; i < workers; ++i)
			workers_.push_back(std::make_unique<Worker>());
		for (std::size_t i = 0; i < workers; ++i)
		{
			workers_[i]->thread = std::jthread([this, i, floatControl](std::stop_token stop) { Run(stop, i, floatControl); });
			platform::SetThreadBackground(workers_[i]->thread, true);
		}
	}

	CollideMaker::~CollideMaker()
	{
		for (std::size_t side = 0; side < Sides; ++side)
			Want(side, {});
		workers_.clear();
		FreeUnused();
	}

	CollideMaker::Handle CollideMaker::Get(Make make)
	{
		return Handle(new Collide(*this, std::move(make)));
	}

	CollideMaker::Handle CollideMaker::Keep(void* collide)
	{
		auto handle = Get({});
		handle->collide_ = collide;
		handle->stage_ = Collide::Stage::Made;
		return handle;
	}

	CollideMaker::Handle CollideMaker::Get(const CollideKey& key, Make make)
	{
		{
			std::scoped_lock lock(keysMutex_);
			if (auto found = keys_.find(key); found != keys_.end())
			{
				if (auto handle = found->second.lock())
					return handle;
			}
		}
		auto handle = Get(std::move(make));
		handle->key_ = key;
		std::scoped_lock lock(keysMutex_);
		keys_[key] = handle;
		return handle;
	}

	void CollideMaker::Want(std::size_t side, std::vector<Handle> order)
	{
		if (workers_.empty())
			return;
		{
			std::scoped_lock lock(mutex_);
			wanted_[side].swap(order);
		}
		wake_.notify_all();
	}

	void CollideMaker::MakeNow(Collide& collide)
	{
		// what it's made of is let go before anyone hears it's done
		auto make = std::exchange(collide.make_, {});
		if (make)
			collide.collide_ = make(collide.cost_);
	}

	void CollideMaker::Need(const Handle& collide)
	{
		if (collide->Made())
			return;
		const auto started = std::chrono::steady_clock::now();
		std::unique_lock lock(mutex_);
		if (collide->stage_ == Collide::Stage::Waiting)
		{
			collide->stage_ = Collide::Stage::Making;
			lock.unlock();
			MakeNow(*collide);
			lock.lock();
			collide->stage_ = Collide::Stage::Made;
			++counts_.here;
			counts_.hereTime += std::chrono::steady_clock::now() - started;
			return;
		}
		if (collide->stage_ != Collide::Stage::Making)
			return;
		// a busy CPU can keep a background thread waiting for long
		std::jthread* thread = nullptr;
		for (auto& worker : workers_)
		{
			if (worker->making == collide.get())
				thread = &worker->thread;
		}
		if (thread)
			platform::SetThreadBackground(*thread, false);
		done_.wait(lock, [&] { return collide->stage_ == Collide::Stage::Made; });
		if (thread)
			platform::SetThreadBackground(*thread, true);
		++counts_.waits;
		counts_.waitTime += std::chrono::steady_clock::now() - started;
	}

	void CollideMaker::Cancel(std::size_t side)
	{
		Want(side, {});
		std::unique_lock lock(mutex_);
		for (auto& worker : workers_)
		{
			if (!worker->making)
				continue;
			platform::SetThreadBackground(worker->thread, false);
			done_.wait(lock, [&, number = worker->number] { return !worker->making || worker->number != number; });
			platform::SetThreadBackground(worker->thread, true);
		}
	}

	CollideMaker::Handle CollideMaker::Next()
	{
		for (std::size_t tried = 0; tried < Sides; ++tried)
		{
			auto& wanted = wanted_[turn_];
			turn_ = (turn_ + 1) % Sides;
			while (!wanted.empty())
			{
				auto next = std::move(wanted.back());
				wanted.pop_back();
				if (next->stage_ == Collide::Stage::Waiting)
					return next;
			}
		}
		return nullptr;
	}

	void CollideMaker::Run(std::stop_token stop, std::size_t index, unsigned floatControl)
	{
		_mm_setcsr(floatControl);
		auto& worker = *workers_[index];
		std::unique_lock lock(mutex_);
		while (!stop.stop_requested())
		{
			auto collide = Next();
			if (!collide)
			{
				wake_.wait(lock, stop, [&] { return std::ranges::any_of(wanted_, [](const auto& wanted) { return !wanted.empty(); }); });
				continue;
			}
			collide->stage_ = Collide::Stage::Making;
			worker.making = collide.get();
			lock.unlock();
			MakeNow(*collide);
			lock.lock();
			collide->stage_ = Collide::Stage::Made;
			++counts_.byWorkers;
			lock.unlock();
			done_.notify_all();
			collide.reset();
			lock.lock();
			worker.making = nullptr;
			++worker.number;
			done_.notify_all();
		}
	}

	void CollideMaker::Retire(Collide& collide)
	{
		decltype(keys_)::node_type gone;
		std::scoped_lock lock(keysMutex_);
		if (collide.collide_)
			retired_.push_back(collide.collide_);
		if (!collide.key_)
			return;
		// another can have been made for the key since
		if (auto found = keys_.find(*collide.key_); found != keys_.end() && found->second.expired())
			gone = keys_.extract(found);
	}

	void CollideMaker::FreeUnused()
	{
		std::vector<void*> retired;
		{
			std::scoped_lock lock(keysMutex_);
			retired.swap(retired_);
		}
		if (retired.empty())
			return;
		std::erase_if(retired, [&](void* collide) {
			if (host_.used(collide))
				return false;
			host_.destroy(collide);
			return true;
		});
		std::scoped_lock lock(keysMutex_);
		retired_.insert(retired_.end(), retired.begin(), retired.end());
	}

	CollideMaker::Counts CollideMaker::TakeCounts()
	{
		std::scoped_lock lock(mutex_);
		return std::exchange(counts_, {});
	}
}

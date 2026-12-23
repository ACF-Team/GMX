#include "recipe/list.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

namespace gmx::recipe
{
	namespace
	{
		constexpr std::size_t MostLists = 200000;
		constexpr std::uint64_t MostRecords = 0x7FFFFFFF;
		constexpr std::size_t Page = 65536;
#ifdef GMX_RECIPE_GUARDED
		constexpr bool Guarded = true;
#else
		constexpr bool Guarded = false;
#endif
		/// Lists over this many bytes grow where they are
		constexpr std::size_t Big = std::size_t{1} << 20;

		// Addresses with no memory behind them, and memory for the first of them
		void* Reserve(std::size_t bytes)
		{
#ifdef _WIN32
			return VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
#else
			void* start = mmap(nullptr, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
			return start == MAP_FAILED ? nullptr : start;
#endif
		}

		bool Commit(std::uint8_t* start, std::size_t from, std::size_t to)
		{
#ifdef _WIN32
			return VirtualAlloc(start + from, to - from, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
			return mprotect(start + from, to - from, PROT_READ | PROT_WRITE) == 0;
#endif
		}

		void Release(void* start, [[maybe_unused]] std::size_t bytes)
		{
#ifdef _WIN32
			VirtualFree(start, 0, MEM_RELEASE);
#else
			munmap(start, bytes);
#endif
		}

		std::size_t Pages(std::size_t bytes) { return (bytes + Page - 1) / Page * Page; }
	}

	Lists::~Lists()
	{
		for (void* block : blocks_)
			std::free(block);
		for (const auto& [start, bytes] : reserved_)
			Release(start, bytes);
	}

	List* Lists::Make(std::uint32_t stride)
	{
		if (stride == 0)
			return nullptr;
		if (!gone_.empty())
		{
			Held* again = gone_.back();
			again->stride = stride;
			if (!Need(*again, 16))
				return nullptr;
			gone_.pop_back();
			return again;
		}
		if (lists_.size() >= MostLists)
			return nullptr;
		auto list = std::make_unique<Held>();
		list->stride = stride;
		if (!Need(*list, 16))
			return nullptr;
		lists_.push_back(std::move(list));
		return lists_.back().get();
	}

	bool Lists::Need(List& which, std::uint64_t count)
	{
		// every one of them comes from Make
		Held& list = static_cast<Held&>(which);
		if (count <= list.room)
			return true;
		const std::uint64_t record = list.stride * sizeof(double);
		const std::uint64_t room = std::max<std::uint64_t>(count, list.room * 2ull + 64);
		if (count > MostRecords)
			return budget_.Take(~std::uint64_t{0});

		if (list.start || (!Guarded && room * record > Big))
		{
			// an eighth more each time, in whole pages
			// as many addresses for each: what one leaves, any other can have
			const std::uint64_t most = Pages(static_cast<std::size_t>(budget_.Most()));
			const std::uint64_t wanted = Pages(static_cast<std::size_t>(std::max(count, count + list.room / 8) * record));
			if (Pages(static_cast<std::size_t>(count * record)) > most)
				return budget_.Take(~std::uint64_t{0});
			if (!list.start && !left_.empty())
			{
				const auto biggest = std::max_element(left_.begin(), left_.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
				list.start = biggest->first;
				list.held = biggest->second;
				left_.erase(biggest);
				budget_.Reuse(list.held);
			}
			const std::uint64_t bytes = std::max<std::uint64_t>(list.held, std::min(wanted, most));
			if (!budget_.Take(bytes - list.held))
				return false;
			if (!list.start)
			{
				list.start = static_cast<std::uint8_t*>(Reserve(static_cast<std::size_t>(most)));
				if (!list.start)
					return budget_.Take(~std::uint64_t{0});
				reserved_.push_back({list.start, static_cast<std::size_t>(most)});
			}
			if (bytes > list.held && !Commit(list.start, list.held, static_cast<std::size_t>(bytes)))
				return budget_.Take(~std::uint64_t{0});
			list.held = static_cast<std::size_t>(bytes);
			auto* data = reinterpret_cast<double*>(list.start);
			if (list.data != data && list.count)
				std::memcpy(data, list.data, static_cast<std::size_t>(list.count * record));
			list.data = data;
			list.room = static_cast<std::uint32_t>(std::min<std::uint64_t>(bytes / record, MostRecords));
			return true;
		}

		// sizes others can use after it
		const std::size_t bytes = Guarded ? static_cast<std::size_t>(room * record) : std::bit_ceil(static_cast<std::size_t>(room * record));
		double* data = BlockOf(bytes);
		if (!data)
			return false;
		list.blocks.push_back({data, bytes});
		if (list.count)
			std::memcpy(data, list.data, static_cast<std::size_t>(list.count * record));
		list.data = data;
		list.room = static_cast<std::uint32_t>(bytes / record);
		return true;
	}

	void Lists::Drop(List& which)
	{
		Held& list = static_cast<Held&>(which);
		if (list.start)
			left_.push_back({list.start, list.held});
		for (const auto& [block, bytes] : list.blocks)
			leftBlocks_[bytes].push_back(block);
		list = Held();
		gone_.push_back(&list);
	}

	double* Lists::BlockOf(std::size_t bytes)
	{
		if (const auto it = leftBlocks_.find(bytes); it != leftBlocks_.end() && !it->second.empty())
		{
			double* block = it->second.back();
			it->second.pop_back();
			budget_.Reuse(bytes);
			return block;
		}
		if (!budget_.Take(bytes))
			return nullptr;
		double* block = NewBlock(bytes);
		if (!block)
			budget_.Take(~std::uint64_t{0});
		return block;
	}

	double* Lists::NewBlock(std::size_t bytes)
	{
		if constexpr (Guarded)
		{
			// for fuzzing: it ends where nothing can be touched
			const std::size_t whole = Pages(bytes);
			auto* start = static_cast<std::uint8_t*>(Reserve(whole + Page));
			if (!start)
				return nullptr;
			reserved_.push_back({start, whole + Page});
			return Commit(start, 0, whole) ? reinterpret_cast<double*>(start + whole - bytes) : nullptr;
		}
		else
		{
			void* block = std::calloc(1, bytes);
			if (block)
				blocks_.push_back(block);
			return static_cast<double*>(block);
		}
	}

	double* Lists::Add(List& list)
	{
		if (!Need(list, list.count + 1ull))
			return nullptr;
		return list.At(list.count++);
	}
}

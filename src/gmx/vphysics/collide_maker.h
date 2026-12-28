#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

// Makes the map's collides on worker threads, the nearest first, for the server and the client of a game. What both
// want is made once and kept while either has it. The main thread frees them, once no object is made from them

namespace gmx::vphysics
{
	/// -1, the default, leaves it to GMX. 0 makes everything on the main thread, 1 and up is that many workers
	inline constexpr std::string_view CollisionThreadsOption = "-gmx_collision_threads";

	/// How many workers the option's value asks for
	std::size_t CollisionThreads(const std::optional<std::string>& value);

	/// What a collide is made of
	struct CollideKey
	{
		enum class Kind : std::int64_t
		{
			Ground,
			Mesh,
			Sweep
		};

		/// Kept while the collide is
		std::shared_ptr<const void> level;
		Kind kind = Kind::Ground;
		/// Which of them: a ground chunk, a tile's first mesh with its surface and square, or a sweep cell with its surface and
		/// its square's size and place
		std::array<std::int64_t, 5> which{};

		bool operator==(const CollideKey&) const = default;
	};

	/// Everything but the workers' own is the main thread's
	class CollideMaker
	{
	public:
		/// Makes a collide, null for nothing. Any thread. cost: about how many triangles it holds
		using Make = std::function<void*(std::size_t& cost)>;

		/// vphysics', or a test's
		struct Host
		{
			/// Whether an object is made from a collide
			std::function<bool(void* collide)> used;
			std::function<void(void* collide)> destroy;
		};

		class Collide
		{
		public:
			~Collide();
			Collide(const Collide&) = delete;
			Collide& operator=(const Collide&) = delete;

			bool Made() const { return stage_.load(std::memory_order_acquire) == Stage::Made; }
			/// Once it's made
			void* Get() const { return collide_; }
			std::size_t Cost() const { return cost_; }

		private:
			friend class CollideMaker;
			enum class Stage
			{
				Waiting,
				Making,
				Made
			};
			Collide(CollideMaker& maker, Make make) : maker_(maker), make_(std::move(make)) {}

			CollideMaker& maker_;
			Make make_;
			std::optional<CollideKey> key_;
			/// Changed under the maker's lock
			std::atomic<Stage> stage_ = Stage::Waiting;
			void* collide_ = nullptr;
			std::size_t cost_ = 0;
		};
		using Handle = std::shared_ptr<Collide>;

		struct Counts
		{
			std::size_t byWorkers = 0;
			/// On the main thread, as something needed them at once
			std::size_t here = 0;
			std::size_t waits = 0;
			std::chrono::steady_clock::duration hereTime{};
			std::chrono::steady_clock::duration waitTime{};
		};

		static constexpr std::size_t Sides = 2;

		CollideMaker(Host host, std::size_t workers);
		/// Finishes what's being made. Every handle has to be gone
		~CollideMaker();
		CollideMaker(const CollideMaker&) = delete;
		CollideMaker& operator=(const CollideMaker&) = delete;

		bool HasWorkers() const { return !workers_.empty(); }
		/// A key's collide where someone has it, else a new one. A new one waits to be wanted or needed
		Handle Get(const CollideKey& key, Make make);
		Handle Get(Make make);
		/// One that's made already
		Handle Keep(void* collide);
		/// What a side wants made, the next at the back. What it wanted before isn't
		void Want(std::size_t side, std::vector<Handle> order);
		/// Has it made by the time it's back, here if no worker is at it
		void Need(const Handle& collide);
		/// Nothing of a side's is wanted, and what was being made is done and let go by its worker
		void Cancel(std::size_t side);
		/// Destroys the collides nobody has a handle to and no object is made from
		void FreeUnused();
		/// Since the last time
		Counts TakeCounts();

	private:
		struct Worker
		{
			std::jthread thread;
			/// What it's at, and how many it was at before
			const Collide* making = nullptr;
			std::uint64_t number = 0;
		};
		struct KeyHash
		{
			std::size_t operator()(const CollideKey& key) const;
		};

		void Run(std::stop_token stop, std::size_t index, unsigned floatControl);
		Handle Next();
		static void MakeNow(Collide& collide);
		void Retire(Collide& collide);

		Host host_;
		std::mutex mutex_;
		std::condition_variable_any wake_;
		std::condition_variable done_;
		std::array<std::vector<Handle>, Sides> wanted_;
		std::size_t turn_ = 0;
		Counts counts_;

		/// Taken with mutex_ held or not, never before it
		std::mutex keysMutex_;
		std::unordered_map<CollideKey, std::weak_ptr<Collide>, KeyHash> keys_;
		std::vector<void*> retired_;

		std::vector<std::unique_ptr<Worker>> workers_;
	};
}

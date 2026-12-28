#include "gmx/vphysics/hit_solver_patch.h"

#include "gmx/hooking/detour.h"
#include "gmx/vphysics/event_list.h"
#include "gmx/vphysics/event_list_patch.h"
#include "gmx/vphysics/hit_solver_math.h"
#include "gmx/vphysics/hit_solver_sites.h"
#if !defined(_WIN32)
#include "gmx/hooking/linux/keep_registers.h"
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace gmx::vphysics
{
	using namespace hit_solver;

	namespace
	{
		using event_list::List;
		using event_list::None;

		/// IVP_Mindist_Event_Solver
		struct PairSolver
		{
			std::byte unused0[0x18];
			/// How fast the pair can get closer
			double speed;
			std::byte* pair;
			std::byte* environment;
			double now;
			double end;
			/// What the hit is, 0 for none
			int type;
			int unused44;
			double hit;
		};
		static_assert(offsetof(PairSolver, speed) == 0x18 && offsetof(PairSolver, now) == 0x30 && offsetof(PairSolver, type) == 0x40 && offsetof(PairSolver, hit) == 0x48);

		// IVP_Mindist
		constexpr std::ptrdiff_t PairEvent = 0x08;
		constexpr std::ptrdiff_t PairFlags = 0x20;
		constexpr std::ptrdiff_t PairObject = 0x48;
		constexpr std::ptrdiff_t PairFeature = 0x5A;
		constexpr std::ptrdiff_t PairSideSize = 56;
		constexpr std::ptrdiff_t PairLength = 0xA8;
		// IVP_Environment and IVP_Time_Manager
		constexpr std::ptrdiff_t EnvironmentTimeManager = 0x08;
		constexpr std::ptrdiff_t TimeManagerManager = 0x08;
		constexpr std::ptrdiff_t TimeManagerList = 0x10;
		constexpr std::ptrdiff_t TimeManagerLast = 0x20;
		constexpr std::ptrdiff_t TimeManagerBase = 0x28;
		// IVP_Real_Object and IVP_Core
		constexpr std::ptrdiff_t ObjectCore = 0xE8;
		constexpr std::ptrdiff_t CoreRadius = 0x80;
		constexpr std::ptrdiff_t CoreSpeed = 0x1DC;
		constexpr std::ptrdiff_t CoreTurning = 0x254;
		// IVP_U_Matrix_Cache: its object, pointers to an object's matrices at the moments every solve looks at, and room for them
		constexpr std::ptrdiff_t CacheMatrices = 0x20;
		constexpr std::ptrdiff_t CacheRoom = 0xD0;

		template <class T>
		void Write(void* base, std::ptrdiff_t offset, const T& value)
		{
			std::memcpy(static_cast<std::byte*>(base) + offset, &value, sizeof value);
		}

		struct State
		{
			std::vector<Detour> detours;
			EventListSites lists;
			HitSolverSites sites;
		};

		std::optional<State>& Installed()
		{
			static std::optional<State> state;
			return state;
		}

		/// What's in Installed. The hooks run too often to go through its static
		State* active = nullptr;

		// ---- movers

		/// Movers kept until what they're made of changes: every piece of an object asks for the same one. Two in each place, so
		/// a pair's two are there together
		struct KeptMover
		{
			alignas(32) std::byte core[160]{};
			std::byte own[24]{};
			const std::byte* object = nullptr;
			Mover mover;
		};
		KeptMover keptMovers[256][2];

		const Mover& MoverOf(const std::byte* object, const std::byte* other)
		{
			auto& places = keptMovers[(reinterpret_cast<std::uintptr_t>(object) >> 4) * 0x9E3779B97F4A7C15ull >> 56];
			auto& kept = places[0].object == object ? places[0] : places[1].object == object ? places[1] : places[places[0].object == other];
			const auto* core = Read<const std::byte*>(object, ObjectCore) + 0x150;
			// its place to its time and scale
			alignas(32) std::byte now[160]{};
			std::memcpy(now, core, 0x8C);
			std::byte own[24]{};
			std::memcpy(own, object + 0x60, 12);
			Write(own, 12, Read<std::uint32_t>(object, 0x78) & 0x800);
			Write(own, 16, Read<const void*>(object, 0x58));
			auto changed = _mm256_setzero_si256();
			for (std::ptrdiff_t i = 0; i < 160; i += 32)
				changed = _mm256_or_si256(changed, _mm256_xor_si256(Read<__m256i>(now, i), Read<__m256i>(kept.core, i)));
			if (kept.object == object && _mm256_testz_si256(changed, changed) && std::memcmp(own, kept.own, sizeof own) == 0 && !kept.mover.NeedsObject())
				return kept.mover;
			std::memcpy(kept.core, now, sizeof now);
			std::memcpy(kept.own, own, sizeof own);
			kept.object = object;
			kept.mover = Mover(object);
			return kept.mover;
		}

		// ---- what a pair's solves share

		/// Moments every solve of a pair looks at, by IVP's number for them. The first is now
		constexpr int Moments = 24;

		/// The pair being solved, counted up. 0 outside of one
		std::uint32_t pairNow = 0;
		std::uint32_t pairsEver = 0;
		PairSolver* pairSolver = nullptr;

		struct MomentPoses
		{
			const std::byte* cache = nullptr;
			const std::byte* object = nullptr;
			std::uint32_t pair = 0;
			std::uint32_t has = 0;
			Pose poses[Moments];
		};
		MomentPoses momentPoses[2];

		/// The half of a measure that's the same for solves in a row
		struct SharedHalves
		{
			double key[9]{};
			const std::byte* cacheA = nullptr;
			const std::byte* cacheB = nullptr;
			std::uint32_t pair = 0;
			std::uint32_t has = 0;
			__m256d halves[Moments];
		};
		template <class Measured>
		SharedHalves sharedHalves;

		template <class Measured>
		constexpr bool Shares = requires { &Measured::Key; };

		// ---- hits not worked out yet

		/// A hit between two moments. Narrowed down a round at a time, it ends at the same bits however many are done at once
		class Hit
		{
		public:
			template <class Measured>
			void Start(const Measured& measured, const Mover& a, const Mover& b, double at, double next, double before, double after, double limit)
			{
				static_assert(sizeof(Measured) <= sizeof measured_ && std::is_trivially_copyable_v<Measured>);
				new (measured_) Measured(measured);
				measure_ = [](const void* own, const Pose& poseA, const Pose& poseB) {
					return (*std::launder(static_cast<const Measured*>(own)))(poseA, poseB);
				};
				a_ = &a;
				b_ = &b;
				at_ = at;
				next_ = next;
				before_ = before;
				after_ = after;
				limit_ = limit;
				rounds_ = 0;
				done_ = false;
			}

			bool Done() const { return done_; }
			int Rounds() const { return rounds_; }
			double Width() const { return next_ - at_; }
			/// Nothing it can end at is outside these. IVP takes differences of times as floats, so a round can step over a bit
			double Earliest() const { return done_ ? time_ : std::min(at_, next_) - Slack(); }
			double Latest() const { return done_ ? time_ : std::max(at_, next_) + Slack(); }

			void Round()
			{
				const double part = AsFloat(next_ - at_) * (limit_ - before_) / (after_ - before_);
				double time = part + at_;
				if ((rounds_ & 3) == 3)
				{
					if (rounds_ > 64)
						return End(at_);
					time = (AsFloat(next_ - time) + AsFloat(Gcc ? -part : at_ - time)) * 0.375 + time;
				}
				Pose poseA, poseB;
				Mover::Both(*a_, *b_, time, poseA, poseB);
				const double now = measure_(measured_, poseA, poseB);
				const double off = std::abs(now - limit_);
				// with a NaN they go different ways, here and below
				if (Gcc ? 0.00000001 > off : !(off >= 0.00000001))
					return End(time);
				++rounds_;
				if (now >= limit_)
				{
					before_ = now;
					at_ = time;
				}
				else
				{
					after_ = now;
					next_ = time;
				}
			}
			double WorkOut()
			{
				while (!done_)
					Round();
				return time_;
			}

			const Mover& MoverA() const { return *a_; }
			const Mover& MoverB() const { return *b_; }
			void MoveTo(const Mover& a, const Mover& b)
			{
				a_ = &a;
				b_ = &b;
			}

		private:
			double Slack() const { return std::abs(next_ - at_) * 1e-5 + std::abs(at_) * 2e-15; }
			void End(double time)
			{
				time_ = time;
				done_ = true;
			}

			alignas(32) std::byte measured_[448];
			double (*measure_)(const void*, const Pose&, const Pose&);
			const Mover* a_;
			const Mover* b_;
			double at_, next_, before_, after_, limit_, time_;
			int rounds_;
			bool done_;
		};

		/// The pair's best hit so far, and the one being looked at. While it isn't worked out, the pair solver's own hit only
		/// stands for it, at the latest it can be
		Hit hits[2];
		int best = 0;
		bool isOpen = false;

		/// The best before the solves that go by its time (PaceAt, and which corner-face solves there are)
		Hit gate;
		enum class Gate
		{
			Unasked,
			None,
			Open,
		};
		Gate gateIs = Gate::Unasked;

		/// 1 over how fast an EdgeBesideCorner solve can change, had the best before it been at a time: calc_next_event_PK's own
		/// sum, which goes down as the time goes up
		double PaceAt(const double* solver, const std::byte* cacheA, const std::byte* cacheB, double time)
		{
			const auto* coreA = Read<const std::byte*>(Read<const std::byte*>(cacheA, 0), ObjectCore);
			const auto* coreB = Read<const std::byte*>(Read<const std::byte*>(cacheB, 0), ObjectCore);
			const float x = static_cast<float>(solver[First]), y = static_cast<float>(solver[First + 1]), z = static_cast<float>(solver[First + 2]);
			const double reach = Root(static_cast<double>((x * x + y * y) + z * z));
			const double straight = static_cast<double>(Read<float>(coreA, CoreSpeed)), around = reach * static_cast<double>(Read<float>(coreA, CoreRadius));
			const float speedB = Read<float>(coreB, CoreTurning) * Read<float>(coreB, CoreRadius) + Read<float>(coreB, CoreSpeed);
			const double apart = static_cast<double>(Read<float>(pairSolver->pair, PairLength)) - AsFloat(time - pairSolver->now) * pairSolver->speed;
			const double turning = static_cast<double>(Read<float>(coreB, CoreRadius) + Read<float>(coreA, CoreRadius));
			const double speed = Gcc ? (static_cast<double>(speedB) + straight) + around : static_cast<double>(speedB) + (straight + around);
			return 1.0 / (speed / (apart > 0.00000001 ? apart : 0.00000001) + turning);
		}

		HitSolverCounts counts;
		bool checkPaces = false;

		/// IVP_3D_Solver::find_first_t_for_value_max_dev: the first time from one to another that what's measured falls to limit.
		/// slot is the moment it starts at, known what it measures there
		template <class Measured>
		int Solve(const double* solver, double limit, double from, double to, int slot, std::byte* cacheA, std::byte* cacheB, const double* known, double* hit)
		{
			const Measured measured(solver);
			const auto* objectA = Read<const std::byte*>(cacheA, 0);
			const auto* objectB = Read<const std::byte*>(cacheB, 0);
			const Mover* moverA = nullptr;
			const Mover* moverB = nullptr;
			auto movers = [&] {
				if (moverA)
					return;
				moverA = &MoverOf(objectA, objectB);
				moverB = &MoverOf(objectB, objectA);
			};
			MomentPoses* kept[2] = {};
			SharedHalves* shared = nullptr;
			if (pairNow)
			{
				for (int side = 0; side < 2; ++side)
				{
					const auto* cache = side ? cacheB : cacheA;
					auto* poses = momentPoses[0].cache == cache ? &momentPoses[0] : momentPoses[1].cache == cache ? &momentPoses[1] : &momentPoses[side];
					if (poses == kept[0])
						poses = &momentPoses[poses == &momentPoses[0]];
					const auto* object = side ? objectB : objectA;
					if (poses->cache != cache || poses->object != object || poses->pair != pairNow)
					{
						poses->cache = cache;
						poses->object = object;
						poses->pair = pairNow;
						poses->has = 0;
					}
					kept[side] = poses;
				}
				if constexpr (Shares<Measured>)
				{
					shared = &sharedHalves<Measured>;
					double key[9];
					Measured::Key(solver, key);
					if (shared->pair != pairNow || shared->cacheA != cacheA || shared->cacheB != cacheB || std::memcmp(key, shared->key, sizeof key) != 0)
					{
						shared->pair = pairNow;
						shared->cacheA = cacheA;
						shared->cacheB = cacheB;
						std::memcpy(shared->key, key, sizeof key);
						shared->has = 0;
					}
				}
			}

			// at one of the shared moments. time only counts for one nobody asked for yet
			auto measureAt = [&](int moment, double time) -> double {
				Pose own[2];
				const Pose* poses[2] = {&own[0], &own[1]};
				const std::uint32_t bit = kept[0] && moment < Moments ? 1u << moment : 0;
				if (kept[0] && (kept[0]->has & bit) && (kept[1]->has & bit))
				{
					poses[0] = &kept[0]->poses[moment];
					poses[1] = &kept[1]->poses[moment];
				}
				else
				{
					auto matrixOf = [&](std::byte* cache) -> double*& { return *reinterpret_cast<double**>(cache + CacheMatrices + 8 * std::ptrdiff_t{moment}); };
					auto roomIn = [&](std::byte* cache) { return reinterpret_cast<double*>(cache + CacheRoom + 128 * std::ptrdiff_t{moment}); };
					auto *&matrixA = matrixOf(cacheA), *&matrixB = matrixOf(cacheB);
					if (!matrixA && !matrixB)
					{
						movers();
						Mover::Both(*moverA, *moverB, time, own[0], own[1]);
						own[0].ToRows(matrixA = roomIn(cacheA));
						own[1].ToRows(matrixB = roomIn(cacheB));
					}
					else
					{
						auto one = [&](double*& matrix, std::byte* cache, const Mover*& mover) {
							if (matrix)
								return Pose::FromRows(matrix);
							movers();
							auto pose = mover->At(time);
							pose.ToRows(matrix = roomIn(cache));
							return pose;
						};
						own[0] = one(matrixA, cacheA, moverA);
						own[1] = one(matrixB, cacheB, moverB);
					}
					for (int side = 0; bit && side < 2; ++side)
					{
						kept[side]->poses[moment] = own[side];
						kept[side]->has |= bit;
					}
				}
				if constexpr (Shares<Measured>)
				{
					if (shared && bit)
					{
						if (!(shared->has & bit))
						{
							shared->halves[moment] = measured.Shared(*poses[0], *poses[1]);
							shared->has |= bit;
						}
						return measured.Rest(*poses[0], *poses[1], shared->halves[moment]);
					}
				}
				return measured(*poses[0], *poses[1]);
			};

			const bool forPair = pairNow && hit == &pairSolver->hit;
			double before = known ? *known : measureAt(0, from);
			const auto isIn = [&](double measured) { return Gcc ? limit >= measured : !(measured > limit); };
			if (isIn(before))
			{
				if (forPair)
					isOpen = false;
				*hit = from;
				return 1;
			}

			// calc_next_event_PP goes by its Corners hit in everything after, so that one's worked out at once
			constexpr bool CanWait = !std::is_same_v<Measured, Corners>;
			// to is the best hit so far. While that's open, it's asked only for what has to be known
			Hit* end = CanWait && forPair && isOpen ? &hits[best] : nullptr;
			bool gated = false;
			if constexpr (std::is_same_v<Measured, EdgeBesideCorner> || std::is_same_v<Measured, EdgeFace>)
			{
				if (forPair && gateIs == Gate::Unasked)
				{
					gateIs = end ? Gate::Open : Gate::None;
					if (end)
						gate = *end;
					if constexpr (std::is_same_v<Measured, EdgeBesideCorner>)
					{
						// it has just gone by the pair's hit for this one
						if (checkPaces)
						{
							++counts.paces;
							counts.wrongPaces += std::bit_cast<std::uint64_t>(PaceAt(solver, cacheA, cacheB, *hit)) != std::bit_cast<std::uint64_t>(solver[2]);
						}
					}
				}
				gated = forPair && gateIs == Gate::Open;
			}
			if constexpr (std::is_same_v<Measured, EdgeFace>)
			{
				// calc_next_event_PF only solves those that could be before the best. It was given the latest that can be
				auto asked = [&](double time) { return *known < AsFloat(time - from) * solver[1]; };
				while (gated)
				{
					const bool atEarliest = asked(gate.Earliest());
					if (atEarliest == asked(gate.Latest()))
					{
						if (!atEarliest)
							return 0;
						break;
					}
					gate.Round();
				}
				gated = false;
			}
			const double pace = solver[2];
			double slowest = pace, fastest = pace;
			auto paces = [&] {
				if constexpr (std::is_same_v<Measured, EdgeBesideCorner>)
				{
					slowest = PaceAt(solver, cacheA, cacheB, gate.Latest());
					fastest = PaceAt(solver, cacheA, cacheB, gate.Earliest());
				}
			};
			if (gated)
				paces();
			auto narrow = [&] {
				if (gated && !gate.Done() && (!end || end->Done() || gate.Width() >= end->Width()))
				{
					gate.Round();
					paces();
				}
				else
				{
					end->Round();
				}
			};
			auto isPast = [&](double at, double apart) {
				if (!end && !gated)
					return AsFloat(at - to) + apart * pace > 0.0;
				for (;; narrow())
				{
					const bool most = AsFloat(at - (end ? end->Earliest() : to)) + apart * fastest > 0.0;
					const bool least = AsFloat(at - (end ? end->Latest() : to)) + apart * slowest > 0.0;
					if (most == least)
						return most;
				}
			};
			auto stepsFrom = [&](double at, double apart) {
				auto steps = [&](double to, double pace) {
					const double wait = apart * pace;
					double look = wait + wait;
					if (AsFloat(at - to) + look > 0.0)
						look = AsFloat(to - at) + 0.00000001;
					return std::max(_mm_cvttsd_si32(_mm_set_sd(look * 200.0)), 1);
				};
				if (!end && !gated)
					return steps(to, pace);
				for (;; narrow())
				{
					const int least = steps(end ? end->Earliest() : to, slowest), most = steps(end ? end->Latest() : to, fastest);
					if (least == most)
						return least;
				}
			};

			double at = from, apart = before - limit;
			if (isPast(at, apart))
				return 0;
			double next, after;
			for (;;)
			{
				const int steps = stepsFrom(at, apart);
				slot += steps;
				next = static_cast<double>(static_cast<float>(steps) * 0.005f) + at;
				after = measureAt(slot, next);
				if (isIn(after))
					break;
				if (slot == 20)
					return 0;
				at = next;
				before = after;
				apart = after - limit;
				if (isPast(at, apart))
					return 0;
			}
			movers();

			if constexpr (CanWait)
			{
				if (forPair)
				{
					auto& found = hits[best ^ 1];
					found.Start(measured, *moverA, *moverB, at, next, before, after, limit);
					for (;;)
					{
						if (static_cast<float>(found.Earliest() - (end ? end->Latest() : to)) > 0.0f)
							return 0;
						if (static_cast<float>(found.Latest() - (end ? end->Earliest() : to)) <= 0.0f)
							break;
						if (!found.Done() && (!end || end->Done() || found.Width() >= end->Width()))
							found.Round();
						else
							end->Round();
					}
					best ^= 1;
					isOpen = true;
					*hit = found.Latest();
					return 1;
				}
			}
			Hit found;
			found.Start(measured, *moverA, *moverB, at, next, before, after, limit);
			const double time = found.WorkOut();
			if (static_cast<float>(time - to) > 0.0f)
				return 0;
			*hit = time;
			return 1;
		}

		using SolveFn = int (*)(const double* solver, double limit, Time from, Time to, int slot, std::byte* cacheA, std::byte* cacheB,
			const double* known, double* hit);

		template <std::size_t... Kinds>
		constexpr auto SolvesOf(std::index_sequence<Kinds...>)
		{
			using Measures = std::tuple<CornerFace, Directions, Corners, CornerAlongEdge, EdgeBesideCorner, CornerEdge, EdgeFace, Edges, EdgesParallel>;
			static_assert(std::tuple_size_v<Measures> == sizeof...(Kinds));
			return std::array{&Solve<std::tuple_element_t<Kinds, Measures>>...};
		}
		constexpr auto Solves = SolvesOf(std::make_index_sequence<static_cast<std::size_t>(Kind::Count)>());
		static_assert(static_cast<std::size_t>(Kind::Count) == std::tuple_size_v<decltype(HitSolverSites::measures)>);

		int SolveHook(const double* solver, double limit, Time from, Time to, int slot, std::byte* cacheA, std::byte* cacheB, const double* known, double* hit)
		{
			const auto measure = *Read<const std::uintptr_t*>(solver, 0);
			const auto& measures = active->sites.measures;
			for (std::size_t kind = 0; kind < measures.size(); ++kind)
			{
				if (measures[kind] == measure)
					return Solves[kind](solver, limit, std::bit_cast<double>(from), std::bit_cast<double>(to), slot, cacheA, cacheB, known, hit);
			}
			return active->detours[0].Original<SolveFn>()(solver, limit, from, to, slot, cacheA, cacheB, known, hit);
		}

		// ---- hits waiting in the event list

		/// Past this many a list's hits are worked out at once, at 1.2 KB each
		constexpr int MostWaiting = 16384;

		/// A pair's hit, in the list at the earliest it can be. Its objects' movers are its own, whatever happens to them
		struct WaitingHit
		{
			Hit hit;
			Mover a, b;
			std::byte* pair;
			/// The list's times are from this
			double base;
			/// Entry::order when the DLL would have put it in
			std::uint32_t order;
		};

		/// An environment's events
		struct Events
		{
			List* list = nullptr;
			/// By entry
			std::vector<WaitingHit*> hits = std::vector<WaitingHit*>(0x10000);
			int waiting = 0;
		};
		std::vector<std::unique_ptr<Events>> allEvents;
		std::vector<std::unique_ptr<WaitingHit>> allHits;
		std::vector<WaitingHit*> spareHits;
		Events* FindEvents(const List* list)
		{
			for (auto& events : allEvents)
				if (events->list == list)
					return events.get();
			return nullptr;
		}

		WaitingHit* TakeOut(Events& events, std::uint32_t entry)
		{
			--events.waiting;
			--counts.waiting;
			return std::exchange(events.hits[entry], nullptr);
		}

		void PutIn(Events& events, std::uint32_t entry, WaitingHit* hit)
		{
			++events.waiting;
			++counts.waiting;
			events.hits[entry] = hit;
			events.list->entries[entry].order = hit->order;
			Write(hit->pair, PairEvent, entry);
		}

		void ListConstructed(List* list)
		{
			// where another was
			auto* events = FindEvents(list);
			for (std::uint32_t entry = 0; events && events->waiting && entry < events->hits.size(); ++entry)
				if (events->hits[entry])
					spareHits.push_back(TakeOut(*events, entry));
		}

		void EntryRemoved(List* list, std::uint32_t entry)
		{
			if (!counts.waiting)
				return;
			auto* events = FindEvents(list);
			if (events && events->hits[entry])
				spareHits.push_back(TakeOut(*events, entry));
		}

		std::uint32_t AddEvent(List* list, void* element, double time)
		{
			return reinterpret_cast<std::uint32_t (*)(List*, void*, float)>(active->lists.add)(list, element, static_cast<float>(time));
		}
		void RemoveEvent(List* list, std::uint32_t entry)
		{
			reinterpret_cast<void (*)(List*, std::uint32_t)>(active->lists.remove)(list, entry);
		}

		/// Where it would be had it gone in when its order says. The list puts a new one in front of those at the same time
		std::uint32_t AddInOrder(Events& events, std::byte* pair, double time, std::uint32_t order)
		{
			struct Later
			{
				std::byte* element;
				std::uint32_t order;
			};
			static std::vector<Later> later;
			later.clear();
			auto* list = events.list;
			const float value = static_cast<float>(time);
			for (std::uint32_t entry = list->first; entry != None && list->entries[entry].value <= value; entry = list->entries[entry].next)
			{
				const auto& at = list->entries[entry];
				if (at.value == value && !events.hits[entry] && static_cast<std::int32_t>(at.order - order) > 0)
					later.push_back({static_cast<std::byte*>(at.element), at.order});
			}
			for (const auto& one : later)
				RemoveEvent(list, Read<std::uint32_t>(one.element, PairEvent));
			const auto added = AddEvent(list, pair, time);
			list->entries[added].order = order;
			for (auto one = later.rbegin(); one != later.rend(); ++one)
			{
				const auto entry = AddEvent(list, one->element, time);
				list->entries[entry].order = one->order;
				Write(one->element, PairEvent, entry);
			}
			return added;
		}

		/// Narrows a waiting hit down until it's worked out or behind the next event
		void Narrow(Events& events, std::uint32_t entry)
		{
			auto* list = events.list;
			const auto behind = list->entries[entry].next;
			const float next = behind == None ? 1.0e10f : list->entries[behind].value;
			auto* hit = TakeOut(events, entry);
			RemoveEvent(list, entry);
			do
				hit->hit.Round();
			while (!hit->hit.Done() && static_cast<float>(hit->hit.Earliest() - hit->base) <= next);
			if (!hit->hit.Done())
				return PutIn(events, AddEvent(list, hit->pair, hit->hit.Earliest() - hit->base), hit);
			Write(hit->pair, PairEvent, AddInOrder(events, hit->pair, hit->hit.WorkOut() - hit->base, hit->order));
			++counts.workedOut;
			spareHits.push_back(hit);
		}

		/// Until no hit waits at the list's front, or level with it
		void WorkOutNext(Events& events)
		{
			while (events.waiting)
			{
				const auto* list = events.list;
				std::uint32_t entry = list->first;
				while (entry != None && list->entries[entry].value == list->smallest && !events.hits[entry])
					entry = list->entries[entry].next;
				if (entry == None || !events.hits[entry])
					return;
				Narrow(events, entry);
			}
		}

		/// IVP_Event_Manager_Standard::simulate_time_events
		void RunEventsHook(void*, std::byte* timeManager, std::byte* environment, Time until)
		{
			auto setTime = reinterpret_cast<void (*)(std::byte*, Time)>(active->sites.setTime);
			for (;;)
			{
				auto* list = Read<List*>(timeManager, TimeManagerList);
				auto* events = FindEvents(list);
				if (!events)
				{
					allEvents.push_back(std::make_unique<Events>());
					events = allEvents.back().get();
					events->list = list;
				}
				WorkOutNext(*events);
				const double base = Read<double>(timeManager, TimeManagerBase);
				const float time = list->smallest;
				if (!(time < static_cast<float>(std::bit_cast<double>(until) - base)))
					break;
				auto* event = static_cast<std::byte*>(list->entries[list->first].element);
				RemoveEvent(list, Read<std::uint32_t>(event, PairEvent));
				Write(event, PairEvent, std::uint32_t{None});
				Write(timeManager, TimeManagerLast, static_cast<double>(time));
				setTime(environment, std::bit_cast<Time>(static_cast<double>(time) + base));
				// IVP_Time_Event::simulate_time_event, after its destructor. GCC has two
				(*reinterpret_cast<void (***)(std::byte*, std::byte*)>(event))[Gcc ? 2 : 1](event, environment);
				if (Read<int>(Read<std::byte*>(timeManager, TimeManagerManager), 8) == 1)
					break;
			}
			setTime(environment, until);
		}

		/// Puts the pair's open hit in the event list, as IVP_Mindist::update_exact_mindist_events does with one worked out.
		/// False when it has to be worked out
		bool LeaveOpen(PairSolver& solver)
		{
			// one this close to now is moved
			constexpr float Close = 1.1e-6f;
			auto& hit = hits[best];
			auto* timeManager = Read<std::byte*>(solver.environment, EnvironmentTimeManager);
			auto* events = FindEvents(Read<List*>(timeManager, TimeManagerList));
			if (!events || events->waiting >= MostWaiting || hit.MoverA().NeedsObject() || hit.MoverB().NeedsObject())
				return false;
			auto isClose = [&] { return static_cast<float>(hit.Earliest() - solver.now) < Close; };
			while (!hit.Done() && isClose() && hit.Rounds() < 12)
				hit.Round();
			if (hit.Done() || isClose())
				return false;
			if (spareHits.empty())
			{
				allHits.push_back(std::make_unique<WaitingHit>());
				spareHits.push_back(allHits.back().get());
			}
			auto* waiting = spareHits.back();
			spareHits.pop_back();
			waiting->a = hit.MoverA();
			waiting->b = hit.MoverB();
			waiting->hit = hit;
			waiting->hit.MoveTo(waiting->a, waiting->b);
			waiting->pair = solver.pair;
			waiting->base = Read<double>(timeManager, TimeManagerBase);
			const auto entry = AddEvent(events->list, solver.pair, hit.Earliest() - waiting->base);
			waiting->order = events->list->entries[entry].order;
			PutIn(*events, entry, waiting);
			++counts.waited;
			Write(solver.pair, PairFlags, static_cast<std::uint8_t>(solver.type));
			// nothing for update_exact_mindist_events to put in
			solver.type = 0;
			return true;
		}

		using SolvePairFn = void (*)(PairSolver* solver);

		void SolvePairHook(PairSolver* solver)
		{
			// calc_next_event_PP, PK, PF or KK, by the closest features: 0 a corner, 1 an edge, 2 a face. What those do with a hit
			// before the next is asked is what Solve knows of
			const auto flags = Read<std::uint32_t>(solver->pair, PairFlags);
			auto feature = [&](std::uint32_t side) { return Read<std::int16_t>(solver->pair, PairFeature + PairSideSize * (side >> 8 & 3)); };
			const int first = feature(flags), second = feature(flags ^ 0x100);
			if ((first == 0 && second >= 0 && second <= 2) || (first == 1 && second == 1))
			{
				if (++pairsEver == 0)
					++pairsEver;
				pairNow = pairsEver;
				pairSolver = solver;
				isOpen = false;
				gateIs = Gate::Unasked;
			}
			active->detours[1].Original<SolvePairFn>()(solver);
			pairNow = 0;
			if (std::exchange(isOpen, false) && !LeaveOpen(*solver))
				solver->hit = hits[best].WorkOut();
		}

		/// What goes in place of the DLL's function
		template <auto Hook>
		void* Replacement()
		{
#if defined(_WIN32)
			return reinterpret_cast<void*>(Hook);
#else
			return reinterpret_cast<void*>(&KeepRegisters<Hook>);
#endif
		}

		// ---- is it the DLL's math

		/// The DLL's answers against ours on made-up objects, for everything the patterns don't cover
		std::expected<void, std::string> Compare(const HitSolverSites& sites)
		{
			std::mt19937_64 random(1);
			std::uniform_real_distribution<double> unit(-1.0, 1.0);
			auto same = [](double a, double b) { return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b); };

			dll.sinesMatch = true;
			for (int i = 0; i < 64 && dll.sinesMatch; ++i)
			{
				alignas(32) double angles[4], ours[4];
				for (auto& angle : angles)
					angle = i % 8 ? unit(random) * 0.785 : std::ldexp(unit(random), -static_cast<int>(random() % 12));
				__m256d sines;
				if (!Sines(_mm256_load_pd(angles), sines))
					continue;
				_mm256_store_pd(ours, sines);
				for (int k = 0; k < 4; ++k)
					dll.sinesMatch = dll.sinesMatch && same(dll.sine(angles[k]), ours[k]);
			}

			for (int round = 0; round < 200; ++round)
			{
				alignas(16) std::byte objects[2][0x100]{}, cores[2][0x280]{};
				Pose poses[2];
				double matrices[2][16]{};
				const double start = round % 4 == 3 ? 123456.789 : unit(random) * 10.0, time = start + 0.015 * std::abs(unit(random));
				for (int side = 0; side < 2; ++side)
				{
					auto* object = objects[side];
					auto* core = cores[side];
					double from[4], to[4];
					const double turn = round % 3 == 0 ? 1.0 : 0.01;
					for (int k = 0; k < 4; ++k)
					{
						from[k] = unit(random);
						to[k] = from[k] + unit(random) * turn;
					}
					for (auto* q : {from, to})
					{
						const double length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
						for (int k = 0; k < 4; ++k)
							q[k] /= round % 5 == 4 && q == to ? -length : length;
					}
					std::memcpy(core + 0x180, from, 32);
					std::memcpy(core + 0x1A0, to, 32);
					for (int k = 0; k < 3; ++k)
					{
						Write(core, 0x150 + 8 * k, unit(random) * 500.0);
						Write(core, 0x170 + 4 * k, static_cast<float>(unit(random) * 60.0));
						Write(object, 0x60 + 4 * k, static_cast<float>(unit(random)));
					}
					Write(core, 0x1D0, start);
					Write(core, 0x1D8, 66.6667f);
					Write(object, 0x78, round % 2 ? 0x800u : 0u);
					Write(object, ObjectCore, core);
					dll.matrixAt(object, std::bit_cast<Time>(time), matrices[side]);
				}
				Mover::Both(Mover(objects[0]), Mover(objects[1]), time, poses[0], poses[1]);
				for (int side = 0; side < 2; ++side)
				{
					double ours[16];
					poses[side].ToRows(ours);
					for (int k = 0; k < 15; ++k)
						if (k % 4 != 3 && !same(ours[k], matrices[side][k]))
							return std::unexpected(std::format("where objects are is worked out differently (round {}, {})", round, k));
				}
				double solver[24]{};
				for (auto& number : solver)
					number = unit(random);
				for (int point : {5, 9, 13, 17})
					solver[point + 3] = 0.0;
				for (std::size_t kind = 0; kind < sites.measures.size(); ++kind)
				{
					double numbers[24];
					std::memcpy(numbers, solver, sizeof solver);
					if (static_cast<Kind>(kind) == Kind::CornerEdge)
					{
						// two points in floats
						for (int k = 0; k < 8; ++k)
							Write(numbers, 48 + 4 * k, static_cast<float>(unit(random)));
					}
					const double theirs = reinterpret_cast<double (*)(const double*, const double*, const double*)>(sites.measures[kind])(numbers, matrices[0], matrices[1]);
					if (!same(theirs, Measure(static_cast<Kind>(kind), numbers, poses[0], poses[1])))
						return std::unexpected(std::format("distance {} is worked out differently (round {})", kind, round));
				}
			}
			return {};
		}
	}

	std::expected<HitSolverSites, std::string> HitSolverSites::Locate(const ModuleImage& image)
	{
		HitSolverSites found;
		std::uintptr_t unused = 0, turn = 0;
		for (auto [site, address] : {
				 std::pair{&sites::HitSolve, &found.solve},
				 {&sites::HitSolvePair, &found.solvePair},
				 {&sites::ObjectMatrixAt, &found.matrixAt},
				 {&sites::QuaternionBetween, &turn},
				 {&sites::HitSolveNear, &unused},
				 {&sites::RunTimeEvents, &found.runEvents},
				 {&sites::NextEventCorners, &unused},
				 {&sites::NextEventCornerEdge, &unused},
				 {&sites::NextEventCornerFace, &unused},
				 {&sites::NextEventEdges, &unused},
				 {&sites::UpdatePairEvent, &unused},
				 {&sites::MeasureCornerFace, &found.measures[static_cast<std::size_t>(Kind::CornerFace)]},
				 {&sites::MeasureDirections, &found.measures[static_cast<std::size_t>(Kind::Directions)]},
				 {&sites::MeasureCorners, &found.measures[static_cast<std::size_t>(Kind::Corners)]},
				 {&sites::MeasureCornerAlongEdge, &found.measures[static_cast<std::size_t>(Kind::CornerAlongEdge)]},
				 {&sites::MeasureEdgeBesideCorner, &found.measures[static_cast<std::size_t>(Kind::EdgeBesideCorner)]},
				 {&sites::MeasureCornerEdge, &found.measures[static_cast<std::size_t>(Kind::CornerEdge)]},
				 {&sites::MeasureEdgeFace, &found.measures[static_cast<std::size_t>(Kind::EdgeFace)]},
				 {&sites::MeasureEdges, &found.measures[static_cast<std::size_t>(Kind::Edges)]},
				 {&sites::MeasureEdgesParallel, &found.measures[static_cast<std::size_t>(Kind::EdgesParallel)]},
			 })
		{
			auto at = site->Resolve(image);
			if (!at)
				return std::unexpected(at.error());
			*address = at->Address();
			for (auto [from, name, target] : {
					 std::tuple{&sites::RunTimeEvents, "setTime", &found.setTime},
#if defined(_WIN32)
					 {&sites::QuaternionBetween, "arcCosine", &found.arcCosine},
					 {&sites::QuaternionBetween, "sine", &found.sine},
#endif
				 })
			{
				if (from != site)
					continue;
				auto captured = at->Capture<std::uintptr_t>(name);
				if (!captured)
					return std::unexpected(captured.error());
				*target = *captured;
			}
		}
#if !defined(_WIN32)
		// libm's, as vphysics_srv.so has them
		found.sine = reinterpret_cast<std::uintptr_t>(static_cast<double (*)(double)>(&::sin));
		found.arcCosine = reinterpret_cast<std::uintptr_t>(static_cast<double (*)(double)>(&::acos));
#endif
		return found;
	}

	std::expected<void, std::string> HitSolverPatch::Apply(const ModuleImage& image)
	{
		const auto* lists = EventListPatch::Applied();
		if (!lists)
			return std::unexpected("needs the event list patch");
		auto found = HitSolverSites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		dll.sine = reinterpret_cast<decltype(dll.sine)>(found->sine);
		dll.arcCosine = reinterpret_cast<decltype(dll.arcCosine)>(found->arcCosine);
		dll.matrixAt = reinterpret_cast<decltype(dll.matrixAt)>(found->matrixAt);
		if (auto same = Compare(*found); !same)
			return same;

		auto& state = Installed();
		state.emplace(State{.detours = {}, .lists = *lists, .sites = *found});
		active = &*state;
		// SolveHook and SolvePairHook know theirs by its place
		for (auto [target, hook] : {
				 std::pair{found->solve, Replacement<&SolveHook>()},
				 {found->solvePair, Replacement<&SolvePairHook>()},
				 {found->runEvents, Replacement<&RunEventsHook>()},
			 })
		{
			auto detour = Detour::Create(reinterpret_cast<void*>(target), hook);
			if (!detour)
			{
				Remove();
				return std::unexpected(detour.error());
			}
			state->detours.push_back(std::move(*detour));
		}
		event_list::Watch({.constructed = &ListConstructed, .removed = &EntryRemoved});
		for (auto& detour : state->detours)
		{
			if (auto enabled = detour.Enable(); !enabled)
			{
				Remove();
				return enabled;
			}
		}
		return {};
	}

	void HitSolverPatch::Remove()
	{
		event_list::Watch({});
		Installed().reset();
		active = nullptr;
		allEvents.clear();
		spareHits.clear();
		allHits.clear();
		counts = {};
	}

	void HitSolverPatch::CheckPaces(bool check)
	{
		checkPaces = check;
	}

	HitSolverCounts HitSolverPatch::Counts()
	{
		return counts;
	}
}

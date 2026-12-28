#include "gmx/vphysics/collide_bounds_patch.h"

#include "gmx/hooking/detour.h"
#include "gmx/math/vector.h"
#include "gmx/vphysics/collide_bounds_sites.h"
#include "gmx/vphysics/ivp.h"
#if !defined(_WIN32)
#include "gmx/hooking/linux/keep_registers.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <emmintrin.h>
#include <limits>
#include <optional>
#include <utility>

namespace gmx::vphysics
{
	namespace
	{
		using math::Vector3f;

		/// leafmap_t: which of a piece's points are corners
		struct Corners
		{
			const std::byte* piece;
			std::uint16_t count;
			std::uint8_t flags;
			std::uint8_t spanCount;
			std::uint16_t first;
			/// How many in a row, how many to skip, how many in a row...
			std::uint8_t spans[14];
		};
		static_assert(sizeof(Corners) == 32);
		constexpr std::uint8_t OneSpan = 2;
		constexpr std::uint8_t ManySpans = 4;

		/// collidemap_t
		struct CornerMap
		{
			int count;
			Corners pieces[1];
		};
		static_assert(offsetof(CornerMap, pieces) == 8);

		/// CTraceIVP up to where it keeps turned points. The DLL's constructor fills it in
		struct alignas(16) Placed
		{
			void* vtable;
			const CornerMap* map;
			const std::byte* surface;
			const void* corners;
			const void* piece;
			void* visited;
			/// IVP metres to the game's units, turned and moved
			float toGame[3][4];
			/// IVP's rotation, by rows
			double rotation[3][4];
			double origin[4];
			float radius;
			std::uint8_t unknown[8];
			bool moved;
			std::byte rest[0x40];
		};
		static_assert(offsetof(Placed, toGame) == 0x30 && offsetof(Placed, rotation) == 0x60 && offsetof(Placed, moved) == 0xEC);

		/// IVP_Compact_Ledgetree_Node. The left one is right behind it
		struct Node
		{
			std::int32_t right;
			std::int32_t piece;
			/// The sphere around everything under it, IVP metres
			float center[3];
			float radius;
			std::byte rest[4];
		};
		static_assert(sizeof(Node) == 28);

		const Node& Left(const Node& node)
		{
			return *(&node + 1);
		}
		const Node& Right(const Node& node)
		{
			return *reinterpret_cast<const Node*>(reinterpret_cast<const std::byte*>(&node) + node.right);
		}

		/// On top of a node's sphere: more than all the rounding there is
		constexpr float SphereSlack = 1.0001f;
		constexpr float RoundingSlack = 1e-5f;
		constexpr float SpareInches = 0.01f;

		constexpr std::ptrdiff_t SurfaceTree = 0x20;
#if defined(_WIN32)
		constexpr int GetCornerMapSlot = 14;
#else
		constexpr int GetCornerMapSlot = 15;
#endif

		using BoundsFn = void (*)(void* self, Vector3f* mins, Vector3f* maxs, void* collide, const Vector3f* origin, const Vector3f* angles);
		using PlaceFn = void* (*)(Placed* placed, void* collide, const Vector3f* origin, const Vector3f* angles);

		struct State
		{
			std::optional<Detour> detour;
			BoundsFn original = nullptr;
			PlaceFn place = nullptr;
		};
		State& Installed()
		{
			static State state;
			return state;
		}

		std::atomic<int> ours = 0, theirs = 0;

		float& Of(Vector3f& v, int axis)
		{
			return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
		}

		const float* PointsOf(const Corners& corners)
		{
			std::int32_t offset;
			std::memcpy(&offset, corners.piece, sizeof(offset));
			return reinterpret_cast<const float*>(corners.piece + offset) + 4 * static_cast<std::size_t>(corners.first);
		}

		/// Four points, by axis
		struct Four
		{
			__m128 x, y, z;
		};

		Four Load(const float* a, const float* b, const float* c, const float* d)
		{
			__m128 x = _mm_loadu_ps(a), y = _mm_loadu_ps(b), z = _mm_loadu_ps(c), w = _mm_loadu_ps(d);
			_MM_TRANSPOSE4_PS(x, y, z, w);
			return {x, y, z};
		}

		/// sub_180026A50's walk along the spans
		class SpanWalk
		{
		public:
			explicit SpanWalk(const Corners& corners) : corners_(corners), left_(corners.spans[0]) {}

			int Next()
			{
				if (left_ == 0)
					Skip();
				--left_;
				return at_++;
			}
			/// In the last four, which stay on the last corner once they run out
			int NextOrLast()
			{
				if (span_ < corners_.spanCount && left_ == 0)
					Skip();
				const int at = at_;
				if (span_ < corners_.spanCount || left_ > 1)
				{
					--left_;
					++at_;
				}
				return at;
			}

		private:
			void Skip()
			{
				at_ += corners_.spans[span_];
				left_ = corners_.spans[span_ + 1];
				span_ += 2;
			}

			const Corners& corners_;
			int at_ = 0;
			int left_;
			int span_ = 1;
		};

		/// Every corner of a single span, four at a time, the last one again to fill up
		template <class Visit>
		void ForEachFour(const Corners& corners, Visit&& visit)
		{
			const float* points = PointsOf(corners);
			const int fours = (corners.count + 3) >> 2;
			for (int i = 0; i < fours - 1; ++i, points += 16)
				visit(Load(points, points + 4, points + 8, points + 12));
			const int last = (corners.count - 1) & 3;
			visit(Load(points, points + 4 * std::min(1, last), points + 4 * std::min(2, last), points + 4 * std::min(3, last)));
		}

		/// Turned but not moved: the DLL turns every corner and takes the furthest each way, which is a minimum and a maximum
		class TurnedBounds
		{
		public:
			explicit TurnedBounds(const Placed& placed)
			{
				const auto& to = placed.toGame;
				for (int column = 0; column < 3; ++column)
					columns_[column] = _mm_setr_ps(to[0][column], to[1][column], to[2][column], 0.0f);
			}

			/// Whether everything in a node's sphere is well inside what's been added
			bool Inside(const Node& node) const
			{
				const auto at = Turned(node.center);
				const auto away = _mm_andnot_ps(_mm_set1_ps(-0.0f), at);
				const auto reach = _mm_add_ps(_mm_mul_ps(away, _mm_set1_ps(RoundingSlack)), _mm_set1_ps(Reach(node) * SphereSlack + SpareInches));
				const auto inside = _mm_and_ps(_mm_cmpgt_ps(_mm_sub_ps(at, reach), least_), _mm_cmplt_ps(_mm_add_ps(at, reach), most_));
				return (_mm_movemask_ps(inside) & Axes) == Axes;
			}

			/// How far a node's sphere goes: down each axis, then up each
			std::array<float, 8> Out(const Node& node) const
			{
				const auto at = Turned(node.center), reach = _mm_set1_ps(Reach(node));
				std::array<float, 8> out;
				_mm_storeu_ps(out.data(), _mm_sub_ps(reach, at));
				_mm_storeu_ps(out.data() + 4, _mm_add_ps(at, reach));
				return out;
			}

			void Add(const Corners& corners)
			{
				auto least = least_, most = most_, broken = broken_;
				auto add = [&](const float* point) {
					const auto at = Turned(point);
					least = _mm_min_ps(least, at);
					most = _mm_max_ps(most, at);
					broken = _mm_or_ps(broken, _mm_cmpunord_ps(at, at));
				};
				const float* points = PointsOf(corners);
				if (corners.flags & ManySpans)
				{
					SpanWalk walk(corners);
					const int before = ((corners.count + 3) >> 2) * 4 - 4;
					for (int i = 0; i < before + 4; ++i)
						add(points + 4 * (i < before ? walk.Next() : walk.NextOrLast()));
				}
				else
				{
					for (const float* end = points + 4 * corners.count; points != end; points += 4)
						add(points);
				}
				least_ = least;
				most_ = most;
				broken_ = broken;
			}

			/// False when the DLL's could have come out another way: with NaNs, and zeros, whose sign is the first corner's
			bool Get(Vector3f& mins, Vector3f& maxs) const
			{
				const auto zero = _mm_setzero_ps(), most = _mm_set1_ps(std::numeric_limits<float>::max()), sign = _mm_set1_ps(-0.0f);
				auto good = _mm_and_ps(_mm_cmpneq_ps(least_, zero), _mm_cmpneq_ps(most_, zero));
				good = _mm_and_ps(good, _mm_and_ps(_mm_cmple_ps(_mm_andnot_ps(sign, least_), most), _mm_cmple_ps(_mm_andnot_ps(sign, most_), most)));
				if ((_mm_movemask_ps(_mm_andnot_ps(broken_, good)) & Axes) != Axes)
					return false;
				alignas(16) float low[4], high[4];
				_mm_store_ps(low, least_);
				_mm_store_ps(high, most_);
				mins = {low[0], low[1], low[2]};
				maxs = {high[0], high[1], high[2]};
				return true;
			}

		private:
			static constexpr int Axes = 7;

			static float Reach(const Node& node)
			{
				return node.radius * static_cast<float>(InchesPerMetre);
			}

			/// sub_1800B7B00's sums
			__m128 Turned(const float* point) const
			{
				const auto x = _mm_mul_ps(_mm_set1_ps(point[0]), columns_[0]), y = _mm_mul_ps(_mm_set1_ps(point[1]), columns_[1]);
				return _mm_add_ps(_mm_add_ps(x, y), _mm_mul_ps(_mm_set1_ps(point[2]), columns_[2]));
			}

			__m128 columns_[3];
			__m128 least_ = _mm_set1_ps(std::numeric_limits<float>::infinity());
			__m128 most_ = _mm_set1_ps(-std::numeric_limits<float>::infinity());
			__m128 broken_ = _mm_setzero_ps();
		};

		/// Turned and moved: the DLL picks the furthest corners in the collide's own axes, the first of equals, and turns those
		class MovedBounds
		{
		public:
			explicit MovedBounds(const Placed& placed) : toGame_(placed.toGame)
			{
				// the game's x, y and z as IVP's x, z and -y
				for (int column = 0; column < 3; ++column)
				{
					ways_[0][column] = static_cast<float>(placed.rotation[0][column]);
					ways_[1][column] = static_cast<float>(placed.rotation[2][column]);
					ways_[2][column] = -static_cast<float>(placed.rotation[1][column]);
				}
			}

			/// The furthest corners: least x, y and z, then most. False when some can't be compared
			bool Pick(const Corners& corners, std::array<Vector3f, 6>& furthest) const
			{
				__m128 way[3][3], best[6];
				__m128i bestAt[6];
				for (int axis = 0; axis < 3; ++axis)
				{
					for (int column = 0; column < 3; ++column)
						way[axis][column] = _mm_set1_ps(ways_[axis][column]);
				}
				for (int i = 0; i < 6; ++i)
				{
					best[i] = _mm_set1_ps(-std::numeric_limits<float>::infinity());
					bestAt[i] = _mm_setzero_si128();
				}
				auto broken = _mm_setzero_ps();
				auto at = _mm_setr_epi32(0, 1, 2, 3);
				const auto negative = _mm_set1_ps(-0.0f);
				ForEachFour(corners, [&](const Four& four) {
					for (int axis = 0; axis < 3; ++axis)
					{
						const auto along = _mm_add_ps(_mm_add_ps(_mm_mul_ps(four.y, way[axis][1]), _mm_mul_ps(four.x, way[axis][0])), _mm_mul_ps(four.z, way[axis][2]));
						broken = _mm_or_ps(broken, _mm_cmpunord_ps(along, along));
						for (auto [i, distance] : {std::pair{axis, _mm_xor_ps(along, negative)}, {axis + 3, along}})
						{
							const auto further = _mm_cmpgt_ps(distance, best[i]);
							best[i] = _mm_max_ps(distance, best[i]);
							const auto mask = _mm_castps_si128(further);
							bestAt[i] = _mm_or_si128(_mm_and_si128(mask, at), _mm_andnot_si128(mask, bestAt[i]));
						}
					}
					at = _mm_add_epi32(at, _mm_set1_epi32(4));
				});
				if (_mm_movemask_ps(broken))
					return false;
				const float* points = PointsOf(corners);
				for (int i = 0; i < 6; ++i)
				{
					alignas(16) float distance[4];
					alignas(16) int index[4];
					_mm_store_ps(distance, best[i]);
					_mm_store_si128(reinterpret_cast<__m128i*>(index), bestAt[i]);
					int found = 0;
					for (int lane = 1; lane < 4; ++lane)
					{
						if (distance[lane] > distance[found] || (distance[lane] == distance[found] && index[lane] < index[found]))
							found = lane;
					}
					if (!std::isfinite(distance[found]))
						return false;
					furthest[i] = ToGame(points + 4 * index[found]);
				}
				return true;
			}

		private:
			/// sub_1800B7800
			Vector3f ToGame(const float* point) const
			{
				Vector3f moved;
				for (int row = 0; row < 3; ++row)
				{
					const float* to = toGame_[row];
					Of(moved, row) = (point[1] * to[1] + point[0] * to[0]) + (point[2] * to[2] + to[3]);
				}
				return moved;
			}

			const float (&toGame_)[3][4];
			float ways_[3][3];
		};

		/// The pieces' corners, in the tree's order
		class Pieces
		{
		public:
			explicit Pieces(const CornerMap& map) : map_(map) {}

			/// Null when the map doesn't have it
			const Corners* Find(const Node& leaf)
			{
				const auto* piece = reinterpret_cast<const std::byte*>(&leaf) + leaf.piece;
				// mostly the one behind the last
				for (int tried = 0; tried < map_.count; ++tried)
				{
					if (next_ >= map_.count)
						next_ = 0;
					const auto& corners = map_.pieces[next_++];
					if (corners.piece == piece)
						return &corners;
				}
				return nullptr;
			}

			/// False as soon as visit is
			template <class Visit>
			bool ForEach(const Node& node, Visit& visit)
			{
				if (node.right == 0)
				{
					const auto* corners = Find(node);
					return corners && visit(*corners);
				}
				return ForEach(Left(node), visit) && ForEach(Right(node), visit);
			}

			/// The same into bounds, without what's inside them already
			bool AddTo(TurnedBounds& bounds, const Node& root)
			{
				// what's furthest out first
				constexpr int ways[] = {0, 1, 2, 4, 5, 6};
				std::array<const Node*, 6> outer{};
				for (int way = 0; way < 6 && root.right != 0; ++way)
				{
					const auto* node = &root;
					while (node->right != 0)
					{
						const auto &left = Left(*node), &right = Right(*node);
						node = bounds.Out(left)[ways[way]] > bounds.Out(right)[ways[way]] ? &left : &right;
					}
					if (std::ranges::find(outer, node) != outer.end())
						continue;
					outer[way] = node;
					const auto* corners = Find(*node);
					if (!corners)
						return false;
					bounds.Add(*corners);
				}
				return AddRest(bounds, root);
			}

		private:
			bool AddRest(TurnedBounds& bounds, const Node& node)
			{
				if (bounds.Inside(node))
					return true;
				if (node.right != 0)
					return AddRest(bounds, Left(node)) && AddRest(bounds, Right(node));
				const auto* corners = Find(node);
				if (corners)
					bounds.Add(*corners);
				return corners != nullptr;
			}

			const CornerMap& map_;
			int next_ = 0;
		};

		/// sub_1800B7130
		constexpr float NoBounds = 99999.0f;

		/// sub_1800B6D90
		void AddPoint(Vector3f point, Vector3f& mins, Vector3f& maxs)
		{
			for (int axis = 0; axis < 3; ++axis)
			{
				const float at = Of(point, axis);
				if (at < Of(mins, axis))
					Of(mins, axis) = at;
				if (at > Of(maxs, axis))
					Of(maxs, axis) = at;
			}
		}

		bool Bounds(void* collide, const Vector3f& origin, const Vector3f& angles, Vector3f& mins, Vector3f& maxs)
		{
			auto getMap = (*static_cast<const CornerMap* (***)(void*)>(collide))[GetCornerMapSlot];
			const auto* map = getMap(collide);
			if (!map || map->count <= 0)
				return false;
			// it doesn't keep turned points of a moved one, and walks along the edges unless they're in one span
			const bool moved = origin.x != 0.0f || origin.y != 0.0f || origin.z != 0.0f;
			const std::uint8_t good = moved ? OneSpan : OneSpan | ManySpans;
			for (int i = 0; i < map->count; ++i)
			{
				const auto& corners = map->pieces[i];
				if (!(corners.flags & good) || (moved && (corners.flags & ManySpans)) || corners.count == 0)
					return false;
			}

			Placed placed;
			Installed().place(&placed, collide, &origin, &angles);
			if (placed.moved != moved)
				return false;
			std::int32_t toTree;
			std::memcpy(&toTree, placed.surface + SurfaceTree, sizeof(toTree));
			const auto& root = *reinterpret_cast<const Node*>(placed.surface + toTree);
			const bool single = root.right == 0;
			Pieces pieces(*map);

			if (!moved)
			{
				TurnedBounds turned(placed);
				Vector3f least, most;
				if (!pieces.AddTo(turned, root) || !turned.Get(least, most))
					return false;
				for (int axis = 0; axis < 3 && !single; ++axis)
				{
					Of(least, axis) = std::min(Of(least, axis), NoBounds);
					Of(most, axis) = std::max(Of(most, axis), -NoBounds);
				}
				mins = least;
				maxs = most;
				return true;
			}

			const MovedBounds pick(placed);
			std::array<Vector3f, 6> furthest;
			if (single)
			{
				const auto* corners = pieces.Find(root);
				if (!corners || !pick.Pick(*corners, furthest))
					return false;
				mins = {furthest[0].x, furthest[1].y, furthest[2].z};
				maxs = {furthest[3].x, furthest[4].y, furthest[5].z};
				return true;
			}
			Vector3f least{NoBounds, NoBounds, NoBounds}, most{-NoBounds, -NoBounds, -NoBounds};
			auto add = [&](const Corners& corners) {
				if (!pick.Pick(corners, furthest))
					return false;
				for (const auto& point : furthest)
					AddPoint(point, least, most);
				return true;
			};
			if (!pieces.ForEach(root, add))
				return false;
			mins = least;
			maxs = most;
			return true;
		}

		void BoundsHook(void* self, Vector3f* mins, Vector3f* maxs, void* collide, const Vector3f* origin, const Vector3f* angles)
		{
			const bool found = Bounds(collide, *origin, *angles, *mins, *maxs);
			// close enough when threads meet
			auto& count = found ? ours : theirs;
			count.store(count.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
			if (!found)
				Installed().original(self, mins, maxs, collide, origin, angles);
		}
	}

	std::expected<CollideBoundsSites, std::string> CollideBoundsSites::Locate(const ModuleImage& image)
	{
		CollideBoundsSites found;
		std::uintptr_t unused = 0;
		for (auto [site, address] : {
				 std::pair{&sites::CollideBounds, &found.bounds},
				 {&sites::PlaceCollide, &found.place},
				 {&sites::PiecesBounds, &unused},
				 {&sites::FurthestCorner, &unused},
				 {&sites::FurthestTurnedCorner, &unused},
				 {&sites::TurnCorners, &unused},
				 {&sites::TurnSpannedCorners, &unused},
				 {&sites::TurnFours, &unused},
				 {&sites::PointToGame, &unused},
#if !defined(_WIN32)
				 {&sites::SetPiece, &unused},
#endif
			 })
		{
			auto at = site->Resolve(image);
			if (!at)
				return std::unexpected(at.error());
			*address = at->Address();
		}
		return found;
	}

	std::expected<void, std::string> CollideBoundsPatch::Apply(const ModuleImage& image)
	{
		auto found = CollideBoundsSites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
#if defined(_WIN32)
		auto* hook = reinterpret_cast<void*>(&BoundsHook);
#else
		auto* hook = reinterpret_cast<void*>(&KeepRegisters<&BoundsHook>);
#endif
		auto detour = Detour::Create(reinterpret_cast<void*>(found->bounds), hook);
		if (!detour)
			return std::unexpected(detour.error());
		auto& state = Installed();
		state.place = reinterpret_cast<PlaceFn>(found->place);
		state.original = detour->Original<BoundsFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour.emplace(std::move(*detour));
		return {};
	}

	void CollideBoundsPatch::Remove()
	{
		Installed().detour.reset();
		ours = theirs = 0;
	}

	CollideBoundsCounts CollideBoundsPatch::Counts()
	{
		return {.ours = ours, .theirs = theirs};
	}
}

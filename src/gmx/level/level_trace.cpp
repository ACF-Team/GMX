#include "gmx/level/level_trace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include <emmintrin.h>

namespace gmx::level
{
	namespace
	{
		/// CM's DIST_EPSILON
		constexpr double DistEpsilon = 0.03125;
		constexpr double NeverUpdated = -9999.0;
		/// How thick a colliding mesh's triangles are behind their fronts
		constexpr double MeshSlab = 16.0;
		/// A sweep's pieces at most, a longer one's longer
		constexpr int MaxPieces = 4096;

		struct Plane
		{
			math::Vector3d normal;
			double distance = 0.0;
			std::uint32_t material = gmxmap::NoIndex;
		};

		struct Sweep
		{
			math::Vector3d start;
			math::Vector3d end;
			math::Vector3d delta;
			math::Vector3d extents;
			bool ray = false;
			partition::Bounds bounds;
		};

		/// How far along the sweep, 0 to limit, it gets within pad of a box. Nullopt when it doesn't
		std::optional<double> SweepEnterLocal(const math::Vector3d& localStart, const math::Vector3d& delta, const math::Vector3d& extents,
			const double bmin[3], const double bmax[3], double pad, double limit)
		{
			double enter = 0.0;
			double leave = limit;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				double reach = extents[axis] + pad;
				double low = bmin[axis] - reach;
				double high = bmax[axis] + reach;
				double d = delta[axis];
				if (std::abs(d) < 1e-12)
				{
					if (localStart[axis] < low || localStart[axis] > high)
						return std::nullopt;
					continue;
				}
				double t0 = (low - localStart[axis]) / d;
				double t1 = (high - localStart[axis]) / d;
				if (!std::isfinite(t0) || !std::isfinite(t1))
					continue;
				if (t0 > t1)
					std::swap(t0, t1);
				enter = std::max(enter, t0);
				leave = std::min(leave, t1);
				if (enter > leave)
					return std::nullopt;
			}
			return enter;
		}

		std::optional<double> SweepEnterLocalFloat(const math::Vector3d& localStart, const math::Vector3d& delta, const math::Vector3d& extents,
			const float bmin[3], const float bmax[3], double pad, double limit)
		{
			const double lo[3] = {bmin[0], bmin[1], bmin[2]};
			const double hi[3] = {bmax[0], bmax[1], bmax[2]};
			return SweepEnterLocal(localStart, delta, extents, lo, hi, pad, limit);
		}

		std::optional<double> SweepEnterBox(const Sweep& sweep, const partition::Bounds& box, double pad, double limit)
		{
			const double lo[3] = {box.min.x, box.min.y, box.min.z};
			const double hi[3] = {box.max.x, box.max.y, box.max.z};
			return SweepEnterLocal(sweep.start, sweep.delta, sweep.extents, lo, hi, pad, limit);
		}

		/// CM_ClipBoxToBrush (engine/cmodel.cpp), a plane at a time. A plane the sweep stays in front of, or a way in past the
		/// way out or the nearest hit, and the rest of the brush's planes make no difference: they needn't be worked out
		class BrushClip
		{
		public:
			BrushClip(const Sweep& sweep, TraceResult& trace, bool allowTie = false) : sweep_(sweep), trace_(trace), allowTie_(allowTie) {}

			/// False when it doesn't hit the brush, whatever its other planes
			bool Add(const math::Vector3d& normal, double distance)
			{
				const auto plane = count_++;
				if (!sweep_.ray)
				{
					// pushed out for the box
					math::Vector3d offset{normal.x < 0.0 ? sweep_.extents.x : -sweep_.extents.x,
						normal.y < 0.0 ? sweep_.extents.y : -sweep_.extents.y, normal.z < 0.0 ? sweep_.extents.z : -sweep_.extents.z};
					distance -= math::Dot(offset, normal);
				}
				double d1 = math::Dot(sweep_.start, normal) - distance;
				double d2 = math::Dot(sweep_.end, normal) - distance;
				if (d2 > 0.0)
					getOut_ = true;
				if (d1 > 0.0)
					startOut_ = true;
				// completely in front of it: no intersection with the brush
				if (d1 > 0.0 && (d2 >= DistEpsilon || d2 >= d1))
					return false;
				if (d1 <= 0.0 && d2 <= 0.0)
					return true;
				if (d1 > d2)
				{
					double fraction = std::max((d1 - DistEpsilon) / (d1 - d2), 0.0);
					if (fraction > enter_)
					{
						enter_ = fraction;
						entered_ = plane;
					}
				}
				else
				{
					double fraction = std::min((d1 + DistEpsilon) / (d1 - d2), 1.0);
					leave_ = std::min(leave_, fraction);
				}
				return !startOut_ || (enter_ < leave_ && (allowTie_ ? enter_ <= trace_.fraction : enter_ < trace_.fraction));
			}

			/// After the last plane. True when it's the nearest hit. planeAt(i) is the i-th plane added
			template <class PlaneAt>
			bool Finish(std::uint32_t contents, PlaneAt&& planeAt)
			{
				if (!startOut_)
				{
					trace_.startSolid = true;
					trace_.contents = contents;
					if (!getOut_)
					{
						trace_.allSolid = true;
						trace_.fraction = 0.0;
						trace_.fractionLeftSolid = 1.0;
					}
					else if (leave_ != 1.0 && leave_ > trace_.fractionLeftSolid)
					{
						trace_.fractionLeftSolid = leave_;
						if (trace_.fraction <= leave_)
						{
							trace_.fraction = 1.0;
							trace_.material = gmxmap::NoIndex;
						}
					}
					return false;
				}
				if (!(enter_ < leave_ && enter_ > NeverUpdated && (allowTie_ ? enter_ <= trace_.fraction : enter_ < trace_.fraction)))
					return false;
				trace_.fraction = std::max(enter_, 0.0);
				const Plane plane = planeAt(entered_);
				trace_.normal = plane.normal;
				trace_.distance = plane.distance;
				trace_.contents = contents;
				trace_.material = plane.material;
				return true;
			}

			/// After the last plane, for a shape of more than one brush: where it's gone into and left, whether the sweep starts and
			/// ends outside it, and the plane it goes in through
			double Enter() const { return enter_; }
			double Leave() const { return leave_; }
			bool StartsOut() const { return startOut_; }
			bool EndsOut() const { return getOut_; }
			std::uint32_t Entered() const { return entered_; }

		private:
			const Sweep& sweep_;
			TraceResult& trace_;
			double enter_ = NeverUpdated;
			double leave_ = 1.0;
			std::uint32_t count_ = 0;
			std::uint32_t entered_ = 0;
			bool getOut_ = false;
			bool startOut_ = false;
			bool allowTie_ = false;
		};

		/// A brush's planes so far, clipped against as they come. Two never face nearly the same way
		class BrushPlanes
		{
		public:
			BrushPlanes(const Sweep& sweep, TraceResult& trace, bool allowTie = false) : clip_(sweep, trace, allowTie) {}

			/// False when the brush isn't hit
			bool Add(const math::Vector3d& normal, double distance)
			{
				planes_[count_++] = {normal.x, normal.y, normal.z, distance};
				return clip_.Add(normal, distance);
			}
			bool Has(const math::Vector3d& normal) const
			{
				for (std::size_t i = 0; i < count_; ++i)
				{
					if (math::Dot(Normal(i), normal) > 0.9999)
						return true;
				}
				return false;
			}
			bool Full() const { return count_ == planes_.size(); }
			bool Finish(std::uint32_t contents)
			{
				return clip_.Finish(contents, [&](std::uint32_t i) { return Plane{Normal(i), planes_[i][3]}; });
			}

		private:
			math::Vector3d Normal(std::size_t i) const { return {planes_[i][0], planes_[i][1], planes_[i][2]}; }

			// left as they are until they're added: most brushes are done with after a plane or two
			std::array<std::array<double, 4>, 20> planes_;
			std::size_t count_ = 0;
			BrushClip clip_;
		};

		bool Overlap(const partition::Bounds& a, const partition::Bounds& b)
		{
			return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y && a.min.z <= b.max.z &&
				a.max.z >= b.min.z;
		}

		void TracePieces(const Level& level, const Sweep& sweep, const partition::Bounds& region, std::uint32_t mask, TraceResult& trace)
		{
			level.ForEachTileTouching(region, [&](const gmxmap::Tile& tile) {
				if (trace.allSolid || tile.pieceCount == 0)
					return;
				auto corner = level.Corner(tile);
				for (std::uint32_t p = 0; p < tile.pieceCount && !trace.allSolid; ++p)
				{
					auto hullIndex = level.pieces[tile.pieceFirst + p].hull;
					const auto& hull = level.hulls[hullIndex];
					if (!(hull.contents & mask))
						continue;
					const auto& local = level.hullBounds[hullIndex];
					if (!Overlap({local.min + corner, local.max + corner}, region))
						continue;
					auto planeAt = [&](std::uint32_t k) {
						const auto& in = level.hullData.planes[hull.planeFirst + k];
						math::Vector3d normal{in.normal[0], in.normal[1], in.normal[2]};
						return Plane{normal, in.distance + math::Dot(normal, corner), in.material};
					};
					BrushClip clip(sweep, trace);
					bool reached = true;
					for (std::uint32_t k = 0; k < hull.planeCount && reached; ++k)
					{
						const auto plane = planeAt(k);
						reached = clip.Add(plane.normal, plane.distance);
					}
					if (reached)
						clip.Finish(hull.contents, planeAt);
				}
			});
		}

		/// The bevels a box needs against a convex of these corners (vbsp's AddBrushBevels): the axial planes it hasn't got,
		/// then planes along the front's edges that touch it. False when the brush isn't hit
		bool AddBevels(const std::array<math::Vector3d, 6>& corners, const std::array<math::Vector3d, 3>& front, BrushPlanes& planes)
		{
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				for (double sign : {-1.0, 1.0})
				{
					math::Vector3d normal{};
					normal[axis] = sign;
					if (planes.Has(normal))
						continue;
					double farthest = -1e300;
					for (const auto& corner : corners)
						farthest = std::max(farthest, math::Dot(normal, corner));
					if (!planes.Add(normal, farthest))
						return false;
				}
			}
			for (std::size_t e = 0; e < 3 && !planes.Full(); ++e)
			{
				auto edge = front[(e + 1) % 3] - front[e];
				for (std::size_t axis = 0; axis < 3 && !planes.Full(); ++axis)
				{
					for (double sign : {-1.0, 1.0})
					{
						math::Vector3d unit{};
						unit[axis] = sign;
						auto normal = math::Cross(edge, unit);
						double size = math::Length(normal);
						if (size < 1e-6 * (1.0 + math::Length(edge)))
							continue;
						normal = normal / size;
						if (planes.Has(normal))
							continue;
						double distance = math::Dot(normal, front[e]);
						bool bevel = true;
						for (const auto& corner : corners)
						{
							if (math::Dot(normal, corner) - distance > 0.1)
							{
								bevel = false;
								break;
							}
						}
						if (bevel && !planes.Full() && !planes.Add(normal, distance))
							return false;
					}
				}
			}
			return true;
		}

		/// A heightfield cell's triangle as a prism down to bottom, with the bevels a box needs. A ray goes without them, as
		/// CM_ClipBoxToBrush skips a brush's bevels for one. True when it's the nearest hit
		bool ClipToPrism(const Sweep& sweep, const std::array<math::Vector3d, 3>& top, double bottom, TraceResult& trace)
		{
			auto up = math::Cross(top[1] - top[0], top[2] - top[0]);
			if (up.z < 0.0)
				up = -up;
			double length = math::Length(up);
			if (!(length > 0.0))
				return false;
			up = up / length;
			BrushPlanes planes(sweep, trace);
			if (!planes.Add(up, math::Dot(up, top[0])) || !planes.Add({0.0, 0.0, -1.0}, -bottom))
				return false;
			for (std::size_t e = 0; e < 3; ++e)
			{
				const auto& a = top[e];
				const auto& b = top[(e + 1) % 3];
				const auto& c = top[(e + 2) % 3];
				math::Vector3d side{b.y - a.y, a.x - b.x, 0.0};
				double size = math::Length(side);
				if (!(size > 0.0))
					continue;
				side = side / size;
				if (math::Dot(side, c - a) > 0.0)
					side = -side;
				if (!planes.Has(side) && !planes.Add(side, math::Dot(side, a)))
					return false;
			}
			if (!sweep.ray)
			{
				std::array<math::Vector3d, 6> corners{top[0], top[1], top[2], {top[0].x, top[0].y, bottom}, {top[1].x, top[1].y, bottom},
					{top[2].x, top[2].y, bottom}};
				if (!AddBevels(corners, top, planes))
					return false;
			}
			return planes.Finish(gmxmap::ContentsSolid);
		}

		double Reach(const math::Vector3d& v)
		{
			return std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
		}

		/// Whether ClipToSlab comes to nothing: the sweep misses the slab grown by far more than its planes round, or gets there
		/// past the nearest hit. Without the planes' square roots, for the many triangles a trace passes by. normal is front's,
		/// any length
		bool PassesBy(const Sweep& sweep, const std::array<math::Vector3d, 3>& front, const math::Vector3d& normal, const math::Vector3d& facing,
			double depth, double nearest)
		{
			const auto from = sweep.start - front[0], to = sweep.end - front[0];
			const double far = Reach(from) + Reach(to) + Reach(front[0]) + Reach(sweep.extents);
			if (!(far < 1e12))
				return false;
			const double spare = 0.1 + far * 1e-9;
			const math::Vector3d grown{std::abs(sweep.extents.x) + spare, std::abs(sweep.extents.y) + spare, std::abs(sweep.extents.z) + spare};
			double enter = -1.0, leave = 2.0;
			// a and b are the ends' distances to a plane times its normal's length, limit how far out it's pushed
			auto past = [&](double a, double b, double limit) {
				a -= limit;
				b -= limit;
				if (a > 0.0)
				{
					if (b > 0.0)
						return true;
					enter = std::max(enter, a / (a - b));
				}
				else if (b > 0.0)
					leave = std::min(leave, a / (a - b));
				return enter > leave || enter > nearest;
			};
			auto pushed = [&](const math::Vector3d& n) { return std::abs(n.x) * grown.x + std::abs(n.y) * grown.y + std::abs(n.z) * grown.z; };

			const double a = math::Dot(normal, from), b = math::Dot(normal, to), limit = pushed(normal), behind = limit + Reach(normal) * depth;
			// the slab is behind the front, or on either side when it's too close to tell
			const double faces = math::Dot(normal, facing), sure = 1e-9 * Reach(normal) * Reach(facing);
			if (past(a, b, faces > sure ? limit : behind) || past(-a, -b, faces < -sure ? limit : behind))
				return true;

			const std::array edges{front[1] - front[0], front[2] - front[1], front[0] - front[2]};
			const double longest = std::max({math::Dot(edges[0], edges[0]), math::Dot(edges[1], edges[1]), math::Dot(edges[2], edges[2])});
			// a sliver's sides can face anywhere
			if (!(math::Dot(normal, normal) > 1e-10 * longest * longest))
				return false;
			std::array<math::Vector3d, 3> sides;
			std::array<double, 3> squares;
			for (std::size_t e = 0; e < 3; ++e)
			{
				auto side = math::Cross(edges[e], normal);
				if (math::Dot(side, edges[(e + 2) % 3]) < 0.0)
					side = -side;
				sides[e] = side;
				squares[e] = math::Dot(side, side);
				// ClipToSlab leaves out a side facing nearly the way another does
				bool alike = false;
				for (std::size_t k = 0; k < e; ++k)
				{
					const double same = math::Dot(side, sides[k]);
					alike = alike || (same > 0.0 && same * same > 0.999 * squares[e] * squares[k]);
				}
				const auto corner = front[e] - front[0];
				if (!alike && past(math::Dot(side, from - corner), math::Dot(side, to - corner), pushed(side)))
					return true;
			}
			return false;
		}

		/// A colliding mesh's triangle as a slab depth thick behind its front (the way facing faces), with the bevels a box needs.
		/// None for a ray. True when it's the nearest hit
		bool ClipToSlab(const Sweep& sweep, const std::array<math::Vector3d, 3>& front, const math::Vector3d& facing, double depth,
			TraceResult& trace, bool allowTie = false)
		{
			auto normal = math::Cross(front[1] - front[0], front[2] - front[0]);
			if (PassesBy(sweep, front, normal, facing, depth, trace.fraction))
				return false;
			double length = math::Length(normal);
			if (!(length > 0.0))
				return false;
			normal = normal / length;
			if (math::Dot(normal, facing) < 0.0)
				normal = -normal;
			BrushPlanes planes(sweep, trace, allowTie);
			if (!planes.Add(normal, math::Dot(normal, front[0])) || !planes.Add(-normal, -math::Dot(normal, front[0]) + depth))
				return false;
			for (std::size_t e = 0; e < 3; ++e)
			{
				const auto& a = front[e];
				const auto& b = front[(e + 1) % 3];
				const auto& c = front[(e + 2) % 3];
				auto side = math::Cross(b - a, normal);
				double size = math::Length(side);
				if (!(size > 0.0))
					continue;
				side = side / size;
				if (math::Dot(side, c - a) > 0.0)
					side = -side;
				if (!planes.Has(side) && !planes.Add(side, math::Dot(side, a)))
					return false;
			}
			if (!sweep.ray)
			{
				auto back = normal * depth;
				std::array<math::Vector3d, 6> corners{front[0], front[1], front[2], front[0] - back, front[1] - back, front[2] - back};
				if (!AddBevels(corners, front, planes))
					return false;
			}
			return planes.Finish(gmxmap::ContentsSolid);
		}

		/// A colliding mesh's triangles by its trees, the nearest boxes first, then its slivers. Hits the same as going through
		/// its triangles in order: the first of two as near is the hit
		void TraceMeshBvh(const Level& level, const gmxmap::Mesh& mesh, std::uint32_t mainRoot, std::uint32_t sliverRoot, const Sweep& sweep,
			const partition::Bounds& region, const math::Vector3d& corner, double pad, TraceResult& trace)
		{
			auto localStart = sweep.start - corner;

			// the region from the corner in floats, a little bigger
			alignas(16) float low[4]{}, high[4]{};
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				low[axis] = static_cast<float>(region.min[axis] - corner[axis] - MeshSlab) - 1.0f;
				high[axis] = static_cast<float>(region.max[axis] - corner[axis] + MeshSlab) + 1.0f;
			}
			const auto lo = _mm_load_ps(low), hi = _mm_load_ps(high);
			auto outside = [&](__m128 min, __m128 max) {
				return (_mm_movemask_ps(_mm_or_ps(_mm_cmplt_ps(max, lo), _mm_cmpgt_ps(min, hi))) & 7) != 0;
			};
			auto nodeOutside = [&](const Level::MeshBvhNode& node) {
				static_assert(sizeof(node) >= 6 * sizeof(float) && offsetof(Level::MeshBvhNode, max) == 3 * sizeof(float));
				auto max = _mm_loadu_ps(node.min + 2);
				return outside(_mm_loadu_ps(node.min), _mm_shuffle_ps(max, max, _MM_SHUFFLE(0, 3, 2, 1)));
			};
			auto mainEnter = [&](const Level::MeshBvhNode& node, double limit) -> std::optional<double> {
				if (nodeOutside(node))
					return std::nullopt;
				return SweepEnterLocalFloat(localStart, sweep.delta, sweep.extents, node.min, node.max, pad, limit);
			};

			std::optional<double> rootEnter;
			if (mainRoot != gmxmap::NoIndex)
				rootEnter = mainEnter(level.meshBvhNodes[mainRoot], trace.fraction);
			const bool visitSlivers = sliverRoot != gmxmap::NoIndex && !nodeOutside(level.meshBvhNodes[sliverRoot]);
			if (!rootEnter && !visitSlivers)
				return;

			const TraceResult before = trace;
			std::uint32_t bestTri = gmxmap::NoIndex;
			bool changed = false;
			std::array<std::pair<std::uint32_t, double>, 96> fixedStack;
			std::size_t sp = 0;
			std::vector<std::pair<std::uint32_t, double>> overflow;
			auto push = [&](std::uint32_t nodeIdx, double enter) {
				if (sp < fixedStack.size())
					fixedStack[sp++] = {nodeIdx, enter};
				else
					overflow.emplace_back(nodeIdx, enter);
			};
			auto empty = [&] { return sp == 0 && overflow.empty(); };
			auto pop = [&] {
				if (!overflow.empty())
				{
					auto top = overflow.back();
					overflow.pop_back();
					return top;
				}
				return fixedStack[--sp];
			};
			auto clipTriangle = [&](std::uint32_t triIdx, bool allowSweepCull) {
				std::uint32_t t = triIdx * 3;
				const std::array shapes{
					&level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + t]],
					&level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + t + 1]],
					&level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + t + 2]],
				};
				static_assert(sizeof(*shapes[0]) >= 4 * sizeof(float) && offsetof(ShapeVertex, position) == 0);
				const auto a = _mm_loadu_ps(shapes[0]->position), b = _mm_loadu_ps(shapes[1]->position), c = _mm_loadu_ps(shapes[2]->position);
				const auto tminV = _mm_min_ps(_mm_min_ps(a, b), c), tmaxV = _mm_max_ps(_mm_max_ps(a, b), c);
				if (outside(tminV, tmaxV))
					return;
				if (allowSweepCull)
				{
					alignas(16) float tmin[4], tmax[4];
					_mm_store_ps(tmin, tminV);
					_mm_store_ps(tmax, tmaxV);
					if (!SweepEnterLocalFloat(localStart, sweep.delta, sweep.extents, tmin, tmax, pad, trace.fraction))
						return;
				}
				std::array<math::Vector3d, 3> front;
				math::Vector3d facing{};
				partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
				for (std::uint32_t k = 0; k < 3; ++k)
				{
					const auto& v = *shapes[k];
					front[k] = corner + math::Vector3d{v.position[0], v.position[1], v.position[2]};
					float nx = 0, ny = 0, nz = 0;
					gmxmap::UnpackNormal(v.normal, nx, ny, nz);
					facing += math::Vector3d{nx, ny, nz};
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						bounds.min[axis] = std::min(bounds.min[axis], front[k][axis] - MeshSlab);
						bounds.max[axis] = std::max(bounds.max[axis], front[k][axis] + MeshSlab);
					}
				}
				if (!Overlap(bounds, region))
					return;
				const bool prevStart = trace.startSolid, prevAll = trace.allSolid;
				const double prevFrac = trace.fraction, prevLeft = trace.fractionLeftSolid;
				const bool allowTie = bestTri != gmxmap::NoIndex && triIdx < bestTri;
				if (ClipToSlab(sweep, front, facing, MeshSlab, trace, allowTie))
				{
					trace.material = mesh.material;
					bestTri = triIdx;
					changed = true;
				}
				else if (trace.startSolid != prevStart || trace.allSolid != prevAll || trace.fraction != prevFrac ||
					trace.fractionLeftSolid != prevLeft)
				{
					changed = true;
				}
			};

			if (rootEnter)
			{
				push(mainRoot, *rootEnter);
				while (!empty() && !trace.allSolid)
				{
					auto [at, entered] = pop();
					if (entered > trace.fraction)
						continue;
					const auto& node = level.meshBvhNodes[at];
					if (node.count == 0)
					{
						std::uint32_t leftIdx = at + 1;
						std::uint32_t rightIdx = node.first;
						auto leftEnter = mainEnter(level.meshBvhNodes[leftIdx], trace.fraction);
						auto rightEnter = mainEnter(level.meshBvhNodes[rightIdx], trace.fraction);
						if (leftEnter && rightEnter)
						{
							if (*leftEnter < *rightEnter)
							{
								push(rightIdx, *rightEnter);
								push(leftIdx, *leftEnter);
							}
							else
							{
								push(leftIdx, *leftEnter);
								push(rightIdx, *rightEnter);
							}
						}
						else if (leftEnter)
						{
							push(leftIdx, *leftEnter);
						}
						else if (rightEnter)
						{
							push(rightIdx, *rightEnter);
						}
						continue;
					}
					for (std::uint32_t i = node.first; i < node.first + node.count && !trace.allSolid; ++i)
						clipTriangle(level.meshBvhTriangles[i], true);
				}
			}

			// slivers
			if (visitSlivers && !trace.allSolid)
			{
				sp = 0;
				overflow.clear();
				push(sliverRoot, 0.0);
				while (!empty() && !trace.allSolid)
				{
					auto [at, entered] = pop();
					const auto& node = level.meshBvhNodes[at];
					if (node.count == 0)
					{
						std::uint32_t leftIdx = at + 1;
						std::uint32_t rightIdx = node.first;
						if (!nodeOutside(level.meshBvhNodes[rightIdx]))
							push(rightIdx, 0.0);
						if (!nodeOutside(level.meshBvhNodes[leftIdx]))
							push(leftIdx, 0.0);
						continue;
					}
					for (std::uint32_t i = node.first; i < node.first + node.count && !trace.allSolid; ++i)
						clipTriangle(level.meshBvhTriangles[i], false);
				}
			}

			if (!changed || !trace.startSolid)
				return;

			// starting in one resets the hits before it, and then the order counts: again, in the mesh's
			trace = before;
			bestTri = gmxmap::NoIndex;
			thread_local std::vector<std::uint32_t> candidates;
			candidates.clear();
			sp = 0;
			overflow.clear();
			if (mainRoot != gmxmap::NoIndex)
			{
				if (auto fullEnter = mainEnter(level.meshBvhNodes[mainRoot], 1.0))
				{
					push(mainRoot, *fullEnter);
					while (!empty())
					{
						auto [at, entered] = pop();
						const auto& node = level.meshBvhNodes[at];
						if (node.count == 0)
						{
							std::uint32_t leftIdx = at + 1;
							std::uint32_t rightIdx = node.first;
							if (auto e = mainEnter(level.meshBvhNodes[leftIdx], 1.0))
								push(leftIdx, *e);
							if (auto e = mainEnter(level.meshBvhNodes[rightIdx], 1.0))
								push(rightIdx, *e);
							continue;
						}
						for (std::uint32_t i = node.first; i < node.first + node.count; ++i)
							candidates.push_back(level.meshBvhTriangles[i]);
					}
				}
			}
			if (visitSlivers)
			{
				sp = 0;
				overflow.clear();
				push(sliverRoot, 0.0);
				while (!empty())
				{
					auto [at, entered] = pop();
					const auto& node = level.meshBvhNodes[at];
					if (node.count == 0)
					{
						std::uint32_t leftIdx = at + 1;
						std::uint32_t rightIdx = node.first;
						if (!nodeOutside(level.meshBvhNodes[rightIdx]))
							push(rightIdx, 0.0);
						if (!nodeOutside(level.meshBvhNodes[leftIdx]))
							push(leftIdx, 0.0);
						continue;
					}
					for (std::uint32_t i = node.first; i < node.first + node.count; ++i)
						candidates.push_back(level.meshBvhTriangles[i]);
				}
			}
			std::sort(candidates.begin(), candidates.end());
			for (std::uint32_t triIdx : candidates)
			{
				if (trace.allSolid)
					break;
				clipTriangle(triIdx, false);
			}
		}

		/// A triangle soup's triangles from a corner, each a slab MeshSlab thick. vertex(i) is the i-th index's, with its position
		/// and packed normal. runs and parts are its boxes (triangle_boxes.h), or null without boxes
		template <class VertexAt>
		void TraceTriangles(const Sweep& sweep, const partition::Bounds& region, const math::Vector3d& corner, std::uint32_t material,
			std::uint32_t indexCount, const TriangleBox* runs, const TriangleBox* parts, VertexAt&& vertex, TraceResult& trace)
		{
			// the region from the corner in floats, a little bigger: a triangle's box is tested there before anything is made of it
			alignas(16) float low[4]{}, high[4]{};
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				low[axis] = static_cast<float>(region.min[axis] - corner[axis] - MeshSlab) - 1.0f;
				high[axis] = static_cast<float>(region.max[axis] - corner[axis] + MeshSlab) + 1.0f;
			}
			const auto lo = _mm_load_ps(low), hi = _mm_load_ps(high);
			// the fourth is whatever comes behind the three
			auto outside = [&](__m128 min, __m128 max) {
				return (_mm_movemask_ps(_mm_or_ps(_mm_cmplt_ps(max, lo), _mm_cmpgt_ps(min, hi))) & 7) != 0;
			};
			auto boxOutside = [&](const TriangleBox& box) {
				static_assert(sizeof(box) == 6 * sizeof(float) && offsetof(TriangleBox, max) == 3 * sizeof(float));
				auto max = _mm_loadu_ps(box.min + 2);
				return outside(_mm_loadu_ps(box.min), _mm_shuffle_ps(max, max, _MM_SHUFFLE(0, 3, 2, 1)));
			};
			for (std::uint32_t t = 0; t + 2 < indexCount && !trace.allSolid; t += 3)
			{
				// a whole run of triangles at a time where it's away from the region, or a part of one
				auto triangle = t / 3;
				if (runs && parts && triangle % TrianglesPerPart == 0)
				{
					if (triangle % TrianglesPerRun == 0 && boxOutside(runs[triangle / TrianglesPerRun]))
					{
						t += (TrianglesPerRun - 1) * 3;
						continue;
					}
					if (boxOutside(parts[triangle / TrianglesPerPart]))
					{
						t += (TrianglesPerPart - 1) * 3;
						continue;
					}
				}
				const std::array shapes{&vertex(t), &vertex(t + 1), &vertex(t + 2)};
				static_assert(sizeof(*shapes[0]) >= 4 * sizeof(float) && offsetof(std::remove_cvref_t<decltype(*shapes[0])>, position) == 0);
				const auto a = _mm_loadu_ps(shapes[0]->position), b = _mm_loadu_ps(shapes[1]->position), c = _mm_loadu_ps(shapes[2]->position);
				if (outside(_mm_min_ps(_mm_min_ps(a, b), c), _mm_max_ps(_mm_max_ps(a, b), c)))
					continue;
				std::array<math::Vector3d, 3> front;
				math::Vector3d facing{};
				partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
				for (std::uint32_t k = 0; k < 3; ++k)
				{
					const auto& v = *shapes[k];
					front[k] = corner + math::Vector3d{v.position[0], v.position[1], v.position[2]};
					float nx = 0, ny = 0, nz = 0;
					gmxmap::UnpackNormal(v.normal, nx, ny, nz);
					facing += math::Vector3d{nx, ny, nz};
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						bounds.min[axis] = std::min(bounds.min[axis], front[k][axis] - MeshSlab);
						bounds.max[axis] = std::max(bounds.max[axis], front[k][axis] + MeshSlab);
					}
				}
				if (!Overlap(bounds, region))
					continue;
				if (ClipToSlab(sweep, front, facing, MeshSlab, trace))
					trace.material = material;
			}
		}

		void TraceMeshes(const Level& level, const Sweep& sweep, const partition::Bounds& region, std::uint32_t mask, TraceResult& trace)
		{
			if (!(mask & gmxmap::ContentsSolid))
				return;
			const double pad = MeshSlab + 4.0 + 0.02 * Reach(sweep.extents);
			math::Vector3d slab{MeshSlab, MeshSlab, MeshSlab};
			level.ForEachTileTouching(region, [&](const gmxmap::Tile& tile) {
				if (trace.allSolid || tile.meshCount == 0)
					return;
				const auto tileIndex = static_cast<std::size_t>(&tile - level.tiles.data());
				if (tileIndex < level.tileHasSlivers.size() && !level.tileHasSlivers[tileIndex] &&
					!SweepEnterBox(sweep, level.BoundsOf(tile), pad, trace.fraction))
					return;
				auto corner = level.Corner(tile);
				for (std::uint32_t m = 0; m < tile.meshCount && !trace.allSolid; ++m)
				{
					auto meshIndex = tile.meshFirst + m;
					const auto& mesh = level.meshes[meshIndex];
					if (!(mesh.flags & gmxmap::MeshCollides))
						continue;
					const auto& local = level.meshBounds[meshIndex];
					partition::Bounds worldBounds{local.min + corner, local.max + corner};
					if (!Overlap({worldBounds.min - slab, worldBounds.max + slab}, region))
						continue;
					const std::uint32_t mainRoot =
						meshIndex < level.meshBvhRoots.size() ? level.meshBvhRoots[meshIndex] : gmxmap::NoIndex;
					const std::uint32_t sliverRoot =
						meshIndex < level.meshSliverBvhRoots.size() ? level.meshSliverBvhRoots[meshIndex] : gmxmap::NoIndex;
					if (mainRoot != gmxmap::NoIndex || sliverRoot != gmxmap::NoIndex)
					{
						if (sliverRoot == gmxmap::NoIndex && !SweepEnterBox(sweep, worldBounds, pad, trace.fraction))
							continue;
						TraceMeshBvh(level, mesh, mainRoot, sliverRoot, sweep, region, corner, pad, trace);
					}
					else
					{
						TraceTriangles(
							sweep, region, corner, mesh.material, mesh.indexCount, nullptr, nullptr,
							[&](std::uint32_t i) -> const auto& { return level.shapeVertices[mesh.vertexFirst + level.indices[mesh.indexFirst + i]]; },
							trace);
					}
				}
			});
			// the sweeps' cells, made for the trace when they aren't held
			level.sweeps.ForEachCellTouching({region.min - slab, region.max + slab}, [&](std::uint32_t cell) {
				if (trace.allSolid)
					return;
				auto built = level.sweeps.Built(cell);
				for (std::size_t p = 0; p < built->parts.size() && !trace.allSolid; ++p)
				{
					const auto& part = built->parts[p];
					if (!part.collides)
						continue;
					const auto& boxes = built->boxes[p];
					TraceTriangles(
						sweep, region, built->corner, part.material, static_cast<std::uint32_t>(part.indices.size()), boxes.runs.data(), boxes.parts.data(),
						[&](std::uint32_t i) -> const auto& { return built->vertices[part.indices[i]]; }, trace);
				}
			});
		}

		/// The cells of a row the box from start by delta to end, extents half its size, can touch, from first to last.
		/// In a heightmap's own axes from a chunk's corner
		bool RowSpan(const math::Vector3d& start, const math::Vector3d& end, const math::Vector3d& extents, double rowLow, double rowHigh,
			double spacing, std::uint32_t lastCell, std::uint32_t& first, std::uint32_t& last)
		{
			double low = rowLow - extents.y;
			double high = rowHigh + extents.y;
			double t0 = 0.0, t1 = 1.0;
			double dy = end.y - start.y;
			if (std::abs(dy) < 1e-12)
			{
				if (start.y < low || start.y > high)
					return false;
			}
			else
			{
				double a = (low - start.y) / dy;
				double b = (high - start.y) / dy;
				t0 = std::max(t0, std::min(a, b));
				t1 = std::min(t1, std::max(a, b));
				if (t0 > t1)
					return false;
			}
			double x0 = start.x + (end.x - start.x) * t0;
			double x1 = start.x + (end.x - start.x) * t1;
			double from = (std::min(x0, x1) - extents.x) / spacing;
			double to = (std::max(x0, x1) + extents.x) / spacing;
			if (to < 0.0 || from > lastCell + 1.0)
				return false;
			first = static_cast<std::uint32_t>(std::clamp(std::floor(from), 0.0, static_cast<double>(lastCell)));
			last = static_cast<std::uint32_t>(std::clamp(std::floor(to), 0.0, static_cast<double>(lastCell)));
			return true;
		}

		/// Narrows rows down to what RowSpan can find anything in, one to spare on each side
		void Rows(double start, double end, double extent, double spacing, std::uint32_t& first, std::uint32_t& past)
		{
			const double low = std::min(start, end) - std::abs(extent), high = std::max(start, end) + std::abs(extent);
			// farther than that a row is lost in the rounding
			if (!(std::max(std::abs(low), std::abs(high)) < spacing * 1e10))
				return;
			first = static_cast<std::uint32_t>(std::clamp(std::floor(low / spacing) - 1.0, 0.0, static_cast<double>(past)));
			past = static_cast<std::uint32_t>(std::clamp(std::floor(high / spacing) + 2.0, 0.0, static_cast<double>(past)));
		}

		void TraceGround(const Level& level, const Sweep& sweep, const partition::Bounds& region, std::uint32_t mask, TraceResult& trace)
		{
			if (level.chunks.empty() || !(mask & gmxmap::ContentsSolid))
				return;
			// a chunk's prisms reach under it
			partition::Bounds reach = region;
			reach.max.z += DeepestGround(level);
			level.ForEachChunkTouching(reach, [&](const Chunk& chunk) {
				if (trace.allSolid)
					return;
				const auto& heightmap = level.HeightmapOf(chunk);
				double depth = DepthOf(heightmap);
				if (region.max.z < chunk.bounds.min.z - depth || region.min.z > chunk.bounds.max.z)
					return;
				const bool holes = (heightmap.record.flags & gmxmap::HeightmapHolesCollide) != 0;
				const std::uint32_t cells = heightmap.record.chunkCells;
				// the sweep in the heightmap's axes from the chunk's corner, its box as wide as it reaches along them
				auto corner = heightmap.Point(chunk.record.x * double(cells), chunk.record.y * double(cells), 0.0);
				auto toLocal = [&](const math::Vector3d& p) {
					auto d = p - corner;
					return math::Vector3d{math::Dot(d, heightmap.axes[0]), math::Dot(d, heightmap.axes[1]), math::Dot(d, heightmap.axes[2])};
				};
				auto start = toLocal(sweep.start), end = toLocal(sweep.end);
				math::Vector3d extents;
				for (std::size_t a = 0; a < 3; ++a)
					extents[a] = std::abs(heightmap.axes[a].x) * sweep.extents.x + std::abs(heightmap.axes[a].y) * sweep.extents.y +
						std::abs(heightmap.axes[a].z) * sweep.extents.z;
				const double sx = heightmap.record.spacing[0], sy = heightmap.record.spacing[1];
				std::uint32_t firstRow = 0, endRow = cells;
				Rows(start.y, end.y, extents.y, sy, firstRow, endRow);
				for (auto j = firstRow; j < endRow && !trace.allSolid; ++j)
				{
					std::uint32_t first = 0, last = 0;
					if (!RowSpan(start, end, extents, j * sy, (j + 1) * sy, sx, cells - 1, first, last))
						continue;
					for (auto i = first; i <= last && !trace.allSolid; ++i)
					{
						if (holes && level.IsHole(chunk, i, j))
							continue;
						auto p00 = level.PointWorld(chunk, i, j);
						auto p10 = level.PointWorld(chunk, i + 1, j);
						auto p11 = level.PointWorld(chunk, i + 1, j + 1);
						auto p01 = level.PointWorld(chunk, i, j + 1);
						double cellLow = std::min(std::min(p00.z, p10.z), std::min(p11.z, p01.z));
						double cellHigh = std::max(std::max(p00.z, p10.z), std::max(p11.z, p01.z));
						if (region.max.z < cellLow - depth || region.min.z > cellHigh)
							continue;
						for (const auto& triangle : {std::array{p00, p10, p11}, std::array{p00, p11, p01}})
						{
							if (ClipToPrism(sweep, triangle, cellLow - depth, trace))
								trace.material = CellMaterial(level, chunk, i, j);
						}
					}
				}
			});
		}

		/// A liquid that's several convex pieces: one body, going from one into the next isn't a hit
		class LiquidClip
		{
		public:
			explicit LiquidClip(const Sweep& sweep) : sweep_(&sweep) {}

			void Add(std::span<const Plane> planes)
			{
				TraceResult alone;
				BrushClip clip(*sweep_, alone);
				if (!std::ranges::all_of(planes, [&](const Plane& plane) { return clip.Add(plane.normal, plane.distance); }))
					return;
				if (!clip.StartsOut())
					stretches_.push_back({NeverUpdated, clip.Leave(), false, clip.EndsOut(), {}});
				else if (clip.Enter() < clip.Leave() && clip.Enter() > NeverUpdated)
					stretches_.push_back({std::max(clip.Enter(), 0.0), clip.Leave(), true, clip.EndsOut(), planes[clip.Entered()]});
			}

			void Finish(std::uint32_t contents, TraceResult& trace)
			{
				std::ranges::sort(stretches_, {}, &Stretch::enter);
				// one is left a DistEpsilon early, where the next is gone into
				const double gap = 2.0 * DistEpsilon / std::max(std::sqrt(math::Dot(sweep_->delta, sweep_->delta)), DistEpsilon);
				auto next = stretches_.begin();
				if (next != stretches_.end() && !next->startsOut)
				{
					double left = 0.0;
					bool endsOut = true;
					for (; next != stretches_.end() && next->enter <= left + gap; ++next)
					{
						left = std::max(left, next->leave);
						endsOut = endsOut && next->endsOut;
					}
					trace.startSolid = true;
					trace.contents = contents;
					if (!endsOut)
					{
						trace.allSolid = true;
						trace.fraction = 0.0;
						trace.fractionLeftSolid = 1.0;
						return;
					}
					if (left > trace.fractionLeftSolid)
					{
						trace.fractionLeftSolid = left;
						if (trace.fraction <= left)
						{
							trace.fraction = 1.0;
							trace.material = gmxmap::NoIndex;
						}
					}
				}
				if (next != stretches_.end() && next->enter < trace.fraction)
				{
					trace.fraction = next->enter;
					trace.normal = next->plane.normal;
					trace.distance = next->plane.distance;
					trace.contents = contents;
					trace.material = next->plane.material;
				}
			}

		private:
			struct Stretch
			{
				double enter, leave;
				bool startsOut, endsOut;
				Plane plane;
			};
			const Sweep* sweep_;
			std::vector<Stretch> stretches_;
		};

		/// The part of the way that's within a stretch of heights, with room around it
		partition::Bounds WayWithin(const Sweep& sweep, double low, double high)
		{
			double from = 0.0, to = 1.0;
			if (sweep.delta.z != 0.0)
			{
				const double a = (low - sweep.extents.z - 1.0 - sweep.start.z) / sweep.delta.z, b = (high + sweep.extents.z + 1.0 - sweep.start.z) / sweep.delta.z;
				from = std::max(from, std::min(a, b));
				to = std::min(to, std::max(a, b));
			}
			const auto p = sweep.start + sweep.delta * from, q = sweep.start + sweep.delta * to;
			const math::Vector3d around{sweep.extents.x + 1.0, sweep.extents.y + 1.0, sweep.extents.z + 1.0};
			return {math::Vector3d{std::min(p.x, q.x), std::min(p.y, q.y), std::min(p.z, q.z)} - around, math::Vector3d{std::max(p.x, q.x), std::max(p.y, q.y), std::max(p.z, q.z)} + around};
		}

		/// The upright plane along an edge of something that lies to the left of it. False for no edge
		bool SideOf(double ax, double ay, double bx, double by, std::uint32_t material, Plane& plane)
		{
			const double x = by - ay, y = ax - bx, length = std::hypot(x, y);
			if (!(length > 0.0))
				return false;
			plane = {{x / length, y / length, 0}, (x * ax + y * ay) / length, material};
			return true;
		}

		/// One with an outline: a prism for each of its pieces the sweep comes near
		void TraceArea(const liquid::Area& area, double surface, const Sweep& sweep, TraceResult& trace)
		{
			const auto way = WayWithin(sweep, area.bottom, surface);
			LiquidClip clip(sweep);
			for (const auto& piece : area.In(way.min.x, way.min.y, way.max.x, way.max.y))
			{
				std::array<Plane, 6> planes{Plane{{0, 0, 1}, surface, area.surfaceMaterial}, Plane{{0, 0, -1}, -area.bottom, area.surfaceMaterial}};
				std::size_t count = 2;
				for (std::size_t i = 0; i < piece.size(); ++i)
				{
					const auto &a = piece[i], &b = piece[(i + 1) % piece.size()];
					count += SideOf(a[0], a[1], b[0], b[1], area.surfaceMaterial, planes[count]);
				}
				clip.Add(std::span(planes).first(count));
			}
			clip.Finish(area.contents, trace);
		}

		/// Rivers: a prism under each triangle of their surface the sweep comes near
		void TraceRivers(const Level& level, const Sweep& sweep, std::uint32_t mask, TraceResult& trace)
		{
			if (level.rivers.Empty() || trace.allSolid)
				return;
			const auto& box = sweep.bounds;
			std::vector<std::uint32_t> near_;
			std::vector<std::pair<std::uint32_t, LiquidClip>> clips;
			const double highest = level.liquidMoves ? level.liquidMoves->Highest() : 0.0;
			level.rivers.Near({{box.min.x, box.min.y, box.min.z - highest}, {box.max.x, box.max.y, box.max.z}}, [&](const liquid::Surface& surface) {
				const auto way = WayWithin(sweep, surface.Bounds().min[2], surface.Bounds().max[2] + highest);
				surface.Near(way.min.x, way.min.y, way.max.x, way.max.y, near_);
				const auto& made = surface.Made();
				const auto& corner = surface.Corner();
				for (auto t : near_)
				{
					const auto& triangle = made.triangles[t];
					const auto& body = level.liquidBodies[triangle.body];
					if (!(body.contents & mask) || level.Gone(triangle.body))
						continue;
					math::Vector3d at[3];
					double depth = 0.0;
					for (int k = 0; k < 3; ++k)
					{
						const auto& c = made.corners[triangle.corners[k]];
						const double rise = level.RiseOf(triangle.body, triangle.other, c.share);
						at[k] = {corner[0] + c.x, corner[1] + c.y, corner[2] + c.z + rise};
						depth = std::max(depth, c.depth + rise);
					}
					if (!(depth > 0.0))
						continue;
					const auto material = body.material < 0 ? gmxmap::NoIndex : static_cast<std::uint32_t>(body.material);
					const auto across = math::Cross(at[1] - at[0], at[2] - at[0]);
					const double length = std::sqrt(math::Dot(across, across));
					if (!(across.z > 0.0))
						continue;
					const auto normal = across * (1.0 / length);
					const double top = math::Dot(normal, at[0]);
					std::array<Plane, 5> planes{Plane{normal, top, material}, Plane{normal * -1.0, depth * normal.z - top, material}};
					std::size_t count = 2;
					for (int k = 0; k < 3; ++k)
						count += SideOf(at[k].x, at[k].y, at[(k + 1) % 3].x, at[(k + 1) % 3].y, material, planes[count]);
					auto clip = std::ranges::find(clips, body.contents, &std::pair<std::uint32_t, LiquidClip>::first);
					if (clip == clips.end())
						clip = clips.insert(clip, {body.contents, LiquidClip(sweep)});
					clip->second.Add(std::span(planes).first(count));
				}
			});
			for (auto& [contents, clip] : clips)
			{
				if (!trace.allSolid)
					clip.Finish(contents, trace);
			}
		}

		void TraceSeas(const Level& level, const Sweep& sweep, std::uint32_t mask, TraceResult& trace)
		{
			level.liquidCells.Near(sweep.bounds.min.x, sweep.bounds.min.y, sweep.bounds.max.x, sweep.bounds.max.y, [&](std::uint32_t index) {
				const auto& sea = level.liquids[index];
				const double surface = sea.surface + level.RiseOf(sea.body);
				if (!(sea.contents & mask) || trace.allSolid || !(surface > sea.bottom) || level.Gone(sea.body))
					return;
				partition::Bounds box{{sea.areaMin[0], sea.areaMin[1], sea.bottom}, {sea.areaMax[0], sea.areaMax[1], surface}};
				if (!Overlap(box, sweep.bounds))
					return;
				if (!sea.Whole())
				{
					TraceArea(sea, surface, sweep, trace);
					return;
				}
				std::array<Plane, 6> planes{
					Plane{{0, 0, 1}, surface, sea.surfaceMaterial},
					Plane{{0, 0, -1}, -sea.bottom, sea.surfaceMaterial},
					Plane{{1, 0, 0}, sea.areaMax[0], sea.surfaceMaterial},
					Plane{{-1, 0, 0}, -sea.areaMin[0], sea.surfaceMaterial},
					Plane{{0, 1, 0}, sea.areaMax[1], sea.surfaceMaterial},
					Plane{{0, -1, 0}, -sea.areaMin[1], sea.surfaceMaterial},
				};
				BrushClip clip(sweep, trace);
				if (std::ranges::all_of(planes, [&](const Plane& plane) { return clip.Add(plane.normal, plane.distance); }))
					clip.Finish(sea.contents, [&](std::uint32_t i) { return planes[i]; });
			});
		}

		bool InsideHull(const Level& level, const gmxmap::Hull& hull, const math::Vector3d& local)
		{
			for (std::uint32_t k = 0; k < hull.planeCount; ++k)
			{
				const auto& plane = level.hullData.planes[hull.planeFirst + k];
				if (plane.normal[0] * local.x + plane.normal[1] * local.y + plane.normal[2] * local.z - plane.distance > 0.0)
					return false;
			}
			return true;
		}
	}

	bool SweepWithin(const Level& level, const math::Vector3d& start, const math::Vector3d& delta, const math::Vector3d& extents, double& enter,
		double& leave)
	{
		enter = 0.0;
		leave = 1.0;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			// the ground's prisms reach under its chunks
			double low = level.extent.min[axis] - (axis == 2 ? DeepestGround(level) : 0.0) - extents[axis] - 1.0;
			double high = level.extent.max[axis] + extents[axis] + 1.0;
			if (delta[axis] == 0.0)
			{
				if (!(start[axis] >= low && start[axis] <= high))
					return false;
				continue;
			}
			double a = (low - start[axis]) / delta[axis];
			double b = (high - start[axis]) / delta[axis];
			enter = std::max(enter, std::min(a, b));
			leave = std::min(leave, std::max(a, b));
		}
		return enter <= leave;
	}

	int PiecesOf(const Level& level, const math::Vector3d& delta, double enter, double leave, const math::Vector3d& extents)
	{
		// hypot: squaring a part past 1e154 overflows
		auto part = delta * (leave - enter);
		double length = std::hypot(part.x, part.y, part.z);
		// no shorter than the box is wide: a piece reaches its extents past each end, shorter ones would look at the same tiles
		double piece = std::max({level.TileSize(), 1.0, 2.0 * std::abs(extents.x), 2.0 * std::abs(extents.y), 2.0 * std::abs(extents.z)});
		return static_cast<int>(std::clamp(std::ceil(length / piece), 1.0, static_cast<double>(MaxPieces)));
	}

	TraceResult Trace(const Level& level, const math::Vector3d& start, const math::Vector3d& delta, const math::Vector3d& extents,
		std::uint32_t mask)
	{
		Sweep sweep;
		sweep.start = start;
		sweep.end = start + delta;
		sweep.delta = delta;
		sweep.extents = extents;
		sweep.ray = extents.x == 0.0 && extents.y == 0.0 && extents.z == 0.0;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			sweep.bounds.min[axis] = std::min(sweep.start[axis], sweep.end[axis]) - extents[axis] - 1.0;
			sweep.bounds.max[axis] = std::max(sweep.start[axis], sweep.end[axis]) + extents[axis] + 1.0;
		}
		TraceResult trace;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			if (!std::isfinite(start[axis]) || !std::isfinite(delta[axis]) || !std::isfinite(extents[axis]))
				return trace;
		}
		double enter = 0.0, leave = 0.0;
		int pieces = SweepWithin(level, start, delta, extents, enter, leave) ? PiecesOf(level, delta, enter, leave, extents) : 0;

		// along that a piece about a tile long at a time, what each piece's box reaches clipped against the whole sweep.
		// A hit before a piece's end is the nearest: what's past it isn't looked at
		for (int k = 0; k < pieces && !trace.allSolid; ++k)
		{
			double from = enter + (leave - enter) * k / pieces, to = enter + (leave - enter) * (k + 1) / pieces;
			auto a = start + delta * from, b = start + delta * to;
			partition::Bounds region;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				region.min[axis] = std::max(std::min(a[axis], b[axis]) - extents[axis] - 1.0, sweep.bounds.min[axis]);
				region.max[axis] = std::min(std::max(a[axis], b[axis]) + extents[axis] + 1.0, sweep.bounds.max[axis]);
			}
			TracePieces(level, sweep, region, mask, trace);
			if (!trace.allSolid)
				TraceMeshes(level, sweep, region, mask, trace);
			if (!trace.allSolid)
				TraceGround(level, sweep, region, mask, trace);
			if (trace.fraction <= to)
				break;
		}
		if (!trace.allSolid)
			TraceSeas(level, sweep, mask, trace);
		if (!trace.allSolid)
			TraceRivers(level, sweep, mask, trace);
		return trace;
	}

	std::uint32_t PointContents(const Level& level, const math::Vector3d& point)
	{
		std::uint32_t contents = 0;
		level.ForEachTileTouching({point, point}, [&](const gmxmap::Tile& tile) {
			auto corner = level.Corner(tile);
			auto local = point - corner;
			for (std::uint32_t p = 0; p < tile.pieceCount; ++p)
			{
				auto hullIndex = level.pieces[tile.pieceFirst + p].hull;
				const auto& bounds = level.hullBounds[hullIndex];
				if (local.x < bounds.min.x || local.y < bounds.min.y || local.z < bounds.min.z || local.x > bounds.max.x ||
					local.y > bounds.max.y || local.z > bounds.max.z)
					continue;
				const auto& hull = level.hulls[hullIndex];
				if (InsideHull(level, hull, local))
					contents |= hull.contents;
			}
		});
		for (const auto* chunk : level.ChunksAt(point.x, point.y))
		{
			if (auto ground = level.ChunkHeight(*chunk, point.x, point.y);
				ground && point.z < *ground && point.z > *ground - DepthOf(level.HeightmapOf(*chunk)))
				contents |= gmxmap::ContentsSolid;
		}
		if (!(contents & gmxmap::ContentsSolid))
		{
			level.liquidCells.Near(point.x, point.y, point.x, point.y, [&](std::uint32_t index) {
				const auto& sea = level.liquids[index];
				if (point.z >= sea.bottom && point.z <= sea.surface + level.RiseOf(sea.body) && !level.Gone(sea.body) && sea.Inside(point.x, point.y))
					contents |= sea.contents;
			});
			if (liquid::Place place; !level.rivers.Empty() && level.RiverAt(point.x, point.y, point.z, place) && point.z <= place.surface && point.z >= place.surface - place.depth)
				contents |= level.liquidBodies[place.body].contents;
		}
		return contents;
	}

	std::uint32_t CellMaterial(const Level& level, const Chunk& chunk, std::uint32_t i, std::uint32_t j)
	{
		const auto& level0 = chunk.view.levels[0];
		int best = 0, most = -1;
		for (int k = 0; k < chunk.view.slotCount; ++k)
		{
			int amount = level0.Amount(k, i, j);
			if (amount > most)
			{
				most = amount;
				best = k;
			}
		}
		return level.HeightmapOf(chunk).slots[chunk.view.slots[best]];
	}

	double DeepestGround(const Level& level)
	{
		double deepest = GroundDepth;
		for (const auto& heightmap : level.heightmaps)
			deepest = std::max(deepest, DepthOf(heightmap));
		return deepest;
	}
}

#include "editor_qt/logic/proportional.h"

#include "editor/mesh_surface.h"
#include "editor/runs.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace gmx::editor
{
	using hammermesh::MeshData;
	using math::Vector3d;

	namespace
	{
		constexpr double Never = std::numeric_limits<double>::infinity();

		/// For finding the nearest of some points
		class PointTree
		{
		public:
			struct Point
			{
				Vector3d at;
				std::uint32_t vertex;
			};

			explicit PointTree(std::vector<Point> points) : points_(std::move(points)), axes_(points_.size()) { Split(0, points_.size()); }

			std::pair<double, std::uint32_t> Nearest(const Vector3d& to) const
			{
				std::pair<double, std::uint32_t> best{Never, 0};
				Search(0, points_.size(), to, best);
				return {std::sqrt(best.first), best.second};
			}

		private:
			void Split(std::size_t from, std::size_t to)
			{
				if (to - from < 2)
					return;
				Vector3d low = points_[from].at, high = low;
				for (auto i = from; i < to; ++i)
				{
					for (std::size_t k = 0; k < 3; ++k)
					{
						low[k] = std::min(low[k], points_[i].at[k]);
						high[k] = std::max(high[k], points_[i].at[k]);
					}
				}
				const auto size = high - low;
				const std::size_t axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
				const auto middle = from + (to - from) / 2;
				const auto at = [&](std::size_t i) { return points_.begin() + static_cast<std::ptrdiff_t>(i); };
				std::nth_element(at(from), at(middle), at(to), [axis](const Point& a, const Point& b) { return a.at[axis] < b.at[axis]; });
				axes_[middle] = static_cast<std::uint8_t>(axis);
				Split(from, middle);
				Split(middle + 1, to);
			}

			void Search(std::size_t from, std::size_t to, const Vector3d& point, std::pair<double, std::uint32_t>& best) const
			{
				if (from >= to)
					return;
				const auto middle = from + (to - from) / 2;
				const auto& here = points_[middle];
				if (const double distance = LengthSqr(here.at - point); distance < best.first)
					best = {distance, here.vertex};
				const double past = point[axes_[middle]] - here.at[axes_[middle]];
				const bool below = past < 0.0;
				below ? Search(from, middle, point, best) : Search(middle + 1, to, point, best);
				if (past * past < best.first)
					below ? Search(middle + 1, to, point, best) : Search(from, middle, point, best);
			}

			std::vector<Point> points_;
			std::vector<std::uint8_t> axes_;
		};

		/// How far a point of a flat face is from what two others of it are this far from, in a straight line between them
		double Across(const Vector3d& a, double fromA, const Vector3d& b, double fromB, const Vector3d& to)
		{
			const auto side = b - a, other = to - a;
			const double length = Length(side);
			if (length <= 0.0)
				return Never;
			const double x = (length * length + fromA * fromA - fromB * fromB) / (2.0 * length), below = fromA * fromA - x * x;
			if (below < 0.0)
				return Never;
			const double y = std::sqrt(below), toX = Dot(other, side) / length, toY = std::sqrt(std::max(0.0, LengthSqr(other) - toX * toX));
			const double cross = y + toY > 0.0 ? x + (toX - x) * y / (y + toY) : x;
			return cross >= 0.0 && cross <= length ? std::hypot(toX - x, toY + y) : Never;
		}

		void Walk(const MeshData& mesh, const std::vector<Vector3d>& points, std::vector<double>& distances, std::vector<std::uint32_t>& nearest)
		{
			const MeshLinks links(mesh);
			std::unordered_multimap<std::uint32_t, std::uint32_t> loose;
			for (std::uint32_t e = 0; e < mesh.EdgeCount(); ++e)
			{
				if (links.CornerOfEdge(e) == MeshLinks::None)
				{
					loose.emplace(mesh.edges[e].a, mesh.edges[e].b);
					loose.emplace(mesh.edges[e].b, mesh.edges[e].a);
				}
			}
			using Step = std::pair<double, std::uint32_t>;
			std::priority_queue<Step, std::vector<Step>, std::greater<>> next;
			for (std::uint32_t v = 0; v < distances.size(); ++v)
			{
				if (distances[v] == 0.0)
					next.emplace(0.0, v);
			}
			std::vector<std::uint8_t> done(distances.size());
			while (!next.empty())
			{
				const auto [distance, vertex] = next.top();
				next.pop();
				if (std::exchange(done[vertex], std::uint8_t(1)))
					continue;
				const auto reach = [&](std::uint32_t to, double far) {
					if (mesh.VertexHidden(to) || far >= distances[to])
						return;
					distances[to] = far;
					nearest[to] = nearest[vertex];
					next.emplace(far, to);
				};
				const auto& at = points[vertex];
				for (auto [edge, end] = loose.equal_range(vertex); edge != end; ++edge)
					reach(edge->second, distance + Distance(at, points[edge->second]));
				for (const auto corner : links.CornersOf(vertex))
				{
					const auto face = links.FaceOf(corner);
					if (mesh.FaceHidden(face))
						continue;
					const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face), own = corner - first;
					const std::uint32_t beside[2] = {mesh.cornerVerts[first + (own + 1) % count], mesh.cornerVerts[first + (own + count - 1) % count]};
					for (std::uint32_t i = 0; i < count; ++i)
					{
						const auto to = mesh.cornerVerts[first + i];
						if (done[to])
							continue;
						double far = distance + Distance(at, points[to]);
						for (const auto other : beside)
						{
							if (other != to && done[other])
								far = std::min(far, Across(at, distance, points[other], distances[other], points[to]));
						}
						reach(to, far);
					}
				}
			}
		}
	}

	double Proportional::Part(double distance, std::uint32_t vertex) const
	{
		if (distance >= size)
			return 0.0;
		const double near = 1.0 - distance / size;
		switch (falloff)
		{
		case Falloff::Smooth:
			return near * near * (3.0 - 2.0 * near);
		case Falloff::Sphere:
			return std::sqrt(near * (2.0 - near));
		case Falloff::Root:
			return std::sqrt(near);
		case Falloff::InverseSquare:
			return near * (2.0 - near);
		case Falloff::Sharp:
			return near * near;
		case Falloff::Linear:
			return near;
		case Falloff::Constant:
			return 1.0;
		case Falloff::Random:
		{
			// the same each time
			auto mixed = vertex * 0x9e3779b9u;
			mixed = (mixed ^ mixed >> 15) * 0x85ebca6bu;
			mixed = (mixed ^ mixed >> 13) * 0xc2b2ae35u;
			return near * static_cast<double>(mixed ^ mixed >> 16) / 4294967295.0;
		}
		}
		return 0.0;
	}

	std::vector<Reach> ReachFrom(const MeshData& mesh, const MeshParts& parts, const math::Matrix3x4d& matrix, bool connected)
	{
		const auto count = mesh.VertexCount();
		std::vector<Vector3d> points(count);
		ForEach(count, 8192, Threads::All, [&](std::size_t v) {
			const auto& at = mesh.positions[v];
			points[v] = VectorTransform(Vector3d{at.x, at.y, at.z}, matrix);
		});
		std::vector<double> distances(count, Never);
		std::vector<std::uint32_t> nearest(count);
		std::vector<PointTree::Point> selected;
		for (std::uint32_t v = 0; v < count; ++v)
		{
			if (!parts.vertices[v])
				continue;
			distances[v] = 0.0;
			nearest[v] = v;
			selected.push_back({points[v], v});
		}
		if (selected.empty())
			return {};
		if (connected)
			Walk(mesh, points, distances, nearest);
		else
		{
			const PointTree tree(std::move(selected));
			ForEach(count, 2048, Threads::All, [&](std::size_t v) {
				if (!parts.vertices[v] && !mesh.VertexHidden(static_cast<std::uint32_t>(v)))
					std::tie(distances[v], nearest[v]) = tree.Nearest(points[v]);
			});
		}
		std::vector<Reach> reached;
		for (std::uint32_t v = 0; v < count; ++v)
		{
			if (!parts.vertices[v] && distances[v] < Never)
				reached.push_back({static_cast<float>(distances[v]), v, nearest[v]});
		}
		std::ranges::sort(reached, {}, &Reach::distance);
		return reached;
	}
}

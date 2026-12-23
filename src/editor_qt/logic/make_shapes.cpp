#include "editor_qt/logic/make_shapes.h"

#include "editor/import_shape.h"
#include "editor/mesh_surface.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <tuple>
#include <utility>
#include <vector>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		struct Point
		{
			double x = 0.0;
			double y = 0.0;
		};
		using Ring = std::vector<std::uint32_t>;

		/// Clean of what sines and cosines leave in the last digits
		double Clean(double part)
		{
			constexpr double fine = 1099511627776.0;
			return std::nearbyint(part * fine) / fine;
		}

		/// A shape's points and faces from a box's low corner. x goes across, y up and z along the axis
		class Maker
		{
		public:
			Maker(const Box& box, int axis, bool back) : box_(box), back_(back)
			{
				constexpr int across[3][3] = {{1, 2, 0}, {0, 2, 1}, {0, 1, 2}};
				std::copy_n(across[axis], 3, axes_);
				turned_ = (axis == 1) != back;
				const auto size = box.Size();
				size_ = {size[static_cast<std::size_t>(axes_[0])], size[static_cast<std::size_t>(axes_[1])], size[static_cast<std::size_t>(axes_[2])]};
			}

			const Vector3d& Size() const { return size_; }

			std::uint32_t Add(const Vector3d& at)
			{
				Vector3d point;
				for (std::size_t i = 0; i < 3; ++i)
				{
					const auto axis = static_cast<std::size_t>(axes_[i]);
					const bool from = i == 0 && back_;
					const double low = from ? box_.high[axis] : box_.low[axis], high = from ? box_.low[axis] : box_.high[axis];
					point[axis] = at[i] == size_[i] ? high : from ? low - at[i] : low + at[i];
				}
				points_.push_back(point);
				return static_cast<std::uint32_t>(points_.size() - 1);
			}

			/// Clockwise from outside
			void Face(Ring ring)
			{
				if (turned_)
					std::ranges::reverse(ring);
				faces_.push_back(std::move(ring));
			}

			/// An outline, the other way round than a clock, stood up from low to high
			void Prism(const std::vector<Point>& outline, double low, double high)
			{
				Ring bottom, top;
				for (const auto& point : outline)
				{
					bottom.push_back(Add({point.x, point.y, low}));
					top.push_back(Add({point.x, point.y, high}));
				}
				for (std::size_t i = 0; i < outline.size(); ++i)
				{
					const auto next = (i + 1) % outline.size();
					Face({bottom[i], top[i], top[next], bottom[next]});
				}
				Face(bottom);
				std::ranges::reverse(top);
				Face(std::move(top));
			}

			hammermesh::MeshData Take(const std::string& material, const Vector3d& origin)
			{
				hammermesh::MeshData mesh;
				mesh.materials = {material};
				for (const auto& point : points_)
					mesh.positions.push_back({point.x - origin.x, point.y - origin.y, point.z - origin.z});
				for (const auto& face : faces_)
				{
					mesh.faceFirst.push_back(mesh.CornerCount());
					mesh.faceSize.push_back(static_cast<std::uint32_t>(face.size()));
					for (const auto vertex : face)
						mesh.cornerVerts.push_back(vertex);
				}
				hammermesh::RebuildEdges(mesh);
				auto matrix = math::Matrix3x4d::Identity();
				matrix.SetOrigin(origin);
				for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
				{
					const auto mapping = WorldMapping(FaceNormal(mesh, face), matrix);
					if (face == 0)
						mesh.defaultMapping = mapping;
					mesh.SetMapping(face, mapping);
				}
				return mesh;
			}

		private:
			Box box_;
			int axes_[3] = {};
			bool back_ = false;
			bool turned_ = false;
			Vector3d size_;
			std::vector<Vector3d> points_;
			std::vector<Ring> faces_;
		};

		/// Round corners go to whole units, or parts of one in something small
		double RoundingOf(const Vector3d& size, int sides)
		{
			const double least = std::min(size.x, size.y);
			return std::exp2(std::clamp(std::floor(std::log2(std::min(least / 64.0, 2.0 * least / sides))), -20.0, 0.0));
		}

		double Rounded(double value, double size, double to)
		{
			const double rounded = std::nearbyint(value / to) * to;
			return std::abs(value - size) < 1.0e-9 * size || rounded > size ? size : std::max(rounded, 0.0);
		}

		/// Around the middle of a square, 0 to 1, flat at the bottom and touching all four sides
		std::vector<Point> Around(int sides)
		{
			std::vector<Point> points;
			Point low{1.0, 1.0}, high{-1.0, -1.0};
			for (int i = 0; i < sides; ++i)
			{
				const double angle = (i + 0.5) / sides * 2.0 * std::numbers::pi - std::numbers::pi / 2.0;
				const auto& point = points.emplace_back(std::cos(angle), std::sin(angle));
				low = {std::min(low.x, point.x), std::min(low.y, point.y)};
				high = {std::max(high.x, point.x), std::max(high.y, point.y)};
			}
			for (auto& point : points)
				point = {Clean((point.x - low.x) / (high.x - low.x)), Clean((point.y - low.y) / (high.y - low.y))};
			return points;
		}

		/// Part of a ring that's as wide as its box, with the walls' width inside it
		struct Bend
		{
			/// Of each side's start, and the last one's end
			std::vector<Point> ways;
			Point middle;
			Point radius;
			double wall = 0.0;
			/// In radians
			double arc = 0.0;
			int sides = 0;
			/// All the way round, its end is its start
			bool closed = false;

			Bend(const Vector3d& size, const ShapeSettings& settings) : sides(std::clamp(settings.sides, 3, ShapeSettings::MostSides))
			{
				const double degrees = std::clamp(settings.arc, 1.0, 360.0);
				arc = degrees * std::numbers::pi / 180.0;
				closed = degrees == 360.0 && settings.addHeight == 0.0;
				for (int i = 0; i < sides + (closed ? 0 : 1); ++i)
				{
					const double angle = settings.startAngle * std::numbers::pi / 180.0 + arc * i / sides;
					ways.push_back({Clean(std::cos(angle)), Clean(std::sin(angle))});
				}
				// the inside is what sticks out farthest where none of it is on that side of the middle
				struct Span
				{
					double low, high, inside;
				};
				const auto spanOf = [&](double Point::*which) {
					const auto [low, high] = std::ranges::minmax(ways, {}, which);
					return Span{low.*which, high.*which, std::max(low.*which, 0.0) + std::max(-(high.*which), 0.0)};
				};
				const auto x = spanOf(&Point::x), y = spanOf(&Point::y);
				const auto mostWall = [](double length, const Span& span) { return length / (span.inside + (span.high - span.low) * 16.0 / 15.0); };
				wall = std::clamp(settings.wallWidth, 1.0e-6 * std::min(size.x, size.y), std::min(mostWall(size.x, x), mostWall(size.y, y)));
				const auto fit = [&](double length, const Span& span, double& radius, double& middle) {
					radius = (length - wall * span.inside) / (span.high - span.low);
					middle = -(span.low < 0.0 ? radius : radius - wall) * span.low;
				};
				fit(size.x, x, radius.x, middle.x);
				fit(size.y, y, radius.y, middle.y);
			}

			/// in is how far in from the outside
			Point At(int side, double in) const
			{
				const auto& way = ways[static_cast<std::size_t>(closed ? side % sides : side)];
				return {middle.x + (radius.x - in) * way.x, middle.y + (radius.y - in) * way.y};
			}
		};

		void Arch(Maker& make, const ShapeSettings& settings)
		{
			const auto& size = make.Size();
			const Bend bend(size, settings);
			// not so much that the wall or a side of the inside goes flat
			const double innermost = (std::min(bend.radius.x, bend.radius.y) - bend.wall) * bend.arc / bend.sides;
			const double rounding = std::min(RoundingOf(size, bend.sides), std::exp2(std::floor(std::log2(std::min(bend.wall / 4.0, innermost / 2.0))))), up = settings.addHeight;
			// sides that are all above each other don't touch
			const bool apart = std::abs(up) >= size.z;
			std::map<std::tuple<int, int, bool, double>, std::uint32_t> points;
			const auto at = [&](int side, int end, bool inside, double height) {
				const int way = bend.closed ? (side + end) % bend.sides : side + end;
				const auto [place, fresh] = points.try_emplace({way, apart ? side : 0, inside, height}, 0u);
				if (fresh)
				{
					const auto point = bend.At(way, inside ? bend.wall : 0.0);
					place->second = make.Add({Rounded(point.x, size.x, rounding), Rounded(point.y, size.y, rounding), height});
				}
				return place->second;
			};
			// across a side's start or end
			const auto wall = [&](int side, int end, double low, double high) {
				if (end)
					make.Face({at(side, 1, false, low), at(side, 1, false, high), at(side, 1, true, high), at(side, 1, true, low)});
				else
					make.Face({at(side, 0, true, low), at(side, 0, true, high), at(side, 0, false, high), at(side, 0, false, low)});
			};
			for (int side = 0; side < bend.sides; ++side)
			{
				const double low = up * side, high = up == 0.0 ? size.z : low + size.z;
				// where the sides next to it start or end
				const bool before = !apart && up != 0.0 && side > 0, after = !apart && up != 0.0 && side + 1 < bend.sides;
				const double beforeAt = up > 0.0 ? up * (side - 1) + size.z : up * (side - 1), afterAt = up > 0.0 ? up * (side + 1) : up * (side + 1) + size.z;
				for (const bool inside : {false, true})
				{
					Ring start{at(side, 0, inside, low)}, end{at(side, 1, inside, high)};
					if (before)
						start.push_back(at(side, 0, inside, beforeAt));
					start.push_back(at(side, 0, inside, high));
					if (after)
						end.push_back(at(side, 1, inside, afterAt));
					end.push_back(at(side, 1, inside, low));
					start.insert(start.end(), end.begin(), end.end());
					if (inside)
						std::ranges::reverse(start);
					make.Face(std::move(start));
				}
				make.Face({at(side, 0, true, high), at(side, 1, true, high), at(side, 1, false, high), at(side, 0, false, high)});
				make.Face({at(side, 0, false, low), at(side, 1, false, low), at(side, 1, true, low), at(side, 0, true, low)});
				if (bend.closed)
					continue;
				if (before)
					up > 0.0 ? wall(side, 0, beforeAt, high) : wall(side, 0, low, beforeAt);
				else if (apart || side == 0)
					wall(side, 0, low, high);
				if (after)
					up > 0.0 ? wall(side, 1, low, afterAt) : wall(side, 1, afterAt, high);
				else if (apart || side + 1 == bend.sides)
					wall(side, 1, low, high);
			}
		}

		void Torus(Maker& make, const ShapeSettings& settings)
		{
			const auto& size = make.Size();
			const Bend bend(size, settings);
			const auto section = Around(std::clamp(settings.sectionSides, 3, ShapeSettings::MostSides));
			std::vector<Ring> rings;
			for (int way = 0; way < static_cast<int>(bend.ways.size()); ++way)
			{
				auto& ring = rings.emplace_back();
				for (const auto& around : section)
				{
					const auto point = bend.At(way, bend.wall * (1.0 - around.x));
					const double height = around.y * size.z;
					ring.push_back(make.Add({point.x, point.y, settings.addHeight == 0.0 ? height : height + settings.addHeight * way}));
				}
			}
			for (int side = 0; side < bend.sides; ++side)
			{
				const auto &from = rings[static_cast<std::size_t>(side)], &to = rings[static_cast<std::size_t>(side + 1) % rings.size()];
				for (std::size_t k = 0; k < section.size(); ++k)
				{
					const auto next = (k + 1) % section.size();
					make.Face({from[k], from[next], to[next], to[k]});
				}
			}
			if (bend.closed)
				return;
			make.Face(rings.back());
			std::ranges::reverse(rings.front());
			make.Face(rings.front());
		}

		void Sphere(Maker& make, int sides)
		{
			const auto& size = make.Size();
			const auto around = Around(sides);
			const int rows = std::max(2, sides / 2);
			// an odd number of rows has none at the middle
			const double widest = std::sin(std::numbers::pi * (rows / 2) / rows);
			const auto bottom = make.Add({size.x / 2.0, size.y / 2.0, 0.0}), top = make.Add({size.x / 2.0, size.y / 2.0, size.z});
			std::vector<Ring> rings;
			for (int row = 1; row < rows; ++row)
			{
				const double angle = std::numbers::pi * row / rows;
				const double wide = Clean(std::sin(angle) / widest), high = Clean((1.0 - std::cos(angle)) / 2.0);
				auto& ring = rings.emplace_back();
				for (const auto& point : around)
					ring.push_back(make.Add({(0.5 + (point.x - 0.5) * wide) * size.x, (0.5 + (point.y - 0.5) * wide) * size.y, high * size.z}));
			}
			for (std::size_t i = 0; i < around.size(); ++i)
			{
				const auto next = (i + 1) % around.size();
				make.Face({bottom, rings.front()[i], rings.front()[next]});
				for (std::size_t row = 0; row + 1 < rings.size(); ++row)
					make.Face({rings[row][i], rings[row + 1][i], rings[row + 1][next], rings[row][next]});
				make.Face({rings.back()[i], top, rings.back()[next]});
			}
		}
	}

	const char* NameOf(ShapeKind kind)
	{
		constexpr const char* names[] = {"Plane", "Box", "Wedge", "Cylinder", "Spike", "Sphere", "Arch", "Torus", "Stairs"};
		return names[static_cast<int>(kind)];
	}

	const char* IconOf(ShapeKind kind)
	{
		constexpr const char* icons[] = {"plane", "box", "wedge", "cylinder", "spike", "sphere", "arch", "torus", "stairs"};
		return icons[static_cast<int>(kind)];
	}

	ShapeSettings ShapeSettings::Of(ShapeKind kind)
	{
		ShapeSettings settings;
		if (kind == ShapeKind::Torus)
		{
			settings.sides = 16;
			settings.arc = 360.0;
		}
		else if (kind == ShapeKind::Arch || kind == ShapeKind::Wedge || kind == ShapeKind::Stairs)
			settings.axis = 1;
		return settings;
	}

	hammermesh::MeshData MakeShape(ShapeKind kind, const Box& box, const ShapeSettings& settings, const std::string& material, const Vector3d& origin)
	{
		const bool turns = kind == ShapeKind::Wedge || kind == ShapeKind::Stairs;
		Maker make(box, std::clamp(settings.axis, 0, 2), turns && settings.back);
		const auto& size = make.Size();
		const int sides = std::clamp(settings.sides, 3, ShapeSettings::MostSides);
		const auto ring = [&] {
			auto points = Around(sides);
			const double rounding = RoundingOf(size, sides);
			for (auto& point : points)
				point = {Rounded(point.x * size.x, size.x, rounding), Rounded(point.y * size.y, size.y, rounding)};
			return points;
		};
		switch (kind)
		{
		case ShapeKind::Plane:
		{
			Ring corners{make.Add({0.0, 0.0, 0.0}), make.Add({0.0, size.y, 0.0}), make.Add({size.x, size.y, 0.0}), make.Add({size.x, 0.0, 0.0})};
			if (settings.back)
				std::ranges::reverse(corners);
			make.Face(std::move(corners));
			break;
		}
		case ShapeKind::Box:
			make.Prism({{0.0, 0.0}, {size.x, 0.0}, {size.x, size.y}, {0.0, size.y}}, 0.0, size.z);
			break;
		case ShapeKind::Wedge:
			make.Prism({{0.0, 0.0}, {size.x, 0.0}, {size.x, size.y}}, 0.0, size.z);
			break;
		case ShapeKind::Cylinder:
			make.Prism(ring(), 0.0, size.z);
			break;
		case ShapeKind::Spike:
		{
			const auto points = ring();
			Ring base;
			for (const auto& point : points)
				base.push_back(make.Add({point.x, point.y, 0.0}));
			const auto top = make.Add({size.x / 2.0, size.y / 2.0, size.z});
			for (std::size_t i = 0; i < base.size(); ++i)
				make.Face({base[i], top, base[(i + 1) % base.size()]});
			make.Face(base);
			break;
		}
		case ShapeKind::Sphere:
			Sphere(make, sides);
			break;
		case ShapeKind::Arch:
			Arch(make, settings);
			break;
		case ShapeKind::Torus:
			Torus(make, settings);
			break;
		case ShapeKind::Stairs:
		{
			const int steps = static_cast<int>(std::clamp(std::round(size.y / std::max(settings.stepHeight, 1.0e-6)), 1.0, double(ShapeSettings::MostSides)));
			const double rounding = std::exp2(std::clamp(std::floor(std::log2(size.x / steps / 8.0)), -20.0, 0.0));
			const auto across = [&](int step) { return Rounded(size.x * step / steps, size.x, rounding); };
			const auto up = [&](int step) { return step == steps ? size.y : size.y * step / steps; };
			std::vector<Point> outline{{0.0, 0.0}, {size.x, 0.0}};
			for (int step = steps; step > 0; --step)
			{
				outline.push_back({across(step), up(step)});
				outline.push_back({across(step - 1), up(step)});
			}
			make.Prism(outline, 0.0, size.z);
			break;
		}
		}
		return make.Take(material, origin);
	}

	hammermesh::FaceMapping WorldMapping(const Vector3d& normal, const math::Matrix3x4d& matrix)
	{
		const auto x = matrix.Column(0), y = matrix.Column(1), z = matrix.Column(2);
		auto world = Cross(y, z) * normal.x + Cross(z, x) * normal.y + Cross(x, y) * normal.z;
		if (Dot(Cross(x, y), z) < 0.0)
			world = -world;
		// Hammer's base axes: floors, then walls along x, then along y
		struct Base
		{
			Vector3d normal, u, v;
		};
		static const Base bases[] = {{{0, 0, 1}, {1, 0, 0}, {0, -1, 0}}, {{1, 0, 0}, {0, 1, 0}, {0, 0, -1}}, {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}};
		const auto* best = &bases[0];
		for (const auto& base : bases)
		{
			if (std::abs(Dot(world, base.normal)) > std::abs(Dot(world, best->normal)) * (1.0 + 1.0e-9))
				best = &base;
		}
		constexpr double scale = 0.25;
		hammermesh::FaceMapping mapping{};
		mapping.mapping = hammermesh::BrushMapping;
		for (const int side : {0, 1})
		{
			const auto& axis = side ? best->v : best->u;
			Vector3d own{Dot(axis, x), Dot(axis, y), Dot(axis, z)};
			const double length = Length(own);
			own = length > 0.0 ? own / length : axis;
			auto* to = side ? mapping.vAxis : mapping.uAxis;
			for (int i = 0; i < 3; ++i)
				to[i] = static_cast<float>(own[static_cast<std::size_t>(i)]) + 0.0f;
			const double of[3] = {axis.x, axis.y, axis.z};
			to[3] = MovedShift(of, 0.0, scale, matrix.Origin()) + 0.0f;
			mapping.scale[side] = static_cast<float>(length > 0.0 ? scale / length : scale);
		}
		return mapping;
	}
}

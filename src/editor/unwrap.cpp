#include "editor/unwrap.h"

#include "gmx/math/transform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <numeric>
#include <unordered_map>

namespace gmx::editor
{
	using hammermesh::Float2;
	using math::Matrix3x4d;
	using math::Vector3d;

	namespace
	{
		using Index = std::uint32_t;
		constexpr auto None = EditMesh::None;

		struct Flat
		{
			double x = 0.0;
			double y = 0.0;
		};

		TextureSize SizeOf(const EditMesh& mesh, Index f, const TextureSizes& sizes)
		{
			const auto material = mesh.Material(f);
			const auto size = sizes && material < mesh.Materials().size() ? sizes(mesh.Materials()[material]) : TextureSize();
			return size.width > 0.0 && size.height > 0.0 ? size : TextureSize();
		}

		void UseUvs(EditMesh& mesh, Index f)
		{
			auto mapping = mesh.Mapping(f);
			mapping.mapping = hammermesh::UvMapping;
			mesh.SetMapping(f, mapping);
		}

		void Put(EditMesh& mesh, Index l, double u, double v) { mesh.SetUv(l, {static_cast<float>(u), static_cast<float>(v)}); }

		std::vector<Index> There(const EditMesh& mesh, std::span<const Index> faces)
		{
			std::vector<Index> there;
			std::ranges::copy_if(faces, std::back_inserter(there), [&](Index f) { return mesh.HasFace(f); });
			std::ranges::sort(there);
			there.erase(std::ranges::unique(there).begin(), there.end());
			return there;
		}

		/// A piece that's laid flat by itself
		struct Chart
		{
			struct Triangle
			{
				std::array<Index, 3> points;
				/// Its corners on its own plane, as the front is seen with y down
				std::array<Flat, 3> flat;
				double area = 0.0;
				/// The way its texture would go, from flat's x
				Flat upright;
			};
			std::vector<Index> faces;
			std::vector<Vector3d> points;
			std::vector<Triangle> triangles;
			std::vector<Flat> uvs;
			Vector3d front;
			double width = 0.0;
			double height = 0.0;
		};

		/// The least squares of angles kept in every triangle, with two points held where they are. Better the longer it goes
		void KeepAngles(Chart& chart)
		{
			const auto count = chart.points.size();
			// the two farthest from each other
			std::array<Index, 2> held{};
			auto farthest = [&](Index from) {
				Index far = from;
				double most = -1.0;
				for (Index i = 0; i < count; ++i)
				{
					if (const double distance = math::Distance(chart.points[i], chart.points[from]); distance > most)
					{
						most = distance;
						far = i;
					}
				}
				return far;
			};
			held[0] = farthest(0);
			held[1] = farthest(held[0]);
			// as far apart as they are
			{
				auto &a = chart.uvs[held[0]], &b = chart.uvs[held[1]];
				const double length = std::hypot(b.x - a.x, b.y - a.y), far = math::Distance(chart.points[held[0]], chart.points[held[1]]);
				if (length > far * 1e-6)
					b = {a.x + (b.x - a.x) * far / length, a.y + (b.y - a.y) * far / length};
				else
					b = {a.x + far, a.y};
			}

			struct Row
			{
				std::array<Index, 3> points;
				std::array<Flat, 3> weights;
			};
			std::vector<Row> rows;
			for (const auto& triangle : chart.triangles)
			{
				const double size = std::sqrt(triangle.area * 2.0);
				if (!(size > 0.0))
					continue;
				Row row{triangle.points, {}};
				for (std::size_t i = 0; i < 3; ++i)
				{
					const auto &a = triangle.flat[(i + 1) % 3], &b = triangle.flat[(i + 2) % 3];
					row.weights[i] = {(b.x - a.x) / size, (b.y - a.y) / size};
				}
				rows.push_back(row);
			}
			std::vector<double> x(count * 2), direction, gradient, scaled, size(count * 2), left(rows.size() * 2), along(rows.size() * 2);
			for (Index i = 0; i < count; ++i)
			{
				x[i * 2] = chart.uvs[i].x;
				x[i * 2 + 1] = chart.uvs[i].y;
			}
			std::vector<bool> fixed(count);
			fixed[held[0]] = fixed[held[1]] = true;
			for (const auto& row : rows)
			{
				for (std::size_t i = 0; i < 3; ++i)
				{
					const auto& w = row.weights[i];
					size[row.points[i] * 2] += w.x * w.x + w.y * w.y;
					size[row.points[i] * 2 + 1] += w.x * w.x + w.y * w.y;
				}
			}
			// each weight times its point, as complex numbers
			auto forward = [&](const std::vector<double>& from, std::vector<double>& to) {
				for (std::size_t r = 0; r < rows.size(); ++r)
				{
					double real = 0.0, imaginary = 0.0;
					for (std::size_t i = 0; i < 3; ++i)
					{
						const auto& w = rows[r].weights[i];
						const double u = from[rows[r].points[i] * 2], v = from[rows[r].points[i] * 2 + 1];
						real += w.x * u - w.y * v;
						imaginary += w.y * u + w.x * v;
					}
					to[r * 2] = real;
					to[r * 2 + 1] = imaginary;
				}
			};
			auto back = [&](const std::vector<double>& from, std::vector<double>& to) {
				to.assign(count * 2, 0.0);
				for (std::size_t r = 0; r < rows.size(); ++r)
				{
					for (std::size_t i = 0; i < 3; ++i)
					{
						const auto p = rows[r].points[i];
						if (fixed[p])
							continue;
						const auto& w = rows[r].weights[i];
						to[p * 2] += w.x * from[r * 2] + w.y * from[r * 2 + 1];
						to[p * 2 + 1] += -w.y * from[r * 2] + w.x * from[r * 2 + 1];
					}
				}
			};
			auto ease = [&](const std::vector<double>& from, std::vector<double>& to) {
				to.resize(from.size());
				for (std::size_t i = 0; i < from.size(); ++i)
					to[i] = size[i] > 0.0 ? from[i] / size[i] : 0.0;
			};
			auto dot = [](const std::vector<double>& a, const std::vector<double>& b) { return std::inner_product(a.begin(), a.end(), b.begin(), 0.0); };
			forward(x, left);
			for (auto& value : left)
				value = -value;
			back(left, gradient);
			ease(gradient, scaled);
			direction = scaled;
			double now = dot(gradient, scaled);
			const double enough = now * 1e-12;
			// a few seconds at most
			const auto most = static_cast<std::size_t>(std::min(200.0 + 20.0 * std::sqrt(static_cast<double>(count)), 2.0e8 / static_cast<double>(rows.size() + 1) + 50.0));
			for (std::size_t i = 0; i < most && now > enough && now > 0.0; ++i)
			{
				forward(direction, along);
				const double steep = dot(along, along);
				if (!(steep > 0.0))
					break;
				const double by = now / steep;
				for (std::size_t k = 0; k < x.size(); ++k)
					x[k] += direction[k] * by;
				for (std::size_t k = 0; k < left.size(); ++k)
					left[k] -= along[k] * by;
				back(left, gradient);
				ease(gradient, scaled);
				const double next = dot(gradient, scaled), keep = next / now;
				for (std::size_t k = 0; k < direction.size(); ++k)
					direction[k] = scaled[k] + direction[k] * keep;
				now = next;
			}
			for (Index i = 0; i < count; ++i)
			{
				if (std::isfinite(x[i * 2]) && std::isfinite(x[i * 2 + 1]))
					chart.uvs[i] = {x[i * 2], x[i * 2 + 1]};
			}
		}

		/// As big as it is in the mesh, the right way up, its corner at 0 0
		void Straighten(Chart& chart)
		{
			double area = 0.0, flat = 0.0;
			Flat turn;
			for (const auto& triangle : chart.triangles)
			{
				const auto &a = chart.uvs[triangle.points[0]], &b = chart.uvs[triangle.points[1]], &c = chart.uvs[triangle.points[2]];
				area += triangle.area;
				flat += std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x)) * 0.5;
				// flat's x runs along the first two
				const double x = b.x - a.x, y = b.y - a.y, length = std::hypot(x, y);
				if (length > 0.0)
				{
					// where the texture's own right went
					turn.x += (x * triangle.upright.x - y * triangle.upright.y) / length * triangle.area;
					turn.y += (y * triangle.upright.x + x * triangle.upright.y) / length * triangle.area;
				}
			}
			const double size = flat > 0.0 ? std::sqrt(area / flat) : 1.0, length = std::hypot(turn.x, turn.y);
			const double c = length > area * 1e-6 ? turn.x / length : 1.0, s = length > area * 1e-6 ? -turn.y / length : 0.0;
			Flat low{1e300, 1e300}, high{-1e300, -1e300};
			for (auto& uv : chart.uvs)
			{
				uv = {(uv.x * c - uv.y * s) * size, (uv.x * s + uv.y * c) * size};
				low = {std::min(low.x, uv.x), std::min(low.y, uv.y)};
				high = {std::max(high.x, uv.x), std::max(high.y, uv.y)};
			}
			for (auto& uv : chart.uvs)
				uv = {uv.x - low.x, uv.y - low.y};
			chart.width = high.x - low.x;
			chart.height = high.y - low.y;
		}

		/// Faces that go together, and which of its points each of their corners is
		class ChartMaker
		{
		public:
			ChartMaker(const EditMesh& mesh, std::vector<Index> faces, const UnwrapHow& how) : mesh_(mesh), how_(how), of_(mesh.FaceEnd(), None), points_(mesh.LoopEnd(), None)
			{
				for (const auto f : faces)
					of_[f] = 0;
				std::vector<bool> done(mesh.FaceEnd());
				for (const auto start : faces)
				{
					if (done[start])
						continue;
					std::vector<Index> piece{start};
					done[start] = true;
					for (std::size_t i = 0; i < piece.size(); ++i)
					{
						ForNext(piece[i], [&](Index next) {
							if (!done[next])
							{
								done[next] = true;
								piece.push_back(next);
							}
						});
					}
					if (LiesFlat(piece))
						Make(std::move(piece));
					else
						Divide(piece);
				}
			}

			std::vector<Chart> charts;
			Index PointOf(Index l) const { return points_[l]; }

		private:
			bool Seam(Index l) const
			{
				const auto e = mesh_.LoopEdge(l);
				if (!mesh_.IsContinuous(e))
					return true;
				const auto f = mesh_.LoopFace(l), other = mesh_.LoopFace(mesh_.RadialLoop(l));
				return of_[other] != of_[f] || mesh_.Material(other) != mesh_.Material(f) || std::abs(mesh_.EdgeFaceAngle(e).value_or(0.0)) > how_.angle;
			}
			template <class Fn>
			void ForNext(Index f, Fn&& fn) const
			{
				for (const auto l : mesh_.FaceLoops(f))
				{
					if (!Seam(l))
						fn(mesh_.LoopFace(mesh_.RadialLoop(l)));
				}
			}

			Vector3d AreaNormal(Index f) const { return mesh_.FaceNormal(f) * mesh_.FaceArea(f); }

			/// Whether it all looks one way, or can be rolled out
			bool LiesFlat(const std::vector<Index>& piece) const
			{
				Vector3d front;
				for (const auto f : piece)
					front += AreaNormal(f);
				front = math::Normalized(front);
				if (std::ranges::all_of(piece, [&](Index f) { return math::Dot(mesh_.FaceNormal(f), front) > 0.2; }))
					return true;
				// a disc: points and faces are one more than the edges
				std::unordered_map<Index, Index> together;
				auto rootOf = [&](Index l) {
					together.try_emplace(l, l);
					while (together[l] != l)
						l = together[l] = together[together[l]];
					return l;
				};
				std::size_t loops = 0, joined = 0;
				for (const auto f : piece)
				{
					for (const auto l : mesh_.FaceLoops(f))
					{
						++loops;
						rootOf(l);
						if (Seam(l))
							continue;
						++joined;
						const auto across = mesh_.RadialLoop(l);
						together[rootOf(l)] = rootOf(mesh_.NextLoop(across));
						together[rootOf(mesh_.NextLoop(l))] = rootOf(across);
					}
				}
				const auto points = std::ranges::count_if(together, [&](const auto& pair) { return pair.first == pair.second; });
				return points + static_cast<std::ptrdiff_t>(piece.size()) == static_cast<std::ptrdiff_t>(loops - joined / 2) + 1;
			}

			/// Into pieces that each look one way
			void Divide(const std::vector<Index>& piece)
			{
				for (const auto start : piece)
				{
					if (of_[start])
						continue;
					const auto mark = static_cast<Index>(++divided_);
					std::vector<Index> part{start};
					of_[start] = mark;
					auto front = AreaNormal(start);
					for (std::size_t i = 0; i < part.size(); ++i)
					{
						for (const auto l : mesh_.FaceLoops(part[i]))
						{
							const auto e = mesh_.LoopEdge(l);
							if (!mesh_.IsContinuous(e))
								continue;
							const auto next = mesh_.LoopFace(mesh_.RadialLoop(l));
							if (of_[next] || mesh_.Material(next) != mesh_.Material(start) || std::abs(mesh_.EdgeFaceAngle(e).value_or(0.0)) > how_.angle ||
								math::Dot(mesh_.FaceNormal(next), math::Normalized(front)) < 0.6)
								continue;
							of_[next] = mark;
							front += AreaNormal(next);
							part.push_back(next);
						}
					}
					parts_.push_back(std::move(part));
				}
				for (auto& part : parts_)
					Make(std::move(part));
				parts_.clear();
			}

			void Make(std::vector<Index> faces)
			{
				auto& chart = charts.emplace_back();
				std::vector<Index> triangles;
				for (const auto f : faces)
				{
					chart.front += AreaNormal(f);
					for (const auto start : mesh_.FaceLoops(f))
					{
						if (points_[start] != None)
							continue;
						// all its corners at the vertex that are joined
						const auto point = static_cast<Index>(chart.points.size()), v = mesh_.LoopVertex(start);
						chart.points.push_back(mesh_.Position(v));
						std::vector<Index> left{start};
						points_[start] = point;
						while (!left.empty())
						{
							const auto l = left.back();
							left.pop_back();
							auto join = [&](Index other) {
								if (points_[other] == None)
								{
									points_[other] = point;
									left.push_back(other);
								}
							};
							if (!Seam(l))
								join(mesh_.NextLoop(mesh_.RadialLoop(l)));
							if (const auto before = mesh_.PreviousLoop(l); !Seam(before))
								join(mesh_.RadialLoop(before));
						}
					}
				}
				chart.front = math::Normalized(chart.front);
				if (chart.front == Vector3d())
					chart.front = {0, 0, 1};
				const auto axes = AxesFor(chart.front, Alignment::Face);
				for (const auto& point : chart.points)
					chart.uvs.push_back({math::Dot(point - chart.points[0], axes[0]), math::Dot(point - chart.points[0], axes[1])});
				bool flat = true;
				for (const auto f : faces)
				{
					const auto normal = mesh_.FaceNormal(f);
					flat = flat && (normal == Vector3d() || math::Dot(normal, chart.front) > 1.0 - 1e-6);
					const auto own = AxesFor(normal == Vector3d() ? chart.front : normal, Alignment::Face);
					mesh_.Triangulate(f, triangles);
					for (std::size_t i = 0; i + 2 < triangles.size(); i += 3)
					{
						Chart::Triangle triangle;
						std::array<Vector3d, 3> at;
						for (std::size_t k = 0; k < 3; ++k)
						{
							triangle.points[k] = points_[triangles[i + k]];
							at[k] = chart.points[triangle.points[k]];
						}
						const auto out = math::Cross(at[2] - at[0], at[1] - at[0]);
						triangle.area = math::Length(out) * 0.5;
						const auto x = math::Normalized(at[1] - at[0]), y = math::Cross(x, math::Normalized(out));
						for (std::size_t k = 0; k < 3; ++k)
							triangle.flat[k] = {math::Dot(at[k] - at[0], x), math::Dot(at[k] - at[0], y)};
						// what turns x to the texture's right
						triangle.upright = {math::Dot(own[0], x), math::Dot(own[0], y)};
						chart.triangles.push_back(triangle);
					}
				}
				chart.faces = std::move(faces);
				if (!flat)
					KeepAngles(chart);
				Straighten(chart);
			}

			const EditMesh& mesh_;
			const UnwrapHow& how_;
			// 0 for faces in it, or the part they were divided into
			std::vector<Index> of_;
			std::vector<Index> points_;
			std::size_t divided_ = 0;
			std::vector<std::vector<Index>> parts_;
		};

		/// Boxes on shelves, in a place as wide for its height as told. Returns its width
		double Pack(std::vector<Chart*>& charts, std::vector<Flat>& places, double shape, double margin)
		{
			std::ranges::stable_sort(charts, std::greater(), [](const Chart* chart) { return chart->height; });
			// many small ones have no room for more
			margin = std::min(margin, 0.5 / (std::sqrt(static_cast<double>(charts.size())) + 1.0));
			double area = 0.0, widest = 0.0;
			for (const auto* chart : charts)
			{
				area += chart->width * chart->height;
				widest = std::max({widest, chart->width, chart->height * shape});
			}
			auto fits = [&](double width) {
				const double gap = width * margin, height = width / shape;
				double x = gap, y = gap, shelf = 0.0;
				places.clear();
				for (const auto* chart : charts)
				{
					if (x > gap && x + chart->width + gap > width)
					{
						x = gap;
						y += shelf + gap;
						shelf = 0.0;
					}
					places.push_back({x, y});
					x += chart->width + gap;
					shelf = std::max(shelf, chart->height);
					if (x > width * (1.0 + 1e-9) || y + shelf + gap > height * (1.0 + 1e-9))
						return false;
				}
				return true;
			};
			double low = std::max(widest, std::sqrt(area * shape)), high = std::max(low, 1e-6) * (1.0 + 4.0 * margin);
			while (!fits(high))
				high *= 1.25;
			for (int i = 0; i < 30; ++i)
			{
				const double middle = (low + high) * 0.5;
				(fits(middle) ? high : low) = middle;
			}
			fits(high);
			return high;
		}
	}

	void Unwrap(EditMesh& mesh, std::span<const Index> faces, const UnwrapHow& how, const TextureSizes& sizes)
	{
		const auto there = There(mesh, faces);
		ChartMaker maker(mesh, there, how);
		std::map<Index, std::vector<Chart*>> byMaterial;
		for (auto& chart : maker.charts)
			byMaterial[mesh.Material(chart.faces[0])].push_back(&chart);
		for (auto& [material, charts] : byMaterial)
		{
			const auto size = SizeOf(mesh, charts[0]->faces[0], sizes);
			std::vector<Flat> places;
			const double filled = size.width / Pack(charts, places, size.width / size.height, std::clamp(how.margin, 0.0, 0.2));
			const double texels = how.scale > 0.0 ? 1.0 / how.scale : filled;
			for (std::size_t i = 0; i < charts.size(); ++i)
			{
				for (const auto f : charts[i]->faces)
				{
					UseUvs(mesh, f);
					for (const auto l : mesh.FaceLoops(f))
					{
						const auto& uv = charts[i]->uvs[maker.PointOf(l)];
						Put(mesh, l, (places[i].x + uv.x) * texels, (places[i].y + uv.y) * texels);
					}
				}
			}
		}
	}

	void ProjectCube(EditMesh& mesh, std::span<const Index> faces, const Matrix3x4d& matrix, double size, const TextureSizes& sizes)
	{
		// around where it is, uvs far from 0 have no room
		const auto middle = matrix.Origin();
		for (const auto f : There(mesh, faces))
		{
			std::vector<Vector3d> points;
			for (const auto v : mesh.FaceVertices(f))
				points.push_back(math::VectorTransform(mesh.Position(v), matrix));
			Vector3d out;
			for (std::size_t i = 1; i + 1 < points.size(); ++i)
				out += math::Cross(points[i + 1] - points[0], points[i] - points[0]);
			const auto axes = AxesFor(math::Normalized(out), Alignment::World);
			const auto texture = SizeOf(mesh, f, sizes);
			const double u = std::fmod(math::Dot(middle, axes[0]), size), v = std::fmod(math::Dot(middle, axes[1]), size);
			UseUvs(mesh, f);
			std::size_t i = 0;
			for (const auto l : mesh.FaceLoops(f))
			{
				const auto by = points[i++] - middle;
				Put(mesh, l, (math::Dot(by, axes[0]) + u) / size * texture.width, (math::Dot(by, axes[1]) + v) / size * texture.height);
			}
		}
	}

	void ProjectView(EditMesh& mesh, std::span<const Index> faces, const Seen& seen, double width, double height, bool fill, const TextureSizes& sizes)
	{
		const auto there = There(mesh, faces);
		Flat low{-width * 0.5, -height * 0.5}, high{width * 0.5, height * 0.5};
		if (fill)
		{
			low = {1e300, 1e300};
			high = {-1e300, -1e300};
			for (const auto f : there)
			{
				for (const auto v : mesh.FaceVertices(f))
				{
					const auto at = seen(mesh.Position(v));
					low = {std::min(low.x, at.x), std::min(low.y, at.y)};
					high = {std::max(high.x, at.x), std::max(high.y, at.y)};
				}
			}
		}
		const double x = high.x > low.x ? high.x - low.x : 1.0, y = high.y > low.y ? high.y - low.y : 1.0;
		for (const auto f : there)
		{
			const auto texture = SizeOf(mesh, f, sizes);
			UseUvs(mesh, f);
			for (const auto l : mesh.FaceLoops(f))
			{
				const auto at = seen(mesh.Position(mesh.LoopVertex(l)));
				Put(mesh, l, (at.x - low.x) / x * texture.width, (at.y - low.y) / y * texture.height);
			}
		}
	}

	void ResetUvs(EditMesh& mesh, std::span<const Index> faces, const TextureSizes& sizes)
	{
		for (const auto f : There(mesh, faces))
		{
			const auto texture = SizeOf(mesh, f, sizes);
			const auto size = mesh.FaceSize(f);
			UseUvs(mesh, f);
			std::size_t i = 0;
			for (const auto l : mesh.FaceLoops(f))
			{
				// clockwise, as the face is
				static constexpr Flat square[] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};
				const double angle = 2.0 * std::numbers::pi * i / size;
				const auto at = size <= 4 ? square[i] : Flat{0.5 - std::sin(angle) * 0.5, 0.5 + std::cos(angle) * 0.5};
				Put(mesh, l, at.x * texture.width, at.y * texture.height);
				++i;
			}
		}
	}
}

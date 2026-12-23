#include "editor/pick.h"

#include "editor/heights.h"
#include "editor/kept.h"
#include "editor/runs.h"

#include "gmx/math/transform.h"

#include <algorithm>
#include <type_traits>
#include <unordered_map>

namespace gmx::editor
{
	namespace
	{
		using math::Matrix3x4d;
		using math::Vector3d;

		// ---- What can be picked ----

		class Pickable
		{
		public:
			Pickable(const Table& objects, const PickChoice& choice) : objects_(objects), choice_(choice) {}

			bool operator()(const Object& object)
			{
				return !(object.hidden && !choice_.hidden) && !(object.locked && !choice_.locked) && Folder(object.folder) && !(choice_.skip && choice_.skip(object));
			}

		private:
			// whether all the folders up from one let it
			bool Folder(Id id)
			{
				if (!id)
					return true;
				auto [place, first] = folders_.try_emplace(id, true);
				if (!first)
					return place->second;
				// one that's in itself ends here
				const auto& folder = objects_.Find(id);
				const bool may = !folder || (!(folder->hidden && !choice_.hidden) && !(folder->locked && !choice_.locked) && Folder(folder->folder));
				folders_[id] = may;
				return may;
			}

			const Table& objects_;
			const PickChoice& choice_;
			std::unordered_map<Id, bool> folders_;
		};

		// ---- Shapes made of parts ----

		// buildings with their walls, a flat roof at the top of each
		struct Solids
		{
			hammermesh::MeshData mesh;
			// the outline each face is of
			std::vector<std::uint32_t> building;
			MeshTreePtr tree;
		};

		std::shared_ptr<const Solids> SolidsOf(const BuildingsPtr& buildings)
		{
			static Kept<Buildings, Solids> made;
			return made.Of(buildings, [&] {
				Solids solids;
				const auto& outlines = buildings->outlines;
				auto& mesh = solids.mesh;
				for (std::uint32_t f = 0; f < outlines.FaceCount(); ++f)
				{
					const auto first = outlines.FaceStart(f), count = outlines.FaceSize(f);
					if (count < 3)
						continue;
					double top = -Box::Infinity;
					for (std::uint32_t c = first; c < first + count; ++c)
						top = std::max(top, outlines.positions[outlines.cornerVerts[c]].z);
					top += f < buildings->values.faces.size() ? buildings->values.faces[f].height : 0.0f;
					// an outline seen from below has its walls the other way around
					double area = 0.0;
					const auto origin = outlines.positions[outlines.cornerVerts[first]];
					for (std::uint32_t k = 0; k < count; ++k)
					{
						const auto &a = outlines.positions[outlines.cornerVerts[first + k]], &b = outlines.positions[outlines.cornerVerts[first + (k + 1) % count]];
						area += (a.x - origin.x) * (b.y - origin.y) - (b.x - origin.x) * (a.y - origin.y);
					}
					const bool up = area <= 0.0;
					const auto low = mesh.VertexCount();
					for (std::uint32_t k = 0; k < count; ++k)
					{
						auto point = outlines.positions[outlines.cornerVerts[first + (up ? k : count - 1 - k)]];
						mesh.positions.push_back(point);
						point.z = top;
						mesh.positions.push_back(point);
					}
					auto face = [&](std::initializer_list<std::uint32_t> vertices) {
						mesh.faceFirst.push_back(mesh.CornerCount());
						mesh.faceSize.push_back(static_cast<std::uint32_t>(vertices.size()));
						for (auto vertex : vertices)
							mesh.cornerVerts.push_back(vertex);
						solids.building.push_back(f);
					};
					for (std::uint32_t k = 0; k < count; ++k)
					{
						const auto a = low + 2 * k, b = low + 2 * ((k + 1) % count);
						face({a, b, b + 1, a + 1});
					}
					face({});
					mesh.faceSize.Set(mesh.FaceCount() - 1, count);
					for (std::uint32_t k = 0; k < count; ++k)
						mesh.cornerVerts.push_back(low + 2 * k + 1);
				}
				solids.tree = std::make_shared<const MeshTree>(mesh, Threads::One);
				return solids;
			});
		}

		// boxes of an object's plants or copies, in its own space
		struct Parts
		{
			std::vector<Box> boxes;
			BoxTree tree;
			// the model's, for copies
			Box model;

			void Make()
			{
				std::vector<std::uint32_t> items;
				Box around;
				for (std::uint32_t i = 0; i < boxes.size(); ++i)
				{
					if (!boxes[i].Finite())
						continue;
					items.push_back(i);
					around.Add(boxes[i]);
				}
				tree.Build(std::move(items), around, [this](std::uint32_t i) { return boxes[i]; }, Threads::One);
			}
		};

		std::shared_ptr<const Parts> PartsOf(const PlantsPtr& plants)
		{
			static Kept<hammermesh::MeshFoliage, Parts> made;
			return made.Of(plants, [&] {
				Parts parts;
				for (const auto& plant : plants->points)
					parts.boxes.push_back(PlantBox(*plants, plant));
				parts.Make();
				return parts;
			});
		}

		std::shared_ptr<const Parts> PartsOf(const CopiesPtr& copies, const Box& model)
		{
			static Kept<hammermesh::MeshInstancing, Parts> made;
			auto parts = made.Find(copies);
			if (parts && parts->model == model)
				return parts;
			Parts fresh;
			fresh.model = model;
			for (const auto& copy : copies->instances)
			{
				const auto matrix = MatrixOf(copy);
				auto& box = fresh.boxes.emplace_back();
				for (int i = 0; i < 8; ++i)
					box.Add(math::VectorTransform(model.Corner(i), matrix));
			}
			fresh.Make();
			return made.Put(copies, std::move(fresh));
		}

		// ---- A ray in an object's space ----

		struct Space
		{
			Matrix3x4d matrix;
			Matrix3x4d inverse;

			explicit Space(const Placement& placement) : matrix(MatrixOf(placement)), inverse(InverseOf(placement)) {}

			// lengths along it stay the same
			Ray Own(const Ray& ray) const { return {math::VectorRotate(ray.from - matrix.Origin(), inverse), math::VectorRotate(ray.along, inverse), ray.most}; }
			Vector3d Normal(const Vector3d& own) const { return math::Normalized(math::VectorIRotate(own, inverse)); }
		};

		// the side of a box a ray goes in at, or out at from inside it
		Vector3d SideOf(const Box& box, const Vector3d& point)
		{
			double nearest = Box::Infinity;
			Vector3d normal;
			for (int i = 0; i < 3; ++i)
			{
				for (double way : {-1.0, 1.0})
				{
					const double off = std::abs(point[i] - (way < 0.0 ? box.low[i] : box.high[i]));
					if (off < nearest)
					{
						nearest = off;
						normal = {};
						normal[i] = way;
					}
				}
			}
			return normal;
		}

		// nearest places of a ray and a line to each other. Gives how far apart they are
		double Approach(const Ray& ray, const Vector3d& a, const Vector3d& b, double& along, Vector3d& point)
		{
			const auto line = b - a, from = ray.from - a;
			const double rr = math::LengthSqr(ray.along), ll = math::LengthSqr(line), rl = math::Dot(ray.along, line);
			const double rf = math::Dot(ray.along, from), lf = math::Dot(line, from), turn = rr * ll - rl * rl;
			double s = ll > 0.0 ? std::clamp(turn > 1e-12 * rr * ll ? (rr * lf - rl * rf) / turn : lf / ll, 0.0, 1.0) : 0.0;
			along = std::clamp(math::Dot(a + line * s - ray.from, ray.along) / rr, 0.0, ray.most);
			if (ll > 0.0)
				s = std::clamp(math::Dot(ray.At(along) - a, line) / ll, 0.0, 1.0);
			point = a + line * s;
			along = std::clamp(math::Dot(point - ray.from, ray.along) / rr, 0.0, ray.most);
			return math::Distance(ray.At(along), point);
		}

		// fn(a, b, point the span starts at) for each piece of a curve's lines, while it gives true
		template <class Fn>
		void ForEachLine(const Curve& curve, const Matrix3x4d& matrix, Fn&& fn)
		{
			auto place = [&](const double* p) { return math::VectorTransform({p[0], p[1], p[2]}, matrix); };
			for (const auto& spline : curve.splines)
			{
				if (!spline.pointCount)
					continue;
				const bool round = spline.flags & hammermesh::SplineCyclic && spline.pointCount > 1;
				if (const auto only = curve.points[spline.pointFirst]; spline.pointCount == 1 && !fn(place(only.position), place(only.position), spline.pointFirst))
					return;
				for (std::uint32_t k = 0; k + (round ? 0 : 1) < spline.pointCount; ++k)
				{
					const auto from = curve.points[spline.pointFirst + k], to = curve.points[spline.pointFirst + (k + 1) % spline.pointCount];
					const auto a = place(from.position), d = place(to.position);
					if (spline.type != hammermesh::BezierSpline)
					{
						if (!fn(a, d, spline.pointFirst + k))
							return;
						continue;
					}
					const auto b = place(from.handles[1]), c = place(to.handles[0]);
					const auto steps = std::clamp(spline.resolution, 1u, 1024u);
					auto last = a;
					for (std::uint32_t i = 1; i <= steps; ++i)
					{
						const double t = double(i) / steps, u = 1.0 - t;
						const auto next = i == steps ? d : a * (u * u * u) + b * (3.0 * u * u * t) + c * (3.0 * u * t * t) + d * (t * t * t);
						if (!fn(last, next, spline.pointFirst + k))
							return;
						last = next;
					}
				}
			}
		}

		// a hit, and what it's compared to others by: a curve's as far ahead of it as a ray may be beside it, and one on a
		// face comes before the face
		struct Ranked
		{
			Picked picked;
			double rank;
		};

		// fn(a, b, corner it starts at) for each edge of a mesh's faces
		template <class Fn>
		void ForEachEdge(const hammermesh::MeshData& mesh, const Matrix3x4d& matrix, Fn&& fn)
		{
			std::vector<Vector3d> points;
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				const auto first = mesh.FaceStart(f), count = mesh.FaceSize(f);
				points.clear();
				for (std::uint32_t k = 0; k < count; ++k)
				{
					const auto& point = mesh.positions[mesh.cornerVerts[first + k]];
					points.push_back(math::VectorTransform({point.x, point.y, point.z}, matrix));
				}
				for (std::uint32_t k = 0; k < count; ++k)
					fn(points[k], points[(k + 1) % count], first + k);
			}
		}

		// rank is under most
		std::optional<Ranked> HitOn(const ObjectPtr& object, const Ray& ray, double most, const PickChoice& choice, const SizeOf& sizeOf)
		{
			const Space space(object->placement);
			auto own = space.Own(ray);
			own.most = std::min(ray.most, most);
			auto hit = [&](double along, const Vector3d& normal, std::uint32_t part) {
				return Ranked{{object, along, ray.At(along), space.Normal(normal), part, std::nullopt}, along};
			};
			auto hitBox = [&](const Box& box, const Ray& in, const Matrix3x4d* from, std::uint32_t part) -> std::optional<Ranked> {
				double enter, leave;
				if (!Cross(box, in, enter, leave))
					return std::nullopt;
				auto normal = SideOf(box, in.At(enter));
				if (from)
					normal = math::VectorRotate(normal, *from);
				return hit(enter, normal, part);
			};
			auto hitParts = [&](const Parts& parts, auto&& test) {
				std::optional<Ranked> best;
				double left = own.most;
				parts.tree.Cast(own, 0.0, 0.0, left, [&](std::uint32_t part, std::uint32_t, std::uint32_t) {
					auto one = test(part, Ray{own.from, own.along, left});
					if (one && (!best || one->rank < best->rank || (one->rank == best->rank && part < best->picked.part)))
					{
						best = std::move(one);
						left = best->rank;
					}
				});
				return best;
			};
			// the nearest line within reach
			std::optional<Ranked> onLine;
			const double length = math::Length(ray.along);
			auto tryLine = [&](const Vector3d& a, const Vector3d& b, std::uint32_t part) {
				double along;
				Vector3d point;
				const double apart = Approach(ray, a, b, along, point), reach = choice.reach + choice.slope * along * length;
				const double rank = along + (apart - reach) / length;
				if (apart <= reach && rank <= most && (!onLine || rank < onLine->rank))
					onLine = Ranked{{object, along, point, math::Normalized(-ray.along), part, std::nullopt}, rank};
				return true;
			};
			return std::visit(
				[&]<class T>(const T& data) -> std::optional<Ranked> {
					if constexpr (std::is_same_v<T, std::monostate>)
						return object->entity ? hitBox(SizeFor(*object, sizeOf), own, nullptr, 0) : std::nullopt;
					else if (!data)
						return std::nullopt;
					else if constexpr (std::is_same_v<T, MeshPtr>)
					{
						if (choice.lines && choice.lines(*object))
						{
							ForEachEdge(*data, space.matrix, tryLine);
							return onLine;
						}
						auto mesh = TreeOf(*data)->Cast(own, {nullptr, choice.backs}, object->placement.scale);
						if (!mesh)
							return std::nullopt;
						auto found = hit(mesh->along, mesh->normal, mesh->face);
						found.picked.mesh = mesh;
						return found;
					}
					else if constexpr (std::is_same_v<T, CurvePtr>)
					{
						ForEachLine(*data, space.matrix, tryLine);
						return onLine;
					}
					else if constexpr (std::is_same_v<T, HeightmapPtr>)
					{
						const auto found = HeightsOf(*object, data)->Cast(own);
						if (!found || (found->back && !choice.backs))
							return std::nullopt;
						return hit(found->along, found->normal, found->y * data->grid.pointsX + found->x);
					}
					else if constexpr (std::is_same_v<T, BuildingsPtr>)
					{
						const auto solids = SolidsOf(data);
						const auto mesh = solids->tree->Cast(own, {nullptr, choice.backs});
						return mesh ? std::optional(hit(mesh->along, mesh->normal, solids->building[mesh->face])) : std::nullopt;
					}
					else if constexpr (std::is_same_v<T, PlantsPtr>)
					{
						const auto parts = PartsOf(data);
						return hitParts(*parts, [&](std::uint32_t part, const Ray& in) { return hitBox(parts->boxes[part], in, nullptr, part); });
					}
					else
					{
						const auto model = SizeFor(*object, sizeOf);
						const auto parts = PartsOf(data, model);
						return hitParts(*parts, [&](std::uint32_t part, const Ray& in) {
							const auto& copy = data->instances[part];
							const double scale = copy.scale;
							const Space inner({{copy.origin[0], copy.origin[1], copy.origin[2]}, {copy.angles[0], copy.angles[1], copy.angles[2]}, {scale, scale, scale}});
							return hitBox(model, inner.Own(in), &inner.matrix, part);
						});
					}
				},
				object->shape);
		}
	}

	std::optional<Picked> PickOn(const ObjectPtr& object, const Ray& ray, const PickChoice& choice, const SizeOf& sizeOf)
	{
		if (!object || !(math::LengthSqr(ray.along) > 0.0))
			return std::nullopt;
		auto hit = HitOn(object, ray, Box::Infinity, choice, sizeOf);
		return hit ? std::optional(std::move(hit->picked)) : std::nullopt;
	}

	Picked Pick(const Document& document, const SpatialIndex& index, const Ray& ray, const PickChoice& choice)
	{
		Pickable pickable(document.Objects(), choice);
		std::optional<Ranked> best;
		index.Cast(ray, choice.reach, choice.slope, [&](const ObjectPtr& object, double& most) {
			if (!pickable(*object))
				return;
			auto hit = HitOn(object, ray, most, choice, index.Sizes());
			if (!hit || (best && !(hit->rank < best->rank || (hit->rank == best->rank && object->id < best->picked.object->id))))
				return;
			best = std::move(hit);
			most = std::max(0.0, best->rank);
		});
		return best ? std::move(best->picked) : Picked{};
	}

	std::vector<Picked> PickAll(const Document& document, const SpatialIndex& index, const Ray& ray, const PickChoice& choice)
	{
		Pickable pickable(document.Objects(), choice);
		std::vector<Ranked> hits;
		index.Cast(ray, choice.reach, choice.slope, [&](const ObjectPtr& object, double&) {
			if (!pickable(*object))
				return;
			if (auto hit = HitOn(object, ray, Box::Infinity, choice, index.Sizes()))
				hits.push_back(std::move(*hit));
		});
		std::ranges::sort(hits, [](const Ranked& a, const Ranked& b) { return a.rank < b.rank || (a.rank == b.rank && a.picked.object->id < b.picked.object->id); });
		std::vector<Picked> all;
		for (auto& hit : hits)
			all.push_back(std::move(hit.picked));
		return all;
	}

	Side Against(const Object& object, const Region& region, const SizeOf& sizeOf)
	{
		const Space space(object.placement);
		// the region in its space, for shapes with many parts
		auto own = [&] { return region.Into(space.matrix, space.inverse); };
		// any and all of its parts
		auto parts = [&](const Parts& parts, auto&& against) {
			const auto inside = own();
			std::size_t in = 0;
			bool any = false;
			parts.tree.Walk(inside, [&](std::uint32_t part, std::uint32_t, std::uint32_t, bool sure) {
				const auto side = sure ? Side::In : against(part);
				in += side == Side::In;
				any |= side != Side::Out;
				return true;
			});
			return !any ? Side::Out : in == parts.boxes.size() ? Side::In : Side::Touches;
		};
		return std::visit(
			[&]<class T>(const T& data) -> Side {
				if constexpr (std::is_same_v<T, std::monostate>)
					return object.entity ? region.Against(SizeFor(object, sizeOf), space.matrix) : Side::Out;
				else if (!data)
					return Side::Out;
				else if constexpr (std::is_same_v<T, MeshPtr>)
					return TreeOf(*data)->Against(own());
				else if constexpr (std::is_same_v<T, CurvePtr>)
				{
					bool any = false, all = true;
					ForEachLine(*data, space.matrix, [&](const Vector3d& a, const Vector3d& b, std::uint32_t) {
						all = all && region.Contains(a) && region.Contains(b);
						any = any || all || region.Touches(a, b);
						return all || !any;
					});
					return !any ? Side::Out : all ? Side::In : Side::Touches;
				}
				else if constexpr (std::is_same_v<T, HeightmapPtr>)
					return HeightsOf(object, data)->Against(own());
				else if constexpr (std::is_same_v<T, BuildingsPtr>)
					return SolidsOf(data)->tree->Against(own());
				else if constexpr (std::is_same_v<T, PlantsPtr>)
				{
					const auto plants = PartsOf(data);
					return parts(*plants, [&](std::uint32_t part) { return region.Against(plants->boxes[part], space.matrix); });
				}
				else
				{
					const auto model = SizeFor(object, sizeOf);
					return parts(*PartsOf(data, model), [&](std::uint32_t part) {
						return region.Against(model, math::ConcatTransforms(space.matrix, MatrixOf(data->instances[part])));
					});
				}
			},
			object.shape);
	}

	std::vector<ObjectPtr> PickIn(const Document& document, const SpatialIndex& index, const Region& region, bool whole, const PickChoice& choice, Threads threads)
	{
		auto found = index.In(region);
		constexpr std::size_t Run = 1024;
		std::vector<std::uint8_t> picked(found.size());
		ForEach((found.size() + Run - 1) / Run, 1, threads, [&](std::size_t r) {
			Pickable pickable(document.Objects(), choice);
			for (std::size_t i = r * Run; i < std::min(found.size(), (r + 1) * Run); ++i)
			{
				if (!pickable(*found[i].object))
					continue;
				auto side = found[i].inside ? Side::In : Against(*found[i].object, region, index.Sizes());
				// only its edges are there
				if (const auto* mesh = std::get_if<MeshPtr>(&found[i].object->shape); side == Side::Touches && mesh && *mesh && choice.lines && choice.lines(*found[i].object))
				{
					const Space space(found[i].object->placement);
					if (TreeOf(**mesh)->Edges(region.Into(space.matrix, space.inverse), {.threads = Threads::One}).empty())
						side = Side::Out;
				}
				picked[i] = whole ? side == Side::In : side != Side::Out;
			}
		});
		std::vector<ObjectPtr> all;
		for (std::size_t i = 0; i < found.size(); ++i)
		{
			if (picked[i])
				all.push_back(std::move(found[i].object));
		}
		return all;
	}
}

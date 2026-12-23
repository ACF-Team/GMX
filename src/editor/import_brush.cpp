#include "editor/import_shape.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		// vbsp's
		constexpr double ClipEpsilon = 0.01;
		constexpr double NormalEpsilon = 0.00001;
		constexpr double DistEpsilon = 0.01;

		struct Plane
		{
			Vector3d normal;
			double dist = 0.0;
		};

		// vbsp's PlaneFromPoints, without rounding distances to whole units
		std::optional<Plane> PlaneOf(const std::array<Vector3d, 3>& points)
		{
			Plane plane;
			plane.normal = Cross(points[0] - points[1], points[2] - points[1]);
			const double length = Length(plane.normal);
			if (!(length > 1e-9) || !std::isfinite(length))
				return std::nullopt;
			plane.normal /= length;
			plane.dist = Dot(points[0], plane.normal);
			for (int axis = 0; axis < 3; ++axis)
			{
				for (double sign : {1.0, -1.0})
				{
					if (std::abs(plane.normal[axis] - sign) >= NormalEpsilon)
						continue;
					plane.normal = {};
					plane.normal[axis] = sign;
					// the very number when they agree
					plane.dist = points[0][axis] == points[1][axis] && points[0][axis] == points[2][axis] ? sign * points[0][axis] :
						Dot(plane.normal, (points[0] + points[1] + points[2]) / 3.0);
					return plane;
				}
			}
			return plane;
		}

		// Either way round
		bool SamePlane(const Plane& a, const Plane& b)
		{
			for (double sign : {1.0, -1.0})
			{
				if (std::abs(a.normal.x - sign * b.normal.x) < NormalEpsilon && std::abs(a.normal.y - sign * b.normal.y) < NormalEpsilon &&
					std::abs(a.normal.z - sign * b.normal.z) < NormalEpsilon && std::abs(a.dist - sign * b.dist) < DistEpsilon)
					return true;
			}
			return false;
		}

		// vbsp's BaseWindingForPlane
		std::vector<Vector3d> BaseWinding(const Plane& plane, double half)
		{
			int major = 0;
			for (int axis = 1; axis < 3; ++axis)
			{
				if (std::abs(plane.normal[axis]) > std::abs(plane.normal[major]))
					major = axis;
			}
			Vector3d up = major == 2 ? Vector3d(1.0, 0.0, 0.0) : Vector3d(0.0, 0.0, 1.0);
			up -= plane.normal * Dot(up, plane.normal);
			up /= Length(up);
			const auto right = Cross(up, plane.normal) * half;
			up *= half;
			const auto middle = plane.normal * plane.dist;
			return {middle - right + up, middle + right + up, middle + right - up, middle - right - up};
		}

		// Leaves what's behind a plane, as vbsp's ChopWindingInPlace
		void Clip(std::vector<Vector3d>& winding, const Plane& plane, std::vector<double>& dists, std::vector<Vector3d>& out)
		{
			dists.clear();
			bool inside = false, outside = false;
			for (const auto& point : winding)
			{
				dists.push_back(plane.dist - Dot(point, plane.normal));
				inside |= dists.back() > ClipEpsilon;
				outside |= dists.back() < -ClipEpsilon;
			}
			if (!inside)
				return winding.clear();
			if (!outside)
				return;
			out.clear();
			for (std::size_t i = 0; i < winding.size(); ++i)
			{
				const auto next = (i + 1) % winding.size();
				const double here = dists[i], there = dists[next];
				if (here >= -ClipEpsilon)
					out.push_back(winding[i]);
				if (!((here > ClipEpsilon && there < -ClipEpsilon) || (here < -ClipEpsilon && there > ClipEpsilon)))
					continue;
				const double t = here / (here - there);
				Vector3d cut;
				for (int axis = 0; axis < 3; ++axis)
					cut[axis] = std::abs(plane.normal[axis]) == 1.0 ? plane.normal[axis] * plane.dist : winding[i][axis] + t * (winding[next][axis] - winding[i][axis]);
				out.push_back(cut);
			}
			winding.swap(out);
		}

		using Corners = std::vector<std::vector<std::uint32_t>>;

		// The windings' points put together where they're within a distance, and each side's corners. The file's own points
		// are used where a corner is on one
		Corners Weld(const std::vector<std::vector<Vector3d>>& windings, const std::vector<Vector3d>& known, double within, std::vector<Vector3d>& points)
		{
			points.clear();
			Corners corners(windings.size());
			for (std::size_t side = 0; side < windings.size(); ++side)
			{
				auto& ring = corners[side];
				for (const auto& at : windings[side])
				{
					auto best = static_cast<std::uint32_t>(points.size());
					double nearest = within * within;
					for (std::uint32_t p = 0; p < points.size(); ++p)
					{
						if (const double distance = LengthSqr(points[p] - at); distance <= nearest)
							nearest = distance, best = p;
					}
					if (best == points.size())
					{
						auto point = at;
						double closest = 4.0 * ClipEpsilon * ClipEpsilon;
						for (const auto& own : known)
						{
							if (const double distance = LengthSqr(own - at); distance <= closest)
								closest = distance, point = own;
						}
						const auto had = std::ranges::find(points, point);
						best = static_cast<std::uint32_t>(had - points.begin());
						if (had == points.end())
							points.push_back(point);
					}
					if (ring.empty() || (ring.back() != best && ring.front() != best))
						ring.push_back(best);
				}
				if (ring.size() < 3)
					ring.clear();
			}
			return corners;
		}

		using Edges = std::map<std::pair<std::uint32_t, std::uint32_t>, int>;

		Edges EdgesOf(const Corners& corners)
		{
			Edges edges;
			for (const auto& ring : corners)
			{
				for (std::size_t i = 0; i < ring.size(); ++i)
					++edges[{ring[i], ring[(i + 1) % ring.size()]}];
			}
			return edges;
		}

		// Every edge once each way
		bool Closed(const Edges& edges)
		{
			for (const auto& [edge, count] : edges)
			{
				if (count != 1 || !edges.contains({edge.second, edge.first}))
					return false;
			}
			return !edges.empty();
		}

		// Puts points that lie on another side's edge into it
		void JoinEdges(Corners& corners, const std::vector<Vector3d>& points, double within)
		{
			const auto edges = EdgesOf(corners);
			for (auto& ring : corners)
			{
				std::vector<std::uint32_t> joined;
				for (std::size_t i = 0; i < ring.size(); ++i)
				{
					const auto from = ring[i], to = ring[(i + 1) % ring.size()];
					joined.push_back(from);
					if (edges.contains({to, from}))
						continue;
					const auto along = points[to] - points[from];
					const double length = LengthSqr(along);
					std::vector<std::pair<double, std::uint32_t>> on;
					for (std::uint32_t p = 0; p < points.size(); ++p)
					{
						if (std::ranges::contains(ring, p))
							continue;
						const double t = Dot(points[p] - points[from], along) / length;
						if (t > 0.0 && t < 1.0 && LengthSqr(points[from] + along * t - points[p]) <= within * within)
							on.push_back({t, p});
					}
					std::ranges::sort(on);
					for (const auto& [t, p] : on)
						joined.push_back(p);
				}
				ring = std::move(joined);
			}
		}

		// Off a whole 128th by less than the clipping's own error
		double Rounded(double value, double error)
		{
			const double whole = std::nearbyint(value * 128.0) / 128.0;
			return std::abs(value - whole) <= error ? whole : value;
		}

		struct Displacement
		{
			int power = 0;
			Vector3d start;
			std::vector<Vector3d> offsets;
			std::vector<std::uint8_t> alphas;
		};

		std::optional<Displacement> ReadDisplacement(const vmf::Items& items, vmf::Range info)
		{
			Displacement displacement;
			vmf::ForEach(items, info, [&](std::size_t i) {
				if (items[i].IsChunk())
					return;
				if (vmf::Same(items[i].name, "power"))
					displacement.power = static_cast<int>(std::clamp<std::int64_t>(vmf::Whole(items[i].value), 0, 100));
				else if (vmf::Same(items[i].name, "startposition"))
				{
					double at[3] = {};
					vmf::Numbers(items[i].value, at);
					displacement.start = {at[0], at[1], at[2]};
				}
			});
			if (displacement.power < 1 || displacement.power > 4)
				return std::nullopt;
			const std::size_t across = (std::size_t(1) << displacement.power) + 1;
			auto rows = [&](std::string_view name, std::size_t each) {
				std::vector<double> values(across * across * each, 0.0);
				vmf::ForEach(items, info, [&](std::size_t chunk) {
					if (!items[chunk].IsChunk() || !vmf::Same(items[chunk].name, name))
						return;
					vmf::ForEach(items, vmf::Inside(items, chunk), [&](std::size_t i) {
						if (items[i].IsChunk() || items[i].name.size() < 4 || !vmf::Same(items[i].name.substr(0, 3), "row"))
							return;
						const auto row = vmf::Whole(items[i].name.substr(3));
						if (row >= 0 && row < static_cast<std::int64_t>(across))
							vmf::Numbers(items[i].value, std::span(values).subspan(static_cast<std::size_t>(row) * across * each, across * each));
					});
				});
				return values;
			};
			const auto normals = rows("normals", 3), distances = rows("distances", 1), offsets = rows("offsets", 3), alphas = rows("alphas", 1);
			for (std::size_t p = 0; p < across * across; ++p)
			{
				displacement.offsets.push_back(Vector3d(normals[p * 3], normals[p * 3 + 1], normals[p * 3 + 2]) * distances[p] +
					Vector3d(offsets[p * 3], offsets[p * 3 + 1], offsets[p * 3 + 2]));
				displacement.alphas.push_back(static_cast<std::uint8_t>(std::clamp(alphas[p] + 0.5, 0.0, 255.0)));
			}
			return displacement;
		}
	}

	struct BrushMesh::Side
	{
		std::array<Vector3d, 3> points;
		std::string_view material;
		Texture texture;
		float rotation = 0.0f;
		std::int32_t lightmapScale = hammermesh::DefaultLightmapScale;
		std::uint32_t smoothing = 0;
		std::optional<Displacement> displacement;
	};

	bool InBrushMesh(std::string_view key, bool inDisplacement)
	{
		static constexpr std::string_view sides[] = {"id", "plane", "material", "uaxis", "vaxis", "rotation", "lightmapscale", "smoothing_groups", "vertices_plus"};
		static constexpr std::string_view displacements[] = {"normals", "distances", "offsets", "offset_normals", "alphas"};
		const auto same = [&](std::string_view known) { return vmf::Same(key, known); };
		return inDisplacement ? std::ranges::any_of(displacements, same) : std::ranges::any_of(sides, same);
	}

	std::uint32_t BrushMesh::MaterialOf(std::string_view name)
	{
		const auto had = std::ranges::find(materials_, name);
		const auto index = static_cast<std::uint32_t>(had - materials_.begin());
		if (had == materials_.end())
			materials_.emplace_back(name);
		return index;
	}

	void BrushMesh::AddFace(const Side& side, const std::vector<std::uint32_t>& corners)
	{
		faceFirst_.push_back(static_cast<std::uint32_t>(corners_.size()));
		faceSize_.push_back(static_cast<std::uint32_t>(corners.size()));
		corners_.insert(corners_.end(), corners.begin(), corners.end());
		faceMaterials_.push_back(MaterialOf(side.material));
		smoothing_.push_back(side.smoothing);
		lightmapScales_.push_back(side.lightmapScale);
		hammermesh::FaceMapping mapping{};
		mapping.mapping = side.displacement ? hammermesh::UvMapping : hammermesh::BrushMapping;
		for (int k = 0; k < 4; ++k)
		{
			mapping.uAxis[k] = static_cast<float>(side.texture.u[k]);
			mapping.vAxis[k] = static_cast<float>(side.texture.v[k]);
		}
		mapping.scale[0] = static_cast<float>(side.texture.scale[0]);
		mapping.scale[1] = static_cast<float>(side.texture.scale[1]);
		mapping.rotation = side.rotation;
		mappings_.push_back(mapping);
		textures_.push_back(side.texture);
	}

	// As the SDK's CCoreDispInfo lays its points and triangles out
	void BrushMesh::AddDisplacement(const Side& side, const std::vector<Vector3d>& corners)
	{
		const auto& displacement = *side.displacement;
		std::size_t start = 0;
		for (std::size_t i = 1; i < 4; ++i)
		{
			if (LengthSqr(corners[i] - displacement.start) < LengthSqr(corners[start] - displacement.start))
				start = i;
		}
		const auto corner = [&](std::size_t i) { return corners[(start + i) % 4]; };
		const std::uint32_t across = (1u << displacement.power) + 1;
		const auto first = static_cast<std::uint32_t>(positions_.size());
		std::vector<std::array<double, 2>> texels;
		for (std::uint32_t i = 0; i < across; ++i)
		{
			const double down = static_cast<double>(i) / (across - 1);
			const auto from = corner(0) + (corner(1) - corner(0)) * down, to = corner(3) + (corner(2) - corner(3)) * down;
			for (std::uint32_t j = 0; j < across; ++j)
			{
				const auto flat = from + (to - from) * (static_cast<double>(j) / (across - 1));
				positions_.push_back(flat + displacement.offsets[i * across + j]);
				alphas_.push_back(displacement.alphas[i * across + j]);
				std::array<double, 2> texel;
				for (int k = 0; k < 2; ++k)
				{
					const auto& axis = k ? side.texture.v : side.texture.u;
					const double scale = side.texture.scale[k];
					texel[k] = (axis[0] * flat.x + axis[1] * flat.y + axis[2] * flat.z) / (scale != 0.0 ? scale : 1.0) + axis[3];
				}
				texels.push_back(texel);
			}
		}
		// whole textures left out, the same for all of it
		for (int k = 0; k < 2; ++k)
		{
			const double whole = std::nearbyint(texels[0][k] / MostTexels) * MostTexels;
			for (auto& texel : texels)
				texel[k] -= whole;
		}
		for (std::uint32_t i = 0; i + 1 < across; ++i)
		{
			for (std::uint32_t j = 0; j + 1 < across; ++j)
			{
				const std::uint32_t at = i * across + j;
				const auto triangles = at % 2 ? std::array{at, at + across, at + 1, at + 1, at + across, at + across + 1} :
					std::array{at, at + across, at + across + 1, at, at + across + 1, at + 1};
				for (std::size_t t = 0; t < 6; t += 3)
				{
					uvs_.resize(corners_.size());
					AddFace(side, {first + triangles[t], first + triangles[t + 1], first + triangles[t + 2]});
					for (std::size_t c = t; c < t + 3; ++c)
						uvs_.push_back({static_cast<float>(texels[triangles[c]][0]), static_cast<float>(texels[triangles[c]][1])});
				}
			}
		}
	}

	std::optional<BrushMesh::Solid> BrushMesh::Add(const vmf::Items& items, vmf::Range solid)
	{
		std::vector<Side> sides;
		std::vector<Vector3d> known;
		bool readable = true;
		vmf::ForEach(items, solid, [&](std::size_t chunk) {
			if (!items[chunk].IsChunk() || !vmf::Same(items[chunk].name, "side"))
				return;
			auto& side = sides.emplace_back();
			bool planed = false;
			vmf::ForEach(items, vmf::Inside(items, chunk), [&](std::size_t i) {
				const auto& [name, value, end] = items[i];
				if (vmf::Same(name, "plane"))
				{
					double at[9] = {};
					planed = vmf::OnlyNumbers(value, at);
					for (int p = 0; p < 3; ++p)
						side.points[p] = {at[p * 3], at[p * 3 + 1], at[p * 3 + 2]};
				}
				else if (vmf::Same(name, "material"))
					side.material = value;
				else if (vmf::Same(name, "uaxis") || vmf::Same(name, "vaxis"))
				{
					double at[5] = {};
					readable &= vmf::OnlyNumbers(value, at);
					const bool isV = name[0] == 'v' || name[0] == 'V';
					auto& axis = isV ? side.texture.v : side.texture.u;
					std::copy_n(at, 4, axis.begin());
					side.texture.scale[isV] = at[4];
				}
				else if (vmf::Same(name, "rotation"))
				{
					double degrees[1] = {};
					vmf::Numbers(value, degrees);
					side.rotation = static_cast<float>(degrees[0]);
				}
				else if (vmf::Same(name, "lightmapscale"))
					side.lightmapScale = static_cast<std::int32_t>(vmf::Whole(value));
				else if (vmf::Same(name, "smoothing_groups"))
					side.smoothing = static_cast<std::uint32_t>(vmf::Whole(value));
				else if (vmf::Same(name, "dispinfo") && items[i].IsChunk())
					side.displacement = ReadDisplacement(items, vmf::Inside(items, i));
				else if (vmf::Same(name, "vertices_plus") && items[i].IsChunk())
				{
					vmf::ForEach(items, vmf::Inside(items, i), [&](std::size_t v) {
						double at[3] = {};
						if (vmf::OnlyNumbers(items[v].value, at))
							known.push_back({at[0], at[1], at[2]});
					});
				}
			});
			readable &= planed;
			known.insert(known.end(), side.points.begin(), side.points.end());
		});
		// far more than any brush has
		if (!readable || sides.size() < 4 || sides.size() > 1024)
			return std::nullopt;

		// round a whole point beside it, a double has more room there
		Vector3d base;
		for (int axis = 0; axis < 3; ++axis)
			base[axis] = std::nearbyint(sides[0].points[0][axis]);
		double extent = 1.0;
		for (auto& point : known)
			point -= base;
		std::vector<std::optional<Plane>> planes;
		for (const auto& side : sides)
		{
			auto points = side.points;
			for (auto& point : points)
			{
				point -= base;
				for (int axis = 0; axis < 3; ++axis)
					extent = std::max(extent, std::abs(point[axis]));
			}
			auto plane = PlaneOf(points);
			// vbsp drops a side on a plane another has
			if (plane && std::ranges::any_of(planes, [&](const auto& other) { return other && SamePlane(*other, *plane); }))
				plane.reset();
			planes.push_back(plane);
		}

		const double half = std::max(extent * 16.0, 1048576.0);
		std::vector<std::vector<Vector3d>> windings(sides.size());
		std::vector<double> dists;
		std::vector<Vector3d> cut;
		for (std::size_t s = 0; s < sides.size(); ++s)
		{
			if (!planes[s])
				continue;
			auto& winding = windings[s];
			winding = BaseWinding(*planes[s], half);
			for (std::size_t other = 0; other < sides.size() && !winding.empty(); ++other)
			{
				if (other != s && planes[other])
					Clip(winding, *planes[other], dists, cut);
			}
			for (auto& point : winding)
			{
				for (int axis = 0; axis < 3; ++axis)
				{
					// as far out as the winding began: nothing cut it there
					if (std::abs(point[axis]) > half * 0.4)
						return std::nullopt;
					point[axis] = Rounded(point[axis], half * 1e-14);
				}
			}
		}

		std::vector<Vector3d> points;
		Corners corners;
		Solid made;
		for (double within : {0.02, 0.05, 0.1, 0.25, 0.5})
		{
			corners = Weld(windings, known, within, points);
			made.closed = Closed(EdgesOf(corners));
			if (!made.closed)
			{
				JoinEdges(corners, points, within);
				made.closed = Closed(EdgesOf(corners));
			}
			if (made.closed)
				break;
		}
		if (std::ranges::count_if(corners, [](const auto& ring) { return !ring.empty(); }) < 4)
			return std::nullopt;
		if (!made.closed)
			corners = Weld(windings, known, 0.02, points);

		made.sides.resize(sides.size());
		for (std::size_t s = 0; s < sides.size(); ++s)
			made.displaced |= sides[s].displacement && windings[s].size() == 4;
		if (made.displaced)
		{
			for (std::size_t s = 0; s < sides.size(); ++s)
			{
				if (!sides[s].displacement || windings[s].size() != 4)
					continue;
				auto winding = windings[s];
				for (auto& at : winding)
				{
					const auto near = std::ranges::min_element(points, {}, [&](const Vector3d& point) { return LengthSqr(point - at); });
					at = (LengthSqr(*near - at) < 0.0025 ? *near : at) + base;
				}
				// always drawn smooth
				if (!sides[s].smoothing)
					sides[s].smoothing = 1;
				made.sides[s].first = static_cast<std::uint32_t>(faceFirst_.size());
				AddDisplacement(sides[s], winding);
				made.sides[s].count = static_cast<std::uint32_t>(faceFirst_.size()) - made.sides[s].first;
			}
			return made;
		}

		Vector3d low = points[corners.front().empty() ? 0 : corners.front()[0]], high = low;
		constexpr auto Unused = ~std::uint32_t(0);
		std::vector<std::uint32_t> places(points.size(), Unused);
		for (auto& ring : corners)
		{
			for (auto& corner : ring)
			{
				const auto& point = points[corner];
				if (places[corner] == Unused)
				{
					places[corner] = static_cast<std::uint32_t>(positions_.size());
					positions_.push_back(point + base);
					alphas_.push_back(255);
				}
				corner = places[corner];
				for (int axis = 0; axis < 3; ++axis)
				{
					low[axis] = std::min(low[axis], point[axis]);
					high[axis] = std::max(high[axis], point[axis]);
				}
			}
		}
		if (std::ranges::all_of(sides, [](const Side& side) { return vmf::Same(side.material, "tools/toolsorigin"); }))
			originBrush_ = base + (low + high) * 0.5;
		for (std::size_t s = 0; s < sides.size(); ++s)
		{
			if (corners[s].empty())
				continue;
			made.sides[s] = {static_cast<std::uint32_t>(faceFirst_.size()), 1};
			// one whose dispinfo can't be used is a face as any other
			sides[s].displacement.reset();
			AddFace(sides[s], corners[s]);
		}
		return made;
	}

	Vector3d BrushMesh::Origin() const
	{
		Middle middle;
		for (const auto& point : positions_)
			middle.Box(point.x, point.y, point.z);
		middle.Pick();
		for (const auto& point : positions_)
			middle.Check(point.x, point.y, point.z);
		return middle.Origin();
	}

	hammermesh::MeshData BrushMesh::Take(const Vector3d& origin)
	{
		hammermesh::MeshData mesh;
		mesh.materials = std::move(materials_);
		std::vector<hammermesh::Double3> positions;
		for (const auto& point : positions_)
			positions.push_back({point.x - origin.x, point.y - origin.y, point.z - origin.z});
		mesh.positions.assign(positions);
		if (std::ranges::any_of(alphas_, [](std::uint8_t alpha) { return alpha != 255; }))
		{
			std::vector<hammermesh::Byte4> colours;
			for (auto alpha : alphas_)
				colours.push_back({{255, 255, 255, alpha}});
			mesh.colours.assign(colours);
		}
		mesh.faceFirst.assign(faceFirst_);
		mesh.faceSize.assign(faceSize_);
		mesh.cornerVerts.assign(corners_);
		if (!uvs_.empty())
		{
			uvs_.resize(corners_.size());
			mesh.uvs.assign(uvs_);
		}
		for (std::size_t f = 0; f < mappings_.size(); ++f)
		{
			auto& mapping = mappings_[f];
			if (mapping.mapping != hammermesh::BrushMapping)
				continue;
			mapping.uAxis[3] = MovedShift(textures_[f].u.data(), textures_[f].u[3], textures_[f].scale[0], origin);
			mapping.vAxis[3] = MovedShift(textures_[f].v.data(), textures_[f].v[3], textures_[f].scale[1], origin);
		}
		// an array only where a face isn't as the rest
		const auto differ = [](const auto& values, const auto& usual) { return std::ranges::any_of(values, [&](const auto& value) { return !(value == usual); }); };
		if (differ(faceMaterials_, 0u))
			mesh.faceMaterials.assign(faceMaterials_);
		if (differ(lightmapScales_, hammermesh::DefaultLightmapScale))
			mesh.lightmapScales.assign(lightmapScales_);
		if (differ(smoothing_, 0u))
			mesh.smoothingGroups.assign(smoothing_);
		if (!mappings_.empty())
		{
			mesh.defaultMapping = mappings_[0];
			if (differ(mappings_, mappings_[0]))
				mesh.faceMappings.assign(mappings_);
		}
		hammermesh::RebuildEdges(mesh);
		return mesh;
	}
}

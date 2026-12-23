#include "editor/mesh_offsets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace gmx::editor
{
	using hammermesh::FaceMapping;
	using hammermesh::Float2;
	using math::Vector3d;

	namespace
	{
		/// By where it puts x, y and z
		struct Turn
		{
			Vector3d x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};

			Vector3d operator()(const Vector3d& v) const { return x * v.x + y * v.y + z * v.z; }

			/// Three directions square to each other onto three others
			static Turn Between(const std::array<Vector3d, 3>& from, const std::array<Vector3d, 3>& to)
			{
				auto put = [&](const Vector3d& axis) { return to[0] * Dot(from[0], axis) + to[1] * Dot(from[1], axis) + to[2] * Dot(from[2], axis); };
				return {put({1, 0, 0}), put({0, 1, 0}), put({0, 0, 1})};
			}
			static Turn Shortest(const Vector3d& from, const Vector3d& to)
			{
				auto axis = Cross(from, to);
				if (Normalize(axis) < 1.0e-9)
				{
					if (Dot(from, to) >= 0.0)
						return {};
					axis = Normalized(Cross(from, std::abs(from.z) < 0.7 ? Vector3d{0, 0, 1} : Vector3d{1, 0, 0}));
				}
				return Between({axis, from, Cross(axis, from)}, {axis, to, Cross(axis, to)});
			}
		};

		/// The texel at a point stays
		FaceMapping TurnedMapping(FaceMapping mapping, const Turn& turn, const Vector3d& about)
		{
			if (mapping.mapping != hammermesh::BrushMapping)
				return mapping;
			for (int i = 0; i < 2; ++i)
			{
				auto& axis = i ? mapping.vAxis : mapping.uAxis;
				const double scale = mapping.scale[i] ? mapping.scale[i] : 1.0f;
				const Vector3d before{axis[0], axis[1], axis[2]};
				const auto after = turn(before).ToFloat();
				const double shift = axis[3] + Dot(about, before - Vector3d(after)) / scale;
				axis[0] = after.x;
				axis[1] = after.y;
				axis[2] = after.z;
				// whole textures off a far one, up to 4096 across
				axis[3] = static_cast<float>(std::abs(shift) > 32768.0 ? std::remainder(shift, 4096.0) : shift);
			}
			return mapping;
		}

		void PutSettings(EditMesh& mesh, std::uint32_t f, const FaceMapping& mapping, std::uint32_t material, std::int32_t lightmapScale)
		{
			mesh.SetMapping(f, mapping);
			mesh.SetMaterial(f, material);
			mesh.SetLightmapScale(f, lightmapScale);
		}

		/// A symmetric matrix's eigenvalues, left on its diagonal, and the vectors as columns
		void Diagonalize(double (&m)[3][3], double (&vectors)[3][3])
		{
			for (int i = 0; i < 3; ++i)
			{
				for (int j = 0; j < 3; ++j)
					vectors[i][j] = i == j;
			}
			for (int pass = 0; pass < 24; ++pass)
			{
				int p = 0, q = 1;
				if (std::abs(m[0][2]) > std::abs(m[p][q]))
					q = 2;
				if (std::abs(m[1][2]) > std::abs(m[p][q]))
					p = 1, q = 2;
				if (std::abs(m[p][q]) < 1.0e-15)
					return;
				const double theta = (m[q][q] - m[p][p]) / (2.0 * m[p][q]);
				const double t = (theta >= 0.0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1.0));
				const double c = 1.0 / std::sqrt(t * t + 1.0), s = t * c;
				auto mix = [&](double& a, double& b) {
					const double was = a;
					a = c * was - s * b;
					b = s * was + c * b;
				};
				for (int k = 0; k < 3; ++k)
				{
					mix(m[k][p], m[k][q]);
					mix(vectors[k][p], vectors[k][q]);
				}
				for (int k = 0; k < 3; ++k)
					mix(m[p][k], m[q][k]);
			}
		}
	}

	Vector3d Inward(const EditMesh& mesh, std::uint32_t loop)
	{
		const auto along = mesh.Position(mesh.LoopVertex(mesh.NextLoop(loop))) - mesh.Position(mesh.LoopVertex(loop));
		// clockwise seen from the front
		return Normalized(Cross(Normalized(along), mesh.FaceNormal(mesh.LoopFace(loop))));
	}

	Vector3d EvenOffset(std::span<const Vector3d> normals, std::span<const double> distances)
	{
		double m[3][3] = {}, vectors[3][3];
		Vector3d sum;
		for (std::size_t i = 0; i < normals.size(); ++i)
		{
			const auto& n = normals[i];
			for (std::size_t r = 0; r < 3; ++r)
			{
				for (std::size_t c = 0; c < 3; ++c)
					m[r][c] += n[r] * n[c];
			}
			sum += n * distances[i];
		}
		Diagonalize(m, vectors);
		const double most = std::max({m[0][0], m[1][1], m[2][2]});
		Vector3d way;
		for (int i = 0; i < 3; ++i)
		{
			// planes this near to each other count as one
			if (!(m[i][i] > most * 1.0e-4))
				continue;
			const Vector3d axis{vectors[0][i], vectors[1][i], vectors[2][i]};
			way += axis * (Dot(axis, sum) / m[i][i]);
		}
		return way;
	}

	Vector3d EvenOffset(std::span<const Vector3d> normals)
	{
		return EvenOffset(normals, std::vector<double>(normals.size(), 1.0));
	}

	Vector3d VertexOffset(const EditMesh& mesh, std::uint32_t v, std::span<const std::uint8_t> chosen, bool even)
	{
		std::vector<Vector3d> normals;
		Vector3d sum;
		for (const auto l : mesh.VertexLoops(v))
		{
			const auto f = mesh.LoopFace(l);
			if (!chosen.empty() && (f >= chosen.size() || !chosen[f]))
				continue;
			const auto sector = SectorOf(mesh, l);
			if (sector.normal == Vector3d())
				continue;
			sum += sector.normal * std::atan2(Length(Cross(sector.before, sector.after)), Dot(sector.before, sector.after));
			// a flat side in many pieces counts once
			if (std::ranges::none_of(normals, [&](const Vector3d& other) { return Dot(other, sector.normal) > 1.0 - 1.0e-9; }))
				normals.push_back(sector.normal);
		}
		if (!even)
			return Normalized(sum);
		// a needle's would go on forever
		constexpr double Longest = 20.0;
		const auto way = EvenOffset(normals);
		const double length = Length(way);
		return length > Longest ? way * (Longest / length) : way;
	}

	Sector SectorOf(const EditMesh& mesh, std::uint32_t loop)
	{
		const auto at = mesh.Position(mesh.LoopVertex(loop));
		return {Normalized(mesh.Position(mesh.LoopVertex(mesh.PreviousLoop(loop))) - at), Normalized(mesh.Position(mesh.LoopVertex(mesh.NextLoop(loop))) - at),
			mesh.FaceNormal(mesh.LoopFace(loop))};
	}

	Vector3d OntoSectors(std::span<const Sector> sectors, const Vector3d& way)
	{
		Vector3d normal;
		for (const auto& sector : sectors)
			normal += sector.normal;
		Normalize(normal);
		auto best = way;
		double least = -1.0;
		for (const auto& sector : sectors)
		{
			const double facing = Dot(sector.normal, normal);
			if (facing < 0.2)
				continue;
			const auto down = way - normal * (Dot(way, sector.normal) / facing);
			// how far it's past each edge
			const double a = -Dot(down, Cross(sector.after, sector.normal)), b = -Dot(down, Cross(sector.normal, sector.before));
			const bool wide = Dot(Cross(sector.before, sector.after), sector.normal) < 0.0;
			const double outside = std::max(0.0, wide ? std::min(a, b) : std::max(a, b));
			if (least < 0.0 || outside < least)
			{
				best = down;
				least = outside;
			}
		}
		return best;
	}

	void EdgeTexture::Put(EditMesh& mesh, std::uint32_t f) const
	{
		auto along = to - from;
		const double length = Normalize(along);
		if (!(length > 0.0))
			return PutSettings(mesh, f, mapping, material, lightmapScale);
		auto out = mesh.FaceCentre(f) - from;
		out -= along * Dot(out, along);
		if (!(Normalize(out) > length * 1.0e-9))
			out = away;
		auto turned = mapping;
		if (Dot(out, away) < 1.0 - 1.0e-12)
			turned = TurnedMapping(mapping, Turn::Between({along, away, Cross(along, away)}, {along, out, Cross(along, out)}), from);
		PutSettings(mesh, f, turned, material, lightmapScale);
		if (mapping.mapping == hammermesh::BrushMapping)
			return;
		for (const auto l : mesh.FaceLoops(f))
		{
			const auto arm = mesh.Position(mesh.LoopVertex(l)) - from;
			const double t = Dot(arm, along) / length, far = Dot(arm, out);
			auto at = [&](int i) { return static_cast<float>(ends[0][i] + (ends[1][i] - ends[0][i]) * t + change[i] * far); };
			mesh.SetUv(l, {at(0), at(1)});
		}
	}

	void PlaneTexture::Put(EditMesh& mesh, std::uint32_t f) const
	{
		PutSettings(mesh, f, mapping, material, lightmapScale);
		if (mapping.mapping == hammermesh::BrushMapping)
			return;
		for (const auto l : mesh.FaceLoops(f))
		{
			const auto arm = mesh.Position(mesh.LoopVertex(l)) - from;
			mesh.SetUv(l, {static_cast<float>(start[0] + Dot(arm, change[0])), static_cast<float>(start[1] + Dot(arm, change[1]))});
		}
	}

	FaceCopy FaceCopy::Of(const EditMesh& mesh, std::uint32_t f)
	{
		FaceCopy copy;
		for (const auto l : mesh.FaceLoops(f))
		{
			copy.vertices.push_back(mesh.LoopVertex(l));
			copy.points.push_back(mesh.Position(mesh.LoopVertex(l)));
			copy.uvs.push_back(mesh.Uv(l));
		}
		copy.normal = mesh.FaceNormal(f);
		copy.area = mesh.FaceArea(f);
		copy.mapping = mesh.Mapping(f);
		copy.material = mesh.Material(f);
		copy.lightmapScale = mesh.LightmapScale(f);
		copy.smoothing = mesh.Smoothing(f);
		return copy;
	}

	void FaceCopy::Weights(const Vector3d& point, std::vector<double>& weights) const
	{
		weights.resize(points.size());
		EditMesh::Weights(points, normal, point, weights);
	}

	Float2 FaceCopy::Uv(const Vector3d& point) const
	{
		std::vector<double> weights;
		Weights(point, weights);
		double u = 0.0, v = 0.0;
		for (std::size_t i = 0; i < weights.size(); ++i)
		{
			u += uvs[i].u * weights[i];
			v += uvs[i].v * weights[i];
		}
		return {static_cast<float>(u), static_cast<float>(v)};
	}

	void FaceCopy::Changes(Vector3d (&change)[2]) const
	{
		change[0] = change[1] = {};
		if (points.empty())
			return;
		const auto x = Normalized(Cross(normal, std::abs(normal.z) < 0.7 ? Vector3d{0, 0, 1} : Vector3d{1, 0, 0})), y = Cross(normal, x);
		const auto count = static_cast<double>(points.size());
		Vector3d middle;
		double means[2] = {};
		for (std::size_t i = 0; i < points.size(); ++i)
		{
			middle += (points[i] - points[0]) / count;
			means[0] += uvs[i].u / count;
			means[1] += uvs[i].v / count;
		}
		// the nearest even one
		double xx = 0.0, xy = 0.0, yy = 0.0, sums[2][2] = {};
		for (std::size_t i = 0; i < points.size(); ++i)
		{
			const auto arm = points[i] - points[0] - middle;
			const double a = Dot(arm, x), b = Dot(arm, y);
			xx += a * a;
			xy += a * b;
			yy += b * b;
			for (int k = 0; k < 2; ++k)
			{
				const double off = (k ? uvs[i].v : uvs[i].u) - means[k];
				sums[k][0] += off * a;
				sums[k][1] += off * b;
			}
		}
		const double determinant = xx * yy - xy * xy;
		if (!(determinant > (xx + yy) * (xx + yy) * 1.0e-12))
			return;
		for (int k = 0; k < 2; ++k)
			change[k] = (x * (sums[k][0] * yy - sums[k][1] * xy) + y * (sums[k][1] * xx - sums[k][0] * xy)) / determinant;
	}

	EdgeTexture FaceCopy::Along(const Vector3d& a, const Vector3d& b, bool inside) const
	{
		EdgeTexture edge;
		edge.from = a;
		edge.to = b;
		edge.away = Normalized(Cross(normal, Normalized(b - a))) * (inside ? -1.0 : 1.0);
		edge.normal = normal;
		edge.mapping = mapping;
		edge.material = material;
		edge.lightmapScale = lightmapScale;
		edge.smoothing = smoothing;
		if (mapping.mapping == hammermesh::BrushMapping)
			return edge;
		const auto start = Uv(a), end = Uv(b);
		Vector3d change[2];
		Changes(change);
		for (int i = 0; i < 2; ++i)
		{
			edge.ends[0][i] = i ? start.v : start.u;
			edge.ends[1][i] = i ? end.v : end.u;
			edge.change[i] = Dot(change[i], edge.away);
		}
		return edge;
	}

	PlaneTexture FaceCopy::Turned(const Vector3d& about, const Vector3d& onto) const
	{
		PlaneTexture plane;
		const auto turn = Turn::Shortest(normal, onto);
		plane.from = about;
		plane.mapping = TurnedMapping(mapping, turn, about);
		plane.material = material;
		plane.lightmapScale = lightmapScale;
		if (mapping.mapping == hammermesh::BrushMapping)
			return plane;
		Vector3d change[2];
		Changes(change);
		const auto start = Uv(about);
		plane.change[0] = turn(change[0]);
		plane.change[1] = turn(change[1]);
		plane.start[0] = start.u;
		plane.start[1] = start.v;
		return plane;
	}

	void PutWorldTexture(EditMesh& mesh, std::uint32_t f)
	{
		const auto normal = mesh.FaceNormal(f);
		const double x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
		FaceMapping mapping{hammermesh::BrushMapping, {1, 0, 0, 0}, {0, 0, -1, 0}, {0.25f, 0.25f}, 0};
		if (z >= x && z >= y)
			mapping.vAxis[1] = -1, mapping.vAxis[2] = 0;
		else if (x >= y)
			mapping.uAxis[0] = 0, mapping.uAxis[1] = 1;
		mesh.SetMapping(f, mapping);
	}
}

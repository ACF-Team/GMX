#include "editor/knife.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr auto None = EditMesh::None;
		using Index = std::uint32_t;
		using On = MeshPlace::On;

		/// What's between two places as an eye sees them
		class Wedge
		{
		public:
			Wedge(const Vector3d& from, const Vector3d& to, const Eye& eye) : eye_(eye)
			{
				if (eye.parallel)
				{
					forward_ = math::Normalized(eye.point);
					from_ = from;
					along_ = to - from;
					along_ -= forward_ * math::Dot(along_, forward_);
					size_ = math::LengthSqr(along_);
					out_ = math::Normalized(math::Cross(forward_, along_));
				}
				else
				{
					from_ = math::Normalized(from - eye.point);
					along_ = math::Normalized(to - eye.point);
					forward_ = math::Normalized(from_ + along_);
					out_ = math::Cross(from_, along_);
					size_ = math::LengthSqr(out_);
					out_ = math::Normalized(out_);
				}
				good_ = size_ > 1e-24;
			}

			bool Good() const { return good_; }
			double Above(const Vector3d& point) const { return math::Dot(point - (eye_.parallel ? from_ : eye_.point), out_); }
			/// How far along something on it is, from 0 to 1. Nullopt for what's before or after
			std::optional<double> Along(const Vector3d& point) const
			{
				double before, after;
				if (eye_.parallel)
				{
					after = math::Dot(point - from_, along_) / size_;
					before = 1.0 - after;
				}
				else
				{
					const auto by = math::Normalized(point - eye_.point);
					const double size = std::sqrt(size_);
					before = math::Dot(math::Cross(by, along_), out_) / size;
					after = math::Dot(math::Cross(from_, by), out_) / size;
				}
				constexpr double least = 1e-9;
				if (before < -least || after < -least || !(before + after > 0.0))
					return std::nullopt;
				return std::clamp(after / (before + after), 0.0, 1.0);
			}

			/// It and what's this near to it
			Region Around(double near) const
			{
				std::vector<Plane> planes;
				auto add = [&](const Vector3d& normal, const Vector3d& through, double back) { planes.push_back({normal, math::Dot(normal, through) - back}); };
				const auto origin = eye_.parallel ? from_ : eye_.point;
				add(out_, origin, near);
				add(-out_, origin, near);
				if (eye_.parallel)
				{
					const auto way = math::Normalized(along_);
					add(way, from_, near);
					add(-way, from_ + along_, near);
				}
				else
				{
					add(math::Cross(out_, from_), origin, near);
					add(math::Cross(along_, out_), origin, near);
					add(forward_, origin, 0.0);
				}
				return Region(std::move(planes));
			}

		private:
			Eye eye_;
			Vector3d from_, along_, forward_, out_;
			double size_ = 0.0;
			bool good_ = false;
		};

		/// Where what's seen at a point is in a face, for going through it
		std::optional<Vector3d> Behind(const EditMesh& mesh, Index f, const Vector3d& point, const Eye& eye)
		{
			const auto normal = mesh.FaceNormal(f);
			const auto along = eye.parallel ? eye.point : point - eye.point, from = eye.parallel ? point : eye.point;
			const double facing = math::Dot(normal, along);
			if (std::abs(facing) <= math::Length(along) * 1e-9)
				return std::nullopt;
			const double t = math::Dot(mesh.Position(mesh.LoopVertex(mesh.FaceLoop(f))) - from, normal) / facing;
			const auto at = from + along * t;
			if ((!eye.parallel && t <= 0.0) || !FlatFace(mesh, f).Inside(at))
				return std::nullopt;
			return at;
		}
	}

	std::vector<FaceCut> CutsAlong(const EditMesh& mesh, const MeshTree& tree, const hammermesh::MeshData& data, const KnifeLine& line)
	{
		const Wedge wedge(line.from.at, line.to.at, line.eye);
		if (!wedge.Good())
			return {};
		const Showing showing{&data, true};
		const double nearest = std::max(line.near(line.from.at), line.near(line.to.at));
		const auto region = wedge.Around(nearest);
		std::map<Index, std::vector<CutPlace>> places;
		auto shown = [&](Index f) { return !mesh.FaceHidden(f); };
		auto put = [&](const MeshPlace& place, double along) {
			auto add = [&](Index f) {
				if (shown(f))
					places[f].push_back({along, place});
			};
			if (place.on == On::Face)
				add(place.index);
			else if (place.on == On::Vertex)
			{
				for (const auto f : mesh.VertexFaces(place.index))
					add(f);
			}
			else if (place.on == On::Edge)
			{
				for (const auto f : mesh.EdgeFaces(place.index))
					add(f);
			}
		};
		auto isEnd = [&](On on, Index which) { return (line.from.on == on && line.from.index == which) || (line.to.on == on && line.to.index == which); };
		put(line.from, 0.0);
		put(line.to, 1.0);

		std::vector<Index> vertices;
		const auto edges = tree.Edges(region, {.showing = showing});
		auto isOn = [&](Index v) {
			const auto at = mesh.Position(v);
			return std::abs(wedge.Above(at)) <= line.near(at) || isEnd(On::Vertex, v);
		};
		for (const auto e : edges)
		{
			const auto a = mesh.EdgeVertex(e, 0), b = mesh.EdgeVertex(e, 1);
			const bool aOn = isOn(a), bOn = isOn(b);
			if (aOn)
				vertices.push_back(a);
			if (bOn)
				vertices.push_back(b);
			const double from = wedge.Above(mesh.Position(a)), to = wedge.Above(mesh.Position(b));
			if (aOn || bOn || (from < 0.0) == (to < 0.0) || isEnd(On::Edge, e))
				continue;
			const auto place = MeshPlace::Edge(mesh, e, from / (from - to));
			const auto along = wedge.Along(place.at);
			if (along && (line.through || !tree.Covered(place.at, line.eye, showing, a, b)))
				put(place, *along);
		}
		std::ranges::sort(vertices);
		vertices.erase(std::ranges::unique(vertices).begin(), vertices.end());
		for (const auto v : vertices)
		{
			if (isEnd(On::Vertex, v))
				continue;
			const auto place = MeshPlace::Vertex(mesh, v);
			const auto along = wedge.Along(place.at);
			if (along && (line.through || !tree.Covered(place.at, line.eye, showing, v)))
				put(place, *along);
		}
		if (line.through)
		{
			for (const auto f : tree.Faces(region, {.showing = showing}))
			{
				double along = 0.0;
				for (const auto* end : {&line.from, &line.to})
				{
					const auto l = end->on == On::Vertex ? mesh.FindLoop(f, end->index) : None;
					const bool has = l != None || (end->on == On::Face && end->index == f) || (end->on == On::Edge && std::ranges::any_of(mesh.FaceEdges(f), [&](Index e) { return e == end->index; }));
					if (!has)
					{
						if (const auto at = Behind(mesh, f, end->at, line.eye))
							places[f].push_back({along, {On::Face, f, 0.0, *at}});
					}
					along = 1.0;
				}
			}
		}
		std::vector<FaceCut> cuts;
		for (auto& [f, on] : places)
			AddFaceCuts(mesh, f, std::move(on), cuts);
		return cuts;
	}
}

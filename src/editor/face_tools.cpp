#include "editor/face_tools.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <unordered_map>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr std::uint32_t None = EditMesh::None;

		std::vector<std::uint8_t> FlagsOf(const EditMesh& mesh, std::span<const std::uint32_t> faces)
		{
			std::vector<std::uint8_t> flags(mesh.FaceEnd());
			for (const auto f : faces)
				flags[f] = 1;
			return flags;
		}

		/// Parts of the faces joined by edges that joins says yes to
		template <class Joins>
		std::vector<std::vector<std::uint32_t>> Islands(const EditMesh& mesh, std::span<const std::uint32_t> faces, Joins&& joins)
		{
			auto left = FlagsOf(mesh, faces);
			std::vector<std::vector<std::uint32_t>> islands;
			for (const auto start : faces)
			{
				if (!std::exchange(left[start], std::uint8_t(0)))
					continue;
				auto& island = islands.emplace_back(1, start);
				for (std::size_t i = 0; i < island.size(); ++i)
				{
					for (const auto l : mesh.FaceLoops(island[i]))
					{
						if (!joins(mesh.LoopEdge(l)))
							continue;
						for (const auto f : mesh.EdgeFaces(mesh.LoopEdge(l)))
						{
							if (std::exchange(left[f], std::uint8_t(0)))
								island.push_back(f);
						}
					}
				}
			}
			return islands;
		}
	}

	std::vector<std::uint32_t> SelectedFaces(const EditMesh& mesh)
	{
		std::vector<std::uint32_t> faces;
		for (const auto f : mesh.Faces())
		{
			if (mesh.FaceSelected(f) && !mesh.FaceHidden(f))
				faces.push_back(f);
		}
		return faces;
	}

	void SelectFaces(EditMesh& mesh, std::span<const std::uint32_t> faces)
	{
		mesh.SelectNone();
		for (const auto f : faces)
		{
			mesh.SelectFace(f, true);
			for (const auto l : mesh.FaceLoops(f))
			{
				mesh.SelectVertex(mesh.LoopVertex(l), true);
				mesh.SelectEdge(mesh.LoopEdge(l), true);
			}
		}
	}

	// Extrude

	Extrusion::Extrusion(EditMesh mesh, Kind kind) : mesh_(std::move(mesh))
	{
		bottom_.assign(mesh_.VertexEnd(), None);
		top_.assign(mesh_.VertexEnd(), None);
		const bool region = kind == Kind::Region;
		// those that don't go with a face or an edge
		std::vector<std::uint32_t> edges, vertices;
		auto selected = [&](std::uint32_t f) { return mesh_.FaceSelected(f) && !mesh_.FaceHidden(f); };
		if (region || kind == Kind::Edges)
		{
			for (const auto e : mesh_.Edges())
			{
				if (mesh_.EdgeSelected(e) && !mesh_.EdgeHidden(e) && !(region && std::ranges::any_of(mesh_.EdgeFaces(e), selected)))
					edges.push_back(e);
			}
		}
		if (region || kind == Kind::Vertices)
		{
			for (const auto v : mesh_.Vertices())
			{
				auto isSelected = [&](std::uint32_t e) { return mesh_.EdgeSelected(e) && !mesh_.EdgeHidden(e); };
				if (mesh_.VertexSelected(v) && !mesh_.VertexHidden(v) && !(region && (std::ranges::any_of(mesh_.VertexFaces(v), selected) || std::ranges::any_of(mesh_.VertexEdges(v), isSelected))))
					vertices.push_back(v);
			}
		}
		if (region || kind == Kind::Faces || kind == Kind::Shell)
			Lift(kind);
		LiftEdges(edges);
		for (const auto v : vertices)
			mesh_.AddEdge(v, TopOf(v));
		for (const auto f : caps_)
		{
			if (mesh_.Mapping(f).mapping == hammermesh::BrushMapping)
				mapped_.push_back({f, mesh_.Mapping(f)});
		}
		SelectFaces(mesh_, caps_);
		for (const auto& moved : moved_)
			mesh_.SelectVertex(moved.vertex, true);
		if (caps_.empty())
		{
			for (const auto& moved : moved_)
			{
				for (const auto e : mesh_.VertexEdges(moved.vertex))
				{
					if (mesh_.VertexSelected(mesh_.OtherVertex(e, moved.vertex)))
						mesh_.SelectEdge(e, true);
				}
			}
		}
	}

	void Extrusion::Lift(Kind kind)
	{
		caps_ = SelectedFaces(mesh_);
		if (caps_.empty())
			return;
		chosen_ = FlagsOf(mesh_, caps_);
		const bool each = kind == Kind::Faces;
		auto faces = [&](std::uint32_t e) {
			std::pair<int, int> count;
			for (const auto f : mesh_.EdgeFaces(e))
				++(chosen_[f] ? count.first : count.second);
			return count;
		};
		struct Plan
		{
			std::uint32_t loop, a, b;
			EdgeTexture own;
			std::uint32_t other;
		};
		std::vector<Plan> plans;
		std::vector<std::uint8_t> border(mesh_.VertexEnd());
		std::vector<EdgeTexture> beside;
		for (const auto f : caps_)
		{
			FaceCopy copy;
			for (const auto l : mesh_.FaceLoops(f))
			{
				const auto e = mesh_.LoopEdge(l);
				const auto [chosen, others] = faces(e);
				if (!each && others == 0 && chosen != 1)
					continue;
				const auto a = mesh_.LoopVertex(l), b = mesh_.LoopVertex(mesh_.NextLoop(l));
				border[a] = border[b] = 1;
				if (!each)
				{
					// one wall for the edge
					bool first = true;
					for (auto other = mesh_.EdgeLoop(e); other != l && first; other = mesh_.RadialLoop(other))
						first = !chosen_[mesh_.LoopFace(other)];
					if (!first)
						continue;
				}
				if (copy.points.empty())
					copy = FaceCopy::Of(mesh_, f);
				const auto from = mesh_.Position(a), to = mesh_.Position(b);
				plans.push_back({l, a, b, copy.Along(from, to), static_cast<std::uint32_t>(beside.size())});
				for (const auto other : mesh_.EdgeLoops(e))
				{
					if (each || chosen_[mesh_.LoopFace(other)])
						continue;
					const auto there = FaceCopy::Of(mesh_, mesh_.LoopFace(other));
					beside.push_back(mesh_.LoopVertex(other) == a ? there.Along(from, to) : there.Along(to, from));
				}
			}
		}

		// sheets and solids on their own
		std::vector<std::vector<std::uint32_t>> closed;
		if (!each)
		{
			for (auto& island : Islands(mesh_, caps_, [](std::uint32_t) { return true; }))
			{
				bool open = false, joined = false;
				Vector3d normal;
				for (const auto f : island)
				{
					normal += mesh_.FaceNormal(f) * mesh_.FaceArea(f);
					for (const auto e : mesh_.FaceEdges(f))
					{
						const auto [chosen, others] = faces(e);
						joined = joined || others > 0;
						open = open || chosen == 1;
					}
				}
				if (joined)
					continue;
				if (open)
					sides_.push_back({std::move(island), normal, false});
				else if (kind == Kind::Shell)
					closed.push_back(std::move(island));
			}
		}
		std::vector<std::uint32_t> inner;
		for (const auto& island : closed)
		{
			auto copies = mesh_.Duplicate({{}, {}, island});
			inner.insert(inner.end(), copies.to.faces.begin(), copies.to.faces.end());
			for (const auto f : island)
				chosen_[f] = 0;
			std::erase_if(caps_, [&](std::uint32_t f) { return !chosen_[f]; });
			caps_.insert(caps_.end(), copies.to.faces.begin(), copies.to.faces.end());
			chosen_.resize(mesh_.FaceEnd());
			for (const auto f : copies.to.faces)
				chosen_[f] = 1;
		}

		// off what stays
		std::vector<std::uint32_t> loops;
		std::unordered_map<std::uint32_t, std::uint32_t> madeFrom;
		const auto end = static_cast<std::uint32_t>(border.size());
		for (std::uint32_t v = 0; v < end; ++v)
		{
			if (!border[v])
				continue;
			loops.clear();
			for (const auto l : mesh_.VertexLoops(v))
			{
				if (chosen_[mesh_.LoopFace(l)])
					loops.push_back(l);
			}
			for (std::size_t i = 0; i < (each ? loops.size() : 1); ++i)
			{
				const auto top = mesh_.DetachLoops(v, each ? std::span(loops).subspan(i, 1) : std::span<const std::uint32_t>(loops));
				if (top == None)
					bottom_[v] = mesh_.AddVertex(mesh_.Position(v), v);
				else
					madeFrom[top] = v;
				if (!each)
					top_[v] = top == None ? v : top;
			}
		}
		auto bottom = [&](std::uint32_t v) { return v < bottom_.size() && bottom_[v] != None ? bottom_[v] : v; };

		// the other side of a sheet
		for (auto& side : sides_)
		{
			std::vector<std::uint32_t> under;
			for (const auto f : side.faces)
			{
				std::vector<std::uint32_t> vertices, uvs;
				for (const auto l : mesh_.FaceLoops(f))
				{
					auto v = mesh_.LoopVertex(l);
					if (const auto found = madeFrom.find(v); found != madeFrom.end())
						v = found->second;
					else if (v < end && !border[v] && bottom_[v] == None)
						bottom_[v] = mesh_.AddVertex(mesh_.Position(v), v);
					vertices.push_back(bottom(v));
					uvs.push_back(l);
				}
				std::ranges::reverse(vertices);
				std::ranges::reverse(uvs);
				if (const auto back = mesh_.AddFace(vertices, f, uvs); back != None)
					under.push_back(back);
			}
			side.faces.insert(side.faces.end(), under.begin(), under.end());
		}

		std::vector<std::uint32_t> sideOf;
		if (!sides_.empty())
		{
			sideOf.assign(mesh_.FaceEnd(), None);
			for (std::uint32_t i = 0; i < sides_.size(); ++i)
			{
				for (const auto f : sides_[i].faces)
					sideOf[f] = i;
			}
		}
		for (std::size_t i = 0; i < plans.size(); ++i)
		{
			const auto& plan = plans[i];
			const auto source = mesh_.LoopFace(plan.loop);
			const std::array vertices{bottom(plan.a), bottom(plan.b), mesh_.LoopVertex(mesh_.NextLoop(plan.loop)), mesh_.LoopVertex(plan.loop)};
			std::vector<EdgeTexture> textures{plan.own};
			const auto last = i + 1 < plans.size() ? plans[i + 1].other : beside.size();
			textures.insert(textures.end(), beside.begin() + plan.other, beside.begin() + static_cast<std::ptrdiff_t>(last));
			const auto face = AddWall(vertices, source, std::move(textures), true);
			if (face != None && !sideOf.empty() && sideOf[source] != None)
				sides_[sideOf[source]].faces.push_back(face);
		}

		// what goes along
		std::vector<std::uint8_t> seen(mesh_.VertexEnd());
		chosen_.resize(mesh_.FaceEnd());
		for (const auto f : caps_)
		{
			for (const auto v : mesh_.FaceVertices(f))
			{
				if (!std::exchange(seen[v], std::uint8_t(1)))
					moved_.push_back({v, mesh_.Position(v), {}, {}});
			}
		}
		ForEach(moved_.size(), 1024, Threads::All, [&](std::size_t i) {
			moved_[i].out = VertexOffset(mesh_, moved_[i].vertex, chosen_, false);
			moved_[i].even = VertexOffset(mesh_, moved_[i].vertex, chosen_, true);
		});
		for (const auto f : inner)
			mesh_.Flip(f);
	}

	std::uint32_t Extrusion::TopOf(std::uint32_t v)
	{
		if (top_[v] == None)
		{
			top_[v] = mesh_.AddVertex(mesh_.Position(v), v);
			const auto out = mesh_.VertexNormal(v);
			moved_.push_back({top_[v], mesh_.Position(v), out, out});
		}
		return top_[v];
	}

	void Extrusion::LiftEdges(std::span<const std::uint32_t> selected)
	{
		struct Along
		{
			std::uint32_t a, b;
			bool fixed = false;
			bool wire = false;
		};
		std::vector<Along> edges;
		std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> at;
		for (const auto e : selected)
		{
			const auto a = mesh_.EdgeVertex(e, 0), b = mesh_.EdgeVertex(e, 1);
			const auto l = mesh_.EdgeLoop(e);
			Along along{a, b, mesh_.IsBoundary(e), l == None};
			if (l != None && mesh_.LoopVertex(l) == b)
				std::swap(along.a, along.b);
			at[a].push_back(static_cast<std::uint32_t>(edges.size()));
			at[b].push_back(static_cast<std::uint32_t>(edges.size()));
			edges.push_back(along);
		}
		if (edges.empty())
			return;

		// loose ones the same way round as those they go on from
		std::vector<std::uint8_t> seen(edges.size());
		struct Chain
		{
			std::vector<std::uint32_t> edges;
			bool loop = true;
		};
		std::vector<Chain> chains;
		for (const bool fixed : {true, false})
		{
			for (std::uint32_t start = 0; start < edges.size(); ++start)
			{
				if (seen[start] || (fixed && !edges[start].fixed))
					continue;
				seen[start] = 1;
				auto& chain = chains.emplace_back();
				chain.edges.push_back(start);
				for (std::size_t i = 0; i < chain.edges.size(); ++i)
				{
					const auto from = edges[chain.edges[i]];
					chain.loop = chain.loop && from.wire;
					for (const auto v : {from.a, from.b})
					{
						const auto& there = at[v];
						if (there.size() != 2)
						{
							chain.loop = false;
							continue;
						}
						const auto next = there[there[0] == chain.edges[i]];
						if (seen[next])
							continue;
						seen[next] = 1;
						auto& to = edges[next];
						if (!to.fixed && (v == from.a ? to.b : to.a) != v)
							std::swap(to.a, to.b);
						chain.edges.push_back(next);
					}
				}
			}
		}
		for (const auto& chain : chains)
		{
			Side side;
			const auto origin = mesh_.Position(edges[chain.edges[0]].a);
			for (const auto i : chain.edges)
			{
				const auto [a, b, fixed, wire] = edges[i];
				const auto from = mesh_.Position(a), to = mesh_.Position(b);
				std::vector<EdgeTexture> textures;
				std::uint32_t like = None;
				const auto e = mesh_.FindEdge(a, b);
				for (const auto l : mesh_.EdgeLoops(e))
				{
					like = mesh_.LoopFace(l);
					const auto copy = FaceCopy::Of(mesh_, like);
					textures.push_back(mesh_.LoopVertex(l) == a ? copy.Along(from, to) : copy.Along(to, from));
				}
				const std::array vertices{b, a, TopOf(a), TopOf(b)};
				if (const auto face = AddWall(vertices, like, std::move(textures), false); face != None)
					side.faces.push_back(face);
				side.normal += Cross(from - origin, to - origin);
			}
			// the walls of a ring face out of it
			if (chain.loop)
				sides_.push_back(std::move(side));
		}
	}

	std::uint32_t Extrusion::AddWall(std::span<const std::uint32_t> vertices, std::uint32_t like, std::vector<EdgeTexture> textures, bool own)
	{
		const auto face = mesh_.AddFace(vertices, like);
		if (face == None)
			return None;
		walls_.push_back({face, static_cast<std::uint32_t>(textures_.size()), static_cast<std::uint32_t>(textures.size()), own});
		textures_.insert(textures_.end(), textures.begin(), textures.end());
		return face;
	}

	void Extrusion::Orient(double sign, const Vector3d& by)
	{
		for (auto& side : sides_)
		{
			const bool flipped = (by == Vector3d() ? sign : Dot(side.normal, by)) < 0.0;
			if (flipped == side.flipped)
				continue;
			side.flipped = flipped;
			for (const auto f : side.faces)
				mesh_.Flip(f);
		}
	}

	void Extrusion::Dress()
	{
		for (const auto& wall : walls_)
		{
			if (!wall.count)
			{
				PutWorldTexture(mesh_, wall.face);
				continue;
			}
			const auto normal = mesh_.FaceNormal(wall.face);
			auto best = wall.first;
			// what it goes on from most evenly, what's pulled out first
			double most = Dot(normal, textures_[best].normal) + 1.0e-3;
			for (auto i = wall.first + 1; i < wall.first + wall.count; ++i)
			{
				if (const double facing = Dot(normal, textures_[i].normal); facing > most)
				{
					best = i;
					most = facing;
				}
			}
			textures_[best].Put(mesh_, wall.face);
			mesh_.SetSmoothing(wall.face, wall.own && best == wall.first ? 0 : textures_[best].smoothing);
		}
	}

	void Extrusion::Move(const Vector3d& by, bool lock)
	{
		for (const auto& moved : moved_)
			mesh_.SetPosition(moved.vertex, moved.from + by);
		for (const auto& cap : mapped_)
		{
			auto mapping = cap.mapping;
			if (lock)
			{
				for (int i = 0; i < 2; ++i)
				{
					auto& axis = i ? mapping.vAxis : mapping.uAxis;
					axis[3] = static_cast<float>(axis[3] - Dot(by, {axis[0], axis[1], axis[2]}) / (mapping.scale[i] ? mapping.scale[i] : 1.0f));
				}
			}
			mesh_.SetMapping(cap.face, mapping);
		}
		Orient(1.0, by);
		Dress();
	}

	void Extrusion::Move(const std::function<Vector3d(const Vector3d&)>& to, const Vector3d& by)
	{
		for (const auto& moved : moved_)
			mesh_.SetPosition(moved.vertex, to(moved.from));
		Orient(1.0, by);
		Dress();
	}

	void Extrusion::Push(double offset, bool even)
	{
		for (const auto& moved : moved_)
			mesh_.SetPosition(moved.vertex, moved.from + (even ? moved.even : moved.out) * offset);
		Orient(offset, {});
		Dress();
	}

	// Inset

	Inset::Inset(EditMesh mesh, const Options& options) : mesh_(std::move(mesh)), options_(options)
	{
		inside_ = SelectedFaces(mesh_);
		if (inside_.empty())
			return;
		const bool outset = options.outset && !options.individual;
		const auto chosen = FlagsOf(mesh_, inside_);
		// the faces that get smaller
		auto shrinks = [&](std::uint32_t f) { return outset ? !chosen[f] && !mesh_.FaceHidden(f) : chosen[f] != 0; };
		auto isWall = [&](std::uint32_t e) {
			if (options.individual)
				return true;
			int own = 0, others = 0;
			for (const auto f : mesh_.EdgeFaces(e))
				++(shrinks(f) ? own : others);
			return own > 0 && (others > 0 || (!outset && options.boundary && own == 1));
		};
		std::vector<std::uint8_t> touched(mesh_.VertexEnd());
		std::vector<std::uint32_t> walls;
		for (const auto f : inside_)
		{
			for (const auto l : mesh_.FaceLoops(f))
			{
				const auto e = mesh_.LoopEdge(l);
				if (!isWall(e))
					continue;
				touched[mesh_.LoopVertex(l)] = touched[mesh_.LoopVertex(mesh_.NextLoop(l))] = 1;
				if (!outset)
					walls.push_back(l);
				else
				{
					for (const auto other : mesh_.EdgeLoops(e))
					{
						if (shrinks(mesh_.LoopFace(other)))
							walls.push_back(other);
					}
				}
			}
		}
		std::ranges::sort(walls);
		walls.erase(std::ranges::unique(walls).begin(), walls.end());
		if (walls.empty())
			return;

		std::unordered_map<std::uint32_t, std::uint32_t> copyOf;
		auto copy = [&](std::uint32_t f) {
			const auto [found, added] = copyOf.insert({f, static_cast<std::uint32_t>(copies_.size())});
			if (added)
				copies_.push_back(FaceCopy::Of(mesh_, f));
			return found->second;
		};
		struct Round
		{
			std::uint32_t vertex;
			std::vector<std::uint32_t> loops;
		};
		std::vector<Round> rounds;
		std::vector<std::uint32_t> left;
		for (std::uint32_t v = 0; v < touched.size(); ++v)
		{
			if (!touched[v])
				continue;
			left.clear();
			for (const auto l : mesh_.VertexLoops(v))
			{
				if (shrinks(mesh_.LoopFace(l)))
					left.push_back(l);
			}
			while (!left.empty())
			{
				Round round{v, {left.back()}};
				left.pop_back();
				std::vector<Vector3d> inward, along;
				std::vector<Sector> sectors;
				Vector3d ending;
				for (std::size_t i = 0; i < round.loops.size(); ++i)
				{
					const auto l = round.loops[i];
					sectors.push_back(SectorOf(mesh_, l));
					for (const auto side : {l, mesh_.PreviousLoop(l)})
					{
						const auto e = mesh_.LoopEdge(side);
						const auto way = side == l ? sectors.back().after : sectors.back().before;
						if (isWall(e))
						{
							inward.push_back(Inward(mesh_, side));
							continue;
						}
						std::size_t more = 0;
						for (const auto other : mesh_.EdgeLoops(e))
						{
							const auto corner = mesh_.LoopVertex(other) == v ? other : mesh_.NextLoop(other);
							if (corner == l)
								continue;
							++more;
							if (const auto place = std::ranges::find(left, corner); place != left.end())
							{
								round.loops.push_back(corner);
								left.erase(place);
							}
						}
						if (more)
							along.push_back(way);
						else
							ending = way;
					}
				}
				if (inward.empty())
					continue;
				Fan fan{v, mesh_.Position(v), {}, {}, {}, 0};
				auto rail = [&](const Vector3d& way) {
					double sum = 0.0;
					for (const auto& in : inward)
						sum += 1.0 / std::max(Dot(way, in), 0.1);
					return way * (sum / static_cast<double>(inward.size()));
				};
				for (const auto& in : inward)
					fan.middle += in;
				fan.middle = Normalized(fan.middle);
				if (inward.size() == 1 && ending != Vector3d())
				{
					// stays on the mesh's edge
					fan.even = fan.rail = Dot(ending, inward[0]) > 0.1 ? rail(ending) : inward[0];
					fan.middle = ending;
				}
				else
				{
					fan.even = OntoSectors(sectors, EvenOffset(inward));
					fan.rail = fan.even;
					if (!along.empty())
					{
						// each was seen from both of its faces
						Vector3d middle;
						for (const auto& way : along)
							middle += way;
						if (Normalize(middle) > 1.0e-6)
							fan.rail = rail(middle);
					}
				}
				fan.copy = copy(mesh_.LoopFace(round.loops[0]));
				for (const auto l : round.loops)
					corners_.push_back({l, static_cast<std::uint32_t>(fans_.size()), copy(mesh_.LoopFace(l))});
				fans_.push_back(fan);
				rounds.push_back(std::move(round));
			}
		}

		std::unordered_map<std::uint32_t, std::uint32_t> fanOf;
		for (const auto& corner : corners_)
			fanOf[corner.loop] = corner.fan;
		struct Plan
		{
			std::uint32_t loop, a, b;
		};
		std::vector<Plan> plans;
		for (const auto l : walls)
			plans.push_back({l, mesh_.LoopVertex(l), mesh_.LoopVertex(mesh_.NextLoop(l))});
		std::unordered_map<std::uint32_t, std::uint32_t> bottom;
		for (std::size_t i = 0; i < rounds.size(); ++i)
		{
			const auto v = rounds[i].vertex;
			const auto top = mesh_.DetachLoops(v, rounds[i].loops);
			if (top == None)
				bottom[v] = mesh_.AddVertex(mesh_.Position(v), v);
			fans_[i].vertex = top == None ? v : top;
		}
		auto under = [&](std::uint32_t v) {
			const auto found = bottom.find(v);
			return found == bottom.end() ? v : found->second;
		};
		for (auto& made : copies_)
		{
			for (auto& v : made.vertices)
				v = under(v);
		}
		for (const auto& plan : plans)
		{
			const auto source = mesh_.LoopFace(plan.loop), next = mesh_.NextLoop(plan.loop);
			const std::array vertices{under(plan.a), under(plan.b), mesh_.LoopVertex(next), mesh_.LoopVertex(plan.loop)};
			const auto face = mesh_.AddFace(vertices, source);
			walls_.push_back({face, copyOf.at(source), plan.loop, {fanOf.at(plan.loop), fanOf.at(next)}, mesh_.Position(vertices[0]), mesh_.Position(vertices[1])});
		}

		std::vector<std::uint32_t> fanAt(mesh_.VertexEnd(), None);
		if (!outset)
		{
			for (std::uint32_t i = 0; i < fans_.size(); ++i)
				fanAt[fans_[i].vertex] = i;
		}
		auto chosenAfter = chosen;
		chosenAfter.resize(mesh_.FaceEnd());
		std::vector<std::uint8_t> seen(mesh_.VertexEnd());
		for (const auto f : inside_)
		{
			for (const auto v : mesh_.FaceVertices(f))
			{
				if (!std::exchange(seen[v], std::uint8_t(1)))
					raised_.push_back({v, mesh_.Position(v), {}, {}, fanAt[v]});
			}
		}
		ForEach(raised_.size(), 1024, Threads::All, [&](std::size_t i) {
			raised_[i].out = VertexOffset(mesh_, raised_[i].vertex, chosenAfter, false);
			raised_[i].even = VertexOffset(mesh_, raised_[i].vertex, chosenAfter, true);
		});
		SelectRim(false);
	}

	void Inset::SelectRim(bool rim)
	{
		if (!rim)
			return SelectFaces(mesh_, inside_);
		std::vector<std::uint32_t> faces;
		for (const auto& wall : walls_)
			faces.push_back(wall.face);
		SelectFaces(mesh_, faces);
	}

	void Inset::Set(const Shape& shape)
	{
		std::vector<Vector3d> flat;
		flat.reserve(fans_.size());
		std::vector<double> weights;
		std::vector<EditMesh::Weighted> mixed;
		for (const auto& fan : fans_)
		{
			flat.push_back(fan.from + (shape.rail ? fan.rail : shape.even ? fan.even : fan.middle) * shape.thickness);
			mesh_.SetPosition(fan.vertex, flat.back());
			const auto& copy = copies_[fan.copy];
			copy.Weights(flat.back(), weights);
			mixed.clear();
			for (std::size_t i = 0; i < weights.size(); ++i)
				mixed.push_back({copy.vertices[i], weights[i]});
			mesh_.MixVertex(fan.vertex, mixed);
		}
		for (const auto& raised : raised_)
		{
			const auto from = raised.fan == None ? raised.from : flat[raised.fan];
			mesh_.SetPosition(raised.vertex, from + (shape.even ? raised.even : raised.out) * shape.depth);
		}
		for (const auto& corner : corners_)
		{
			const auto& copy = copies_[corner.copy];
			if (copy.mapping.mapping != hammermesh::BrushMapping)
				mesh_.SetUv(corner.loop, copy.Uv(flat[corner.fan]));
		}
		const bool outset = options_.outset && !options_.individual;
		for (const auto& wall : walls_)
		{
			const auto& copy = copies_[wall.copy];
			if (outset)
				copy.Along(flat[wall.fans[0]], flat[wall.fans[1]]).Put(mesh_, wall.face);
			else
				copy.Along(wall.from, wall.to, true).Put(mesh_, wall.face);
			mesh_.SetSmoothing(wall.face, shape.depth == 0.0 ? copy.smoothing : 0);
			if (shape.depth != 0.0 || copy.mapping.mapping == hammermesh::BrushMapping)
				continue;
			// exactly as the faces beside it
			const auto next = mesh_.NextLoop(wall.loop);
			mesh_.SetUv(mesh_.FindLoop(wall.face, mesh_.LoopVertex(wall.loop)), mesh_.Uv(wall.loop));
			mesh_.SetUv(mesh_.FindLoop(wall.face, mesh_.LoopVertex(next)), mesh_.Uv(next));
			mesh_.SetUv(mesh_.PreviousLoop(mesh_.FindLoop(wall.face, mesh_.LoopVertex(next))), copy.Uv(wall.to));
			mesh_.SetUv(mesh_.NextLoop(mesh_.FindLoop(wall.face, mesh_.LoopVertex(wall.loop))), copy.Uv(wall.from));
		}
	}

	// Cutting up and joining

	namespace
	{
		/// The smallest angle of a triangle, in radians
		double Sharpest(const Vector3d& a, const Vector3d& b, const Vector3d& c)
		{
			auto at = [](const Vector3d& from, const Vector3d& one, const Vector3d& two) { return std::atan2(Length(Cross(one - from, two - from)), Dot(one - from, two - from)); };
			return std::min({at(a, b, c), at(b, c, a), at(c, a, b)});
		}

		using Triangle = std::array<std::uint32_t, 3>;

		/// Whether a polygon's triangle has its front where the polygon has
		bool Faces(const std::vector<Vector3d>& points, const Triangle& t, const Vector3d& normal)
		{
			return Dot(Cross(points[t[2]] - points[t[0]], points[t[1]] - points[t[0]]), normal) > 0.0;
		}

	}

	void Beautify(const std::vector<Vector3d>& points, const Vector3d& normal, std::vector<Triangle>& triangles, const std::function<bool(std::uint32_t, std::uint32_t)>& taken)
	{
		for (std::size_t pass = 0, changed = 1; changed && pass < points.size() + 4; ++pass)
		{
			changed = 0;
			for (std::size_t i = 0; i < triangles.size(); ++i)
			{
				for (std::size_t j = i + 1; j < triangles.size(); ++j)
				{
					for (std::size_t k = 0; k < 3; ++k)
					{
						auto &one = triangles[i], &two = triangles[j];
						const auto a = one[k], b = one[(k + 1) % 3], c = one[(k + 2) % 3];
						const auto at = std::ranges::find(two, b) - two.begin();
						if (at == 3 || two[(at + 1) % 3] != a)
							continue;
						const auto d = two[(at + 2) % 3];
						const Triangle first{c, a, d}, second{d, b, c};
						if (!Faces(points, first, normal) || !Faces(points, second, normal) || taken(c, d))
							break;
						const double now = std::min(Sharpest(points[a], points[b], points[c]), Sharpest(points[b], points[a], points[d]));
						if (std::min(Sharpest(points[c], points[a], points[d]), Sharpest(points[d], points[b], points[c])) > now + 1.0e-9)
						{
							one = first;
							two = second;
							++changed;
						}
						break;
					}
				}
			}
		}
	}

	bool Triangulate(EditMesh& mesh, QuadCut quads, PolygonCut polygons)
	{
		std::vector<std::uint32_t> corners, loops, faces, given;
		bool any = false;
		for (const auto f : SelectedFaces(mesh))
		{
			const auto size = mesh.FaceSize(f);
			if (size == 3)
			{
				faces.push_back(f);
				continue;
			}
			loops.clear();
			for (const auto l : mesh.FaceLoops(f))
				loops.push_back(l);
			std::vector<Vector3d> points;
			for (const auto l : loops)
				points.push_back(mesh.Position(mesh.LoopVertex(l)));
			const auto normal = mesh.FaceNormal(f);
			auto taken = [&](std::uint32_t a, std::uint32_t b) { return mesh.FindEdge(mesh.LoopVertex(loops[a]), mesh.LoopVertex(loops[b])) != None; };
			hammermesh::TriangulatePolygon(size, [&](std::uint32_t k) { return &points[k].x; }, corners);
			std::vector<Triangle> triangles;
			for (std::size_t i = 0; i + 2 < corners.size(); i += 3)
				triangles.push_back({corners[i], corners[i + 1], corners[i + 2]});
			if (size == 4)
			{
				const std::array<std::array<Triangle, 2>, 2> cuts{{{{{0, 1, 2}, {0, 2, 3}}}, {{{0, 1, 3}, {1, 2, 3}}}}};
				auto fits = [&](int cut) { return Faces(points, cuts[cut][0], normal) && Faces(points, cuts[cut][1], normal) && !taken(cut, cut + 2); };
				auto sharp = [&](int cut) {
					double least = 4.0;
					for (const auto& t : cuts[cut])
						least = std::min(least, Sharpest(points[t[0]], points[t[1]], points[t[2]]));
					return least;
				};
				const double first = Distance(points[0], points[2]), second = Distance(points[1], points[3]);
				int cut = 0;
				if (quads == QuadCut::Beauty)
					cut = sharp(1) > sharp(0) + 1.0e-9;
				else if (quads == QuadCut::Alternate)
					cut = 1;
				else if (quads == QuadCut::Shortest)
					cut = second < first - 1.0e-9;
				else if (quads == QuadCut::Longest)
					cut = second > first + 1.0e-9;
				if (!fits(cut) && fits(1 - cut))
					cut = 1 - cut;
				if (fits(cut))
					triangles.assign(cuts[cut].begin(), cuts[cut].end());
			}
			else if (polygons == PolygonCut::Beauty)
				Beautify(points, normal, triangles, taken);
			given.clear();
			for (const auto& t : triangles)
			{
				const std::array vertices{mesh.LoopVertex(loops[t[0]]), mesh.LoopVertex(loops[t[1]]), mesh.LoopVertex(loops[t[2]])};
				const std::array uvs{loops[t[0]], loops[t[1]], loops[t[2]]};
				if (const auto made = mesh.AddFace(vertices, f, uvs); made != None)
					given.push_back(made);
			}
			mesh.RemoveFace(f);
			faces.insert(faces.end(), given.begin(), given.end());
			any = true;
		}
		if (any)
			SelectFaces(mesh, faces);
		return any;
	}

	bool ToQuads(EditMesh& mesh, const QuadLimits& limits)
	{
		struct Pair
		{
			double error;
			std::uint32_t edge;
		};
		constexpr double Degrees = std::numbers::pi / 180.0;
		std::vector<Pair> pairs;
		for (const auto e : mesh.Edges())
		{
			if (!mesh.IsContinuous(e))
				continue;
			const auto one = mesh.EdgeLoop(e), two = mesh.RadialLoop(one);
			const auto f = mesh.LoopFace(one), g = mesh.LoopFace(two);
			if (mesh.FaceSize(f) != 3 || mesh.FaceSize(g) != 3 || !mesh.FaceSelected(f) || !mesh.FaceSelected(g) || mesh.FaceHidden(f) || mesh.FaceHidden(g))
				continue;
			const auto a = mesh.LoopVertex(one), b = mesh.LoopVertex(two), c = mesh.LoopVertex(mesh.PreviousLoop(one)), d = mesh.LoopVertex(mesh.PreviousLoop(two));
			if (c == d)
				continue;
			const auto normal = mesh.FaceNormal(f), other = mesh.FaceNormal(g);
			const double bend = std::acos(std::clamp(Dot(normal, other), -1.0, 1.0));
			if (normal == Vector3d() || other == Vector3d() || bend > limits.faceAngle * Degrees + 1.0e-9)
				continue;
			if (limits.materials && (mesh.Material(f) != mesh.Material(g) || !(mesh.Mapping(f) == mesh.Mapping(g))))
				continue;
			if (limits.uvs && mesh.Mapping(f).mapping != hammermesh::BrushMapping)
			{
				auto same = [&](std::uint32_t l, std::uint32_t m) {
					const auto x = mesh.Uv(l), y = mesh.Uv(m);
					return std::abs(x.u - y.u) < 0.01f && std::abs(x.v - y.v) < 0.01f;
				};
				if (!same(one, mesh.NextLoop(two)) || !same(mesh.NextLoop(one), two))
					continue;
			}
			// a, d, b, c clockwise
			const std::array points{mesh.Position(a), mesh.Position(d), mesh.Position(b), mesh.Position(c)};
			const auto up = Normalized(normal + other);
			double worst = 0.0, sum = 0.0;
			for (std::size_t i = 0; i < 4; ++i)
			{
				const auto before = points[(i + 3) % 4] - points[i], after = points[(i + 1) % 4] - points[i];
				double angle = std::atan2(Dot(Cross(before, after), up), Dot(before, after));
				if (angle < 0.0)
					angle += 2.0 * std::numbers::pi;
				const double off = std::abs(angle - std::numbers::pi * 0.5);
				worst = std::max(worst, off);
				sum += off;
			}
			if (worst > limits.shapeAngle * Degrees + 1.0e-9)
				continue;
			pairs.push_back({sum + bend, e});
		}
		std::ranges::stable_sort(pairs, {}, &Pair::error);
		bool any = false;
		for (const auto& [error, e] : pairs)
		{
			if (!mesh.HasEdge(e) || !mesh.IsContinuous(e))
				continue;
			const auto one = mesh.EdgeLoop(e);
			if (mesh.FaceSize(mesh.LoopFace(one)) == 3 && mesh.FaceSize(mesh.LoopFace(mesh.RadialLoop(one))) == 3)
				any = mesh.JoinFaces(e) != None || any;
		}
		return any;
	}

	bool Poke(EditMesh& mesh, double offset, bool relative)
	{
		std::vector<std::uint32_t> made;
		for (const auto f : SelectedFaces(mesh))
		{
			const auto copy = FaceCopy::Of(mesh, f);
			// by how long the edges at each corner are
			Vector3d middle;
			double all = 0.0, away = 0.0;
			const auto count = copy.points.size();
			for (std::size_t i = 0; i < count; ++i)
			{
				const auto& at = copy.points[i];
				const double weight = Distance(at, copy.points[(i + 1) % count]) + Distance(at, copy.points[(i + count - 1) % count]);
				middle += (at - copy.points[0]) * weight;
				all += weight;
			}
			middle = copy.points[0] + (all > 0.0 ? middle / all : Vector3d());
			for (const auto& at : copy.points)
				away += Distance(at, middle) / static_cast<double>(count);
			const auto uv = copy.Uv(middle);
			const auto tip = mesh.AddVertex(middle, copy.vertices[0]);
			mesh.MixVertexIn(tip, f);
			mesh.SetPosition(tip, middle + copy.normal * (relative ? offset * away : offset));
			std::vector<std::uint32_t> loops;
			for (const auto l : mesh.FaceLoops(f))
				loops.push_back(l);
			for (const auto l : loops)
			{
				const auto next = mesh.NextLoop(l);
				const std::array vertices{mesh.LoopVertex(l), mesh.LoopVertex(next), tip};
				const std::array uvs{l, next, None};
				const auto face = mesh.AddFace(vertices, f, uvs);
				if (face == None)
					continue;
				mesh.SetUv(mesh.FindLoop(face, tip), uv);
				if (offset != 0.0 && copy.mapping.mapping == hammermesh::BrushMapping)
					copy.Along(mesh.Position(vertices[0]), mesh.Position(vertices[1]), true).Put(mesh, face);
				if (offset != 0.0)
					mesh.SetSmoothing(face, copy.smoothing & SmoothGroup);
				made.push_back(face);
			}
			mesh.RemoveFace(f);
		}
		if (made.empty())
			return false;
		SelectFaces(mesh, made);
		return true;
	}

	bool FlipFaces(EditMesh& mesh)
	{
		const auto faces = SelectedFaces(mesh);
		for (const auto f : faces)
			mesh.Flip(f);
		return !faces.empty();
	}

	bool Recalculate(EditMesh& mesh, bool inside)
	{
		const auto faces = SelectedFaces(mesh);
		const auto chosen = FlagsOf(mesh, faces);
		std::vector<std::uint8_t> turned(mesh.FaceEnd()), seen(mesh.FaceEnd());
		bool any = false;
		for (const auto start : faces)
		{
			if (std::exchange(seen[start], std::uint8_t(1)))
				continue;
			std::vector<std::uint32_t> island{start};
			for (std::size_t i = 0; i < island.size(); ++i)
			{
				const auto f = island[i];
				for (const auto l : mesh.FaceLoops(f))
				{
					// past exactly one other
					std::uint32_t across = None;
					int others = 0;
					for (const auto other : mesh.EdgeLoops(mesh.LoopEdge(l)))
					{
						if (other != l && chosen[mesh.LoopFace(other)])
						{
							across = other;
							++others;
						}
					}
					if (others != 1)
						continue;
					const auto g = mesh.LoopFace(across);
					if (std::exchange(seen[g], std::uint8_t(1)))
						continue;
					turned[g] = turned[f] ^ static_cast<std::uint8_t>(mesh.LoopVertex(across) == mesh.LoopVertex(l));
					island.push_back(g);
				}
			}
			const auto origin = mesh.FaceCentre(start);
			Vector3d middle;
			double area = 0.0;
			for (const auto f : island)
			{
				const double own = mesh.FaceArea(f);
				middle += (mesh.FaceCentre(f) - origin) * own;
				area += own;
			}
			if (area > 0.0)
				middle /= area;
			double out = 0.0, size = 0.0, kept = 0.0;
			for (const auto f : island)
			{
				const auto arm = mesh.FaceCentre(f) - origin - middle;
				const double own = mesh.FaceArea(f), sign = turned[f] ? -1.0 : 1.0;
				out += Dot(mesh.FaceNormal(f), arm) * own * sign;
				size += Length(arm) * own;
				kept += own * sign;
			}
			// a flat one keeps the way most of it is
			const bool flat = std::abs(out) <= size * 1.0e-6;
			const bool other = flat ? (kept < 0.0) != inside : (out < 0.0) != inside;
			for (const auto f : island)
			{
				if (turned[f] != static_cast<std::uint8_t>(other))
				{
					mesh.Flip(f);
					any = true;
				}
			}
		}
		return any;
	}

	// Cleaning up

	namespace
	{
		struct Cell
		{
			std::int64_t x, y, z;

			bool operator==(const Cell&) const = default;
		};
		struct CellHash
		{
			std::size_t operator()(const Cell& cell) const
			{
				return static_cast<std::size_t>(cell.x) * 73856093u ^ static_cast<std::size_t>(cell.y) * 19349663u ^ static_cast<std::size_t>(cell.z) * 83492791u;
			}
		};

		/// Each vertex to the first one before it that's near and stays
		std::vector<std::pair<std::uint32_t, std::uint32_t>> NearPairs(const EditMesh& mesh, std::span<const std::uint32_t> vertices, std::span<const std::uint32_t> keep, double distance)
		{
			std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
			std::unordered_map<Cell, std::vector<std::uint32_t>, CellHash> cells;
			const double size = std::max(distance, 1.0e-6);
			auto cellOf = [&](const Vector3d& at) {
				return Cell{static_cast<std::int64_t>(std::floor(at.x / size)), static_cast<std::int64_t>(std::floor(at.y / size)), static_cast<std::int64_t>(std::floor(at.z / size))};
			};
			for (const auto v : keep)
				cells[cellOf(mesh.Position(v))].push_back(v);
			for (const auto v : vertices)
			{
				const auto at = mesh.Position(v);
				const auto cell = cellOf(at);
				std::uint32_t near = None;
				double least = distance;
				for (int i = 0; i < 27; ++i)
				{
					const auto found = cells.find({cell.x + i % 3 - 1, cell.y + i / 3 % 3 - 1, cell.z + i / 9 - 1});
					if (found == cells.end())
						continue;
					for (const auto other : found->second)
					{
						const double far = Distance(at, mesh.Position(other));
						if (far <= least && (near == None || far < least))
						{
							near = other;
							least = far;
						}
					}
				}
				if (near != None)
					pairs.push_back({v, near});
				else
					cells[cell].push_back(v);
			}
			return pairs;
		}
	}

	std::size_t MergeNear(EditMesh& mesh, std::span<const std::uint32_t> vertices, double distance, std::span<const std::uint32_t> keep)
	{
		const auto pairs = NearPairs(mesh, vertices, keep, distance);
		const auto before = mesh.VertexCount();
		mesh.Weld(pairs);
		return before - mesh.VertexCount();
	}

	std::size_t MergeByDistance(EditMesh& mesh, double distance, bool unselected)
	{
		std::vector<std::uint32_t> vertices, keep;
		for (const auto v : mesh.Vertices())
		{
			if (mesh.VertexHidden(v))
				continue;
			if (mesh.VertexSelected(v))
				vertices.push_back(v);
			else if (unselected)
				keep.push_back(v);
		}
		return MergeNear(mesh, vertices, distance, keep);
	}

	bool DeleteLoose(EditMesh& mesh, bool vertices, bool edges, bool faces)
	{
		EditMesh::Elements loose;
		if (faces)
		{
			for (const auto f : SelectedFaces(mesh))
			{
				if (std::ranges::all_of(mesh.FaceEdges(f), [&](std::uint32_t e) { return mesh.IsBoundary(e); }))
					loose.faces.push_back(f);
			}
		}
		if (edges)
		{
			for (const auto e : mesh.Edges())
			{
				if (mesh.EdgeSelected(e) && mesh.IsWire(e) && !mesh.EdgeHidden(e))
					loose.edges.push_back(e);
			}
		}
		if (vertices)
		{
			for (const auto v : mesh.Vertices())
			{
				if (mesh.VertexSelected(v) && mesh.VertexEdge(v) == None && !mesh.VertexHidden(v))
					loose.vertices.push_back(v);
			}
		}
		if (loose.faces.empty() && loose.edges.empty() && loose.vertices.empty())
			return false;
		mesh.Remove({{}, {}, loose.faces}, EditMesh::Removal::Faces);
		std::erase_if(loose.edges, [&](std::uint32_t e) { return !mesh.HasEdge(e); });
		mesh.Remove({{}, loose.edges, {}}, EditMesh::Removal::Edges);
		std::erase_if(loose.vertices, [&](std::uint32_t v) { return !mesh.HasVertex(v); });
		mesh.Remove({loose.vertices, {}, {}}, EditMesh::Removal::Vertices);
		return true;
	}

	bool DissolveDegenerate(EditMesh& mesh, double distance)
	{
		bool any = false;
		std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
		auto shorts = [&] {
			pairs.clear();
			for (const auto e : mesh.Edges())
			{
				if (mesh.EdgeSelected(e) && !mesh.EdgeHidden(e) && Distance(mesh.Position(mesh.EdgeVertex(e, 0)), mesh.Position(mesh.EdgeVertex(e, 1))) <= distance)
					pairs.push_back({mesh.EdgeVertex(e, 1), mesh.EdgeVertex(e, 0)});
			}
			const auto before = mesh.VertexCount();
			mesh.Weld(pairs);
			any = any || mesh.VertexCount() != before;
		};
		shorts();
		// a corner nearly on the longest edge goes onto it
		for (const auto f : SelectedFaces(mesh))
		{
			if (!mesh.HasFace(f) || mesh.FaceSize(f) != 3)
				continue;
			std::uint32_t longest = None;
			double length = 0.0;
			for (const auto l : mesh.FaceLoops(f))
			{
				const double own = Distance(mesh.Position(mesh.LoopVertex(l)), mesh.Position(mesh.LoopVertex(mesh.NextLoop(l))));
				if (own > length)
				{
					longest = l;
					length = own;
				}
			}
			if (longest == None || mesh.FaceArea(f) * 2.0 > distance * length)
				continue;
			const auto a = mesh.LoopVertex(longest), b = mesh.LoopVertex(mesh.NextLoop(longest)), tip = mesh.LoopVertex(mesh.PreviousLoop(longest));
			const auto along = mesh.Position(b) - mesh.Position(a);
			const double t = std::clamp(Dot(mesh.Position(tip) - mesh.Position(a), along) / (length * length), 0.0, 1.0);
			const auto split = mesh.SplitEdge(mesh.LoopEdge(longest), a, t);
			if (split.vertex == None)
				continue;
			pairs.assign(1, {split.vertex, tip});
			mesh.Weld(pairs);
			any = true;
		}
		shorts();
		return any;
	}

	// Shading

	bool ShadeFaces(EditMesh& mesh, Shade shade)
	{
		const auto faces = SelectedFaces(mesh);
		bool any = false;
		auto set = [&](std::uint32_t f, std::uint32_t groups) {
			any = any || mesh.Smoothing(f) != groups;
			mesh.SetSmoothing(f, groups);
		};
		if (shade != Shade::Flat)
		{
			for (const auto f : faces)
				set(f, shade == Shade::Smooth ? SmoothGroup : 0);
			return any;
		}
		auto left = FlagsOf(mesh, faces);
		for (const auto f : faces)
		{
			std::uint32_t taken = SmoothGroup;
			for (const auto v : mesh.FaceVertices(f))
			{
				for (const auto other : mesh.VertexFaces(v))
				{
					if (other != f && !left[other])
						taken |= mesh.Smoothing(other);
				}
			}
			left[f] = 0;
			// none when all 32 are round it
			set(f, ~taken & (taken + 1));
		}
		return any;
	}
}

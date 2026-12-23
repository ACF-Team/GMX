#include "editor_qt/logic/make_clip.h"

#include "editor/bounds.h"
#include "editor/runs.h"
#include "editor_qt/logic/make_meshes.h"
#include "editor_qt/logic/make_shapes.h"
#include "editor_qt/logic/mesh_tool.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr auto None = EditMesh::None;
		/// How near the plane counts as on it, in units
		constexpr double OnIt = 1.0e-4;

		struct Flat
		{
			double x = 0.0;
			double y = 0.0;
		};

		/// Even or odd crossings
		bool Inside(const std::vector<Flat>& ring, const Flat& at)
		{
			bool inside = false;
			for (std::size_t i = 0, last = ring.size() - 1; i < ring.size(); last = i++)
			{
				const auto &a = ring[i], &b = ring[last];
				if ((a.y > at.y) != (b.y > at.y) && at.x < (b.x - a.x) * (at.y - a.y) / (b.y - a.y) + a.x)
					inside = !inside;
			}
			return inside;
		}

		/// Two directions across a normal
		struct Across
		{
			Vector3d right;
			Vector3d up;

			explicit Across(const Vector3d& normal)
			{
				const auto unit = Normalized(normal);
				right = Normalized(Cross(unit, std::abs(unit.z) < 0.7 ? Vector3d{0.0, 0.0, 1.0} : Vector3d{1.0, 0.0, 0.0}));
				up = Cross(unit, right);
			}
			Flat Of(const Vector3d& at) const { return {Dot(at, right), Dot(at, up)}; }
		};

		class Clipper
		{
		public:
			Clipper(EditMesh& mesh, const Placement& placement, const math::Matrix3x4d& matrix, const Plane& plane) : mesh_(mesh), matrix_(matrix), plane_(plane)
			{
				const auto x = matrix_.Column(0), y = matrix_.Column(1), z = matrix_.Column(2);
				own_ = {Dot(plane.normal, x), Dot(plane.normal, y), Dot(plane.normal, z)};
				// a cut straight across the map lands on the very number
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					if (std::abs(plane.normal[axis]) == 1.0 && placement.angles == Vector3d{} && placement.scale == Vector3d{1.0, 1.0, 1.0})
					{
						exact_ = axis;
						at_ = plane.normal[axis] * plane.distance - placement.origin[axis];
					}
				}
				Box box;
				for (const auto v : mesh.Vertices())
					box.Add(mesh.Position(v));
				const auto size = VectorRotate(box.Empty() ? Vector3d() : box.Size(), matrix_);
				near_ = std::min(OnIt, Length(size) * 1.0e-4);
			}

			bool Run(ClipSide keep, bool fill, const std::vector<std::uint32_t>* only)
			{
				if (own_ == Vector3d{})
					return false;
				std::vector<std::uint32_t> faces, edges;
				if (only)
				{
					for (const auto f : *only)
					{
						faces.push_back(f);
						for (const auto e : mesh_.FaceEdges(f))
							edges.push_back(e);
					}
					std::ranges::sort(edges);
					edges.erase(std::ranges::unique(edges).begin(), edges.end());
				}
				else
				{
					for (const auto f : mesh_.Faces())
						faces.push_back(f);
					for (const auto e : mesh_.Edges())
						edges.push_back(e);
				}
				for (const auto v : mesh_.Vertices())
					Measure(v);
				bool changed = false;
				for (const auto e : edges)
				{
					const auto a = mesh_.EdgeVertex(e, 0), b = mesh_.EdgeVertex(e, 1);
					if (Side(a) * Side(b) >= 0)
						continue;
					const auto split = mesh_.SplitEdge(e, a, above_[a] / (above_[a] - above_[b]));
					if (split.vertex == None)
						continue;
					if (exact_)
					{
						auto at = mesh_.Position(split.vertex);
						at[*exact_] = at_;
						mesh_.SetPosition(split.vertex, at);
					}
					Put(split.vertex, 0.0);
					changed = true;
				}
				for (std::size_t i = 0, count = faces.size(); i < count; ++i)
				{
					const auto pieces = Divide(faces[i]);
					changed = changed || !pieces.empty();
					faces.insert(faces.end(), pieces.begin(), pieces.end());
				}
				if (keep == ClipSide::Both)
					return changed;

				std::vector<std::uint32_t> dropped;
				for (const auto f : faces)
				{
					if ((SideOf(f) > 0) != (keep == ClipSide::Front))
						dropped.push_back(f);
				}
				std::unordered_set<std::uint32_t> open;
				for (const auto f : dropped)
				{
					for (const auto e : mesh_.FaceEdges(f))
					{
						if (Side(mesh_.EdgeVertex(e, 0)) == 0 && Side(mesh_.EdgeVertex(e, 1)) == 0 && mesh_.EdgeFaceCount(e, 2) > 1)
							open.insert(e);
					}
				}
				mesh_.Remove({{}, {}, dropped}, EditMesh::Removal::Faces);
				changed = changed || !dropped.empty();
				if (!only)
				{
					// loose ones
					std::vector<std::uint32_t> loose;
					for (const auto v : mesh_.Vertices())
					{
						if (Side(v) == (keep == ClipSide::Front ? -1 : 1))
							loose.push_back(v);
					}
					changed = changed || !loose.empty();
					for (const auto v : loose)
						mesh_.RemoveVertex(v);
				}
				if (fill)
					Close({open.begin(), open.end()});
				return changed;
			}

		private:
			void Put(std::uint32_t v, double above)
			{
				if (v >= above_.size())
					above_.resize(std::max<std::size_t>(mesh_.VertexEnd(), v + 1));
				above_[v] = above;
			}
			void Measure(std::uint32_t v)
			{
				const double above = Dot(plane_.normal, VectorTransform(mesh_.Position(v), matrix_)) - plane_.distance;
				Put(v, std::abs(above) <= near_ ? 0.0 : above);
			}
			int Side(std::uint32_t v) const { return above_[v] > 0.0 ? 1 : above_[v] < 0.0 ? -1 : 0; }

			/// One in the plane is on the side that has something behind it
			int SideOf(std::uint32_t f) const
			{
				for (const auto v : mesh_.FaceVertices(f))
				{
					if (Side(v))
						return Side(v);
				}
				return Dot(mesh_.FaceNormal(f), own_) > 0.0 ? -1 : 1;
			}

			/// The new faces
			std::vector<std::uint32_t> Divide(std::uint32_t f)
			{
				bool front = false, back = false;
				std::vector<std::uint32_t> on;
				for (const auto v : mesh_.FaceVertices(f))
				{
					const int side = Side(v);
					front = front || side > 0;
					back = back || side < 0;
					if (!side)
						on.push_back(v);
				}
				if (!front || !back || on.size() < 2)
					return {};
				std::vector<std::uint32_t> pieces{f};
				const auto split = [&](std::uint32_t a, std::uint32_t b) {
					for (const auto piece : pieces)
					{
						const auto from = mesh_.FindLoop(piece, a), to = mesh_.FindLoop(piece, b);
						if (from == None || to == None)
							continue;
						if (const auto made = mesh_.SplitFace(from, to); made.face != None)
						{
							pieces.push_back(made.face);
							return;
						}
					}
				};
				if (on.size() == 2)
					split(on[0], on[1]);
				else
				{
					// from side to side along the cut, where that's in the face
					const auto normal = mesh_.FaceNormal(f), along = Cross(normal, own_);
					if (normal == Vector3d{} || along == Vector3d{})
						return {};
					const Across across(normal);
					std::vector<Flat> ring;
					for (const auto v : mesh_.FaceVertices(f))
						ring.push_back(across.Of(mesh_.Position(v)));
					std::ranges::stable_sort(on, {}, [&](std::uint32_t v) { return Dot(mesh_.Position(v), along); });
					for (std::size_t i = 0; i + 1 < on.size(); ++i)
					{
						if (Inside(ring, across.Of((mesh_.Position(on[i]) + mesh_.Position(on[i + 1])) * 0.5)))
							split(on[i], on[i + 1]);
					}
				}
				pieces.erase(pieces.begin());
				return pieces;
			}

			struct Loop
			{
				std::vector<std::uint32_t> vertices;
				std::vector<std::uint32_t> edges;
				std::vector<Flat> ring;
				Flat low{Box::Infinity, Box::Infinity};
				Flat high{-Box::Infinity, -Box::Infinity};
				/// In how many others it is
				int depth = 0;
			};

			/// Closed ways round, each the other way than the faces beside them
			std::vector<Loop> LoopsOf(const std::vector<std::uint32_t>& edges, const Across& across) const
			{
				struct Way
				{
					std::uint32_t to;
					std::uint32_t edge;
					bool used = false;
				};
				std::map<std::uint32_t, std::vector<Way>> ways;
				for (const auto e : edges)
				{
					if (!mesh_.HasEdge(e) || !mesh_.IsBoundary(e))
						continue;
					const auto to = mesh_.LoopVertex(mesh_.EdgeLoop(e));
					ways[mesh_.OtherVertex(e, to)].push_back({to, e});
				}
				const auto flat = [&](std::uint32_t v) { return across.Of(mesh_.Position(v)); };
				std::vector<Loop> loops;
				for (auto& [start, firsts] : ways)
				{
					for (std::size_t f = 0; f < firsts.size(); ++f)
					{
						if (firsts[f].used)
							continue;
						std::vector<std::uint32_t> path{start}, taken;
						auto* way = &firsts[f];
						while (way)
						{
							way->used = true;
							taken.push_back(way->edge);
							const auto from = path.back(), at = way->to;
							if (const auto before = std::ranges::find(path, at); before != path.end())
							{
								// round once: what's left goes on from here
								const auto first = before - path.begin();
								auto& loop = loops.emplace_back();
								loop.vertices.assign(before, path.end());
								loop.edges.assign(taken.begin() + first, taken.end());
								path.erase(before + 1, path.end());
								taken.resize(static_cast<std::size_t>(first));
							}
							else
								path.push_back(at);
							way = nullptr;
							const auto next = ways.find(at);
							if (next == ways.end())
								break;
							// where corners touch, the sharpest turn stays with its own
							const auto a = flat(from), b = flat(at);
							double best = 0.0;
							for (auto& each : next->second)
							{
								if (each.used)
									continue;
								const auto c = flat(each.to);
								const double x = b.x - a.x, y = b.y - a.y, dx = c.x - b.x, dy = c.y - b.y;
								const double turn = std::atan2(x * dy - y * dx, x * dx + y * dy);
								if (!way || turn < best)
								{
									way = &each;
									best = turn;
								}
							}
						}
					}
				}
				std::erase_if(loops, [](const Loop& loop) { return loop.vertices.size() < 3; });
				for (auto& loop : loops)
				{
					for (const auto v : loop.vertices)
					{
						const auto& at = loop.ring.emplace_back(flat(v));
						loop.low = {std::min(loop.low.x, at.x), std::min(loop.low.y, at.y)};
						loop.high = {std::max(loop.high.x, at.x), std::max(loop.high.y, at.y)};
					}
				}
				return loops;
			}

			static bool Holds(const Loop& outer, const Loop& inner)
			{
				if (inner.low.x < outer.low.x || inner.low.y < outer.low.y || inner.high.x > outer.high.x || inner.high.y > outer.high.y)
					return false;
				const Flat middle{(inner.ring[0].x + inner.ring[1].x) / 2.0, (inner.ring[0].y + inner.ring[1].y) / 2.0};
				return Inside(outer.ring, middle);
			}

			void Close(const std::vector<std::uint32_t>& edges)
			{
				auto loops = LoopsOf(edges, Across(own_));
				for (auto& loop : loops)
				{
					for (const auto& other : loops)
						loop.depth += &other != &loop && Holds(other, loop);
				}
				for (const auto& loop : loops)
				{
					if (loop.depth % 2)
						continue;
					const auto beside = Beside(loop);
					const auto face = mesh_.AddFace(loop.vertices, beside);
					if (face == None)
						continue;
					std::vector<std::uint32_t> inner;
					std::vector<const Loop*> holes;
					for (const auto& other : loops)
					{
						if (other.depth != loop.depth + 1 || !Holds(loop, other))
							continue;
						inner.insert(inner.end(), other.edges.begin(), other.edges.end());
						holes.push_back(&other);
					}
					std::vector<std::uint32_t> made{face};
					if (!holes.empty())
					{
						made = mesh_.CutFace(face, inner);
						if (made.empty())
							made = {face};
						std::erase_if(made, [&](std::uint32_t piece) {
							const bool hole = std::ranges::any_of(holes, [&](const Loop* each) {
								return mesh_.FaceSize(piece) == each->vertices.size() && std::ranges::all_of(mesh_.FaceVertices(piece), [&](std::uint32_t v) { return std::ranges::contains(each->vertices, v); });
							});
							if (hole)
								mesh_.RemoveFace(piece);
							return hole;
						});
					}
					for (const auto piece : made)
					{
						mesh_.SetMapping(piece, WorldMapping(mesh_.FaceNormal(piece), matrix_));
						mesh_.SetSmoothing(piece, 0);
						mesh_.SetFaceHidden(piece, false);
					}
				}
			}

			/// A face beside a loop with the material most of it has
			std::uint32_t Beside(const Loop& loop) const
			{
				std::map<std::uint32_t, std::pair<double, std::uint32_t>> lengths;
				for (const auto e : loop.edges)
				{
					const auto f = mesh_.LoopFace(mesh_.EdgeLoop(e));
					auto& [length, face] = lengths.try_emplace(mesh_.Material(f), 0.0, f).first->second;
					length += Length(mesh_.Position(mesh_.EdgeVertex(e, 0)) - mesh_.Position(mesh_.EdgeVertex(e, 1)));
				}
				return std::ranges::max_element(lengths, {}, [](const auto& each) { return each.second.first; })->second.second;
			}

			EditMesh& mesh_;
			const math::Matrix3x4d& matrix_;
			Plane plane_;
			/// In the mesh's space, any length
			Vector3d own_;
			std::optional<std::size_t> exact_;
			double at_ = 0.0;
			double near_ = OnIt;
			std::vector<double> above_;
		};

		/// 1 for a box in front of a plane, -1 behind it, 0 for one it goes through
		int SideOf(const Box& box, const Plane& plane)
		{
			double low = Box::Infinity, high = -Box::Infinity;
			for (int i = 0; i < 8; ++i)
			{
				const double above = plane.Above(box.Corner(i));
				low = std::min(low, above);
				high = std::max(high, above);
			}
			return low >= -OnIt ? 1 : high <= OnIt ? -1 : 0;
		}

		std::string NameOf(ClipSide side)
		{
			return side == ClipSide::Front ? "Front" : side == ClipSide::Back ? "Back" : "Both";
		}
	}

	bool Clip(EditMesh& mesh, const Placement& placement, const Plane& plane, ClipSide keep, bool fill, const std::vector<std::uint32_t>* only)
	{
		const auto matrix = MatrixOf(placement);
		return Clipper(mesh, placement, matrix, plane).Run(keep, fill, only);
	}

	void ClipOperation::Do(Stage& stage, bool)
	{
		if (stage.partsBefore)
		{
			const auto data = stage.Mesh();
			const auto faces = stage.partsBefore->Faces();
			if (!data || faces.empty())
				return;
			auto mesh = OpenMesh(*data, *stage.partsBefore);
			if (Clip(mesh, stage.draft.Find(stage.editing)->placement, plane_, keep_, fill_, &faces))
				PutMesh(stage, mesh);
			return;
		}
		const auto meshes = SelectedMeshes(stage.editor);
		struct Cut
		{
			bool changed = false;
			MeshPtr kept;
			MeshPtr other;
		};
		std::vector<Cut> cuts(meshes.size());
		ForEach(meshes.size(), 8, Threads::All, [&](std::size_t i) {
			const auto& object = *meshes[i];
			auto& cut = cuts[i];
			const auto& data = std::get<MeshPtr>(object.shape);
			if (const int side = SideOf(stage.editor.Places().BoundsOf(object.id), plane_))
			{
				cut.changed = keep_ != ClipSide::Both && (side > 0) != (keep_ == ClipSide::Front);
				return;
			}
			const auto threads = meshes.size() > 1 ? Threads::One : Threads::All;
			const auto half = [&](ClipSide side) -> MeshPtr {
				auto mesh = EditMesh::From(*data, threads);
				if (!Clip(mesh, object.placement, plane_, side, fill_))
					return data;
				return mesh.FaceCount() ? std::make_shared<const hammermesh::MeshData>(mesh.To(nullptr, EditMesh::Corners::InOrder, threads)) : nullptr;
			};
			cut.kept = half(keep_ == ClipSide::Front ? ClipSide::Front : ClipSide::Back);
			if (keep_ == ClipSide::Both)
			{
				cut.other = half(ClipSide::Front);
				// all of it is on one side
				if (!cut.kept || !cut.other || cut.kept == data || cut.other == data)
					return;
			}
			cut.changed = cut.kept != data;
		});
		auto selected = stage.before.Ids();
		for (std::size_t i = 0; i < meshes.size(); ++i)
		{
			auto& cut = cuts[i];
			if (!cut.changed)
				continue;
			const auto id = meshes[i]->id;
			if (!cut.kept)
			{
				stage.draft.Remove(id);
				selected.erase(id);
				continue;
			}
			auto object = *meshes[i];
			object.shape = cut.kept;
			stage.draft.Put(object);
			if (cut.other)
			{
				object.id = halves_.try_emplace(id, Id::New()).first->second;
				object.shape = cut.other;
				stage.draft.Put(std::move(object));
				selected.insert(halves_.at(id));
			}
		}
		auto selection = stage.before;
		selection.Set(std::move(selected));
		stage.SetSelection(std::move(selection));
	}

	std::vector<PropertyRow> ClipOperation::Settings(const Editor&, Changed changed)
	{
		std::vector<PropertyRow> rows;
		rows.push_back(SettingRow("Keep", ChoiceSetting({{"Front", "Front"}, {"Back", "Back"}, {"Both", "Both"}}, NameOf(keep_), [this, changed](const std::string& to) {
			keep_ = to == "Front" ? ClipSide::Front : to == "Back" ? ClipSide::Back : ClipSide::Both;
			changed(false);
		})));
		// both halves are filled as objects, and in a mesh there's nothing open
		if (keep_ == ClipSide::Both)
			return rows;
		Property fill;
		fill.kind = Property::Kind::Check;
		fill.value = fill_;
		fill.set = [this, changed](const Value& to, bool) {
			fill_ = std::get<bool>(to);
			changed(false);
		};
		rows.push_back(SettingRow("Fill", std::move(fill)));
		return rows;
	}

	ClipTool::ClipTool(Editor& editor) : editor_(editor)
	{
		editor.Watch([this](Editor::What what) {
			if (what == Editor::What::Map || (what == Editor::What::Tools && editor_.tool != Name))
			{
				line_.reset();
				section_.reset();
			}
		});
	}

	void ClipTool::Show()
	{
		editor_.Tell(Editor::What::Tools);
		editor_.Tell(Editor::What::View);
	}

	void ClipTool::PutAway()
	{
		line_.reset();
		section_.reset();
		Show();
	}

	void ClipTool::NextSide()
	{
		keep_ = static_cast<ClipSide>((static_cast<int>(keep_) + 1) % 3);
		Show();
	}

	std::optional<Plane> ClipTool::PlaneOf() const
	{
		if (!line_)
			return std::nullopt;
		auto normal = Cross(line_->to - line_->from, line_->into);
		const double length = Length(normal), along = Length(line_->to - line_->from);
		if (!(along > 0.0) || length < along * 1.0e-3)
			return std::nullopt;
		normal /= length;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			if (std::abs(normal[axis]) > 1.0 - 1.0e-12)
			{
				const double sign = normal[axis] > 0.0 ? 1.0 : -1.0;
				normal = {};
				normal[axis] = sign;
			}
		}
		return Plane{normal, Dot(normal, line_->from)};
	}

	void ClipTool::Make()
	{
		const auto plane = PlaneOf();
		if (!plane)
			return;
		line_.reset();
		section_.reset();
		editor_.Start(std::make_unique<ClipOperation>(*plane, keep_));
	}

	Vector3d ClipTool::PlaceOf(const Pointer& at, const Vector3d& near) const
	{
		const auto& camera = at.view->camera;
		const bool snaps = Snaps(editor_, at);
		if (SideAxesOf(camera))
			return SpotAt(editor_, at, near).point;
		if (camera.orthographic || !line_ || !line_->on)
			return OnPlane(at, near, camera.Forward()).value_or(near);
		// past its edge the surface goes on
		const auto hit = SurfaceAt(editor_, at);
		const bool same = hit.object && hit.object->id == line_->on;
		const auto on = same ? std::optional(hit.point) : OnPlane(at, line_->from, line_->into);
		return !on ? near : snaps ? SnappedOn(*on, same ? hit.normal : line_->into, editor_.grid) : *on;
	}

	OperationPtr ClipTool::Pull(End end, std::optional<Line> was)
	{
		return std::make_unique<ToolDrag>(ToolDrag::Does{"Clip", [this, end](const Pointer& to) { (*line_).*end = PlaceOf(to, (*line_).*end); }, [this, was] { line_ = was; },
			[this] { return NameOf(keep_); }, this});
	}

	OperationPtr ClipTool::Drag(const Pointer& at)
	{
		const auto was = line_;
		const auto& camera = at.view->camera;
		Line line;
		line.into = camera.Forward();
		auto near = camera.target;
		if (const auto selected = editor_.SelectedBounds(); selected.Finite())
			near = selected.Centre();
		if (!camera.orthographic)
		{
			if (const auto hit = SurfaceAt(editor_, at); hit.object)
			{
				line.into = -hit.normal;
				line.on = hit.object->id;
				near = hit.point;
			}
			else
				near = OnPlane(at, near, camera.Forward()).value_or(near);
		}
		line.from = near;
		line_ = line;
		line_->from = line_->to = PlaceOf(at, near);
		return Pull(&Line::to, was);
	}

	ClipTool::End ClipTool::EndAt(const Pointer& at) const
	{
		if (!line_ || !at.view)
			return nullptr;
		ViewShapes none;
		const Sketch sketch(*at.view, none);
		for (const auto end : {&Line::to, &Line::from})
		{
			if (const auto place = sketch.At((*line_).*end); place && Sketch::Over(at, *place))
				return end;
		}
		return nullptr;
	}

	bool ClipTool::Hover(const Editor& editor, const Pointer& at)
	{
		hot_ = editor.tool == Name ? EndAt(at) : nullptr;
		return hot_ != nullptr;
	}

	OperationPtr ClipTool::Grab(const Editor& editor, const Pointer& at)
	{
		const auto end = editor.tool == Name ? EndAt(at) : nullptr;
		return end ? Pull(end, line_) : nullptr;
	}

	const ClipTool::Section& ClipTool::SectionOf(const Plane& plane) const
	{
		const auto parts = editor_.Parts();
		const auto same = [&](const Section& section) {
			return section.plane.normal == plane.normal && section.plane.distance == plane.distance && section.keep == keep_ && section.selection == editor_.selection.Version() &&
				section.state == editor_.Map().State() && section.parts == parts;
		};
		if (section_ && same(*section_))
			return *section_;
		auto& section = section_.emplace(Section{plane, keep_, editor_.selection.Version(), editor_.Map().State(), parts, {}, {}});
		// lines past this only slow it down
		constexpr std::size_t mostLines = 8192, mostEdges = 2048;
		std::vector<ObjectPtr> meshes;
		if (parts)
			meshes = {editor_.Shown(editor_.Editing())};
		else if (editor_.selection.Size() <= 1024)
			meshes = SelectedMeshes(editor_);
		for (const auto& object : meshes)
		{
			const int whole = SideOf(editor_.Places().BoundsOf(object->id), plane);
			const auto& mesh = *std::get<MeshPtr>(object->shape);
			const auto matrix = MatrixOf(object->placement);
			const auto place = [&](std::uint32_t v) {
				const auto& at = mesh.positions[v];
				return VectorTransform({at.x, at.y, at.z}, matrix);
			};
			if (keep_ != ClipSide::Both && !parts && mesh.EdgeCount() <= mostEdges && section.dropped.size() < mostLines)
			{
				const double sign = keep_ == ClipSide::Front ? 1.0 : -1.0;
				for (std::size_t e = 0; e < mesh.edges.size(); ++e)
				{
					auto a = place(mesh.edges[e].a), b = place(mesh.edges[e].b);
					const double da = plane.Above(a) * sign, db = plane.Above(b) * sign;
					if (da >= -OnIt && db >= -OnIt)
						continue;
					if (da > 0.0)
						a = a + (b - a) * (da / (da - db));
					else if (db > 0.0)
						b = b + (a - b) * (db / (db - da));
					section.dropped.emplace_back(a, b);
				}
			}
			if (whole)
				continue;
			std::vector<double> above(mesh.VertexCount());
			constexpr std::size_t run = 16384;
			ForEach(above.size(), run, Threads::All, [&](std::size_t v) { above[v] = plane.Above(place(static_cast<std::uint32_t>(v))); });
			const std::size_t runs = (mesh.FaceCount() + run - 1) / run;
			std::vector<std::vector<std::uint32_t>> crossed(runs);
			ForEach(runs, 1, Threads::All, [&](std::size_t r) {
				const auto end = std::min<std::size_t>(mesh.FaceCount(), (r + 1) * run);
				for (auto face = static_cast<std::uint32_t>(r * run); face < end; ++face)
				{
					const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
					const bool front = above[mesh.cornerVerts[first]] > 0.0;
					bool both = false;
					for (auto corner = first + 1; corner < first + count && !both; ++corner)
						both = (above[mesh.cornerVerts[corner]] > 0.0) != front;
					if (both && !mesh.FaceHidden(face) && (!parts || parts->faces[face]))
						crossed[r].push_back(face);
				}
			});
			for (const auto& faces : crossed)
			{
				for (const auto face : faces)
				{
					if (section.cut.size() >= mostLines)
						break;
					const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
					std::vector<Vector3d> on;
					auto last = mesh.cornerVerts[first + count - 1];
					for (auto corner = first; corner < first + count; ++corner)
					{
						const auto at = mesh.cornerVerts[corner];
						if ((above[at] > 0.0) != (above[last] > 0.0))
							on.push_back(place(last) + (place(at) - place(last)) * (above[last] / (above[last] - above[at])));
						last = at;
					}
					if (on.size() > 2)
					{
						const auto along = on[1] - on[0];
						std::ranges::sort(on, {}, [&](const Vector3d& at) { return Dot(at, along); });
					}
					for (std::size_t i = 0; i + 1 < on.size(); i += 2)
						section.cut.emplace_back(on[i], on[i + 1]);
				}
			}
		}
		return section;
	}

	void ClipTool::Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (!line_ || editor.tool != Name)
			return;
		Sketch sketch(view, shapes);
		if (const auto plane = PlaneOf())
		{
			const auto& section = SectionOf(*plane);
			for (const auto& [a, b] : section.dropped)
				sketch.Line(a, b, colors.axes[0], 1.5f);
			for (const auto& [a, b] : section.cut)
				sketch.Line(a, b, HandleFill, 2.0f);
			// on through the view it's seen as a line in
			if (view.camera.orthographic && std::abs(Dot(plane->normal, view.camera.Forward())) < 1.0e-6)
			{
				const auto along = Normalized(line_->to - line_->from) * 262144.0;
				sketch.Line(line_->from - along, line_->to + along, WithAlpha(colors.selected, 0xa0), 1.0f, true);
			}
		}
		sketch.Line(line_->from, line_->to, colors.selected, 2.0f);
		for (const auto end : {&Line::from, &Line::to})
		{
			if (const auto at = sketch.At((*line_).*end))
				sketch.Square(*at, colors.selected, hot_ == end ? colors.selected : HandleFill);
		}
	}
}

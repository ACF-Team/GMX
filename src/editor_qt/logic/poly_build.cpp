#include "editor_qt/logic/poly_build.h"

#include "editor/face_cuts.h"
#include "editor_qt/logic/edge_operations.h"
#include "editor_qt/logic/view_picture.h"
#include "gmx/math/transform.h"

#include <array>
#include <cmath>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr auto None = EditMesh::None;
		constexpr const char* Tool = "tool.poly_build";
		// In pixels
		constexpr double VertexReach = 14.0;
		constexpr double EdgeReach = 40.0;

		/// What's under the mouse
		struct Element
		{
			PartKind kind = PartKind::Vertices;
			std::uint32_t which = None;
		};
		Element Under(const Editor& editor, const EditedView& view, const Pointer& at)
		{
			if (const auto vertex = view.VertexAt(at.x, at.y, VertexReach * view.Scale()); vertex.which != None)
				return {PartKind::Vertices, vertex.which};
			const auto links = editor.EditMeshOf();
			// open ones, and none to take away
			if (const auto edge = view.EdgeAt(at.x, at.y, EdgeReach * view.Scale(), [&](std::uint32_t e) { return !at.shift && (links->IsBoundary(e) || links->IsWire(e)); }); edge.which != None)
				return {PartKind::Edges, edge.which};
			if (const auto hit = view.FaceAt(at.x, at.y))
				return {PartKind::Faces, hit->face};
			return {};
		}

		/// Selects it alone, and what's made is moved from there
		void PickOnly(Editor& editor, const Element& element)
		{
			const auto mesh = editor.EditedMesh();
			auto parts = MeshParts::Of(*mesh, element.kind);
			if (element.which != None)
			{
				parts.Own()[element.which] = 1;
				parts.active = element.which;
			}
			parts.Follow(*mesh);
			editor.SetParts(std::move(parts));
		}

		/// Under the mouse as far away as a place, on the grid
		Vector3d PlaceAt(const Editor& editor, const EditedView& view, const Pointer& at, const Vector3d& own)
		{
			const auto forward = at.view->camera.Forward();
			const auto ray = at.view->camera.RayAt(at.x, at.y, at.view->height);
			auto place = ray.At(math::Dot(view.World(own) - ray.from, forward) / math::Dot(ray.along, forward));
			if (editor.snap)
			{
				const auto side = at.view->camera.LooksFrom();
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					// not off the plane it's looked at from a side
					if (!side || std::abs(forward[axis]) < 0.5)
						place[axis] = std::round(place[axis] / editor.grid) * editor.grid;
				}
			}
			return view.Own(place);
		}

		void SelectOnly(EditMesh& mesh, std::initializer_list<std::uint32_t> vertices, std::uint32_t edge = None)
		{
			mesh.SelectNone();
			for (const auto v : vertices)
				mesh.SelectVertex(v, true);
			if (edge != None)
				mesh.SelectEdge(edge, true);
		}

		std::uint32_t FaceBeside(const EditMesh& mesh, std::uint32_t e)
		{
			const auto l = mesh.EdgeLoop(e);
			return l == None ? None : mesh.LoopFace(l);
		}
		/// The way a face on an edge has to go round to agree with the one that's there
		std::pair<std::uint32_t, std::uint32_t> Onward(const EditMesh& mesh, std::uint32_t e)
		{
			const auto l = mesh.EdgeLoop(e);
			const auto a = mesh.EdgeVertex(e, 0), b = mesh.EdgeVertex(e, 1);
			return l != None && mesh.LoopVertex(l) == a ? std::pair(b, a) : std::pair(a, b);
		}

		OperationPtr Extrude(std::uint32_t e)
		{
			return std::make_unique<MovedOperation>("Extrude Edges", [e](EditMesh& mesh, const Stage&) -> std::optional<PartKind> {
				if (!mesh.HasEdge(e))
					return std::nullopt;
				const auto [a, b] = Onward(mesh, e);
				const auto to = mesh.AddVertex(mesh.Position(b), b), from = mesh.AddVertex(mesh.Position(a), a);
				mesh.AddFace(std::array{a, b, to, from}, FaceBeside(mesh, e));
				SelectOnly(mesh, {to, from}, mesh.FindEdge(to, from));
				return PartKind::Vertices;
			});
		}

		/// A triangle on an edge, a quad between a vertex' two open edges, or else a loose edge or vertex
		OperationPtr Build(const Element& element, const Vector3d& at)
		{
			return std::make_unique<MovedOperation>("Poly Build", [element, at](EditMesh& mesh, const Stage&) -> std::optional<PartKind> {
				const auto added = mesh.AddVertex(at);
				if (element.kind == PartKind::Edges && mesh.HasEdge(element.which))
				{
					const auto [a, b] = Onward(mesh, element.which);
					mesh.AddFace(std::array{a, b, added}, FaceBeside(mesh, element.which));
				}
				else if (element.kind == PartKind::Vertices && mesh.HasVertex(element.which))
				{
					const auto v = element.which;
					std::vector<std::uint32_t> open;
					for (const bool wires : {false, true})
					{
						if (open.size() == 2)
							break;
						open.clear();
						for (const auto e : mesh.VertexEdges(v))
						{
							if (wires ? mesh.IsWire(e) : mesh.IsBoundary(e))
								open.push_back(e);
						}
					}
					if (open.size() == 2)
					{
						const auto like = FaceBeside(mesh, open[0]);
						// into the vertex along one and out along the other
						const bool in = Onward(mesh, open[0]).second == v;
						mesh.AddFace(std::array{v, mesh.OtherVertex(open[in], v), added, mesh.OtherVertex(open[!in], v)}, like);
					}
					else
						mesh.AddEdge(v, added);
				}
				SelectOnly(mesh, {added});
				return PartKind::Vertices;
			});
		}

		OperationPtr Take(const Element& element)
		{
			return std::make_unique<MeshEdit>("Delete", [element](EditMesh& mesh, const Stage&) {
				if (element.kind == PartKind::Faces)
					mesh.Remove({{}, {}, {element.which}}, EditMesh::Removal::Faces);
				else if (element.kind == PartKind::Edges || !mesh.DissolveVertex(element.which))
					return false;
				mesh.SelectNone();
				return true;
			});
		}

		class PolyBuildHover : public Handles
		{
		public:
			void Draw(const Editor& editor, const ViewState& state, const MarkColors& colors, ViewShapes& shapes) const override
			{
				const auto mesh = editor.EditedMesh();
				if (!element_ || element_->which == None || &state != view_ || editor.tool != Tool || mesh != mesh_)
					return;
				const auto view = EditedView::Of(editor, state);
				if (!view)
					return;
				auto at = [&](std::uint32_t v) {
					const auto& p = mesh->positions[v];
					return Vector3d(p.x, p.y, p.z);
				};
				auto line = [&](std::uint32_t a, std::uint32_t b) { shapes.over.push_back({view->World(at(a)), view->World(at(b)), colors.active, static_cast<float>(2.0 * state.scale)}); };
				if (element_->kind == PartKind::Vertices)
				{
					if (const auto seen = view->See(at(element_->which)); view->InFront(seen))
						shapes.flat.push_back(DotAt(seen.x, seen.y, 9.0 * state.scale, colors.active));
				}
				else if (element_->kind == PartKind::Edges)
					line(mesh->edges[element_->which].a, mesh->edges[element_->which].b);
				else
				{
					const auto first = mesh->FaceStart(element_->which), size = mesh->FaceSize(element_->which);
					for (std::uint32_t i = 0; i < size; ++i)
						line(mesh->cornerVerts[first + i], mesh->cornerVerts[first + (i + 1) % size]);
				}
			}
			bool Hover(const Editor& editor, const Pointer& at) override
			{
				element_.reset();
				if (editor.mode != Mode::Edit || editor.tool != Tool || !at.view)
					return false;
				mesh_ = editor.EditedMesh();
				view_ = at.view;
				if (const auto view = EditedView::Of(editor, *at.view))
					element_ = Under(editor, *view, at);
				return element_ && element_->which != None;
			}
			OperationPtr Grab(const Editor&, const Pointer&) override { return nullptr; }

		private:
			std::optional<Element> element_;
			const ViewState* view_ = nullptr;
			MeshPtr mesh_;
		};
	}

	void AddPolyBuild(Editor& editor)
	{
		UseTool(editor, Tool);
		editor.handles.push_back(std::make_unique<PolyBuildHover>());
		auto build = [&editor](const EditedView& view, const Element& element, const Pointer& at) {
			const auto& mesh = *editor.EditMeshOf();
			const auto target = element.kind == PartKind::Faces ? Element{} : element;
			Vector3d beside = view.Own(at.view->camera.target);
			if (target.which != None)
				beside = target.kind == PartKind::Vertices ? mesh.Position(target.which) : MeshPlace::Edge(mesh, target.which, 0.5).at;
			PickOnly(editor, target);
			return Build(target, PlaceAt(editor, view, at, beside));
		};
		editor.toolDrags[Tool] = [&editor, build](const Pointer& at) -> OperationPtr {
			const auto view = editor.mode == Mode::Edit ? EditedView::Of(editor, *at.view) : std::nullopt;
			if (!view || at.shift)
				return nullptr;
			const auto element = Under(editor, *view, at);
			if (at.ctrl)
				return build(*view, element, at);
			if (element.which == None || element.kind == PartKind::Faces)
				return nullptr;
			PickOnly(editor, element);
			if (element.kind == PartKind::Edges)
				return Extrude(element.which);
			return std::make_unique<MoveOperation>();
		};
		editor.toolClicks[Tool] = [&editor, build](const Pointer& at) {
			const auto view = editor.mode == Mode::Edit ? EditedView::Of(editor, *at.view) : std::nullopt;
			if (!view)
				return false;
			const auto element = Under(editor, *view, at);
			if (at.shift)
			{
				if (element.which != None)
					editor.Start(Take(element));
				return true;
			}
			if (!at.ctrl)
			{
				PickOnly(editor, element);
				return true;
			}
			auto operation = build(*view, element, at);
			// without the mouse it's done where it is
			const auto was = std::exchange(editor.pointer, {});
			editor.Start(std::move(operation));
			editor.pointer = was;
			return true;
		};
	}
}

#include "editor_qt/logic/edge_operations.h"

#include "editor/bounds.h"
#include "editor/subdivide.h"
#include "editor/unwrap.h"
#include "editor_qt/logic/mesh_tool.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/setting_rows.h"
#include "editor_qt/logic/view_picture.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <unordered_map>

namespace gmx::editor
{
	using hammermesh::MeshData;
	using math::Matrix3x4d;
	using math::Vector3d;

	namespace
	{
		constexpr auto None = EditMesh::None;
		using Index = std::uint32_t;
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;

		/// How near the mouse has to be to an edge for a loop cut, in pixels
		constexpr double CutReach = 75.0;
		constexpr int MostCuts = 1000;

		bool Confirms(const Key& key) { return key.name == "Enter" || key.name == "Space" || key.name == "Numpad Enter"; }
		bool Plain(const Key& key, const char* name) { return key.name == name && !key.ctrl && !key.shift && !key.alt; }

		double ToSegment(const FlatLine::Point& p, const FlatLine::Point& a, const FlatLine::Point& b)
		{
			const double x = b.x - a.x, y = b.y - a.y, length = x * x + y * y;
			const double t = length > 0.0 ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / length, 0.0, 1.0) : 0.0;
			return std::hypot(a.x + x * t - p.x, a.y + y * t - p.y);
		}

		/// How much of the way puts it on the grid, by the axis it goes along most. The same when no line is on the way
		double PartOnGrid(const Vector3d& from, const Vector3d& way, double part, double grid)
		{
			std::size_t axis = 0;
			for (std::size_t i = 1; i < 3; ++i)
			{
				if (std::abs(way[i]) > std::abs(way[axis]) + 1e-9)
					axis = i;
			}
			if (std::abs(way[axis]) < 1e-9)
				return part;
			const double line = std::round((from[axis] + way[axis] * part) / grid);
			for (const double by : {0.0, -1.0, 1.0})
			{
				const double to = ((line + by) * grid - from[axis]) / way[axis];
				if (to >= -1e-9 && to <= 1.0 + 1e-9)
					return std::clamp(to, 0.0, 1.0);
			}
			return part;
		}

		void SelectWithEnds(EditMesh& mesh, Index e)
		{
			mesh.SelectEdge(e, true);
			mesh.SelectVertex(mesh.EdgeVertex(e, 0), true);
			mesh.SelectVertex(mesh.EdgeVertex(e, 1), true);
		}
		void SelectWhole(EditMesh& mesh, Index f)
		{
			mesh.SelectFace(f, true);
			for (const auto e : mesh.FaceEdges(f))
				SelectWithEnds(mesh, e);
		}
	}

	std::shared_ptr<const EditMesh> LinksOn(const Stage& stage)
	{
		const auto mesh = stage.Mesh();
		if (!mesh)
			return nullptr;
		return stage.editor.EditedMesh() == mesh ? stage.editor.EditMeshOf() : std::make_shared<const EditMesh>(EditMesh::From(*mesh));
	}

	// Sliding

	void SlideOperation::Do(Stage& stage, bool last)
	{
		const auto mesh = stage.Mesh();
		if (!mesh || !stage.partsBefore)
			return;
		if (mesh != of_ || Stale())
		{
			base_.reset();
			parts_.reset();
			links_.reset();
			Prepare(stage);
			of_ = mesh;
		}
		if (!base_)
			return;
		if (following_)
			Follow(stage.editor);
		following_ = following_ && !last;
		auto places = Places();
		std::erase_if(places, [&](const auto& moved) { return moved.second == links_->Position(moved.first); });
		if (places.empty())
		{
			if (base_ != mesh)
				stage.SetMesh(base_, parts_);
			return;
		}
		auto moved = std::make_shared<MeshData>(*base_);
		Moves::To(*links_, std::move(places)).Apply(*moved);
		stage.SetMesh(std::move(moved), parts_);
	}

	bool SlideOperation::Begin(const Editor&, const Pointer& at, bool drag)
	{
		if (!at.view)
			return false;
		from_ = last_ = at;
		x_ = at.x;
		y_ = at.y;
		drag_ = drag;
		following_ = true;
		return true;
	}

	void SlideOperation::Follow(const Editor& editor)
	{
		const auto view = EditedView::Of(editor, *from_.view);
		if (!view)
			return;
		if (!aimed_ || AimsAgain())
			Aim(*view);
		aimed_ = true;
		if (const auto number = typed_[0])
		{
			how_.factor = *number;
			return;
		}
		const double x = x_ - from_.x, y = y_ - from_.y, length = way_.x * way_.x + way_.y * way_.y;
		if (x == 0.0 && y == 0.0)
		{
			how_.factor = 0.0;
			return;
		}
		how_.factor = (x * way_.x + y * way_.y) / length;
		if (editor.snap != last_.ctrl)
			how_.factor = OnGrid(how_.factor, view->Matrix(), editor.grid);
		if (how_.clamp)
			how_.factor = std::clamp(how_.factor, -1.0, 1.0);
	}

	Operation::Step SlideOperation::On(const Editor&, const OperationInput& input)
	{
		switch (input.kind)
		{
		case Kind::Press:
			return input.button == Button::Right ? Step::Cancelled : input.button == Button::Left && !drag_ ? Step::Done : Step::Pass;
		case Kind::Release:
			return drag_ && input.button == Button::Left ? Step::Done : Step::Same;
		case Kind::Wheel:
			return Step::Pass;
		case Kind::KeyUp:
			return Step::Same;
		case Kind::Key:
			if (input.key.name == "Esc")
				return Step::Cancelled;
			if (Confirms(input.key))
				return Step::Done;
			if (Plain(input.key, "E"))
				how_.even = !how_.even;
			else if (Plain(input.key, "F"))
				how_.flipped = !how_.flipped;
			else if (Plain(input.key, "C"))
			{
				how_.side = how_.factor < 0.0;
				how_.clamp = !how_.clamp;
			}
			else if (!typed_.Take(input.key))
				return Step::Same;
			return Step::Goes;
		case Kind::Move:
			break;
		}
		const double slow = input.at.shift ? 0.1 : 1.0;
		x_ += (input.at.x - last_.x) * slow;
		y_ += (input.at.y - last_.y) * slow;
		last_ = input.at;
		return Step::Goes;
	}

	std::string SlideOperation::Status(const Editor&) const
	{
		const auto typed = typed_.Text(0);
		return "Factor: " + (typed.empty() ? NumberText(how_.factor, 4) : typed) + (how_.even ? "   Even" : "") + (how_.even && how_.flipped ? "   Flipped" : "") + (how_.clamp ? "" : "   Unclamped");
	}

	std::vector<Operation::Hint> SlideOperation::Hints() const
	{
		auto hints = Operation::Hints();
		hints.insert(hints.end(), {{{}, "E", "Even"}, {{}, "F", "Flipped"}, {{}, "C", "Clamp"}, {{}, "Ctrl", "Snap"}});
		return hints;
	}

	void SlideOperation::Draw(const Editor& editor, const ViewState& state, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (!base_ || !following_)
			return;
		if (const auto view = EditedView::Of(editor, state))
			DrawWays(*view, colors, shapes);
	}

	std::vector<PropertyRow> SlideOperation::Settings(const Editor&, Changed changed)
	{
		return {NumberSetting("Factor", how_.factor, how_.clamp ? -1.0 : -100.0, how_.clamp ? 1.0 : 100.0, 0.01, changed), CheckSetting("Even", how_.even, changed),
			CheckSetting("Flipped", how_.flipped, changed), CheckSetting("Clamp", how_.clamp, changed)};
	}

	bool EdgeSlideOperation::Can(const Editor& editor)
	{
		const auto parts = editor.Parts();
		const auto mesh = editor.EditMeshOf();
		if (!parts || !mesh)
			return false;
		const auto edges = parts->Edges();
		return !edges.empty() && EdgeSlide::Of(*mesh, edges).vertices.size() == parts->Count(PartKind::Vertices);
	}

	void EdgeSlideOperation::Prepare(Stage& stage)
	{
		links_ = LinksOn(stage);
		slide_ = EdgeSlide::Of(*links_, stage.partsBefore->Edges());
		if (slide_.Empty())
			return;
		base_ = stage.Mesh();
		parts_ = stage.partsBefore;
		Agree();
	}

	void EdgeSlideOperation::Agree(Index vertex, const Vector3d& towards)
	{
		auto& vertices = slide_.vertices;
		std::unordered_map<Index, std::size_t> placeOf;
		std::vector<std::vector<std::size_t>> of(slide_.runs);
		for (std::size_t i = 0; i < vertices.size(); ++i)
		{
			placeOf[vertices[i].vertex] = i;
			of[vertices[i].run].push_back(i);
		}
		auto sideTo = [&](const EdgeSlide::Vertex& from, const EdgeSlide::Vertex& to) {
			const auto way = to.from - from.from;
			for (int side = 0; side < 2; ++side)
			{
				if (from.sides[side] != Vector3d() && math::Distance(from.sides[side], way) <= math::Length(way) * 1e-9)
					return side;
			}
			return -1;
		};
		together_.assign(slide_.runs, None);
		for (Index start = 0; start < slide_.runs; ++start)
		{
			if (together_[start] != None)
				continue;
			together_[start] = start;
			std::vector<Index> left{start};
			while (!left.empty())
			{
				const auto run = left.back();
				left.pop_back();
				for (const auto i : of[run])
				{
					for (const auto e : links_->VertexEdges(vertices[i].vertex))
					{
						const auto other = placeOf.find(links_->OtherVertex(e, vertices[i].vertex));
						if (other == placeOf.end() || together_[vertices[other->second].run] != None)
							continue;
						const auto next = vertices[other->second].run;
						const int out = sideTo(vertices[i], vertices[other->second]), back = sideTo(vertices[other->second], vertices[i]);
						if (out < 0 || back < 0)
							continue;
						together_[next] = start;
						if (out == back)
							slide_.Turn(next);
						left.push_back(next);
					}
				}
			}
		}
		if (const auto found = placeOf.find(vertex); found != placeOf.end())
		{
			const auto at = vertices[found->second];
			const auto way = towards - at.from;
			if (math::Dot(math::Normalized(at.sides[0]), way) < math::Dot(math::Normalized(at.sides[1]), way))
				TurnTogether(together_[at.run]);
		}
		for (const auto which : turned_)
			TurnTogether(which);
		active_ = std::min(active_, vertices.empty() ? 0 : vertices.size() - 1);
	}

	void EdgeSlideOperation::TurnTogether(Index which)
	{
		for (Index run = 0; run < slide_.runs; ++run)
		{
			if (together_[run] == which)
				slide_.Turn(run);
		}
	}

	void EdgeSlideOperation::Aim(const EditedView& view)
	{
		struct Best
		{
			double away = 1e300;
			FlatLine::Point way;
		};
		Best best;
		std::map<Index, Best> own;
		for (const bool hidden : {false, true})
		{
			for (std::size_t i = 0; i < slide_.vertices.size(); ++i)
			{
				const auto& vertex = slide_.vertices[i];
				const auto line = view.SeeLine(vertex.from + vertex.sides[0], vertex.from + vertex.sides[1]);
				if (!line)
					continue;
				const auto& [a, b] = *line;
				const double away = ToSegment({from_.x, from_.y}, a, b);
				const FlatLine::Point way{(a.x - b.x) * 0.5, (a.y - b.y) * 0.5};
				if (auto& nearest = own[together_[vertex.run]]; away < nearest.away)
					nearest = {away, way};
				if (away < best.away && std::hypot(way.x, way.y) > 0.3 && (hidden || view.Shows(vertex.from)))
				{
					best = {away, way};
					active_ = i;
				}
			}
			if (best.away < 1e300)
				break;
		}
		if (best.away == 1e300)
			return;
		way_ = best.way;
		for (const auto& [which, nearest] : own)
		{
			if (nearest.way.x * way_.x + nearest.way.y * way_.y >= 0.0)
				continue;
			turned_.push_back(which);
			TurnTogether(which);
		}
	}

	double EdgeSlideOperation::OnGrid(double factor, const Matrix3x4d& matrix, double grid) const
	{
		if (slide_.Empty())
			return factor;
		const auto& vertex = slide_.vertices[active_];
		const auto from = math::VectorTransform(vertex.from, matrix);
		auto snapped = [&](int side, double part) { return PartOnGrid(from, math::VectorRotate(vertex.sides[side], matrix), part, grid); };
		if (!how_.even)
		{
			const int side = factor < 0.0;
			if (!how_.clamp && std::abs(factor) > 1.0)
				return factor;
			return snapped(side, std::min(std::abs(factor), 1.0)) * (side ? -1.0 : 1.0);
		}
		// along both sides as one line, and back
		const double all = math::Distance(vertex.sides[0], vertex.sides[1]);
		if (!(all > 0.0))
			return factor;
		const double middle = std::clamp(math::Dot(-vertex.sides[0], vertex.sides[1] - vertex.sides[0]) / (all * all), 0.0, 1.0);
		const double t = (1.0 - std::clamp(factor, -1.0, 1.0)) * 0.5;
		const double to = t < middle ? middle * (1.0 - snapped(0, 1.0 - t / middle)) : middle < 1.0 ? middle + (1.0 - middle) * snapped(1, (t - middle) / (1.0 - middle)) : t;
		return 1.0 - to * 2.0;
	}

	void EdgeSlideOperation::DrawWays(const EditedView& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (slide_.Empty())
			return;
		const auto& vertex = slide_.vertices[active_];
		const auto from = view.World(vertex.from);
		for (const auto& side : vertex.sides)
		{
			if (side != Vector3d())
				shapes.over.push_back({from, view.World(vertex.from + side * (how_.clamp ? 1.0 : 100.0)), colors.active, static_cast<float>(view.Scale())});
		}
		if (!how_.even)
			return;
		if (const auto at = view.See(vertex.from + vertex.sides[how_.flipped]); view.InFront(at))
			shapes.flat.push_back(DotAt(at.x, at.y, 7.0 * view.Scale(), colors.active));
	}

	Index LoopCutOperation::EdgeUnder(const Editor& editor, const Pointer& at)
	{
		if (!at.view)
			return None;
		const auto view = EditedView::Of(editor, *at.view);
		return view ? view->EdgeAt(at.x, at.y, CutReach * at.view->scale).which : None;
	}

	bool LoopCutOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		if (edge_ != None || !at.view)
			return false;
		edge_ = EdgeUnder(editor, at);
		if (drag)
			return edge_ != None && SlideOperation::Begin(editor, at, true);
		choosing_ = true;
		return true;
	}

	void LoopCutOperation::Do(Stage& stage, bool last)
	{
		if (!choosing_)
			SlideOperation::Do(stage, last);
	}

	Operation::Step LoopCutOperation::On(const Editor& editor, const OperationInput& input)
	{
		if (!choosing_)
		{
			if (input.kind != Kind::Press || input.button != Button::Right)
				return SlideOperation::On(editor, input);
			// in the middle
			following_ = false;
			how_.factor = 0.0;
			return Step::Done;
		}
		auto more = [&](int by) {
			cuts_ = std::clamp(cuts_ + by, 1, MostCuts);
			count_.Clear();
			return Step::Goes;
		};
		auto choose = [&] {
			if (edge_ == None)
				return Step::Cancelled;
			choosing_ = false;
			SlideOperation::Begin(editor, input.at, false);
			return Step::Goes;
		};
		switch (input.kind)
		{
		case Kind::Press:
			return input.button == Button::Left ? choose() : input.button == Button::Right ? Step::Cancelled : Step::Pass;
		case Kind::Wheel:
			if (!input.at.alt)
				return more(input.notches > 0.0 ? 1 : -1);
			smoothness_ = std::clamp(smoothness_ + (input.notches > 0.0 ? 0.05 : -0.05), -4.0, 4.0);
			return Step::Goes;
		case Kind::Key:
			if (input.key.name == "Esc")
				return Step::Cancelled;
			if (Confirms(input.key))
				return choose();
			if (input.key.name == "Page Up" || input.key.name == "Numpad +")
				return more(1);
			if (input.key.name == "Page Down" || input.key.name == "Numpad -")
				return more(-1);
			if (!count_.Take(input.key))
				return Step::Same;
			cuts_ = static_cast<int>(std::clamp(std::round(std::abs(count_[0].value_or(1.0))), 1.0, static_cast<double>(MostCuts)));
			return Step::Goes;
		case Kind::Move:
			if (const auto edge = EdgeUnder(editor, input.at); edge != edge_)
			{
				edge_ = edge;
				return Step::Goes;
			}
			return Step::Same;
		default:
			return Step::Same;
		}
	}

	void LoopCutOperation::Prepare(Stage& stage)
	{
		made_ = {edge_, cuts_, smoothness_};
		auto mesh = *LinksOn(stage);
		if (!mesh.HasEdge(edge_))
			return;
		const auto ring = RingOf(mesh, edge_);
		const auto cut = CutRing(mesh, ring, cuts_, smoothness_);
		mesh.SelectNone();
		auto kind = stage.partsBefore->kind;
		const bool alone = ring.faces.empty();
		if (alone)
			kind = PartKind::Vertices;
		else if (kind == PartKind::Faces || cuts_ > 1)
			kind = PartKind::Edges;
		for (const auto v : cut.vertices)
			mesh.SelectVertex(v, true);
		if (!alone)
		{
			for (const auto e : cut.across)
				mesh.SelectEdge(e, true);
		}
		std::tie(base_, parts_) = CloseMesh(mesh, kind, stage.partsBefore.get());
		links_ = std::make_shared<const EditMesh>(EditMesh::From(*base_));
		slide_ = alone ? EdgeSlide::Along(*links_, parts_->Vertices()) : EdgeSlide::Of(*links_, parts_->Edges());
		// the edge is still the part from its first vertex
		const auto first = links_->EdgeVertex(edge_, 0);
		Agree(links_->OtherVertex(edge_, first), links_->Position(first));
	}

	std::string LoopCutOperation::Status(const Editor& editor) const
	{
		if (!choosing_)
			return SlideOperation::Status(editor);
		const auto typed = count_.Text(0);
		return "Cuts: " + (typed.empty() ? NumberText(cuts_) : typed) + "   Smooth: " + NumberText(smoothness_, 2);
	}

	void LoopCutOperation::DrawLines(const EditedView& view, const EditMesh& mesh, Index edge, int cuts, double smoothness, const MarkColors& colors, ViewShapes& shapes)
	{
		if (!mesh.HasEdge(edge))
			return;
		// more can't be told apart
		for (const auto& [a, b] : LinesAcross(mesh, RingOf(mesh, edge), std::min(cuts, 100), smoothness))
		{
			if (a != b)
				shapes.over.push_back({view.World(a), view.World(b), colors.active, static_cast<float>(2.0 * view.Scale())});
			else if (const auto at = view.See(a); view.InFront(at))
				shapes.flat.push_back(DotAt(at.x, at.y, 7.0 * view.Scale(), colors.active));
		}
	}

	void LoopCutOperation::Draw(const Editor& editor, const ViewState& state, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (!choosing_)
			return SlideOperation::Draw(editor, state, colors, shapes);
		const auto mesh = editor.EditMeshOf();
		if (const auto view = EditedView::Of(editor, state); view && mesh)
			DrawLines(*view, *mesh, edge_, cuts_, smoothness_, colors, shapes);
	}

	std::vector<PropertyRow> LoopCutOperation::Settings(const Editor& editor, Changed changed)
	{
		std::vector<PropertyRow> rows{NumberSetting("Cuts", cuts_, 1, MostCuts, changed), NumberSetting("Smooth", smoothness_, -4.0, 4.0, 0.01, changed)};
		for (auto& row : SlideOperation::Settings(editor, changed))
			rows.push_back(std::move(row));
		return rows;
	}

	void VertexSlideOperation::Prepare(Stage& stage)
	{
		links_ = LinksOn(stage);
		slide_ = VertexSlide::Of(*links_, stage.partsBefore->Vertices());
		if (slide_.Empty())
			return;
		slide_.Pick(towards_);
		base_ = stage.Mesh();
		parts_ = stage.partsBefore;
		active_ = std::min(active_, slide_.vertices.size() - 1);
	}

	void VertexSlideOperation::Aim(const EditedView& view)
	{
		if (!aimed_)
		{
			double best = 1e300;
			for (std::size_t i = 0; i < slide_.vertices.size(); ++i)
			{
				const auto at = view.See(slide_.vertices[i].from);
				if (const double away = std::hypot(at.x - from_.x, at.y - from_.y); view.InFront(at) && away < best)
				{
					best = away;
					active_ = i;
				}
			}
		}
		if (x_ != from_.x || y_ != from_.y)
		{
			const auto from = view.RayAt(from_.x, from_.y), to = view.RayAt(x_, y_);
			// one of these is nothing, by whether it's orthographic
			towards_ = math::Normalized((to.from - from.from) + (math::Normalized(to.along) - math::Normalized(from.along)));
			slide_.Pick(towards_);
		}
		const auto& vertex = slide_.vertices[active_];
		const auto a = view.See(vertex.from), b = view.See(vertex.to[vertex.picked]);
		if (view.InFront(a) && view.InFront(b) && std::hypot(b.x - a.x, b.y - a.y) > 0.3)
			way_ = {b.x - a.x, b.y - a.y};
	}

	double VertexSlideOperation::OnGrid(double factor, const Matrix3x4d& matrix, double grid) const
	{
		if (slide_.Empty() || (!how_.clamp && (factor < 0.0 || factor > 1.0)))
			return factor;
		const auto& vertex = slide_.vertices[active_];
		return PartOnGrid(math::VectorTransform(vertex.from, matrix), math::VectorRotate(vertex.to[vertex.picked] - vertex.from, matrix), std::clamp(factor, 0.0, 1.0), grid);
	}

	void VertexSlideOperation::DrawWays(const EditedView& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		for (std::size_t i = 0; i < std::min<std::size_t>(slide_.vertices.size(), 2000); ++i)
		{
			const auto& vertex = slide_.vertices[i];
			const auto way = (vertex.to[vertex.picked] - vertex.from) * (how_.clamp ? 1.0 : 100.0);
			shapes.over.push_back({view.World(how_.clamp ? vertex.from : vertex.from - way), view.World(vertex.from + way), colors.active, static_cast<float>(view.Scale())});
		}
	}

	void MovedOperation::Do(Stage& stage, bool last)
	{
		const auto mesh = stage.Mesh();
		if (!mesh || !stage.partsBefore)
			return;
		if (mesh != of_)
		{
			of_ = mesh;
			base_.reset();
			auto opened = OpenMesh(stage);
			if (const auto kind = fn_(opened, stage))
				std::tie(base_, parts_) = CloseMesh(opened, *kind, stage.partsBefore.get());
		}
		if (!base_)
			return;
		Stage after(stage.editor, stage.draft, stage.before, parts_, stage.editing);
		after.SetMesh(base_, parts_);
		move_.Do(after, last);
		stage.SetMesh(after.Mesh(), after.PartsAfter());
	}

	void SeparateOperation::Do(Stage& stage, bool)
	{
		const auto links = LinksOn(stage);
		if (!links || !stage.partsBefore)
			return;
		const auto mesh = stage.Mesh();
		// what stays first
		std::vector<Elements> pieces;
		auto each = [&](auto&& ofFace, auto&& ofEdge, auto&& ofVertex) {
			for (const auto f : links->Faces())
				pieces[ofFace(f)].faces.push_back(f);
			for (const auto e : links->Edges())
			{
				if (links->IsWire(e))
					pieces[ofEdge(e)].edges.push_back(e);
			}
			for (const auto v : links->Vertices())
			{
				if (links->VertexEdge(v) == None)
					pieces[ofVertex(v)].vertices.push_back(v);
			}
		};
		if (by_ == By::Selection)
		{
			const auto& parts = *stage.partsBefore;
			pieces.resize(2);
			each([&](Index f) { return parts.faces[f]; }, [&](Index e) { return parts.edges[e]; }, [&](Index v) { return parts.vertices[v]; });
		}
		else if (by_ == By::Material)
		{
			// loose edges stay with the first
			std::map<Index, std::size_t> placeOf;
			for (const auto f : links->Faces())
				placeOf[links->Material(f)] = 0;
			for (auto& [material, place] : placeOf)
				place = std::exchange(pieces, std::vector<Elements>(pieces.size() + 1)).size();
			if (pieces.empty())
				return;
			each([&](Index f) { return placeOf[links->Material(f)]; }, [](Index) { return 0; }, [](Index) { return 0; });
		}
		else
		{
			std::vector<Index> partOf;
			pieces.resize(links->Parts(partOf));
			each([&](Index f) { return partOf[links->LoopVertex(links->FaceLoop(f))]; }, [&](Index e) { return partOf[links->EdgeVertex(e, 0)]; }, [&](Index v) { return partOf[v]; });
		}
		std::erase_if(pieces, [](const Elements& piece) { return piece.faces.empty() && piece.edges.empty() && piece.vertices.empty(); });
		if (pieces.size() < 2)
			return;
		const auto object = stage.draft.Find(stage.editing);
		while (ids_.size() + 1 < pieces.size())
			ids_.push_back(Id::New());
		for (std::size_t i = 1; i < pieces.size(); ++i)
		{
			auto piece = *object;
			piece.id = ids_[i - 1];
			piece.shape = std::make_shared<const MeshData>(Extract(*mesh, pieces[i]));
			stage.draft.Put(std::move(piece));
		}
		auto stays = std::make_shared<const MeshData>(Extract(*mesh, pieces[0]));
		auto parts = std::make_shared<const MeshParts>(MeshParts::Of(*stays, stage.partsBefore->kind, stage.partsBefore->also));
		stage.SetMesh(std::move(stays), std::move(parts));
	}

	TextureSizes SizesIn(const Editor& editor)
	{
		return [&editor](const std::string& material) {
			const auto [width, height] = editor.window.textureSize ? editor.window.textureSize(material) : std::pair(0, 0);
			return width > 0 && height > 0 ? TextureSize{static_cast<double>(width), static_cast<double>(height)} : TextureSize();
		};
	}

	// Commands

	namespace
	{
		/// Where a loop cut would go, while its tool is on
		class LoopCutHover : public Handles
		{
		public:
			void Draw(const Editor& editor, const ViewState& state, const MarkColors& colors, ViewShapes& shapes) const override
			{
				if (edge_ == None || &state != view_ || editor.tool != "tool.loop_cut" || editor.EditedMesh() != mesh_)
					return;
				if (const auto view = EditedView::Of(editor, state))
					LoopCutOperation::DrawLines(*view, *editor.EditMeshOf(), edge_, 1, 0.0, colors, shapes);
			}
			bool Hover(const Editor& editor, const Pointer& at) override
			{
				edge_ = None;
				if (editor.mode != Mode::Edit || editor.tool != "tool.loop_cut")
					return false;
				mesh_ = editor.EditedMesh();
				view_ = at.view;
				edge_ = LoopCutOperation::EdgeUnder(editor, at);
				return edge_ != None;
			}
			OperationPtr Grab(const Editor&, const Pointer&) override { return nullptr; }

		private:
			Index edge_ = None;
			const ViewState* view_ = nullptr;
			MeshPtr mesh_;
		};

		OperationPtr Make(std::string name, MeshEdit::Fn fn, MeshEdit::Rows rows = {})
		{
			return std::make_unique<MeshEdit>(std::move(name), std::move(fn), std::move(rows));
		}
		/// Always changes something
		OperationPtr MakeSure(std::string name, std::function<void(EditMesh&, const MeshParts&, const Stage&)> fn, MeshEdit::Rows rows = {})
		{
			return Make(
				std::move(name),
				[fn = std::move(fn)](EditMesh& mesh, const Stage& stage) {
					fn(mesh, *stage.partsBefore, stage);
					return true;
				},
				std::move(rows));
		}

		OperationPtr Delete(EditMesh::Removal removal)
		{
			return MakeSure("Delete", [removal](EditMesh& mesh, const MeshParts& parts, const Stage&) {
				mesh.Remove({parts.Vertices(), parts.Edges(), parts.Faces()}, removal);
				mesh.SelectNone();
			});
		}

		OperationPtr DissolveVerticesNow()
		{
			return MakeSure("Dissolve Vertices", [](EditMesh& mesh, const MeshParts& parts, const Stage&) {
				DissolveVertices(mesh, parts.Vertices());
				mesh.SelectNone();
			});
		}

		OperationPtr DissolveEdgesNow(std::string name)
		{
			auto vertices = std::make_shared<bool>(true);
			return MakeSure(
				std::move(name),
				[vertices](EditMesh& mesh, const MeshParts& parts, const Stage&) {
					DissolveEdges(mesh, parts.Edges(), *vertices);
					mesh.SelectNone();
				},
				[vertices](const Operation::Changed& changed) { return std::vector{CheckSetting("Vertices", *vertices, changed)}; });
		}

		OperationPtr DissolveFacesNow()
		{
			auto vertices = std::make_shared<bool>(false);
			return MakeSure(
				"Dissolve Faces",
				[vertices](EditMesh& mesh, const MeshParts& parts, const Stage&) {
					const auto joined = mesh.DissolveFaces(parts.Faces(), *vertices);
					mesh.SelectNone();
					for (const auto f : joined)
					{
						if (mesh.HasFace(f))
							SelectWhole(mesh, f);
					}
				},
				[vertices](const Operation::Changed& changed) { return std::vector{CheckSetting("Vertices", *vertices, changed)}; });
		}

		OperationPtr DissolveLimitedNow()
		{
			struct Values
			{
				double degrees = 5.0;
				bool boundaries = false;
				bool materials = true;
				bool uvs = true;
			};
			auto values = std::make_shared<Values>();
			return MakeSure(
				"Limited Dissolve",
				[values](EditMesh& mesh, const MeshParts& parts, const Stage&) {
					DissolveLimited(mesh, parts.Faces(), {values->degrees * std::numbers::pi / 180.0, values->boundaries, values->materials, values->uvs});
				},
				[values](const Operation::Changed& changed) {
					return std::vector{NumberSetting("Max Angle", values->degrees, 0.0, 180.0, 1.0, changed, "\u00b0"), CheckSetting("Boundaries", values->boundaries, changed),
						CheckSetting("Material", values->materials, changed), CheckSetting("UVs", values->uvs, changed)};
				});
		}

		OperationPtr CollapseNow()
		{
			return MakeSure("Collapse", [](EditMesh& mesh, const MeshParts& parts, const Stage&) {
				const auto left = Collapse(mesh, parts.Edges());
				mesh.SelectNone();
				for (const auto v : left)
					mesh.SelectVertex(v, true);
			});
		}

		enum class MergeAt
		{
			Center,
			Cursor,
			First,
			Last,
		};
		OperationPtr MergeNow(MergeAt where)
		{
			return MakeSure("Merge", [where](EditMesh& mesh, const MeshParts& parts, const Stage& stage) {
				const auto vertices = parts.Vertices();
				Vector3d at;
				Index keep = None;
				if (where == MergeAt::Center || (where != MergeAt::Cursor && parts.order.empty()))
				{
					for (const auto v : vertices)
						at += mesh.Position(v) / static_cast<double>(vertices.size());
				}
				else if (where == MergeAt::Cursor)
					at = math::VectorTransform(stage.editor.cursor, InverseOf(stage.draft.Find(stage.editing)->placement));
				else
				{
					keep = where == MergeAt::First ? parts.order.front() : parts.order.back();
					at = mesh.Position(keep);
				}
				const auto left = Merge(mesh, vertices, at, keep);
				mesh.SelectNone();
				if (mesh.HasVertex(left))
					mesh.SelectVertex(left, true);
			});
		}

		OperationPtr SplitNow()
		{
			return Make("Split", [](EditMesh& mesh, const Stage& stage) {
				const auto faces = stage.partsBefore->Faces();
				if (mesh.Detach(faces).empty())
					return false;
				mesh.SelectNone();
				for (const auto f : faces)
					SelectWhole(mesh, f);
				return true;
			});
		}

		OperationPtr ConnectNow()
		{
			return Make("Connect Vertex Path", [](EditMesh& mesh, const Stage& stage) {
				const auto vertices = stage.partsBefore->Vertices();
				auto order = stage.partsBefore->order;
				if (order.size() != vertices.size() && vertices.size() == 2)
					order = vertices;
				Indices made;
				if (order.size() == vertices.size())
				{
					for (std::size_t i = 0; i + 1 < order.size(); ++i)
					{
						auto edges = ConnectInFaces(mesh, std::array{order[i], order[i + 1]});
						if (edges.empty() && mesh.FindEdge(order[i], order[i + 1]) == None)
							edges = ConnectPath(mesh, order[i], order[i + 1]);
						made.insert(made.end(), edges.begin(), edges.end());
					}
				}
				else
					made = ConnectInFaces(mesh, vertices);
				if (made.empty())
					return false;
				for (const auto e : made)
				{
					if (mesh.HasEdge(e))
						SelectWithEnds(mesh, e);
				}
				return true;
			});
		}

		/// Whether all of a mesh of triangles and quads is selected
		bool IsAllOf(const MeshData& mesh, const MeshParts& parts)
		{
			if (parts.Count(PartKind::Edges) != mesh.EdgeCount())
				return false;
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				if (mesh.FaceSize(f) > 4)
					return false;
			}
			return true;
		}

		OperationPtr SubdivideNow()
		{
			auto how = std::make_shared<Subdivision>();
			return MakeSure(
				"Subdivide",
				[how](EditMesh& mesh, const MeshParts& parts, const Stage& stage) {
					auto used = *how;
					// not more than there's room for
					const double faces = static_cast<double>(parts.Count(PartKind::Faces)) + 1.0;
					while (used.cuts > 1 && faces * (used.cuts + 1.0) * (used.cuts + 1.0) > 4.0e6)
						--used.cuts;
					if (used.smoothness == 0.0 && IsAllOf(*stage.Mesh(), parts))
					{
						// much faster for all of it
						mesh = EditMesh::From(*SubdivideAll(*stage.Mesh(), used.cuts));
						mesh.SelectAll();
						return;
					}
					for (const auto f : Subdivide(mesh, parts.Edges(), used).faces)
					{
						if (mesh.FaceSelected(f))
							SelectWhole(mesh, f);
					}
				},
				[how](const Operation::Changed& changed) {
					return std::vector{NumberSetting("Cuts", how->cuts, 1, 100, changed), NumberSetting("Smooth", how->smoothness, -4.0, 4.0, 0.01, changed),
						CheckSetting("N-Gons", how->ngons, changed), ChoiceSetting("Corner", how->corner, {"Inner Vertex", "Path", "Straight Cut", "Fan"}, changed)};
				});
		}

		OperationPtr RotateNow(bool counterclockwise)
		{
			enum class Way
			{
				Clockwise,
				Counterclockwise,
			};
			auto way = std::make_shared<Way>(counterclockwise ? Way::Counterclockwise : Way::Clockwise);
			return Make(
				"Rotate Selected Edge",
				[way](EditMesh& mesh, const Stage& stage) {
					Indices turned;
					for (const auto e : stage.partsBefore->Edges())
					{
						if (const auto to = RotateEdge(mesh, e, *way == Way::Counterclockwise); to != None)
							turned.push_back(to);
					}
					if (turned.empty())
						return false;
					mesh.SelectNone();
					for (const auto e : turned)
					{
						if (!mesh.HasEdge(e))
							continue;
						SelectWithEnds(mesh, e);
						for (const auto f : mesh.EdgeFaces(e))
							mesh.SelectFace(f, true);
					}
					return true;
				},
				[way](const Operation::Changed& changed) { return std::vector{ChoiceSetting("Rotation", *way, {"Clockwise", "Counter Clockwise"}, changed)}; });
		}

		void StartRip(Editor& editor)
		{
			const auto view = EditedView::Of(editor, *editor.pointer.view);
			const auto parts = editor.Parts();
			if (!view || !parts)
				return;
			const Pull pull = [view = *view, x = editor.pointer.x, y = editor.pointer.y](const Vector3d& at) {
				const auto seen = view.See(at);
				return view.InFront(seen) ? std::hypot(seen.x - x, seen.y - y) : 1e9;
			};
			const auto rip = [edges = parts->Edges(), vertices = parts->Vertices(), pull](EditMesh& mesh) { return Rip(mesh, edges, vertices, pull); };
			// nothing to move when it can't
			auto trial = *editor.EditMeshOf();
			if (rip(trial).vertices.empty())
				return;
			editor.Start(std::make_unique<MovedOperation>("Rip", [rip](EditMesh& mesh, const Stage& stage) {
				const auto pulled = rip(mesh);
				mesh.SelectNone();
				for (const auto e : pulled.edges)
					mesh.SelectEdge(e, true);
				for (const auto v : pulled.vertices)
					mesh.SelectVertex(v, true);
				return std::optional(pulled.edges.empty() ? PartKind::Vertices : stage.partsBefore->kind);
			}));
		}

		OperationPtr UnwrapNow()
		{
			struct Values
			{
				double degrees = 66.0;
				double margin = 0.01;
				double scale = 0.25;
				bool fill = false;
			};
			auto values = std::make_shared<Values>();
			return MakeSure(
				"Unwrap",
				[values](EditMesh& mesh, const MeshParts& parts, const Stage& stage) {
					// in the world's units
					const auto& size = stage.draft.Find(stage.editing)->placement.scale;
					const double bigger = std::cbrt(std::abs(size.x * size.y * size.z));
					Unwrap(mesh, parts.Faces(), {values->degrees * std::numbers::pi / 180.0, values->margin, values->fill || !(bigger > 0.0) ? 0.0 : values->scale / bigger}, SizesIn(stage.editor));
				},
				[values](const Operation::Changed& changed) {
					auto rows = std::vector{NumberSetting("Angle Limit", values->degrees, 0.0, 180.0, 1.0, changed, "\u00b0"), NumberSetting("Margin", values->margin, 0.0, 0.2, 0.001, changed)};
					if (!values->fill)
						rows.push_back(NumberSetting("Scale", values->scale, 0.001, 1024.0, 0.01, changed));
					rows.push_back(CheckSetting("To Bounds", values->fill, changed));
					return rows;
				});
		}

		OperationPtr ProjectCubeNow()
		{
			auto size = std::make_shared<double>(128.0);
			return MakeSure(
				"Cube Projection",
				[size](EditMesh& mesh, const MeshParts& parts, const Stage& stage) {
					ProjectCube(mesh, parts.Faces(), MatrixOf(stage.draft.Find(stage.editing)->placement), *size, SizesIn(stage.editor));
				},
				[size](const Operation::Changed& changed) { return std::vector{NumberSetting("Cube Size", *size, 0.001, 1.0e6, 1.0, changed)}; });
		}

		OperationPtr ProjectViewNow(const Editor& editor)
		{
			const auto view = EditedView::Of(editor, *editor.view);
			if (!view)
				return nullptr;
			auto fill = std::make_shared<bool>(false);
			const auto seen = [view = *view](const Vector3d& point) {
				const auto at = view.See(point);
				return Vector3d(at.x, at.y, at.depth);
			};
			return MakeSure(
				"Project from View",
				[fill, seen, width = editor.view->width, height = editor.view->height](EditMesh& mesh, const MeshParts& parts, const Stage& stage) {
					ProjectView(mesh, parts.Faces(), seen, width, height, *fill, SizesIn(stage.editor));
				},
				[fill](const Operation::Changed& changed) { return std::vector{CheckSetting("To Bounds", *fill, changed)}; });
		}

		OperationPtr ResetUvsNow()
		{
			return MakeSure("Reset UVs", [](EditMesh& mesh, const MeshParts& parts, const Stage& stage) { ResetUvs(mesh, parts.Faces(), SizesIn(stage.editor)); });
		}
	}

	Menu DeleteMenu()
	{
		return {{"mesh.delete_vertices", {}, {}}, {"mesh.delete_edges", {}, {}}, {"mesh.delete_faces", {}, {}}, {}, {"mesh.delete_edges_faces", {}, {}}, {"mesh.delete_only_faces", {}, {}}, {},
			{"mesh.dissolve_vertices", {}, {}}, {"mesh.dissolve_edges", {}, {}}, {"mesh.dissolve_faces", {}, {}}, {}, {"mesh.dissolve_limited", {}, {}}, {},
			{"mesh.collapse", {}, {}}, {"mesh.delete_loops", {}, {}}};
	}

	Menu MergeMenu()
	{
		return {{"mesh.merge_first", {}, {}}, {"mesh.merge_last", {}, {}}, {"mesh.merge_center", {}, {}}, {"mesh.merge_cursor", {}, {}}, {"mesh.merge_collapse", {}, {}},
			{"mesh.merge_distance", {}, {}}};
	}

	Menu SeparateMenu() { return {{"mesh.separate_selection", {}, {}}, {"mesh.separate_material", {}, {}}, {"mesh.separate_loose", {}, {}}}; }

	Menu UnwrapMenu() { return {{"uv.unwrap", {}, {}}, {}, {"uv.cube", {}, {}}, {"uv.from_view", {}, {}}, {}, {"uv.reset", {}, {}}}; }

	void UseTool(Editor& editor, const char* id)
	{
		auto command = *editor.commands.Find(id);
		command.run = [&editor, id = command.id] {
			editor.tool = id;
			editor.Tell(Editor::What::Tools);
		};
		editor.commands.Add(std::move(command));
	}

	void AddEdgeCommands(Editor& editor)
	{
		using Can = std::function<bool()>;
		auto add = [&](const char* id, const char* text, const char* keys, Can can, std::function<void()> run) {
			editor.commands.Add({id, text, "Mesh", ParseKeys(keys), {}, std::move(run), std::move(can)});
		};
		auto start = [&](const char* id, const char* text, const char* keys, Can can, std::function<OperationPtr()> make) {
			add(id, text, keys, std::move(can), [&editor, make = std::move(make)] { editor.Start(make()); });
		};
		auto has = [&editor](PartKind kind, std::size_t least = 1) -> Can {
			return [&editor, kind, least] {
				const auto parts = editor.mode == Mode::Edit ? editor.Parts() : nullptr;
				return parts && parts->Count(kind) >= least;
			};
		};
		const Can edit = [&editor] { return editor.mode == Mode::Edit && editor.EditedMesh(); };
		const auto vertices = has(PartKind::Vertices), two = has(PartKind::Vertices, 2), edges = has(PartKind::Edges), faces = has(PartKind::Faces);
		const Can slides = [&editor, edges] { return edges() && EdgeSlideOperation::Can(editor); };
		auto byMouse = [&editor](Can can) -> Can { return [&editor, can = std::move(can)] { return editor.pointer.view && editor.view && can(); }; };
		auto popup = [&](const char* id, const char* text, const char* keys, Can can, Menu (*menu)()) {
			add(id, text, keys, [&editor, can = std::move(can)] { return editor.window.popup && can(); }, [&editor, menu] { editor.window.popup(menu()); });
		};

		start("mesh.loop_cut", "Loop Cut and Slide", "Ctrl R", byMouse(edit), [] { return std::make_unique<LoopCutOperation>(); });
		start("mesh.edge_slide", "Slide Edges", "", byMouse(slides), [] { return std::make_unique<EdgeSlideOperation>(); });
		start("mesh.vertex_slide", "Slide Vertices", "Shift V", byMouse(vertices), [] { return std::make_unique<VertexSlideOperation>(); });
		start("mesh.connect", "Connect Vertex Path", "J", two, ConnectNow);
		start("mesh.subdivide", "Subdivide", "", edges, SubdivideNow);
		start("mesh.rotate_edge", "Rotate Edge CW", "", edges, [] { return RotateNow(false); });
		start("mesh.rotate_edge_back", "Rotate Edge CCW", "", edges, [] { return RotateNow(true); });
		add("mesh.rip", "Rip", "V", byMouse([&editor, vertices] { return vertices() && editor.Parts()->Count(PartKind::Faces) == 0; }), [&editor] { StartRip(editor); });
		start("mesh.split", "Split", "Y", faces, SplitNow);

		popup("mesh.delete", "Delete", "X, Delete", vertices, DeleteMenu);
		start("mesh.delete_vertices", "Vertices", "", vertices, [] { return Delete(EditMesh::Removal::Vertices); });
		start("mesh.delete_edges", "Edges", "", edges, [] { return Delete(EditMesh::Removal::Edges); });
		start("mesh.delete_faces", "Faces", "", faces, [] { return Delete(EditMesh::Removal::Faces); });
		start("mesh.delete_edges_faces", "Only Edges & Faces", "", edges, [] { return Delete(EditMesh::Removal::OnlyEdgesAndFaces); });
		start("mesh.delete_only_faces", "Only Faces", "", faces, [] { return Delete(EditMesh::Removal::OnlyFaces); });
		start("mesh.dissolve_vertices", "Dissolve Vertices", "", vertices, DissolveVerticesNow);
		start("mesh.dissolve_edges", "Dissolve Edges", "", edges, [] { return DissolveEdgesNow("Dissolve Edges"); });
		start("mesh.dissolve_faces", "Dissolve Faces", "", faces, DissolveFacesNow);
		start("mesh.dissolve_limited", "Limited Dissolve", "", faces, DissolveLimitedNow);
		start("mesh.dissolve", "Dissolve Selection", "Ctrl Delete", vertices, [&editor] {
			const auto kind = editor.Parts()->kind;
			return kind == PartKind::Vertices ? DissolveVerticesNow() : kind == PartKind::Edges ? DissolveEdgesNow("Dissolve Edges") : DissolveFacesNow();
		});
		start("mesh.collapse", "Collapse Edges & Faces", "", edges, CollapseNow);
		start("mesh.delete_loops", "Edge Loops", "", edges, [] { return DissolveEdgesNow("Delete Edge Loop"); });

		const Can ordered = [&editor, two] { return two() && editor.Parts()->kind == PartKind::Vertices && !editor.Parts()->order.empty(); };
		popup("mesh.merge", "Merge", "M", two, MergeMenu);
		start("mesh.merge_center", "At Center", "", two, [] { return MergeNow(MergeAt::Center); });
		start("mesh.merge_cursor", "At Cursor", "", two, [] { return MergeNow(MergeAt::Cursor); });
		start("mesh.merge_collapse", "Collapse", "", edges, CollapseNow);
		start("mesh.merge_first", "At First", "", ordered, [] { return MergeNow(MergeAt::First); });
		start("mesh.merge_last", "At Last", "", ordered, [] { return MergeNow(MergeAt::Last); });

		popup("mesh.separate", "Separate", "P", edit, SeparateMenu);
		start("mesh.separate_selection", "Selection", "", vertices, [] { return std::make_unique<SeparateOperation>(SeparateOperation::By::Selection); });
		start("mesh.separate_material", "By Material", "", edit, [] { return std::make_unique<SeparateOperation>(SeparateOperation::By::Material); });
		start("mesh.separate_loose", "By Loose Parts", "", edit, [] { return std::make_unique<SeparateOperation>(SeparateOperation::By::LooseParts); });

		popup("uv.menu", "UV Mapping", "U", faces, UnwrapMenu);
		start("uv.unwrap", "Unwrap", "", faces, UnwrapNow);
		start("uv.cube", "Cube Projection", "", faces, ProjectCubeNow);
		start("uv.from_view", "Project from View", "", [&editor, faces] { return editor.view && faces(); }, [&editor] { return ProjectViewNow(editor); });
		start("uv.reset", "Reset UVs", "", faces, ResetUvsNow);

		// G again while moving slides, and back
		editor.another = [&editor](const Operation& running, const Key& key) -> OperationPtr {
			if (!Plain(key, "G") || editor.mode != Mode::Edit)
				return nullptr;
			if (dynamic_cast<const SlideOperation*>(&running) && !dynamic_cast<const LoopCutOperation*>(&running))
			{
				auto move = std::make_unique<TransformOperation>(TransformOperation::Way::Move);
				move->Use(editor.proportional);
				return move;
			}
			if (running.Name() != "Move")
				return nullptr;
			if (EdgeSlideOperation::Can(editor))
				return std::make_unique<EdgeSlideOperation>();
			return std::make_unique<VertexSlideOperation>();
		};

		UseTool(editor, "tool.loop_cut");
		editor.handles.push_back(std::make_unique<LoopCutHover>());
		editor.toolDrags["tool.loop_cut"] = [edit](const Pointer&) -> OperationPtr { return edit() ? std::make_unique<LoopCutOperation>() : nullptr; };
		editor.toolClicks["tool.loop_cut"] = [&editor, edit](const Pointer& at) {
			if (!edit())
				return false;
			if (const auto edge = LoopCutOperation::EdgeUnder(editor, at); edge != None)
				editor.Start(std::make_unique<LoopCutOperation>(edge));
			return true;
		};
		UseTool(editor, "tool.edge_slide");
		editor.toolDrags["tool.edge_slide"] = [slides](const Pointer&) -> OperationPtr { return slides() ? std::make_unique<EdgeSlideOperation>() : nullptr; };
	}
}

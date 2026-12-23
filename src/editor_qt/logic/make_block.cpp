#include "editor_qt/logic/make_block.h"

#include "editor/bounds.h"
#include "editor/mesh_surface.h"
#include "editor_qt/logic/make_meshes.h"
#include "editor_qt/logic/make_view.h"
#include "editor_qt/logic/numbers.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		std::string AxisName(std::size_t axis, bool back = false)
		{
			return std::string(back ? "-" : "") + "XYZ"[axis];
		}

		/// Which way a wedge or stairs rise
		std::string DirectionOf(const ShapeSettings& settings)
		{
			return AxisName(settings.axis == 0 ? 1 : 0, settings.back);
		}

		bool Rises(ShapeKind kind)
		{
			return kind == ShapeKind::Wedge || kind == ShapeKind::Stairs;
		}
	}

	std::vector<Property> SettingsOf(ShapeKind kind, const ShapeSettings& settings, std::function<void(const ShapeSettings&, bool)> set)
	{
		std::vector<Property> rows;
		const auto add = [&](const char* name, double value, double step, double low, double high, auto put, const char* unit = "") {
			rows.push_back(NumberSetting(name, value, step, low, high, [settings, set, put](double to, bool again) {
				auto changed = settings;
				put(changed, to);
				set(changed, again);
			}));
			rows.back().unit = unit;
		};
		const auto sides = [&](const char* name, int ShapeSettings::*which) {
			add(name, settings.*which, 1.0, 3.0, ShapeSettings::MostSides, [which](ShapeSettings& changed, double to) { changed.*which = static_cast<int>(std::round(to)); });
			rows.back().wholeSteps = true;
			rows.back().decimals = 0;
		};
		constexpr double least = 1.0 / 64.0;
		const bool bends = kind == ShapeKind::Arch || kind == ShapeKind::Torus;
		if (bends)
			add("Wall Width", settings.wallWidth, 1.0, least, FarthestPlace, [](ShapeSettings& changed, double to) { changed.wallWidth = to; });
		if (bends || kind == ShapeKind::Cylinder || kind == ShapeKind::Spike || kind == ShapeKind::Sphere)
			sides("Sides", &ShapeSettings::sides);
		if (kind == ShapeKind::Torus)
			sides("Section Sides", &ShapeSettings::sectionSides);
		if (bends)
		{
			add("Arc", settings.arc, 5.0, 1.0, 360.0, [](ShapeSettings& changed, double to) { changed.arc = to; }, "\u00b0");
			add("Start Angle", settings.startAngle, 5.0, -360.0, 360.0, [](ShapeSettings& changed, double to) { changed.startAngle = to; }, "\u00b0");
			add("Add Height", settings.addHeight, 1.0, -FarthestPlace, FarthestPlace, [](ShapeSettings& changed, double to) { changed.addHeight = to; });
		}
		if (kind == ShapeKind::Stairs)
			add("Step Height", settings.stepHeight, 1.0, least, FarthestPlace, [](ShapeSettings& changed, double to) { changed.stepHeight = to; });
		return rows;
	}

	void AddShapeOperation::Do(Stage& stage, bool)
	{
		const auto middle = box_.Centre();
		if (stage.partsBefore)
		{
			const auto mesh = stage.Mesh();
			if (!mesh)
				return;
			auto added = MakeShape(kind_, box_, settings_, material_, middle);
			Transform(added, math::ConcatTransforms(InverseOf(stage.draft.Find(stage.editing)->placement), MatrixOf(Placement{middle, {}, {1.0, 1.0, 1.0}})));
			AppendSelected(stage, *mesh, added);
			return;
		}
		Object object;
		object.id = id_;
		object.name = NameOf(kind_);
		object.placement.origin = middle;
		if (const auto& active = stage.draft.Find(stage.before.Active()); active && IsFolder(*active))
			object.folder = active->id;
		object.shape = std::make_shared<const hammermesh::MeshData>(MakeShape(kind_, box_, settings_, material_, middle));
		stage.draft.Put(std::move(object));
		Selection selection;
		selection.Only(id_);
		stage.SetSelection(std::move(selection));
	}

	std::vector<PropertyRow> AddShapeOperation::Settings(const Editor& editor, Changed changed)
	{
		std::vector<PropertyRow> rows;
		for (auto& property : SettingsOf(kind_, settings_, [this, changed](const ShapeSettings& to, bool again) {
				 settings_ = to;
				 changed(again);
			 }))
		{
			auto label = std::exchange(property.name, {});
			rows.push_back(SettingRow(std::move(label), std::move(property)));
		}
		const double step = editor.snap ? editor.grid : 1.0;
		const auto vector = [&](const char* label, const Vector3d& value, double low, auto put) {
			auto row = VectorSetting(label, value, step, editor.snap, low, [put, changed](const Vector3d& to, bool again) {
				put(to);
				changed(again);
			});
			// as Move's box has them
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				auto& field = row.fields[axis];
				auto name = std::exchange(field.name, {});
				rows.push_back(SettingRow(axis == 0 ? label + (" " + name) : std::move(name), std::move(field)));
			}
		};
		constexpr double least = 1.0 / 1024.0;
		vector("Size", box_.Size(), least, [this](const Vector3d& to) {
			// stands where it stood
			const auto middle = box_.Centre();
			box_ = {{middle.x - to.x / 2.0, middle.y - to.y / 2.0, box_.low.z}, {middle.x + to.x / 2.0, middle.y + to.y / 2.0, box_.low.z + to.z}};
		});
		if (kind_ == ShapeKind::Plane)
			rows.pop_back();
		vector("Location", box_.Centre(), -FarthestPlace, [this](const Vector3d& to) {
			const auto by = to - box_.Centre();
			box_ = {box_.low + by, box_.high + by};
		});
		if (Rises(kind_))
		{
			rows.push_back(SettingRow("Direction", ChoiceSetting({{"X", "X"}, {"-X", "-X"}, {"Y", "Y"}, {"-Y", "-Y"}}, DirectionOf(settings_), [this, changed](const std::string& to) {
				settings_.axis = to.back() == 'X' ? 1 : 0;
				settings_.back = to.front() == '-';
				changed(false);
			})));
		}
		else if (kind_ != ShapeKind::Plane && kind_ != ShapeKind::Box)
		{
			rows.push_back(SettingRow("Axis", ChoiceSetting({{"X", "X"}, {"Y", "Y"}, {"Z", "Z"}}, AxisName(static_cast<std::size_t>(settings_.axis)), [this, changed](const std::string& to) {
				settings_.axis = to.front() - 'X';
				changed(false);
			})));
		}
		return rows;
	}

	OperationPtr AddShapeAt(const Editor& editor, ShapeKind kind)
	{
		if (!editor.view)
			return nullptr;
		Vector3d size{64.0, 64.0, 64.0};
		if (kind == ShapeKind::Plane)
			size = {128.0, 128.0, 0.0};
		else if (kind == ShapeKind::Arch)
			size = {128.0, 32.0, 96.0};
		else if (kind == ShapeKind::Torus)
			size = {128.0, 128.0, 32.0};
		else if (kind == ShapeKind::Stairs)
			size = {128.0, 64.0, 64.0};
		Pointer middle;
		middle.view = editor.view;
		const auto spot = SpotAt(editor, middle);
		const auto through = MainAxis(spot.normal);
		Box box;
		const bool snaps = editor.snap;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			// beside a wall or on the floor, else in the middle of it
			const bool stands = !SideAxesOf(editor.view->camera) && axis == through;
			box.low[axis] = stands ? spot.point[axis] - (spot.normal[axis] < 0.0 ? size[axis] : 0.0) : spot.point[axis] - size[axis] / 2.0;
			if (snaps && !stands)
				box.low[axis] = Snapped(box.low[axis], editor.grid);
			box.high[axis] = box.low[axis] + size[axis];
		}
		return std::make_unique<AddShapeOperation>(kind, box, ShapeSettings::Of(kind), editor.Material());
	}

	/// Changes only the tool's box, and puts it back when it isn't done
	class BlockTool::Drag : public Operation
	{
	public:
		enum class What
		{
			New,
			Move,
			Size,
		};

		Drag(BlockTool& tool, What what, const std::array<int, 3>& sides = {}) : tool_(tool), what_(what), sides_(sides), before_(tool.box_), drawnBefore_(tool.drawn_), lastBefore_(tool.last_) {}
		~Drag() override
		{
			if (done_)
				return;
			tool_.box_ = before_;
			tool_.drawn_ = drawnBefore_;
			tool_.last_ = lastBefore_;
		}

		std::string Name() const override { return NameOf(tool_.kind_); }
		void Do(Stage&, bool last) override
		{
			done_ = done_ || last;
			if (last && tool_.box_)
				tool_.last_ = *tool_.box_;
		}

		bool Begin(const Editor& editor, const Pointer& at, bool drag) override
		{
			if (!at.view || !drag)
				return false;
			from_ = at;
			if (what_ == What::New)
				BeginNew(editor);
			else if (what_ == What::Move && !SideAxesOf(at.view->camera))
			{
				// along the side it was taken at
				const auto ray = at.view->camera.RayAt(at.x, at.y, at.view->height);
				double enter = 0.0, leave = 0.0;
				Cross(*before_, ray, enter, leave);
				start_ = ray.At(enter);
				double nearest = Box::Infinity;
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					const double off = std::min(std::abs(start_[axis] - before_->low[axis]), std::abs(start_[axis] - before_->high[axis]));
					if (off < nearest)
					{
						nearest = off;
						through_ = axis;
					}
				}
			}
			return true;
		}

		Step On(const Editor& editor, const OperationInput& input) override
		{
			const auto step = DragStep(input);
			if (step != Step::Goes)
				return step;
			if (what_ == What::New)
				Stretch(editor, input.at);
			else
				Change(editor, input.at);
			return step;
		}

		std::string Status(const Editor&) const override { return tool_.box_ ? SizeText(tool_.box_->Size()) : std::string(); }
		void Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const override { tool_.Draw(editor, view, colors, shapes); }

	private:
		void BeginNew(const Editor& editor)
		{
			const auto side = SideAxesOf(from_.view->camera);
			// as deep as the last box, or what's selected
			depth_ = before_ ? *before_ : tool_.last_;
			if (!before_)
			{
				if (const auto selected = editor.SelectedBounds(); selected.Finite() && (!side || selected.Size()[side->through] > 0.0))
					depth_ = selected;
			}
			const auto spot = SpotAt(editor, from_, depth_.low);
			start_ = spot.point;
			normal_ = spot.normal;
			through_ = side ? side->through : MainAxis(normal_);
			side_ = side.has_value();
			tool_.drawn_ = {};
			tool_.drawn_.through = through_;
			tool_.drawn_.side = side_;
			if (side_)
				return;
			tool_.drawn_.down = normal_[through_] < 0.0;
			if (Snaps(editor, from_) && std::abs(normal_[through_]) < 0.99999)
				start_[through_] = Snapped(start_[through_], editor.grid);
			// what's selected can be any height
			const double height = (before_ ? *before_ : tool_.last_).Size()[through_];
			depth_.low[through_] = tool_.drawn_.down ? start_[through_] - height : start_[through_];
			depth_.high[through_] = tool_.drawn_.down ? start_[through_] : start_[through_] + height;
		}

		void Stretch(const Editor& editor, const Pointer& at)
		{
			Vector3d to;
			if (side_)
				to = SpotAt(editor, at, depth_.low).point;
			else
			{
				Vector3d up;
				up[through_] = 1.0;
				const auto on = OnPlane(at, start_, up);
				if (!on)
					return;
				to = *on;
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					if (axis != through_ && Snaps(editor, at))
						to[axis] = Snapped(to[axis], editor.grid);
				}
			}
			Box box;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				const bool through = axis == through_;
				box.low[axis] = through ? depth_.low[axis] : std::min(start_[axis], to[axis]);
				box.high[axis] = through ? depth_.high[axis] : std::max(start_[axis], to[axis]);
				tool_.drawn_.back[axis] = !through && to[axis] < start_[axis];
				// nothing yet
				if (!(box.high[axis] > box.low[axis]))
				{
					tool_.box_ = before_;
					return;
				}
			}
			const auto size = box.Size();
			tool_.drawn_.narrow = size.x < size.y ? 0 : 1;
			tool_.box_ = box;
		}

		void Change(const Editor& editor, const Pointer& at)
		{
			auto box = *before_;
			const bool snaps = Snaps(editor, at);
			if (what_ == What::Move)
			{
				Vector3d by;
				if (const auto side = SideAxesOf(from_.view->camera))
				{
					const auto &camera = from_.view->camera;
					by = camera.RayAt(at.x, at.y, at.view->height).from - camera.RayAt(from_.x, from_.y, at.view->height).from;
					by[side->through] = 0.0;
				}
				else
				{
					Vector3d up;
					up[through_] = 1.0;
					const auto on = OnPlane(at, start_, up);
					if (!on)
						return;
					by = *on - start_;
					by[through_] = 0.0;
				}
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					if (std::abs(by[axis]) < 1.0e-6)
						continue;
					const double to = snaps ? Snapped(box.low[axis] + by[axis], editor.grid) : box.low[axis] + by[axis];
					box.high[axis] = to + (box.high[axis] - box.low[axis]);
					box.low[axis] = to;
				}
			}
			else
			{
				const auto middle = box.Centre();
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					if (!sides_[axis])
						continue;
					Vector3d along;
					along[axis] = 1.0;
					auto point = middle;
					point[axis] = sides_[axis] > 0 ? box.high[axis] : box.low[axis];
					double to = point[axis] + AlongAxis(from_, at, point, along);
					if (snaps)
						to = Snapped(to, editor.grid);
					const double other = sides_[axis] > 0 ? box.low[axis] : box.high[axis];
					// past the other side it turns round
					if (to == other)
						to += (sides_[axis] > 0 ? 1.0 : -1.0) * (snaps ? editor.grid : 1.0 / 64.0);
					box.low[axis] = std::clamp(std::min(to, other), -FarthestPlace, FarthestPlace);
					box.high[axis] = std::clamp(std::max(to, other), -FarthestPlace, FarthestPlace);
				}
			}
			tool_.box_ = box;
		}

		BlockTool& tool_;
		What what_;
		std::array<int, 3> sides_{};
		std::optional<Box> before_;
		HowDrawn drawnBefore_;
		Box lastBefore_;
		Pointer from_;
		Box depth_;
		Vector3d start_;
		Vector3d normal_;
		std::size_t through_ = 2;
		bool side_ = false;
		bool done_ = false;
	};

	BlockTool::BlockTool(Editor& editor) : editor_(editor)
	{
		for (int i = 0; i < ShapeKinds; ++i)
			settings_[static_cast<std::size_t>(i)] = ShapeSettings::Of(static_cast<ShapeKind>(i));
		editor.Watch([this](Editor::What what) {
			if (what == Editor::What::Map || (what == Editor::What::Tools && editor_.tool != Name))
				box_.reset();
		});
	}

	ShapeSettings BlockTool::Now() const
	{
		auto settings = settings_[static_cast<std::size_t>(kind_)];
		const auto through = static_cast<int>(drawn_.through), narrow = static_cast<int>(drawn_.narrow);
		const bool stands = !drawn_.side || through == 2;
		if (Rises(kind_))
		{
			// a wedge has its own shape in the view it's drawn in, stairs go up
			settings.axis = kind_ == ShapeKind::Wedge && drawn_.side ? through : stands ? narrow : through;
			settings.back = drawn_.back[settings.axis == 0 ? 1 : 0];
		}
		else if (kind_ == ShapeKind::Arch)
			settings.axis = drawn_.side ? through : narrow;
		else
		{
			settings.axis = through;
			settings.back = drawn_.down;
		}
		return settings;
	}

	void BlockTool::Show()
	{
		editor_.Tell(Editor::What::Tools);
		editor_.Tell(Editor::What::View);
	}

	void BlockTool::SetKind(ShapeKind kind)
	{
		kind_ = kind;
		Show();
	}

	void BlockTool::PutAway()
	{
		box_.reset();
		Show();
	}

	void BlockTool::Make()
	{
		if (!box_)
			return;
		last_ = *box_;
		auto operation = std::make_unique<AddShapeOperation>(kind_, *box_, Now(), editor_.Material());
		box_.reset();
		editor_.Start(std::move(operation));
	}

	OperationPtr BlockTool::Start(const Editor&, const Pointer&)
	{
		return std::make_unique<Drag>(*this, Drag::What::New);
	}

	std::vector<BlockTool::Handle> BlockTool::HandlesIn(const ViewState& view) const
	{
		std::vector<Handle> handles;
		if (!box_)
			return handles;
		ViewShapes none;
		const Sketch sketch(view, none);
		const auto middle = box_->Centre();
		if (const auto side = SideAxesOf(view.camera))
		{
			auto low = *sketch.At(box_->low), high = *sketch.At(box_->high);
			const bool acrossTurned = high.x < low.x, upTurned = high.y > low.y;
			if (acrossTurned)
				std::swap(low.x, high.x);
			if (upTurned)
				std::swap(low.y, high.y);
			constexpr double off = 9.0, room = 3.0 * Sketch::HandleSize;
			const double x[] = {low.x - off, (low.x + high.x) / 2.0, high.x + off}, y[] = {low.y + off, (low.y + high.y) / 2.0, high.y - off};
			for (int across = -1; across <= 1; ++across)
			{
				for (int up = -1; up <= 1; ++up)
				{
					if ((!across && !up) || (!across && high.x - low.x < room) || (!up && low.y - high.y < room))
						continue;
					Handle handle;
					handle.sides[side->across] = acrossTurned ? -across : across;
					handle.sides[side->up] = upTurned ? -up : up;
					handle.at = {x[across + 1], y[up + 1]};
					handles.push_back(handle);
				}
			}
			return handles;
		}
		const auto eye = view.camera.Position(), forward = view.camera.Forward();
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			for (const int way : {-1, 1})
			{
				auto point = middle;
				point[axis] = way > 0 ? box_->high[axis] : box_->low[axis];
				const auto at = sketch.At(point);
				if (!at)
					continue;
				Handle handle;
				handle.sides[axis] = way;
				handle.at = *at;
				handle.behind = (view.camera.orthographic ? forward : point - eye)[axis] * way >= 0.0;
				handles.push_back(handle);
			}
		}
		std::ranges::stable_partition(handles, &Handle::behind);
		return handles;
	}

	std::optional<std::array<int, 3>> BlockTool::At(const Pointer& at) const
	{
		const auto handles = HandlesIn(*at.view);
		for (auto handle = handles.rbegin(); handle != handles.rend(); ++handle)
		{
			if (Sketch::Over(at, handle->at))
				return handle->sides;
		}
		return std::nullopt;
	}

	void BlockTool::Draw(const Editor& editor, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (!box_ || editor.tool != Name)
			return;
		Sketch sketch(view, shapes);
		const auto settings = Now();
		if (!preview_ || preview_->kind != kind_ || !(preview_->box == *box_) || !(preview_->settings == settings))
			preview_ = Preview{kind_, *box_, settings, MakeShape(kind_, *box_, settings, {}, {})};
		const auto& mesh = preview_->mesh;
		const auto place = [&](std::uint32_t vertex) {
			const auto& at = mesh.positions[vertex];
			return Vector3d{at.x, at.y, at.z};
		};
		const auto side = SideAxesOf(view.camera);
		const auto eye = view.camera.Position(), forward = view.camera.Forward();
		std::vector<std::uint8_t> seen(mesh.EdgeCount());
		std::vector<Vector3d> corners;
		for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
		{
			corners.clear();
			const auto first = mesh.FaceStart(face);
			for (auto corner = first; corner < first + mesh.FaceSize(face); ++corner)
				corners.push_back(place(mesh.cornerVerts[corner]));
			if (Dot(FaceNormal(mesh, face), view.camera.orthographic ? forward : corners.front() - eye) >= 0.0)
				continue;
			sketch.Fill(corners, WithAlpha(colors.selected, 0x38));
			for (auto corner = first; corner < first + mesh.FaceSize(face); ++corner)
				seen[mesh.cornerEdges[corner]] = 1;
		}
		for (std::uint32_t edge = 0; edge < mesh.EdgeCount(); ++edge)
		{
			// those behind it only faintly, and not from a side
			if (seen[edge] || !side)
				sketch.Line(place(mesh.edges[edge].a), place(mesh.edges[edge].b), seen[edge] ? colors.selected : WithAlpha(colors.selected, 0x60), seen[edge] ? 1.5f : 1.0f);
		}
		if (kind_ != ShapeKind::Box)
		{
			for (const auto& [a, b] : BoxEdges)
				sketch.Line(box_->Corner(a), box_->Corner(b), colors.selected, 1.5f, true);
		}
		for (const auto& handle : HandlesIn(view))
		{
			const bool hot = hot_ == handle.sides;
			sketch.Square(handle.at, handle.behind ? WithAlpha(colors.selected, 0x70) : colors.selected, hot ? colors.selected : handle.behind ? WithAlpha(HandleFill, 0x70) : HandleFill);
		}

		const auto size = box_->Size();
		if (side)
		{
			const auto low = *sketch.At(box_->low), high = *sketch.At(box_->high);
			sketch.Tag(Sketch::Point{(low.x + high.x) / 2.0, std::max(low.y, high.y) + 28.0}, NumberText(size[side->across], 3));
			sketch.Tag(Sketch::Point{std::max(low.x, high.x) + 34.0, (low.y + high.y) / 2.0}, NumberText(size[side->up], 3));
			return;
		}
		const auto middle = sketch.At(box_->Centre());
		if (!middle)
			return;
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			// beside the edge that's farthest out, the lower one
			std::optional<Sketch::Point> best;
			double farthest = -1.0;
			for (const auto& [a, b] : BoxEdges)
			{
				if ((a ^ b) != 1 << axis)
					continue;
				const auto at = sketch.At((box_->Corner(a) + box_->Corner(b)) * 0.5);
				if (!at)
					continue;
				const double off = axis == 2 ? middle->x - at->x : (at->y - middle->y) * 4.0 + std::abs(at->x - middle->x);
				if (!best || off > farthest)
				{
					best = at;
					farthest = off;
				}
			}
			if (!best)
				continue;
			const double x = best->x - middle->x, y = best->y - middle->y, length = std::max(std::hypot(x, y), 1.0);
			sketch.Tag(Sketch::Point{best->x + x / length * 24.0, best->y + y / length * 18.0}, NumberText(size[axis], 3));
		}
	}

	bool BlockTool::Hover(const Editor& editor, const Pointer& at)
	{
		hot_ = editor.tool == Name && box_ && at.view ? At(at) : std::nullopt;
		return hot_.has_value();
	}

	OperationPtr BlockTool::Grab(const Editor& editor, const Pointer& at)
	{
		if (editor.tool != Name || !box_ || !at.view)
			return nullptr;
		if (const auto sides = At(at))
		{
			hot_ = sides;
			return std::make_unique<Drag>(*this, Drag::What::Size, *sides);
		}
		double enter = 0.0, leave = 0.0;
		const auto ray = at.view->camera.RayAt(at.x, at.y, at.view->height);
		return Cross(*box_, ray, enter, leave) ? std::make_unique<Drag>(*this, Drag::What::Move) : nullptr;
	}

	PropertyPanels BlockTool::Panels()
	{
		PropertyRow list;
		list.form = PropertyRow::Form::List;
		for (int i = 1; i < ShapeKinds; ++i)
		{
			list.lines.push_back({NameOf(static_cast<ShapeKind>(i))});
			list.icons.push_back(IconOf(static_cast<ShapeKind>(i)));
		}
		list.picked = static_cast<int>(kind_) - 1;
		list.pick = [this](int line) { SetKind(static_cast<ShapeKind>(line + 1)); };
		PropertyPanels panels;
		panels.push_back({"Shape", {std::move(list)}, true, nullptr, nullptr});
		auto fields = SettingsOf(kind_, settings_[static_cast<std::size_t>(kind_)], [this](const ShapeSettings& to, bool) {
			settings_[static_cast<std::size_t>(kind_)] = to;
			Show();
		});
		if (!fields.empty())
		{
			PropertyRow row;
			row.form = PropertyRow::Form::Stack;
			row.fields = std::move(fields);
			panels.push_back({NameOf(kind_), {std::move(row)}, true, nullptr, nullptr});
		}
		return panels;
	}
}

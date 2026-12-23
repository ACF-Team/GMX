#include "editor_qt/logic/face_operations.h"

#include "editor/bounds.h"
#include "editor/mesh_fill.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/mesh_tool.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/view_picture.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		using Changed = Operation::Changed;

		PropertyRow Row(const char* label, Property property)
		{
			PropertyRow row;
			row.label = label;
			row.fields.push_back(std::move(property));
			return row;
		}

		struct Range
		{
			double min = -1.0e7;
			double max = 1.0e7;
			double step = 1.0;
			int decimals = 4;
			const char* unit = "";
		};
		template <class T>
		PropertyRow NumberRow(const char* label, T& number, const Range& range, const Changed& changed)
		{
			Property property;
			property.kind = Property::Kind::Number;
			property.value = static_cast<double>(number);
			property.min = range.min;
			property.max = range.max;
			property.step = range.step;
			property.decimals = std::is_integral_v<T> ? 0 : range.decimals;
			property.wholeSteps = std::is_integral_v<T>;
			property.unit = range.unit;
			property.atRight = true;
			property.set = [&number, changed](const Value& to, bool again) {
				number = static_cast<T>(std::is_integral_v<T> ? std::round(std::get<double>(to)) : std::get<double>(to));
				changed(again);
			};
			return Row(label, std::move(property));
		}

		/// From 0 to 1
		PropertyRow SliderRow(const char* label, double& number, const Changed& changed)
		{
			auto row = NumberRow(label, number, Range{0.0, 1.0, 0.05}, changed);
			row.fields[0].slider = 1.0;
			return row;
		}

		PropertyRow CheckRow(const char* label, bool& on, const Changed& changed)
		{
			Property property;
			property.kind = Property::Kind::Check;
			property.value = on;
			property.set = [&on, changed](const Value& to, bool) {
				on = std::get<bool>(to);
				changed(false);
			};
			return Row(label, std::move(property));
		}

		/// texts in the order of the enum
		template <class T>
		PropertyRow ChoiceRow(const char* label, T& choice, std::initializer_list<const char*> texts, const Changed& changed)
		{
			Property property;
			property.kind = Property::Kind::Choice;
			for (const auto* text : texts)
				property.choices.push_back({std::to_string(property.choices.size()), text});
			property.value = std::to_string(static_cast<int>(choice));
			property.set = [&choice, changed](const Value& to, bool) {
				choice = static_cast<T>(std::stoi(std::get<std::string>(to)));
				changed(false);
			};
			return Row(label, std::move(property));
		}

		Range Distances(const Editor& editor, double min) { return {min, 1.0e7, editor.snap ? editor.grid : 1.0}; }

		bool HasParts(const Editor& editor) { return editor.mode == Mode::Edit && editor.Parts() && !editor.Parts()->Empty(); }

		/// The average front of the selected faces, in the world. 0 0 0 for none
		Vector3d FrontOf(const Editor& editor)
		{
			const auto mesh = editor.EditMeshOf();
			const auto parts = editor.Parts();
			Vector3d sum;
			for (const auto f : parts->Faces())
				sum += mesh->FaceNormal(f) * mesh->FaceArea(f);
			if (Length(sum) < 1.0e-9)
				return {};
			// a normal goes the other way than the axes scale
			auto placement = editor.Shown(editor.Editing())->placement;
			auto& scale = placement.scale;
			const double sign = scale.x * scale.y * scale.z < 0.0 ? -1.0 : 1.0;
			for (std::size_t i = 0; i < 3; ++i)
				scale[i] = 1.0 / (std::abs(scale[i]) > 1.0e-9 ? scale[i] : 1.0e-9);
			placement.origin = {};
			return Normalized(VectorRotate(sum, MatrixOf(placement))) * sign;
		}

		/// Units of the world to one of the mesh
		double ScaleOf(const Editor& editor)
		{
			const auto& scale = editor.Shown(editor.Editing())->placement.scale;
			const double size = std::cbrt(std::abs(scale.x * scale.y * scale.z));
			return size > 1.0e-9 ? size : 1.0;
		}

		bool Finishes(const Key& key) { return key.name == "Enter" || key.name == "Space" || key.name == "Numpad Enter"; }

		/// What a click or a key for all of them does. None for others
		std::optional<Operation::Step> CommonStep(const OperationInput& input, bool drag)
		{
			using Kind = OperationInput::Kind;
			using Button = OperationInput::Button;
			using Step = Operation::Step;
			if (input.kind == Kind::Press)
				return input.button == Button::Right ? Step::Cancelled : input.button == Button::Left && !drag ? Step::Done : Step::Pass;
			if (input.kind == Kind::Release)
				return drag && input.button == Button::Left ? Step::Done : Step::Same;
			if (input.kind == Kind::Key && input.key.name == "Esc")
				return Step::Cancelled;
			if (input.kind == Kind::Key && Finishes(input.key))
				return Step::Done;
			return std::nullopt;
		}

		double Snapped(const Editor& editor, double distance, bool other)
		{
			return editor.snap != other ? std::round(distance / editor.grid) * editor.grid : distance;
		}

		std::string TypedOr(const TypedNumbers& typed, std::size_t i, double number, int decimals = 3)
		{
			const auto text = typed.Text(i);
			return text.empty() ? NumberText(number, decimals) : text;
		}
	}

	void MeshEdit::Do(Stage& stage, bool)
	{
		if (!stage.partsBefore || !stage.Mesh())
			return;
		auto mesh = OpenMesh(stage);
		if (fn_(mesh, stage))
			PutMesh(stage, mesh);
	}

	// Extrude

	std::string ExtrudeOperation::Name() const
	{
		switch (kind_)
		{
		case Extrusion::Kind::Faces:
			return "Extrude Individual Faces";
		case Extrusion::Kind::Edges:
			return "Extrude Edges";
		case Extrusion::Kind::Vertices:
			return "Extrude Vertices";
		default:
			return push_ ? "Extrude Along Normals" : "Extrude Region and Move";
		}
	}

	bool ExtrudeOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		pivot_ = editor.SelectedBounds().Centre();
		const bool faces = kind_ == Extrusion::Kind::Region || kind_ == Extrusion::Kind::Faces;
		auto front = faces ? FrontOf(editor) : Vector3d();
		if (front == Vector3d() && push_)
			front = at.view ? at.view->camera.Up() : Vector3d{0, 0, 1};
		if (front != Vector3d())
		{
			// flat ones as the world has them
			auto x = Cross(Vector3d{0, 0, 1}, front);
			if (Normalize(x) < 1.0e-6)
				x = {1, 0, 0};
			axes_ = {x, Cross(front, x), front};
			alongNormal_ = true;
			move_.SetAxes(axes_, pivot_);
			move_.Lock().kind = AxisLock::Kind::Axis;
			move_.Lock().axis = 2;
		}
		return move_.Begin(editor, at, drag);
	}

	void ExtrudeOperation::Do(Stage& stage, bool)
	{
		const auto by = move_.World();
		if (by == Vector3d() || !stage.partsBefore)
			return;
		if (const auto mesh = stage.Mesh(); !made_ || mesh != from_)
		{
			from_ = mesh;
			made_.emplace(OpenMesh(stage), kind_);
		}
		if (!made_->Any())
			return;
		if (push_)
			made_->Push(Dot(by, axes_[2]) / ScaleOf(stage.editor), even_);
		else
			made_->Move(VectorRotate(by, InverseOf(stage.draft.Find(stage.editing)->placement)), stage.editor.textureLock);
		PutMesh(stage, made_->Mesh());
	}

	std::vector<PropertyRow> ExtrudeOperation::Settings(const Editor& editor, Changed changed)
	{
		auto rows = move_.Settings(editor, changed);
		if (push_)
		{
			rows = {std::move(rows[2])};
			rows[0].label = "Offset";
			rows.push_back(CheckRow("Offset Even", even_, changed));
			return rows;
		}
		// it has its own when it isn't along the normal any more
		if (axes_[2] == Vector3d() || std::ranges::any_of(rows, [](const PropertyRow& row) { return row.label == "Orientation"; }))
			return rows;
		Property orientation;
		orientation.kind = Property::Kind::Choice;
		orientation.choices = {{"global", "Global"}, {"normal", "Normal"}};
		orientation.value = std::string(alongNormal_ && !move_.Lock().local ? "normal" : "global");
		orientation.set = [this, changed](const Value& to, bool) {
			alongNormal_ = std::get<std::string>(to) == "normal";
			move_.Lock().local = false;
			move_.SetAxes(alongNormal_ ? axes_ : std::array{Vector3d{1, 0, 0}, Vector3d{0, 1, 0}, Vector3d{0, 0, 1}}, pivot_);
			changed(false);
		};
		rows.push_back(Row("Orientation", std::move(orientation)));
		return rows;
	}

	// Pulling

	bool PullDistance::Begin(const Editor& editor, const Pointer& at)
	{
		const auto box = editor.SelectedBounds();
		if (!at.view || box.Empty())
			return false;
		middle_ = box.Centre();
		view_ = at.view;
		const auto& camera = view_->camera;
		const auto seen = camera.See(middle_, view_->height);
		middleX_ = seen.x;
		middleY_ = seen.y;
		units_ = camera.UnitsPerPixel(view_->height) * (camera.orthographic ? 1.0 : std::max(seen.depth, 1.0) / camera.distance);
		x_ = at.x;
		y_ = at.y;
		last_ = at;
		Restart();
		return true;
	}

	double PullDistance::Far() const { return std::hypot(x_ - middleX_, y_ - middleY_); }

	void PullDistance::Restart()
	{
		start_ = Far();
		pixels_ = 0.0;
	}

	void PullDistance::Follow(const Pointer& at)
	{
		const double slow = at.shift ? 0.1 : 1.0;
		x_ += (at.x - last_.x) * slow;
		y_ += (at.y - last_.y) * slow;
		last_ = at;
		pixels_ = Far() - start_;
	}

	void PullDistance::Draw(const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const
	{
		if (&view != view_)
			return;
		FlatLine line;
		line.points = {{middleX_, middleY_}, {x_, y_}};
		line.color = colors.edge;
		line.dashed = true;
		shapes.flat.push_back(std::move(line));
	}

	// Inset

	void InsetOperation::Do(Stage& stage, bool)
	{
		if ((thickness_ == 0.0 && depth_ == 0.0) || !stage.partsBefore)
			return;
		if (const auto mesh = stage.Mesh(); !made_ || mesh != from_ || !(madeWith_ == settings_.options))
		{
			from_ = mesh;
			madeWith_ = settings_.options;
			made_.emplace(OpenMesh(stage), madeWith_);
		}
		if (!made_->Any())
			return;
		made_->SelectRim(settings_.rim);
		made_->Set({thickness_, depth_, settings_.even, settings_.rail});
		PutMesh(stage, made_->Mesh());
	}

	bool InsetOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		scale_ = ScaleOf(editor);
		drag_ = drag;
		return pull_.Begin(editor, at);
	}

	Operation::Step InsetOperation::On(const Editor& editor, const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		if (const auto step = CommonStep(input, drag_))
			return *step;
		if (input.kind == Kind::Wheel)
			return Step::Pass;
		if (input.kind == Kind::Key)
		{
			const auto& key = input.key;
			auto& options = settings_.options;
			if (key.name == "O" && !key.ctrl)
				options.outset = !options.outset;
			else if (key.name == "I" && !key.ctrl)
				options.individual = !options.individual;
			else if (key.name == "B" && !key.ctrl)
				options.boundary = !options.boundary;
			else if (!typed_.Take(key))
				return Step::Same;
		}
		pull_.Follow(input.at);
		// each goes on from where it was
		if (input.at.ctrl != deep_)
		{
			deep_ = input.at.ctrl;
			before_ = deep_ ? depth_ : thickness_;
			pull_.Restart();
		}
		const double to = before_ - Snapped(editor, pull_.Units(), false) / scale_;
		(deep_ ? depth_ : thickness_) = deep_ ? to : std::max(to, 0.0);
		if (typed_.Any())
		{
			thickness_ = std::max(typed_[0].value_or(0.0), 0.0);
			depth_ = typed_[1].value_or(0.0);
		}
		*kept_ = settings_;
		return Step::Goes;
	}

	std::string InsetOperation::Status(const Editor&) const
	{
		auto text = "Thickness: " + TypedOr(typed_, 0, thickness_) + "   Depth: " + TypedOr(typed_, 1, depth_);
		if (settings_.options.outset)
			text += "   Outset";
		if (settings_.options.individual)
			text += "   Individual";
		if (!settings_.options.boundary)
			text += "   No Boundary";
		return text;
	}

	std::vector<Operation::Hint> InsetOperation::Hints() const
	{
		auto hints = Operation::Hints();
		hints.push_back({{}, "Ctrl", "Depth"});
		hints.push_back({{}, "O", "Outset"});
		hints.push_back({{}, "I", "Individual"});
		return hints;
	}

	void InsetOperation::Draw(const Editor&, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const { pull_.Draw(view, colors, shapes); }

	std::vector<PropertyRow> InsetOperation::Settings(const Editor& editor, Changed again)
	{
		const Changed changed = [this, again](bool same) {
			*kept_ = settings_;
			again(same);
		};
		return {
			CheckRow("Boundary", settings_.options.boundary, changed),
			CheckRow("Offset Even", settings_.even, changed),
			CheckRow("Edge Rail", settings_.rail, changed),
			NumberRow("Thickness", thickness_, Distances(editor, 0.0), changed),
			NumberRow("Depth", depth_, Distances(editor, -1.0e7), changed),
			CheckRow("Outset", settings_.options.outset, changed),
			CheckRow("Select Outer", settings_.rim, changed),
			CheckRow("Individual", settings_.options.individual, changed),
		};
	}

	// Bevel

	void BevelOperation::Do(Stage& stage, bool last)
	{
		if (!(amount_ > 0.0) || !stage.partsBefore)
			return;
		if (const auto mesh = stage.Mesh(); !made_ || mesh != from_ || !(madeWith_ == settings_.options))
		{
			from_ = mesh;
			madeWith_ = settings_.options;
			made_.emplace(OpenMesh(stage), madeWith_);
		}
		if (!made_->Any())
			return;
		made_->Set(amount_, settings_.clamp, std::min(settings_.material, static_cast<int>(made_->Mesh().Materials().size()) - 1));
		if (last && made_->Met())
		{
			auto finished = *made_;
			finished.Finish();
			return PutMesh(stage, finished.Mesh());
		}
		PutMesh(stage, made_->Mesh());
	}

	bool BevelOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		scale_ = ScaleOf(editor);
		drag_ = drag;
		return pull_.Begin(editor, at);
	}

	Operation::Step BevelOperation::On(const Editor& editor, const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		if (const auto step = CommonStep(input, drag_))
			return *step;
		auto& options = settings_.options;
		if (input.kind == Kind::Wheel)
		{
			options.segments = std::clamp(options.segments + (input.notches > 0.0 ? 1 : -1), 1, Bevel::MostSegments);
			*kept_ = settings_;
			return Step::Goes;
		}
		pull_.Follow(input.at);
		auto now = [&] { return sets_ == Sets::Width ? amount_ : sets_ == Sets::Profile ? options.profile : static_cast<double>(options.segments); };
		auto to = [&](Sets sets) {
			sets_ = sets_ == sets ? Sets::Width : sets;
			before_ = now();
			pull_.Restart();
			typed_.Clear();
		};
		if (input.kind == Kind::Key)
		{
			const auto& key = input.key;
			if (key.ctrl || key.alt)
				return Step::Same;
			if (key.name == "A")
			{
				sets_ = Sets::Profile;
				to(Sets::Profile);
			}
			else if (key.name == "P")
				to(Sets::Profile);
			else if (key.name == "S")
				to(Sets::Segments);
			else if (key.name == "M")
				options.kind = static_cast<Bevel::Width>((static_cast<int>(options.kind) + 1) % 4);
			else if (key.name == "V")
				options.vertices = !options.vertices;
			else if (key.name == "C")
				settings_.clamp = !settings_.clamp;
			else if (!typed_.Take(key))
				return Step::Same;
		}
		const double typed = typed_[0].value_or(0.0);
		if (sets_ == Sets::Profile)
			options.profile = std::clamp(typed_.Any() ? typed : before_ + pull_.Pixels() / 300.0, 0.0, 1.0);
		else if (sets_ == Sets::Segments)
			options.segments = std::clamp(static_cast<int>(std::round(typed_.Any() ? typed : before_ + pull_.Pixels() / 20.0)), 1, Bevel::MostSegments);
		else if (typed_.Any())
			amount_ = std::max(typed, 0.0);
		else if (options.kind == Bevel::Width::Percent)
			amount_ = std::clamp(before_ + pull_.Pixels() / 4.0, 0.0, 100.0);
		else
			amount_ = std::max(before_ + Snapped(editor, pull_.Units(), input.at.ctrl) / scale_, 0.0);
		*kept_ = settings_;
		return Step::Goes;
	}

	std::string BevelOperation::Status(const Editor&) const
	{
		constexpr const char* names[] = {"Offset", "Width", "Depth", "Percent"};
		const auto& options = settings_.options;
		auto text = [&](Sets sets, double number, int decimals) { return sets_ == sets ? TypedOr(typed_, 0, number, decimals) : NumberText(number, decimals); };
		return std::string(names[static_cast<int>(options.kind)]) + ": " + text(Sets::Width, amount_, 3) + "   Segments: " + text(Sets::Segments, options.segments, 0) +
			"   Profile: " + text(Sets::Profile, options.profile, 3) + (options.vertices ? "   Vertices" : "") + (settings_.clamp ? "   Clamp" : "");
	}

	std::vector<Operation::Hint> BevelOperation::Hints() const
	{
		auto hints = Operation::Hints();
		hints.push_back({"mouse_middle", {}, "Segments"});
		hints.push_back({{}, "P", "Profile"});
		hints.push_back({{}, "Ctrl", "Snap"});
		return hints;
	}

	void BevelOperation::Draw(const Editor&, const ViewState& view, const MarkColors& colors, ViewShapes& shapes) const { pull_.Draw(view, colors, shapes); }

	std::vector<PropertyRow> BevelOperation::Settings(const Editor& editor, Changed again)
	{
		const Changed changed = [this, again](bool same) {
			*kept_ = settings_;
			again(same);
		};
		auto& options = settings_.options;
		constexpr const char* names[] = {"Offset", "Width", "Depth", "Percent"};
		const bool percent = options.kind == Bevel::Width::Percent;
		Property affect;
		affect.kind = Property::Kind::Buttons;
		affect.choices = {{"vertices", "Vertices"}, {"edges", "Edges"}};
		affect.value = std::string(options.vertices ? "vertices" : "edges");
		affect.set = [&options, changed](const Value& to, bool) {
			options.vertices = std::get<std::string>(to) == "vertices";
			changed(false);
		};
		return {
			Row("Affect", std::move(affect)),
			ChoiceRow("Width Type", options.kind, {"Offset", "Width", "Depth", "Percent"}, changed),
			NumberRow(names[static_cast<int>(options.kind)], amount_, percent ? Range{0.0, 100.0, 1.0} : Distances(editor, 0.0), changed),
			NumberRow("Segments", options.segments, {1.0, Bevel::MostSegments, 1.0}, changed),
			SliderRow("Profile", options.profile, changed),
			NumberRow("Material", settings_.material, {-1.0, 1023.0, 1.0}, changed),
			CheckRow("Clamp Overlap", settings_.clamp, changed),
		};
	}

	namespace
	{
		/// Blender's Ctrl + right click: what's selected goes on to the mouse, edges turned towards it halfway. A new
		/// vertex when nothing is
		class ExtrudeToMouse : public Operation
		{
		public:
			explicit ExtrudeToMouse(bool turnSource) : turnSource_(turnSource) {}

			std::string Name() const override { return "Extrude to Cursor or Add"; }
			bool Begin(const Editor& editor, const Pointer& at, bool) override
			{
				view_ = at.view ? std::optional(*at.view) : std::nullopt;
				x_ = at.x;
				y_ = at.y;
				const auto box = editor.Parts()->Empty() ? BoundsOf(*editor.Shown(editor.Editing())) : editor.SelectedBounds();
				middle_ = box.Empty() ? editor.Shown(editor.Editing())->placement.origin : box.Centre();
				return false;
			}
			void Do(Stage& stage, bool) override
			{
				if (!view_ || !stage.partsBefore)
					return;
				const auto& camera = view_->camera;
				const auto ray = camera.RayAt(x_, y_, view_->height);
				const auto forward = camera.Forward();
				const auto target = ray.At(Dot(middle_ - ray.from, forward) / std::max(Dot(ray.along, forward), 1.0e-6));
				const auto& placement = stage.draft.Find(stage.editing)->placement;
				const auto world = MatrixOf(placement), own = InverseOf(placement);
				auto mesh = OpenMesh(stage);
				if (stage.partsBefore->Empty())
				{
					mesh.SelectVertex(mesh.AddVertex(VectorTransform(target, own)), true);
					return PutMesh(stage, mesh);
				}

				// square to the edges as they're seen, on the mouse's side
				double x = 0.0, y = 0.0;
				for (const auto e : mesh.Edges())
				{
					if (!mesh.EdgeSelected(e))
						continue;
					const auto a = camera.See(VectorTransform(mesh.Position(mesh.EdgeVertex(e, 0)), world), view_->height), b = camera.See(VectorTransform(mesh.Position(mesh.EdgeVertex(e, 1)), world), view_->height);
					const double side = (b.x - a.x) * (y_ - a.y) - (b.y - a.y) * (x_ - a.x) >= 0.0 ? 1.0 : -1.0;
					x -= (b.y - a.y) * side;
					y += (b.x - a.x) * side;
				}
				const auto from = Normalized(camera.Right() * x - camera.Up() * y), to = Normalized(target - middle_);
				auto axis = Cross(from, to);
				double angle = 0.0;
				if (from != Vector3d() && Normalize(axis) > 1.0e-9)
					angle = std::acos(std::clamp(Dot(from, to), -1.0, 1.0)) * (turnSource_ ? 0.5 : 1.0);
				auto turned = [&](const Vector3d& at, double by) {
					const auto arm = at - middle_;
					return middle_ + arm * std::cos(by) + Cross(axis, arm) * std::sin(by) + axis * (Dot(axis, arm) * (1.0 - std::cos(by)));
				};
				if (turnSource_ && angle != 0.0)
				{
					for (const auto v : mesh.Vertices())
					{
						if (mesh.VertexSelected(v))
							mesh.SetPosition(v, VectorTransform(turned(VectorTransform(mesh.Position(v), world), angle), own));
					}
				}
				Extrusion extrusion(std::move(mesh), Extrusion::Kind::Region);
				extrusion.Move([&](const Vector3d& at) { return VectorTransform(turned(VectorTransform(at, world), angle) + target - middle_, own); }, VectorRotate(target - middle_, own));
				PutMesh(stage, extrusion.Mesh());
			}
			std::vector<PropertyRow> Settings(const Editor&, Changed changed) override { return {CheckRow("Rotate Source", turnSource_, changed)}; }

		private:
			bool turnSource_;
			std::optional<ViewState> view_;
			double x_ = 0.0, y_ = 0.0;
			Vector3d middle_;
		};

		/// Out of the view, in the mesh's own space
		Vector3d TowardsView(const Stage& stage)
		{
			const auto* view = stage.editor.view;
			return view ? VectorRotate(-view->camera.Forward(), InverseOf(stage.draft.Find(stage.editing)->placement)) : Vector3d{0, 0, 1};
		}

		/// Settings in a box of their own, for the operation and the next one
		template <class T>
		OperationPtr Adjusted(const char* name, const std::shared_ptr<T>& kept, std::function<bool(EditMesh&, T&, const Stage&)> fn, std::function<std::vector<PropertyRow>(T&, const Changed&)> rows)
		{
			auto own = std::make_shared<T>(*kept);
			return std::make_unique<MeshEdit>(name, [own, fn](EditMesh& mesh, const Stage& stage) { return fn(mesh, *own, stage); }, [own, kept, rows](const Changed& again) {
				return rows(*own, [own, kept, again](bool same) {
					*kept = *own;
					again(same);
				});
			});
		}
	}

	void AddFaceCommands(Editor& editor)
	{
		auto& commands = editor.commands;
		auto add = [&](const char* id, const char* text, const char* keys, std::function<void()> run, std::function<bool()> canRun = nullptr) {
			if (!canRun)
				canRun = [&editor] { return HasParts(editor); };
			commands.Add({id, text, "Mesh", ParseKeys(keys), {}, std::move(run), std::move(canRun)});
		};
		auto edit = [&](const char* id, const char* text, const char* keys, std::function<OperationPtr()> make) {
			add(id, text, keys, [&editor, make = std::move(make)] { editor.Start(make()); });
		};
		// what has no settings
		auto plain = [&](const char* id, const char* text, const char* keys, MeshEdit::Fn fn) {
			edit(id, text, keys, [text, fn = std::move(fn)] { return std::make_unique<MeshEdit>(text, fn); });
		};
		auto counts = [&editor](PartKind kind) { return HasParts(editor) && std::ranges::find(editor.Parts()->All(kind), std::uint8_t(1)) != editor.Parts()->All(kind).end(); };
		auto withFaces = [counts] { return counts(PartKind::Faces); };
		auto withEdges = [counts] { return counts(PartKind::Edges); };
		auto extrude = [&editor](Extrusion::Kind kind, bool push) { return [&editor, kind, push] { editor.Start(std::make_unique<ExtrudeOperation>(kind, push)); }; };
		using Kind = Extrusion::Kind;

		add("mesh.extrude", "Extrude Faces", "E", extrude(Kind::Region, false));
		add("mesh.extrude_normals", "Extrude Faces Along Normals", "", extrude(Kind::Region, true), withFaces);
		add("mesh.extrude_individual", "Extrude Individual Faces", "", extrude(Kind::Faces, true), withFaces);
		add("mesh.extrude_edges", "Extrude Edges", "", extrude(Kind::Edges, false), withEdges);
		add("mesh.extrude_vertices", "Extrude Vertices", "", extrude(Kind::Vertices, false));
		add("mesh.extrude_menu", "Extrude", "Alt E", [&editor, withFaces, withEdges] {
			Menu menu;
			if (withFaces())
				menu = {{"mesh.extrude"}, {"mesh.extrude_normals"}, {"mesh.extrude_individual"}, {}};
			if (withEdges() && editor.selectMode < 2)
				menu.push_back({"mesh.extrude_edges"});
			if (editor.selectMode == 0)
				menu.push_back({"mesh.extrude_vertices"});
			if (!menu.empty() && menu.back().IsLine())
				menu.pop_back();
			editor.window.popup(menu);
		}, [&editor] { return HasParts(editor) && editor.window.popup; });

		const auto inset = std::make_shared<InsetOperation::Kept>();
		const auto bevel = std::make_shared<BevelOperation::Kept>();
		add("mesh.inset", "Inset Faces", "I", [&editor, inset] { editor.Start(std::make_unique<InsetOperation>(inset)); }, withFaces);
		add("mesh.bevel_edges", "Bevel Edges", "Ctrl B", [&editor, bevel] { editor.Start(std::make_unique<BevelOperation>(bevel, false)); }, withEdges);
		add("mesh.bevel_vertices", "Bevel Vertices", "Ctrl Shift B", [&editor, bevel] { editor.Start(std::make_unique<BevelOperation>(bevel, true)); });

		plain("mesh.make_face", "New Edge/Face from Vertices", "F", [](EditMesh& mesh, const Stage& stage) { return MakeEdgeFace(mesh, TowardsView(stage)); });
		edit("mesh.fill", "Fill", "Alt F", [kept = std::make_shared<bool>(true)] {
			return Adjusted<bool>("Fill", kept, [](EditMesh& mesh, bool& beauty, const Stage& stage) { return FillEdges(mesh, beauty, TowardsView(stage)); },
				[](bool& beauty, const Changed& changed) { return std::vector{CheckRow("Beauty", beauty, changed)}; });
		});
		edit("mesh.grid_fill", "Grid Fill", "", [] {
			struct Shape
			{
				GridShape grid;
				bool found = false;
			};
			return Adjusted<Shape>("Grid Fill", std::make_shared<Shape>(), [](EditMesh& mesh, Shape& shape, const Stage& stage) {
				if (!std::exchange(shape.found, true))
					shape.grid = GridFor(mesh);
				return shape.grid.span > 0 && FillGrid(mesh, shape.grid, TowardsView(stage));
			}, [](Shape& shape, const Changed& changed) {
				// nothing it could fill
				if (shape.grid.span <= 0)
					return std::vector<PropertyRow>();
				return std::vector{NumberRow("Span", shape.grid.span, {1.0, 1000.0}, changed), NumberRow("Offset", shape.grid.offset, {-1000.0, 1000.0}, changed)};
			});
		});
		edit("mesh.bridge", "Bridge Edge Loops", "", [kept = std::make_shared<BridgeShape>()] {
			return Adjusted<BridgeShape>("Bridge Edge Loops", kept, [](EditMesh& mesh, BridgeShape& shape, const Stage&) { return Bridge(mesh, shape); }, [](BridgeShape& shape, const Changed& changed) {
				return std::vector{ChoiceRow("Connect", shape.connect, {"Open Loop", "Closed Loop", "Loop Pairs"}, changed), CheckRow("Merge", shape.merge, changed),
					SliderRow("Factor", shape.mergeAt, changed), NumberRow("Twist", shape.twist, {-1000.0, 1000.0}, changed), NumberRow("Cuts", shape.cuts, {0.0, 1000.0}, changed),
					NumberRow("Smoothness", shape.smoothness, {0.0, 10.0, 0.1}, changed)};
			});
		});

		struct Offset
		{
			double distance = 0.0;
			bool on = false;
		};
		edit("mesh.poke", "Poke Faces", "", [] {
			return Adjusted<Offset>("Poke Faces", std::make_shared<Offset>(), [](EditMesh& mesh, Offset& offset, const Stage&) { return Poke(mesh, offset.distance, offset.on); },
				[](Offset& offset, const Changed& changed) { return std::vector{NumberRow("Offset", offset.distance, {}, changed), CheckRow("Relative", offset.on, changed)}; });
		});
		edit("mesh.solidify", "Solidify Faces", "", [&editor] {
			return Adjusted<Offset>("Solidify Faces", std::make_shared<Offset>(Offset{editor.grid, true}), [](EditMesh& mesh, Offset& offset, const Stage&) {
				Extrusion extrusion(std::move(mesh), Extrusion::Kind::Shell);
				if (!extrusion.Any())
					return false;
				extrusion.Push(-offset.distance, offset.on);
				mesh = std::move(extrusion.Mesh());
				return true;
			}, [&editor](Offset& offset, const Changed& changed) { return std::vector{NumberRow("Thickness", offset.distance, Distances(editor, -1.0e7), changed), CheckRow("Offset Even", offset.on, changed)}; });
		});
		struct Cuts
		{
			QuadCut quads = QuadCut::Beauty;
			PolygonCut polygons = PolygonCut::Beauty;
		};
		edit("mesh.triangulate", "Triangulate Faces", "Ctrl T", [kept = std::make_shared<Cuts>()] {
			return Adjusted<Cuts>("Triangulate Faces", kept, [](EditMesh& mesh, Cuts& cuts, const Stage&) { return Triangulate(mesh, cuts.quads, cuts.polygons); }, [](Cuts& cuts, const Changed& changed) {
				return std::vector{ChoiceRow("Quads", cuts.quads, {"Beauty", "Fixed", "Fixed Alternate", "Shortest Diagonal", "Longest Diagonal"}, changed), ChoiceRow("N-gons", cuts.polygons, {"Beauty", "Clip"}, changed)};
			});
		});
		edit("mesh.to_quads", "Triangles to Quads", "Alt J", [kept = std::make_shared<QuadLimits>()] {
			return Adjusted<QuadLimits>("Triangles to Quads", kept, [](EditMesh& mesh, QuadLimits& limits, const Stage&) { return ToQuads(mesh, limits); }, [](QuadLimits& limits, const Changed& changed) {
				const Range degrees{0.0, 180.0, 1.0, 2, "\xC2\xB0"};
				return std::vector{NumberRow("Face Angle", limits.faceAngle, degrees, changed), NumberRow("Shape Angle", limits.shapeAngle, degrees, changed), CheckRow("UVs", limits.uvs, changed),
					CheckRow("Materials", limits.materials, changed)};
			});
		});

		plain("mesh.flip", "Flip", "", [](EditMesh& mesh, const Stage&) { return FlipFaces(mesh); });
		for (const bool inside : {false, true})
		{
			edit(inside ? "mesh.recalculate_inside" : "mesh.recalculate", inside ? "Recalculate Inside" : "Recalculate Outside", inside ? "Ctrl Shift N" : "Shift N", [inside] {
				return Adjusted<bool>("Recalculate Normals", std::make_shared<bool>(inside), [](EditMesh& mesh, bool& in, const Stage&) { return Recalculate(mesh, in); },
					[](bool& in, const Changed& changed) { return std::vector{CheckRow("Inside", in, changed)}; });
			});
		}

		edit("mesh.merge_distance", "By Distance", "", [kept = std::make_shared<Offset>(Offset{0.1, false})] {
			return Adjusted<Offset>("Merge by Distance", kept, [](EditMesh& mesh, Offset& offset, const Stage&) { return MergeByDistance(mesh, offset.distance, offset.on) > 0; },
				[](Offset& offset, const Changed& changed) { return std::vector{NumberRow("Distance", offset.distance, {0.0, 1.0e6, 0.1}, changed), CheckRow("Unselected", offset.on, changed)}; });
		});
		edit("mesh.dissolve_degenerate", "Degenerate Dissolve", "", [kept = std::make_shared<double>(0.01)] {
			return Adjusted<double>("Degenerate Dissolve", kept, [](EditMesh& mesh, double& distance, const Stage&) { return DissolveDegenerate(mesh, distance); },
				[](double& distance, const Changed& changed) { return std::vector{NumberRow("Distance", distance, {0.0, 1.0e6, 0.01}, changed)}; });
		});
		struct Loose
		{
			bool vertices = true, edges = true, faces = false;
		};
		edit("mesh.delete_loose", "Delete Loose", "", [kept = std::make_shared<Loose>()] {
			return Adjusted<Loose>("Delete Loose", kept, [](EditMesh& mesh, Loose& loose, const Stage&) { return DeleteLoose(mesh, loose.vertices, loose.edges, loose.faces); }, [](Loose& loose, const Changed& changed) {
				return std::vector{CheckRow("Vertices", loose.vertices, changed), CheckRow("Edges", loose.edges, changed), CheckRow("Faces", loose.faces, changed)};
			});
		});
		plain("mesh.shade_smooth", "Shade Smooth", "", [](EditMesh& mesh, const Stage&) { return ShadeFaces(mesh, Shade::Smooth); });
		plain("mesh.shade_flat", "Shade Flat", "", [](EditMesh& mesh, const Stage&) { return ShadeFaces(mesh, Shade::Flat); });
		plain("mesh.shade_auto", "Shade Auto Smooth", "", [](EditMesh& mesh, const Stage&) { return ShadeFaces(mesh, Shade::Auto); });

		auto drags = [&editor](const char* tool, std::function<bool()> can, std::function<OperationPtr()> make) {
			editor.toolDrags[tool] = [can = std::move(can), make = std::move(make)](const Pointer&) { return can() ? make() : nullptr; };
		};
		drags("tool.extrude", [&editor] { return HasParts(editor); }, [] { return std::make_unique<ExtrudeOperation>(Kind::Region, false); });
		drags("tool.inset", withFaces, [inset] { return std::make_unique<InsetOperation>(inset); });
		drags("tool.bevel", [&editor] { return HasParts(editor); }, [&editor, bevel, withEdges] { return std::make_unique<BevelOperation>(bevel, !withEdges()); });
		editor.rightClicks.push_back([&editor](const Pointer& at) {
			if (!at.ctrl || at.alt || editor.mode != Mode::Edit || !editor.Parts())
				return false;
			editor.pointer = at;
			editor.Start(std::make_unique<ExtrudeToMouse>(!at.shift));
			return true;
		});
	}
}

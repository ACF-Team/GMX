#include "editor_qt/logic/terrain_mode.h"

#include "editor/bounds.h"
#include "editor/files.h"
#include "editor/height_picture.h"
#include "editor_qt/logic/brush_fields.h"
#include "editor_qt/logic/editor.h"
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
		/// More points than these and dragging a setting waits for the mouse
		constexpr std::size_t MostWhileDragged = 2'500'000;
		constexpr const char* ImageFilter = "*.png *.raw *.r16";

		struct ToolInfo
		{
			const char* id;
			GroundTool tool;
			const char* text;
			const char* keys;
			const char* icon;
		};
		constexpr ToolInfo Tools[] = {
			{"tool.ground_raise", GroundTool::Raise, "Raise", "V", "raise"},
			{"tool.ground_smooth", GroundTool::Smooth, "Smooth", "S", "smooth"},
			{"tool.ground_flatten", GroundTool::Flatten, "Flatten", "Shift T", "flatten"},
			{"tool.ground_ramp", GroundTool::Ramp, "Ramp", "R", "ramp"},
			{"tool.ground_erode", GroundTool::Erode, "Erode", "E", "erode"},
			{"tool.ground_paint", GroundTool::Paint, "Paint", "P", "paint"},
			{"tool.ground_holes", GroundTool::Holes, "Holes", "O", "holes"},
		};
		const ToolInfo& InfoOf(GroundTool tool)
		{
			return *std::ranges::find(Tools, tool, &ToolInfo::tool);
		}

		HeightmapPtr HeightmapOf(const ObjectPtr& object)
		{
			const auto* found = object ? std::get_if<HeightmapPtr>(&object->shape) : nullptr;
			return found && HasPoints(*found) ? *found : nullptr;
		}

		/// Units of the world in one of the heightmap's own
		double ScaleOf(const Object& ground)
		{
			const auto& scale = ground.placement.scale;
			return std::max((std::abs(scale.x) + std::abs(scale.y)) * 0.5, 1.0e-6);
		}

		bool CanPaint(const Heightmap& heightmap, int layer)
		{
			if (layer < 0 || layer >= static_cast<int>(heightmap.layers.size()))
				return false;
			const auto settings = GroundLayer::Of(heightmap.layers[static_cast<std::size_t>(layer)].settings);
			return settings.kind == LayerKind::Paint && settings.shown && settings.strength > 0.0;
		}

		/// A brush's circle on the ground, with one inside it for its strength
		void DrawRing(const Object& ground, const Vector3d& at, double radius, double strength, ViewShapes& shapes)
		{
			const auto heights = HeightsOf(ground, std::get<HeightmapPtr>(ground.shape));
			const auto matrix = MatrixOf(ground.placement);
			auto ring = [&](double size, ShapeColor color, float width) {
				constexpr int Parts = 96;
				std::optional<Vector3d> last;
				for (int i = 0; i <= Parts; ++i)
				{
					const double turn = i * 2.0 * std::numbers::pi / Parts, x = at.x + std::cos(turn) * size, y = at.y + std::sin(turn) * size;
					const auto place = math::VectorTransform(Vector3d{x, y, heights->Over(x, y)}, matrix);
					if (last)
						shapes.over.push_back({*last, place, color, width});
					last = place;
				}
			};
			ring(radius, BrushRed(0.9), 2.0f);
			if (strength > 0.0)
				ring(radius * std::min(strength, 1.0), BrushRed(0.45), 1.0f);
		}

		PropertyRow RowOf(std::string label, Property property)
		{
			PropertyRow row;
			row.label = std::move(label);
			row.fields.push_back(std::move(property));
			return row;
		}

		Property NumberOf(double value, double least, double most, double step, std::function<void(double, bool)> set)
		{
			Property property;
			property.kind = Property::Kind::Number;
			property.value = value;
			property.min = least;
			property.max = most;
			property.step = step;
			property.set = [set = std::move(set)](const Value& to, bool again) { set(std::get<double>(to), again); };
			return property;
		}
	}

	std::optional<GroundTool> GroundToolOf(const std::string& tool)
	{
		const auto found = std::ranges::find(Tools, tool, [](const ToolInfo& info) { return std::string(info.id); });
		return found != std::end(Tools) ? std::optional(found->tool) : std::nullopt;
	}

	bool HasGround(const Editor& editor)
	{
		const auto* found = editor.Active() ? std::get_if<HeightmapPtr>(&editor.Active()->shape) : nullptr;
		return found && HasPoints(*found);
	}

	ObjectPtr SculptedGround(const Editor& editor)
	{
		if (editor.mode != Mode::Sculpt || !editor.Editing())
			return nullptr;
		const auto& object = editor.Shown(editor.Editing());
		return HeightmapOf(object) ? object : nullptr;
	}

	std::optional<Vector3d> GroundAt(const Editor&, const Object& ground, const Pointer& at)
	{
		if (!at.view)
			return std::nullopt;
		const auto ray = at.view->camera.RayAt(at.x, at.y, at.view->height);
		const auto into = InverseOf(ground.placement);
		const Ray own{math::VectorTransform(ray.from, into), math::VectorRotate(ray.along, into)};
		const auto hit = HeightsOf(ground, std::get<HeightmapPtr>(ground.shape))->Cast(own);
		return hit ? std::optional(own.At(hit->along)) : std::nullopt;
	}

	namespace
	{
		double& StrengthNow(Editor& editor)
		{
			return editor.ground.strengths[static_cast<std::size_t>(GroundToolOf(editor.tool).value_or(GroundTool::Raise))];
		}

		/// Units of the world in a view's pixel, as far away as a place on the ground is
		double PixelAt(const Object& ground, const std::optional<Vector3d>& at, const ViewState& view)
		{
			const auto& camera = view.camera;
			const double pixel = camera.UnitsPerPixel(view.height);
			if (camera.orthographic || !at)
				return pixel;
			return pixel * std::max(Dot(math::VectorTransform(*at, MatrixOf(ground.placement)) - camera.Position(), camera.Forward()), 1.0) / camera.distance;
		}

		double RadiusAt(const GroundBrushes& brushes, const Object& ground, const Vector3d& at, const ViewState& view)
		{
			return brushes.inUnits ? brushes.radius : brushes.pixels * PixelAt(ground, at, view);
		}
	}

	std::string GroundStrokeOperation::Name() const
	{
		if (brush_.smooths)
			return "Smooth";
		return brush_.tool == GroundTool::Raise && brush_.turned ? "Lower" : InfoOf(brush_.tool).text;
	}

	void GroundStrokeOperation::Do(Stage& stage, bool last)
	{
		const auto found = stage.draft.Find(ground_);
		const auto heightmap = HeightmapOf(found);
		if (!heightmap || path_.empty())
			return;
		const bool ramp = brush_.tool == GroundTool::Ramp && !brush_.smooths;
		if (ramp && path_.size() < 2)
			return;
		if (!stroke_ || from_ != heightmap || !(painted_ == brush_) || ramp)
		{
			from_ = heightmap;
			painted_ = brush_;
			done_ = 0;
			auto start = heightmap;
			int layer = layer_;
			for (int i = static_cast<int>(heightmap->layers.size()) - 1; !CanPaint(*heightmap, layer) && i >= 0; --i)
				layer = i;
			if (!CanPaint(*heightmap, layer))
			{
				auto more = *heightmap;
				layer = static_cast<int>(more.layers.size());
				more.layers.push_back({LayerSettings(LayerKind::Paint, NextLayerId(more)), {}});
				start = std::make_shared<const Heightmap>(std::move(more));
			}
			auto brush = brush_;
			brush.radius /= ScaleOf(*found);
			stroke_ = std::make_unique<GroundStroke>(start, GroundSizeOf(*found, start->grid), static_cast<int>(GroundMaterials(*found).size()), static_cast<std::size_t>(layer), brush);
		}
		if (ramp)
			stroke_->Ramp(path_.front(), path_.back());
		for (; !ramp && done_ < path_.size(); ++done_)
			stroke_->To(path_[done_].x, path_[done_].y, sizes_ ? pressures_[done_] : 1.0, strengths_ ? pressures_[done_] : 1.0);
		auto object = *found;
		object.shape = last ? stroke_->Done() : stroke_->Now();
		if (last)
			stroke_.reset();
		stage.draft.Put(std::move(object));
	}

	void GroundStrokeOperation::Add(const Vector3d& place, double pressure)
	{
		path_.push_back(place);
		pressures_.push_back(pressure);
	}

	bool GroundStrokeOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		if (const auto& ground = editor.Shown(ground_); drag && ground)
		{
			if (const auto hit = GroundAt(editor, *ground, at))
				Add(*hit, at.pressure);
		}
		return drag;
	}

	Operation::Step GroundStrokeOperation::On(const Editor& editor, const OperationInput& input)
	{
		using Kind = OperationInput::Kind;
		using Button = OperationInput::Button;
		switch (input.kind)
		{
		case Kind::Press:
			return input.button == Button::Right ? Step::Cancelled : Step::Same;
		case Kind::Release:
			return input.button == Button::Left ? Step::Done : Step::Same;
		case Kind::Key:
			return input.key.name == "Esc" ? Step::Cancelled : Step::Same;
		case Kind::Move:
			break;
		default:
			return Step::Same;
		}
		const auto& ground = editor.Shown(ground_);
		const auto hit = ground ? GroundAt(editor, *ground, input.at) : std::nullopt;
		if (!hit)
			return Step::Same;
		if (brush_.tool == GroundTool::Ramp && !brush_.smooths && path_.size() > 1)
		{
			path_.pop_back();
			pressures_.pop_back();
		}
		Add(*hit, input.at.pressure);
		return Step::Goes;
	}

	void GroundStrokeOperation::Draw(const Editor& editor, const ViewState&, const MarkColors&, ViewShapes& shapes) const
	{
		const auto& ground = editor.Shown(ground_);
		if (!HeightmapOf(ground) || path_.empty())
			return;
		const double radius = brush_.radius / ScaleOf(*ground);
		DrawRing(*ground, path_.back(), radius, brush_.strength, shapes);
		if (brush_.tool != GroundTool::Ramp || brush_.smooths || path_.size() < 2)
			return;
		DrawRing(*ground, path_.front(), radius, brush_.strength, shapes);
		const auto matrix = MatrixOf(ground->placement);
		shapes.over.push_back({math::VectorTransform(path_.front(), matrix), math::VectorTransform(path_.back(), matrix), BrushRed(0.9), 2.0f});
	}

	std::vector<PropertyRow> GroundStrokeOperation::Settings(const Editor&, Changed changed)
	{
		if (path_.empty())
			return {};
		std::vector<PropertyRow> rows;
		rows.push_back(RowOf("Radius", NumberOf(brush_.radius, GroundBrushes::LeastRadius, GroundBrushes::MostRadius, std::max(brush_.radius * 0.05, 0.1), [this, changed](double to, bool again) {
			brush_.radius = to;
			changed(again);
		})));
		if (brush_.tool == GroundTool::Ramp && !brush_.smooths)
		{
			for (const auto& [label, end] : {std::pair("Start Height", false), std::pair("End Height", true)})
			{
				rows.push_back(RowOf(label, NumberOf((end ? path_.back() : path_.front()).z, -1.0e6, 1.0e6, 8.0, [this, end, changed](double to, bool again) {
					(end ? path_.back() : path_.front()).z = to;
					changed(again);
				})));
			}
		}
		if (brush_.tool != GroundTool::Holes || brush_.smooths)
		{
			rows.push_back(RowOf("Strength", NumberOf(brush_.strength, 0.0, 1.0, 0.05, [this, changed](double to, bool again) {
				brush_.strength = to;
				changed(again);
			})));
		}
		return rows;
	}

	AddGroundOperation::AddGroundOperation(std::vector<std::string> materials, std::string source, HeightPicture picture)
		: materials_(std::move(materials)), source_(std::move(source)), picture_(std::move(picture))
	{
		// a point a pixel
		sizeX_ = std::clamp(picture_.width - 1, 1, MostGroundPoints - 1) * spacing_;
		sizeY_ = std::clamp(picture_.height - 1, 1, MostGroundPoints - 1) * spacing_;
	}

	void AddGroundOperation::Do(Stage& stage, bool)
	{
		auto object = MakeGround(sizeX_, sizeY_, spacing_, materials_);
		object.id = id_;
		if (!picture_.values.empty())
		{
			auto heightmap = *std::get<HeightmapPtr>(object.shape);
			auto settings = LayerSettings(LayerKind::Elevation, 2);
			SetSetting(settings, "source", source_);
			SetSetting(settings, "low", NumberText(low_));
			SetSetting(settings, "high", NumberText(high_));
			heightmap.layers.insert(heightmap.layers.begin(), {std::move(settings), TilesOfPicture(heightmap.grid, picture_)});
			object.shape = std::make_shared<const Heightmap>(std::move(heightmap));
			PutTogether(object);
		}
		stage.draft.Put(std::move(object));
		Selection selection;
		selection.Only(id_);
		stage.SetSelection(std::move(selection));
	}

	std::vector<PropertyRow> AddGroundOperation::Settings(const Editor&, Changed changed)
	{
		std::vector<PropertyRow> rows;
		auto add = [&](const char* label, double AddGroundOperation::*which, double least, double most, double step) {
			auto number = NumberOf(this->*which, least, most, step, [this, which, changed](double to, bool again) {
				this->*which = to;
				changed(again);
			});
			number.atEnd = !picture_.values.empty();
			rows.push_back(RowOf(label, std::move(number)));
		};
		add("Size X", &AddGroundOperation::sizeX_, 2.0, 33554432.0, 1024.0);
		add("Y", &AddGroundOperation::sizeY_, 2.0, 33554432.0, 1024.0);
		add("Spacing", &AddGroundOperation::spacing_, 1.0, 65536.0, 8.0);
		if (!picture_.values.empty())
		{
			add("Low", &AddGroundOperation::low_, -1.0e6, 1.0e6, 64.0);
			add("High", &AddGroundOperation::high_, -1.0e6, 1.0e6, 64.0);
		}
		return rows;
	}

	namespace
	{
		const char* IconOf(LayerKind kind)
		{
			constexpr const char* icons[] = {"paint", "smooth", "terrain", "layers"};
			return icons[static_cast<int>(kind)];
		}

		void ChangeGround(Editor& editor, std::string_view name, bool again, bool compose, const std::function<void(Object&, Heightmap&)>& fn)
		{
			const auto* active = editor.Active();
			if (!active || active->locked)
				return;
			editor.ChangeObject(name, again, active->id, [&](Object& object) {
				const auto* found = std::get_if<HeightmapPtr>(&object.shape);
				if (!found || !HasPoints(*found))
					return;
				auto heightmap = compose ? *WithAllLayers(*found, GroundSizeOf(object, (*found)->grid), static_cast<int>(GroundMaterials(object).size())) : **found;
				fn(object, heightmap);
				object.shape = std::make_shared<const Heightmap>(std::move(heightmap));
				if (compose)
					PutTogether(object);
			});
		}
	}

	std::vector<GroundLayerLine> LayersOf(const Object& ground)
	{
		std::vector<GroundLayerLine> lines;
		const auto* heightmap = std::get_if<HeightmapPtr>(&ground.shape);
		for (int i = heightmap && *heightmap ? static_cast<int>((*heightmap)->layers.size()) - 1 : -1; i >= 0; --i)
		{
			const auto layer = GroundLayer::Of((*heightmap)->layers[static_cast<std::size_t>(i)].settings);
			lines.push_back({i, IconOf(layer.kind), layer.name, layer.strength, layer.shown});
		}
		return lines;
	}

	namespace
	{
		/// An elevation's heights from an image the user picks
		void TakeElevation(Editor& editor, int layer)
		{
			const auto file = editor.window.pickFile("Open Image", ImageFilter);
			if (file.empty())
				return;
			const auto picture = ReadHeightPicture(file);
			if (!picture)
				return editor.window.say(picture.error());
			ChangeGround(editor, "Image", false, true, [&](Object&, Heightmap& heightmap) {
				if (layer < 0 || layer >= static_cast<int>(heightmap.layers.size()))
					return;
				auto& to = heightmap.layers[static_cast<std::size_t>(layer)];
				to.tiles = TilesOfPicture(heightmap.grid, *picture);
				SetSetting(to.settings, "source", TextOf(file));
				if (!GroundLayer::Of(to.settings).ranged)
				{
					SetSetting(to.settings, "low", "0");
					SetSetting(to.settings, "high", "4096");
				}
			});
		}
	}

	int PickedLayer(const Editor& editor, const Object& ground)
	{
		const auto* heightmap = std::get_if<HeightmapPtr>(&ground.shape);
		const int count = heightmap && *heightmap ? static_cast<int>((*heightmap)->layers.size()) : 0;
		return editor.ground.layer >= 0 && editor.ground.layer < count ? editor.ground.layer : count - 1;
	}

	void ChangeLayer(Editor& editor, std::string_view name, bool again, int layer, const std::function<void(gmx::editor::Settings&)>& fn)
	{
		ChangeGround(editor, name, again, true, [&](Object&, Heightmap& heightmap) {
			if (layer >= 0 && layer < static_cast<int>(heightmap.layers.size()))
				fn(heightmap.layers[static_cast<std::size_t>(layer)].settings);
		});
	}

	void AddLayer(Editor& editor, LayerKind kind)
	{
		ChangeGround(editor, "Add Layer", false, true, [&](Object&, Heightmap& heightmap) {
			auto& layers = heightmap.layers;
			auto place = layers.end();
			// an elevation is under everything, noise under what's painted
			if (kind == LayerKind::Elevation)
				place = layers.begin();
			while (kind != LayerKind::Paint && place != layers.begin() && GroundLayer::Of((place - 1)->settings).kind == LayerKind::Paint)
				--place;
			place = layers.insert(place, {LayerSettings(kind, NextLayerId(heightmap)), {}});
			editor.ground.layer = static_cast<int>(place - layers.begin());
		});
		editor.Tell(Editor::What::Tools);
	}

	void RemoveLayer(Editor& editor, int layer)
	{
		ChangeGround(editor, "Remove Layer", false, true, [&](Object&, Heightmap& heightmap) {
			if (layer < 0 || layer >= static_cast<int>(heightmap.layers.size()))
				return;
			heightmap.layers.erase(heightmap.layers.begin() + layer);
			editor.ground.layer = std::min(layer, static_cast<int>(heightmap.layers.size()) - 1);
		});
		editor.Tell(Editor::What::Tools);
	}

	void MoveLayer(Editor& editor, int layer, int up)
	{
		ChangeGround(editor, up > 0 ? "Move Layer Up" : "Move Layer Down", false, true, [&](Object&, Heightmap& heightmap) {
			const int to = layer + up;
			if (std::min(layer, to) < 0 || std::max(layer, to) >= static_cast<int>(heightmap.layers.size()))
				return;
			const auto first = heightmap.layers.begin();
			up > 0 ? std::rotate(first + layer, first + layer + 1, first + to + 1) : std::rotate(first + to, first + layer, first + layer + 1);
			editor.ground.layer = to;
		});
		editor.Tell(Editor::What::Tools);
	}

	void ResizeActiveGround(Editor& editor, bool again, double sizeX, double sizeY, double spacing)
	{
		if (const auto* active = editor.Active(); active && !active->locked)
			editor.ChangeObject("Size", again, active->id, [&](Object& object) { ResizeGround(object, sizeX, sizeY, spacing); });
	}

	void AddGroundMaterial(Editor& editor, const std::string& material)
	{
		ChangeGround(editor, "Add Material", false, false, [&](Object& object, Heightmap&) {
			auto materials = GroundMaterials(object);
			materials.push_back(material);
			auto settings = object.settings ? *object.settings : gmx::editor::Settings();
			SetGroundMaterials(settings, materials);
			object.settings = std::make_shared<const gmx::editor::Settings>(std::move(settings));
			editor.ground.slot = static_cast<int>(materials.size()) - 1;
		});
		editor.Tell(Editor::What::Tools);
	}

	namespace
	{
		/// The brush's circle, and strokes where it is
		class GroundHandles final : public Handles
		{
		public:
			void Draw(const Editor& editor, const ViewState& view, const MarkColors&, ViewShapes& shapes) const override
			{
				const auto ground = Of(editor);
				if (!ground || over_ != &view)
					return;
				if (const auto at = GroundAt(editor, *ground, editor.pointer))
					DrawRing(*ground, *at, RadiusAt(editor.ground, *ground, *at, view) / ScaleOf(*ground), editor.ground.strengths[static_cast<std::size_t>(*GroundToolOf(editor.tool))], shapes);
			}

			bool Hover(const Editor& editor, const Pointer& at) override
			{
				over_ = Of(editor) ? at.view : nullptr;
				return over_ != nullptr;
			}
			void Leave() override { over_ = nullptr; }
			bool Always(const Editor& editor) const override { return Of(editor) != nullptr; }

			OperationPtr Grab(const Editor& editor, const Pointer& at) override
			{
				const auto ground = Of(editor);
				const auto hit = ground && !ground->locked ? GroundAt(editor, *ground, at) : std::nullopt;
				if (!hit)
					return nullptr;
				const auto tool = *GroundToolOf(editor.tool);
				const auto& brushes = editor.ground;
				GroundBrush brush;
				brush.tool = tool;
				brush.radius = RadiusAt(brushes, *ground, *hit, *at.view);
				brush.smooths = at.shift && tool != GroundTool::Holes;
				brush.strength = brushes.strengths[static_cast<std::size_t>(brush.smooths ? GroundTool::Smooth : tool)];
				brush.falloff = brushes.falloff;
				brush.turned = at.ctrl;
				brush.slot = std::clamp(brushes.slot, 0, static_cast<int>(GroundMaterials(*ground).size()) - 1);
				return std::make_unique<GroundStrokeOperation>(ground->id, brush, brushes.layer, brushes.radiusPressure, brushes.strengthPressure);
			}

		private:
			const ViewState* over_ = nullptr;

			static ObjectPtr Of(const Editor& editor) { return GroundToolOf(editor.tool) ? SculptedGround(editor) : nullptr; }
		};
	}

	namespace
	{
		Property ChoiceOf(Property::Kind kind, std::vector<Choice> choices, std::string now, std::function<void(const std::string&)> set)
		{
			Property property;
			property.kind = kind;
			property.choices = std::move(choices);
			property.value = std::move(now);
			property.set = [set = std::move(set)](const Value& to, bool) { set(std::get<std::string>(to)); };
			return property;
		}

		std::string ShortName(const std::string& material) { return material.substr(material.rfind('/') + 1); }

		PropertyPanels BrushPanels(Editor& editor)
		{
			const auto ground = SculptedGround(editor);
			const auto tool = GroundToolOf(editor.tool);
			if (!ground || !tool)
				return {};
			auto& brushes = editor.ground;
			PropertyPanel settings{"Brush Settings", {}, true, nullptr, nullptr};
			settings.rows.push_back(BrushRow({GroundRadius(editor), BrushPen(editor, brushes.radiusPressure)}));
			settings.rows.push_back(BrushRow({BrushButtons({{"view", "View"}, {"scene", "Scene"}}, brushes.inUnits ? "scene" : "view", [&editor](const std::string& to) {
				editor.ground.inUnits = to == "scene";
				editor.Tell(Editor::What::Tools);
				editor.Tell(Editor::What::View);
			})}));
			// a hole is one or isn't
			if (tool != GroundTool::Holes)
				settings.rows.push_back(BrushRow({GroundStrength(editor), BrushPen(editor, brushes.strengthPressure)}));
			PropertyPanels panels{std::move(settings)};
			if (tool == GroundTool::Paint)
			{
				auto& materials = panels.emplace_back(PropertyPanel{"Materials", {}, true, nullptr, nullptr});
				materials.add = [&editor] { AddGroundMaterial(editor, editor.Material()); };
				PropertyRow list;
				list.form = PropertyRow::Form::List;
				list.pictures = true;
				for (const auto& material : GroundMaterials(*ground))
					list.lines.push_back({material, ShortName(material)});
				list.picked = std::clamp(brushes.slot, 0, static_cast<int>(list.lines.size()) - 1);
				list.pick = [&editor](int line) {
					editor.ground.slot = line;
					editor.Tell(Editor::What::Tools);
				};
				materials.rows.push_back(std::move(list));
			}
			if (tool != GroundTool::Holes)
			{
				panels.push_back(FalloffPanel(brushes.falloff, [&editor] { editor.Tell(Editor::What::Tools); }));
				panels.back().open = false;
			}
			return panels;
		}

		/// Of a layer's settings: "" for none
		std::string TextIn(const gmx::editor::Settings& settings, std::string_view key)
		{
			const auto* found = FindSetting(settings, key);
			return found ? *found : std::string();
		}

	}

	std::string GroundBrushes::Text() const
	{
		std::string text = std::string(inUnits ? "1" : "0") + " " + NumberText(radius) + " " + NumberText(pixels) + " " + (radiusPressure ? "1" : "0") + " " + (strengthPressure ? "1" : "0") + " " +
			NumberText(static_cast<int>(falloff));
		for (const double strength : strengths)
			text += " " + NumberText(strength);
		return text;
	}

	void GroundBrushes::Read(const std::string& text)
	{
		std::vector<double> numbers;
		for (std::size_t at = 0; at < text.size();)
		{
			const auto end = std::min(text.find(' ', at), text.size());
			const auto number = ParseNumber(text.substr(at, end - at));
			if (!number)
				return;
			numbers.push_back(*number);
			at = end + 1;
		}
		if (numbers.size() != 6 + strengths.size())
			return;
		inUnits = numbers[0] != 0.0;
		radius = std::clamp(numbers[1], LeastRadius, MostRadius);
		pixels = std::clamp(numbers[2], LeastRadius, MostPixels);
		radiusPressure = numbers[3] != 0.0;
		strengthPressure = numbers[4] != 0.0;
		falloff = static_cast<Falloff>(std::clamp(numbers[5], 0.0, static_cast<double>(Falloff::Constant)));
		for (std::size_t i = 0; i < strengths.size(); ++i)
			strengths[i] = std::clamp(numbers[6 + i], 0.0, 1.0);
	}

	Property GroundRadius(Editor& editor)
	{
		const auto& brushes = editor.ground;
		// most of the slider for what's used most
		return BrushNumber("Radius", brushes.inUnits ? brushes.radius : brushes.pixels, GroundBrushes::LeastRadius, brushes.inUnits ? 16384.0 : GroundBrushes::MostPixels, 3.0, [&editor](double to) {
			(editor.ground.inUnits ? editor.ground.radius : editor.ground.pixels) = to;
			editor.Tell(Editor::What::Tools);
			editor.Tell(Editor::What::View);
		});
	}

	Property GroundStrength(Editor& editor)
	{
		return BrushNumber("Strength", StrengthNow(editor), 0.0, 1.0, 1.0, [&editor](double to) {
			StrengthNow(editor) = to;
			editor.Tell(Editor::What::Tools);
		});
	}

	PropertyPanels GroundPanels(Editor& editor)
	{
		if (!HasGround(editor))
			return {};
		const auto& ground = *editor.Active();
		const auto& heightmap = std::get<HeightmapPtr>(ground.shape);
		if (!heightmap)
			return {};
		// one this big takes a while
		const bool atEnd = static_cast<std::size_t>(heightmap->grid.pointsX) * heightmap->grid.pointsY > MostWhileDragged;
		PropertyPanel layers{"Layers", {}, true, nullptr, nullptr};
		layers.add = [&editor] {
			auto add = [&editor](const char* text, LayerKind kind) { return MenuItem{{}, text, {}, [&editor, kind] { AddLayer(editor, kind); }}; };
			const Menu kinds{add("Paint", LayerKind::Paint), add("Noise", LayerKind::Noise), add("Elevation", LayerKind::Elevation)};
			if (editor.window.popup)
				editor.window.popup(kinds);
		};
		const int picked = PickedLayer(editor, ground);
		layers.remove = [&editor, picked] { RemoveLayer(editor, picked); };
		const auto lines = LayersOf(ground);
		PropertyRow list;
		list.form = PropertyRow::Form::List;
		for (const auto& line : lines)
		{
			auto strength = NumberText(std::round(line.strength * 100.0) / 100.0);
			if (strength.find('.') == strength.npos)
				strength += ".00";
			else if (strength.find('.') + 2 == strength.size())
				strength += "0";
			list.lines.push_back({line.name, strength});
			list.icons.push_back(line.icon);
			list.eyes.push_back(line.shown);
		}
		const int count = static_cast<int>(lines.size());
		list.picked = count - 1 - picked;
		list.pick = [&editor, count](int line) {
			editor.ground.layer = count - 1 - line;
			editor.Tell(Editor::What::Tools);
		};
		list.look = [&editor, count, lines](int line) {
			const bool shown = lines[static_cast<std::size_t>(line)].shown;
			ChangeLayer(editor, shown ? "Hide Layer" : "Show Layer", false, count - 1 - line, [shown](gmx::editor::Settings& settings) { SetSetting(settings, "shown", shown ? "0" : "1"); });
		};
		list.move = [&editor, count](int from, int to) { MoveLayer(editor, count - 1 - from, from - to); };
		if (count > 0)
			layers.rows.push_back(std::move(list));
		PropertyPanels panels;
		if (picked >= 0)
		{
			const auto& settings = heightmap->layers[static_cast<std::size_t>(picked)].settings;
			const auto layer = GroundLayer::Of(settings);
			auto put = [&editor, picked](std::string name, std::string key) {
				return [&editor, picked, name = std::move(name), key = std::move(key)](const std::string& to, bool again) {
					ChangeLayer(editor, name, again, picked, [&](gmx::editor::Settings& changed) { SetSetting(changed, key, to); });
				};
			};
			auto number = [&](const char* label, const char* key, double value, double least, double most, double step) {
				auto property = NumberOf(value, least, most, step, [set = put(label, key)](double to, bool again) { set(NumberText(to), again); });
				property.atEnd = atEnd;
				return RowOf(label, std::move(property));
			};
			auto strength = BrushNumber("", layer.strength, 0.0, 1.0, 1.0, nullptr);
			strength.set = [set = put("Strength", "opacity")](const Value& to, bool again) { set(NumberText(std::get<double>(to)), again); };
			strength.atEnd = atEnd;
			layers.rows.push_back(RowOf("Strength", std::move(strength)));
			layers.rows.push_back(RowOf("Blend", ChoiceOf(Property::Kind::Choice, {{"add", "Add"}, {"replace", "Replace"}}, layer.replaces ? "replace" : "add",
				[set = put("Blend", "blend")](const std::string& to) { set(to, false); })));
			panels.push_back(std::move(layers));
			if (layer.kind == LayerKind::Noise)
			{
				auto& noise = panels.emplace_back(PropertyPanel{"Noise", {}, true, nullptr, nullptr});
				noise.rows.push_back(RowOf("Type", ChoiceOf(Property::Kind::Choice, {{"smooth", "Smooth"}, {"ridged", "Ridged"}}, layer.ridged ? "ridged" : "smooth",
					[set = put("Type", "noise")](const std::string& to) { set(to, false); })));
				noise.rows.push_back(number("Size", "noisesize", layer.noiseSize, 1.0, 1.0e7, std::max(layer.noiseSize * 0.05, 1.0)));
				// a layer without heights has none
				auto height = NumberOf(layer.affects & GroundLayer::Heights ? layer.noiseHeight : 0.0, -1.0e6, 1.0e6, 32.0, [&editor, picked](double to, bool again) {
					ChangeLayer(editor, "Height", again, picked, [&](gmx::editor::Settings& changed) {
						SetSetting(changed, "noiseheight", NumberText(to));
						SetSetting(changed, "affects", NumberText((GroundLayer::Of(changed).affects & ~1u) | (to != 0.0 ? 1u : 0u)));
					});
				});
				height.atEnd = atEnd;
				noise.rows.push_back(RowOf("Height", std::move(height)));
				auto detail = number("Detail", "noisedetail", layer.noiseDetail, 1.0, 12.0, 1.0);
				detail.fields.front().wholeSteps = true;
				noise.rows.push_back(std::move(detail));
				auto seed = number("Seed", "noiseseed", layer.noiseSeed, 0.0, 1.0e6, 1.0);
				seed.fields.front().wholeSteps = true;
				noise.rows.push_back(std::move(seed));
				std::vector<Choice> materials{{"", "None"}};
				const auto names = GroundMaterials(ground);
				for (std::size_t slot = 0; slot < names.size(); ++slot)
					materials.push_back({std::to_string(slot), ShortName(names[slot])});
				noise.rows.push_back(RowOf("Material", ChoiceOf(Property::Kind::Choice, std::move(materials), layer.affects & GroundLayer::Materials ? std::to_string(layer.slot) : "",
					[&editor, picked](const std::string& to) {
						ChangeLayer(editor, "Material", false, picked, [&](gmx::editor::Settings& changed) {
							SetSetting(changed, "affects", NumberText((GroundLayer::Of(changed).affects & ~2u) | (to.empty() ? 0u : 2u)));
							if (!to.empty())
								SetSetting(changed, "material", to);
						});
					})));
				auto slope = [&](bool end) {
					auto property = NumberOf(end ? layer.steepTo : layer.steepFrom, 0.0, 90.0, 1.0, [&editor, picked, end](double to, bool again) {
						ChangeLayer(editor, "Slope", again, picked, [&](gmx::editor::Settings& changed) {
							const auto now = GroundLayer::Of(changed);
							SetSetting(changed, "slope", NumberText(end ? now.steepFrom : to) + " " + NumberText(end ? to : now.steepTo));
						});
					});
					property.unit = "\u00b0";
					property.atEnd = atEnd;
					return property;
				};
				auto slopes = RowOf("Slope", slope(false));
				slopes.fields.push_back(slope(true));
				noise.rows.push_back(std::move(slopes));
			}
			else if (layer.kind == LayerKind::Elevation)
			{
				auto& elevation = panels.emplace_back(PropertyPanel{"Elevation", {}, true, nullptr, nullptr});
				Property image;
				image.kind = Property::Kind::Button;
				const auto source = TextIn(settings, "source");
				image.name = source.empty() ? "Open" : source.substr(source.find_last_of("/\\") + 1);
				if (editor.window.pickFile)
					image.set = [&editor, picked](const Value&, bool) { TakeElevation(editor, picked); };
				elevation.rows.push_back(RowOf("Image", std::move(image)));
				if (layer.ranged)
				{
					elevation.rows.push_back(number("Low", "low", layer.low, -1.0e6, 1.0e6, 64.0));
					elevation.rows.push_back(number("High", "high", layer.high, -1.0e6, 1.0e6, 64.0));
				}
			}
		}
		else
			panels.push_back(std::move(layers));

		PropertyPanel size{"Size", {}, true, nullptr, nullptr};
		const auto now = GroundSizeOf(ground, heightmap->grid);
		auto part = [&](const char* label, double value, int which) {
			auto property = NumberOf(value, which == 2 ? 1.0 : 2.0, which == 2 ? 65536.0 : 33554432.0, which == 2 ? 1.0 : 1024.0, [&editor, now, which](double to, bool) {
				ResizeActiveGround(editor, false, which == 0 ? to : now.sizeX, which == 1 ? to : now.sizeY, which == 2 ? to : now.stepX);
			});
			property.atEnd = true;
			size.rows.push_back(RowOf(label, std::move(property)));
		};
		part("X", now.sizeX, 0);
		part("Y", now.sizeY, 1);
		part("Spacing", now.stepX, 2);
		panels.push_back(std::move(size));
		if (ground.locked)
		{
			for (auto& panel : panels)
			{
				panel.add = panel.remove = nullptr;
				for (auto& row : panel.rows)
				{
					row.look = nullptr;
					row.move = nullptr;
					for (auto& field : row.fields)
						field.set = nullptr;
				}
			}
		}
		return panels;
	}

	void AddTerrainMode(Editor& editor)
	{
		editor.handles.push_back(std::make_unique<GroundHandles>());
		auto sculpting = [&editor] { return SculptedGround(editor) != nullptr; };
		constexpr auto* place = "Terrain";
		for (const auto& info : Tools)
		{
			editor.commands.Add({info.id, info.text, place, ParseKeys(info.keys), info.icon, [&editor, id = info.id] {
				editor.tool = editor.ground.tool = id;
				editor.Tell(Editor::What::Tools);
				editor.Tell(Editor::What::View);
			}, sculpting, [&editor, id = info.id] { return editor.tool == id; }});
			editor.toolPanels[info.id] = [&editor] { return BrushPanels(editor); };
		}
		auto brush = [&editor, sculpting] { return sculpting() && GroundToolOf(editor.tool) && editor.pointer.view; };
		auto size = [&editor](bool strength) {
			return [&editor, strength] {
				auto& brushes = editor.ground;
				BrushDial dial;
				if (strength)
					dial = {[&editor] { return StrengthNow(editor); }, [&editor](double to) { StrengthNow(editor) = std::clamp(to, 0.0, 1.0); }, nullptr};
				else if (brushes.inUnits)
				{
					dial = {[&brushes] { return brushes.radius; }, [&brushes](double to) { brushes.radius = std::clamp(to, GroundBrushes::LeastRadius, GroundBrushes::MostRadius); },
						[](const Editor& in, const Pointer& at) {
							const auto ground = SculptedGround(in);
							return PixelAt(*ground, GroundAt(in, *ground, at), *at.view);
						}};
				}
				else
					dial = {[&brushes] { return brushes.pixels; }, [&brushes](double to) { brushes.pixels = std::clamp(to, GroundBrushes::LeastRadius, GroundBrushes::MostPixels); }, nullptr};
				editor.Start(std::make_unique<BrushSizeOperation>(std::move(dial), strength));
			};
		};
		editor.commands.Add({"ground.radius", "Radius", place, ParseKeys("F"), {}, size(false), brush});
		editor.commands.Add({"ground.strength", "Strength", place, ParseKeys("Shift F"), {}, size(true), brush});
		for (const bool bigger : {false, true})
		{
			editor.commands.Add({bigger ? "ground.bigger" : "ground.smaller", bigger ? "Bigger Brush" : "Smaller Brush", place, ParseKeys(bigger ? "]" : "["), {}, [&editor, bigger] {
				auto& brushes = editor.ground;
				auto& radius = brushes.inUnits ? brushes.radius : brushes.pixels;
				radius = std::clamp(bigger ? radius / 0.9 : radius * 0.9, GroundBrushes::LeastRadius, brushes.inUnits ? GroundBrushes::MostRadius : GroundBrushes::MostPixels);
				editor.Tell(Editor::What::Tools);
				editor.Tell(Editor::What::View);
			}, sculpting, nullptr, true});
		}

		auto materials = [&editor] { return std::vector<std::string>{editor.picked[0].empty() ? "nature/grassfloor002a" : editor.picked[0]}; };
		editor.commands.Add({"add.heightmap", "Heightmap", "Object Mode", {}, "heightmap", [&editor, materials] { editor.Start(std::make_unique<AddGroundOperation>(materials())); },
			[&editor] { return editor.mode == Mode::Object; }});
		editor.commands.Add({"add.heightmap_image", "Heightmap from Image...", "Object Mode", {}, {}, [&editor, materials] {
			const auto file = editor.window.pickFile("Heightmap from Image", ImageFilter);
			if (file.empty())
				return;
			auto picture = ReadHeightPicture(file);
			if (!picture)
				return editor.window.say(picture.error());
			editor.Start(std::make_unique<AddGroundOperation>(materials(), TextOf(file), std::move(*picture)));
		}, [&editor] { return editor.mode == Mode::Object && editor.window.pickFile && editor.window.say; }});
		auto isGround = [&editor] { return HasGround(editor); };
		// a heightmap has no Edit Mode for Tab to go to
		editor.commands.Add({"ground.sculpt_mode", "Sculpt Mode", place, ParseKeys("Tab"), "sculpt", [&editor] { editor.SetMode(editor.mode == Mode::Sculpt ? Mode::Object : Mode::Sculpt); }, isGround});
		// meshes have it too
		if (const auto* mode = editor.commands.Find("mode.sculpt"))
		{
			auto both = *mode;
			both.canRun = [isGround, mesh = mode->canRun] { return isGround() || (mesh && mesh()); };
			editor.commands.Add(std::move(both));
		}
	}
}

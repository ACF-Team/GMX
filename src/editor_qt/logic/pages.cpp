#include "editor_qt/logic/pages.h"

#include "editor/bounds.h"
#include "editor_qt/logic/numbers.h"
#include "editor_qt/logic/transform.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <variant>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		constexpr const char* Axes[] = {"X", "Y", "Z"};
		/// How far from the middle a map goes
		constexpr double Farthest = 16777216.0;

		Property Number(std::string name, double value, double step, std::function<void(double, bool)> set)
		{
			Property property;
			property.kind = Property::Kind::Number;
			property.name = std::move(name);
			property.value = value;
			property.step = step;
			if (set)
				property.set = [set = std::move(set)](const Value& to, bool again) { set(std::get<double>(to), again); };
			return property;
		}

		Property Check(bool value, std::function<void(bool)> set)
		{
			Property property;
			property.kind = Property::Kind::Check;
			property.value = value;
			if (set)
				property.set = [set = std::move(set)](const Value& to, bool) { set(std::get<bool>(to)); };
			return property;
		}

		Property Text(std::string value, std::function<void(const std::string&)> set)
		{
			Property property;
			property.value = std::move(value);
			if (set)
				property.set = [set = std::move(set)](const Value& to, bool) { set(std::get<std::string>(to)); };
			return property;
		}

		Property ButtonFor(Editor& editor, const char* command, const char* text)
		{
			Property property;
			property.kind = Property::Kind::Button;
			property.name = text;
			if (editor.commands.CanRun(command))
				property.set = [&editor, command = std::string(command)](const Value&, bool) { editor.commands.Run(command); };
			return property;
		}

		PropertyRow Row(std::string label, std::vector<Property> fields, PropertyRow::Form form = PropertyRow::Form::Labelled)
		{
			PropertyRow row;
			row.label = std::move(label);
			row.fields = std::move(fields);
			row.form = form;
			return row;
		}

		/// A placement's vector, an axis a number. order says which of its parts each axis is
		PropertyRow Vector(Editor& editor, const char* label, const Object& object, Vector3d Placement::*which, const std::array<std::size_t, 3>& order, double step, const char* unit)
		{
			PropertyRow row = Row(label, {}, PropertyRow::Form::Stack);
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				auto part = order[axis];
				auto number = Number(Axes[axis], (object.placement.*which)[part], step, [&editor, id = object.id, which, part, label](double to, bool again) {
					editor.ChangeObject(label, again, id, [&](Object& changed) { (changed.placement.*which)[part] = to; });
				});
				number.unit = unit;
				number.atRight = true;
				number.wholeSteps = editor.snap && which == &Placement::origin;
				const double most = which == &Placement::origin ? Farthest : which == &Placement::angles ? 36000.0 : 2.0 * Farthest;
				number.min = -most;
				number.max = most;
				if (object.locked)
					number.set = nullptr;
				row.fields.push_back(std::move(number));
			}
			return row;
		}

		std::vector<PropertyRow> TransformRows(Editor& editor, const Object& object, bool scale)
		{
			std::vector<PropertyRow> rows;
			rows.push_back(Vector(editor, "Location", object, &Placement::origin, {0, 1, 2}, editor.snap ? editor.grid : 1.0, ""));
			// X turns it around X, an entity's angles have that last
			rows.push_back(Vector(editor, "Rotation", object, &Placement::angles, {2, 0, 1}, 1.0, "\u00b0"));
			if (scale)
				rows.push_back(Vector(editor, "Scale", object, &Placement::scale, {0, 1, 2}, 0.01, ""));
			return rows;
		}

		std::optional<PropertyRow> DimensionsRow(Editor& editor, const Object& object)
		{
			if (std::holds_alternative<std::monostate>(object.shape))
				return std::nullopt;
			const auto own = OwnBoundsOf(object);
			if (own.Empty())
				return std::nullopt;
			auto row = Row("Dimensions", {}, PropertyRow::Form::Stack);
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				const double size = own.Size()[axis];
				auto number = Number(Axes[axis], std::abs(size * object.placement.scale[axis]), editor.snap ? editor.grid : 1.0, [&editor, id = object.id, axis, size](double to, bool again) {
					editor.ChangeObject("Dimensions", again, id, [&](Object& changed) { changed.placement.scale[axis] = to / size; });
				});
				number.min = 0.001;
				number.max = 2.0 * Farthest;
				number.atRight = true;
				number.wholeSteps = editor.snap;
				if (size <= 0.0 || object.locked)
					number.set = nullptr;
				row.fields.push_back(std::move(number));
			}
			return row;
		}

		/// Of the vertices selected in Edit Mode, which move with it
		PropertyRow MedianRow(Editor& editor, const Object& object)
		{
			auto row = Row("Median", {}, PropertyRow::Form::Stack);
			const auto mesh = editor.EditedMesh();
			const auto parts = editor.Parts();
			if (!mesh || !parts || !parts->Fits(*mesh) || parts->Empty())
				return row;
			const auto middle = MedianOf(*mesh, *parts, MatrixOf(object.placement));
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				auto number = Number(Axes[axis], middle[axis], editor.snap ? editor.grid : 1.0, [&editor, axis, parts](double to, bool again) {
					editor.ChangeObject("Move", again, editor.Editing(), [&](Object& changed) {
						const auto& was = std::get<MeshPtr>(changed.shape);
						if (!parts->Fits(*was))
							return;
						Vector3d by;
						by[axis] = to - MedianOf(*was, *parts, MatrixOf(changed.placement))[axis];
						changed.shape = MoveParts(*was, *parts, changed.placement, Motion::Move(by), editor.textureLock);
					});
				});
				number.atRight = true;
				number.wholeSteps = editor.snap;
				number.min = -Farthest;
				number.max = Farthest;
				row.fields.push_back(std::move(number));
			}
			return row;
		}

		const SharedText* KeyOf(const Entity& entity, std::string_view key)
		{
			for (const auto& [name, value] : entity.settings)
			{
				if (name == key)
					return &value;
			}
			return nullptr;
		}

		void ChangeEntity(Editor& editor, std::string_view name, bool again, Id id, const std::function<void(Entity&)>& fn)
		{
			editor.ChangeObject(name, again, id, [&](Object& object) {
				if (!object.entity)
					return;
				auto entity = *object.entity;
				fn(entity);
				object.entity = std::make_shared<const Entity>(std::move(entity));
			});
		}

		void SetKey(Editor& editor, Id id, const std::string& key, const std::string& value, bool again)
		{
			ChangeEntity(editor, key, again, id, [&](Entity& entity) {
				for (auto& [name, was] : entity.settings)
				{
					if (name == key)
					{
						was = value;
						return;
					}
				}
				entity.settings.emplace_back(key, value);
			});
		}

		PropertyPanel KeysPanel(Editor& editor, const Object& object, const EntityInfo* info)
		{
			PropertyPanel panel{"Properties", {}, true, nullptr, nullptr};
			const auto& entity = *object.entity;
			auto add = [&](const EntityInfo::Key& key, const std::string& value) {
				Property property;
				property.kind = key.kind;
				property.value = value;
				property.icon = key.icon;
				property.choices = key.choices;
				if (key.kind == Property::Kind::Number)
				{
					const auto number = ParseNumber(value);
					// text in a number's place is kept as it is
					if (number || value.empty())
						property.value = number.value_or(0.0);
					else
						property.kind = Property::Kind::Text;
				}
				property.set = [&editor, id = object.id, name = key.name](const Value& to, bool again) {
					const auto* text = std::get_if<std::string>(&to);
					SetKey(editor, id, name, text ? *text : NumberText(std::get<double>(to)), again);
				};
				panel.rows.push_back(Row(key.text, {std::move(property)}));
			};
			if (info)
			{
				for (const auto& key : info->keys)
				{
					const auto* value = KeyOf(entity, key.name);
					add(key, value ? value->Str() : key.fallback);
				}
			}
			for (const auto& [name, value] : entity.settings)
			{
				if (name == "spawnflags" && info && !info->flags.empty())
					continue;
				if (!info || std::ranges::none_of(info->keys, [&](const EntityInfo::Key& key) { return key.name == name; }))
					add({name.Str(), name.Str(), Property::Kind::Text, {}, {}, {}}, value);
			}
			return panel;
		}

		PropertyPanel FlagsPanel(Editor& editor, const Object& object, const EntityInfo& info)
		{
			PropertyPanel panel{"Flags", {}, true, nullptr, nullptr};
			std::uint32_t flags = 0;
			if (const auto* value = KeyOf(*object.entity, "spawnflags"))
				flags = static_cast<std::uint32_t>(std::clamp(ParseNumber(*value).value_or(0.0), 0.0, 4294967295.0));
			else
			{
				for (const auto& flag : info.flags)
					flags |= flag.fallback ? flag.bit : 0;
			}
			for (const auto& flag : info.flags)
			{
				panel.rows.push_back(Row(flag.text, {Check((flags & flag.bit) != 0, [&editor, id = object.id, flags, bit = flag.bit](bool on) {
					SetKey(editor, id, "spawnflags", NumberText(on ? flags | bit : flags & ~bit), false);
				})}));
			}
			return panel;
		}

		PropertyPanel OutputsPanel(Editor& editor, const Object& object, const EntityInfo* info)
		{
			PropertyPanel panel{"Outputs", {}, true, nullptr, nullptr};
			panel.add = [&editor, id = object.id, name = info && !info->outputs.empty() ? info->outputs.front() : std::string()] {
				const auto count = editor.Map().Objects().Find(id)->entity->outputs.size();
				editor.pickedOutput = static_cast<int>(count);
				ChangeEntity(editor, "Outputs", false, id, [&](Entity& entity) { entity.outputs.push_back({name, {}, {}, {}, 0.0, -1}); });
			};
			const auto& outputs = object.entity->outputs;
			if (outputs.empty())
				return panel;
			auto list = Row({}, {}, PropertyRow::Form::List);
			for (const auto& output : outputs)
				list.lines.push_back({output.name.Str(), output.target.Str(), output.input.Str()});
			list.picked = editor.pickedOutput;
			list.pick = [&editor](int line) {
				editor.pickedOutput = editor.pickedOutput == line ? -1 : line;
				editor.Tell(Editor::What::Tools);
			};
			panel.rows.push_back(std::move(list));

			const auto picked = static_cast<std::size_t>(editor.pickedOutput);
			if (editor.pickedOutput < 0 || picked >= outputs.size())
				return panel;
			const auto& output = outputs[picked];
			auto change = [&editor, id = object.id, picked](bool again, const std::function<void(Output&)>& fn) {
				ChangeEntity(editor, "Outputs", again, id, [&](Entity& entity) {
					if (picked < entity.outputs.size())
						fn(entity.outputs[picked]);
				});
			};
			auto text = [&](const char* label, SharedText Output::*which) {
				panel.rows.push_back(Row(label, {Text((output.*which).Str(), [change, which](const std::string& to) { change(false, [&](Output& changed) { changed.*which = to; }); })}));
			};
			text("My Output", &Output::name);
			text("Target Entity", &Output::target);
			text("Target Input", &Output::input);
			text("Parameter", &Output::parameter);
			auto delay = Number({}, output.delay, 0.1, [change](double to, bool again) { change(again, [&](Output& changed) { changed.delay = to; }); });
			delay.min = 0.0;
			panel.rows.push_back(Row("Delay", {std::move(delay)}));
			panel.rows.push_back(Row("Only Once", {Check(output.times == 1, [change](bool on) { change(false, [&](Output& changed) { changed.times = on ? 1 : -1; }); })}));
			auto remove = Property{};
			remove.kind = Property::Kind::Button;
			remove.name = "Delete";
			remove.set = [&editor, id = object.id, picked](const Value&, bool) {
				editor.pickedOutput = -1;
				ChangeEntity(editor, "Outputs", false, id, [&](Entity& entity) { entity.outputs.erase(entity.outputs.begin() + static_cast<std::ptrdiff_t>(picked)); });
			};
			panel.rows.push_back(Row({}, {std::move(remove)}));
			return panel;
		}

		PropertyPanel InputsPanel(Editor& editor, const Object& object)
		{
			PropertyPanel panel{"Inputs", {}, false, nullptr, nullptr};
			const auto* name = KeyOf(*object.entity, "targetname");
			panel.fill = [&editor, name = name ? *name : SharedText()] {
				std::vector<PropertyRow> rows;
				auto list = Row({}, {}, PropertyRow::Form::List);
				for (const auto& each : name.empty() ? std::vector<ObjectPtr>() : editor.SendersTo(name))
				{
					for (const auto& output : each->entity->outputs)
					{
						if (output.target == name)
							list.lines.push_back({each->name.Str(), output.name.Str(), output.input.Str()});
					}
				}
				if (!list.lines.empty())
					rows.push_back(std::move(list));
				return rows;
			};
			return panel;
		}

		PropertyRow ClassRow(Editor& editor, const Object& object)
		{
			Property property;
			property.kind = Property::Kind::Choice;
			property.value = object.entity->classname.Str();
			for (const auto& [name, info] : editor.entities.All())
				property.choices.push_back({name, name});
			property.set = [&editor, id = object.id](const Value& to, bool) {
				ChangeEntity(editor, "Class", false, id, [&](Entity& entity) { entity.classname = std::get<std::string>(to); });
			};
			return Row({}, {std::move(property)}, PropertyRow::Form::Wide);
		}

		/// Every face with a material of a mesh
		void ChangeMappings(Editor& editor, Id id, int slot, bool again, const std::function<void(hammermesh::FaceMapping&)>& fn)
		{
			editor.ChangeObject("Mapping", again, id, [&](Object& object) {
				const auto* mesh = std::get_if<MeshPtr>(&object.shape);
				if (!mesh || !*mesh)
					return;
				auto changed = **mesh;
				bool any = false;
				for (std::uint32_t face = 0; face < changed.FaceCount(); ++face)
				{
					if (changed.Material(face) != static_cast<std::uint32_t>(slot))
						continue;
					auto mapping = changed.Mapping(face);
					const auto was = mapping;
					fn(mapping);
					if (mapping == was)
						continue;
					changed.SetMapping(face, mapping);
					any = true;
				}
				if (any)
					object.shape = std::make_shared<const hammermesh::MeshData>(std::move(changed));
			});
		}

		void TurnMapping(hammermesh::FaceMapping& mapping, double degrees)
		{
			const double by = (degrees - mapping.rotation) * std::numbers::pi / 180.0;
			const Vector3d u{mapping.uAxis[0], mapping.uAxis[1], mapping.uAxis[2]}, v{mapping.vAxis[0], mapping.vAxis[1], mapping.vAxis[2]};
			const auto turnedU = u * std::cos(by) + v * std::sin(by), turnedV = v * std::cos(by) - u * std::sin(by);
			for (int i = 0; i < 3; ++i)
			{
				mapping.uAxis[i] = static_cast<float>(turnedU[static_cast<std::size_t>(i)]);
				mapping.vAxis[i] = static_cast<float>(turnedV[static_cast<std::size_t>(i)]);
			}
			mapping.rotation = static_cast<float>(degrees);
		}

		Page MaterialPage(Editor& editor, const Object& object, Page page)
		{
			const auto* found = std::get_if<MeshPtr>(&object.shape);
			if (!found || !*found)
				return page;
			const auto& mesh = **found;
			auto slots = Row({}, {}, PropertyRow::Form::List);
			slots.pictures = true;
			for (const auto& material : mesh.materials)
				slots.lines.push_back({material});
			slots.picked = editor.materialSlot;
			slots.pick = [&editor, names = mesh.materials](int line) {
				editor.materialSlot = line;
				// Assign and the tools take it from here
				editor.Pick(0, names[static_cast<std::size_t>(line)]);
			};
			if (!slots.lines.empty())
				page.top.push_back(std::move(slots));
			if (editor.mode == Mode::Edit)
			{
				page.top.push_back(Row({}, {ButtonFor(editor, "material.assign", "Assign"), ButtonFor(editor, "material.select", "Select"),
					ButtonFor(editor, "material.deselect", "Deselect")}, PropertyRow::Form::Wide));
			}

			const int slot = editor.materialSlot;
			hammermesh::FaceMapping mapping = mesh.defaultMapping;
			for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
			{
				if (mesh.Material(face) == static_cast<std::uint32_t>(slot))
				{
					mapping = mesh.Mapping(face);
					break;
				}
			}
			const bool uv = mapping.mapping == hammermesh::UvMapping;
			PropertyPanel panel{"Mapping", {}, true, nullptr, nullptr};
			Property align;
			align.kind = Property::Kind::Buttons;
			align.choices = {{"world", "World"}, {"face", "Face"}, {"uv", "UV"}};
			align.value = std::string(uv ? "uv" : "world");
			panel.rows.push_back(Row("Align", {std::move(align)}));
			auto number = [&](double value, double step, std::function<void(hammermesh::FaceMapping&, double)> put) {
				auto property = Number({}, value, step, [&editor, id = object.id, slot, put = std::move(put)](double to, bool again) {
					ChangeMappings(editor, id, slot, again, [&](hammermesh::FaceMapping& changed) { put(changed, to); });
				});
				// no farther than floats go
				property.min = -Farthest;
				property.max = Farthest;
				if (uv)
					property.set = nullptr;
				return property;
			};
			panel.rows.push_back(Row("Scale", {number(mapping.scale[0], 0.01, [](auto& m, double to) { m.scale[0] = static_cast<float>(to); }),
				number(mapping.scale[1], 0.01, [](auto& m, double to) { m.scale[1] = static_cast<float>(to); })}));
			panel.rows.push_back(Row("Shift", {number(mapping.uAxis[3], 1.0, [](auto& m, double to) { m.uAxis[3] = static_cast<float>(to); }),
				number(mapping.vAxis[3], 1.0, [](auto& m, double to) { m.vAxis[3] = static_cast<float>(to); })}));
			auto rotation = number(mapping.rotation, 1.0, [](auto& m, double to) { TurnMapping(m, to); });
			rotation.unit = "\u00b0";
			panel.rows.push_back(Row("Rotation", {std::move(rotation)}));
			panel.rows.push_back(Row("Justify", {ButtonFor(editor, "material.left", "L"), ButtonFor(editor, "material.right", "R"), ButtonFor(editor, "material.top", "T"),
				ButtonFor(editor, "material.bottom", "B"), ButtonFor(editor, "material.center", "C")}));
			panel.rows.push_back(Row({}, {ButtonFor(editor, "material.fit", "Fit")}));
			panel.rows.push_back(Row("Treat as One", {Check(true, nullptr)}));
			page.panels.push_back(std::move(panel));
			return page;
		}
	}

	Vector3d MedianOf(const Object& object, const MeshParts& parts)
	{
		const auto* mesh = std::get_if<MeshPtr>(&object.shape);
		if (!mesh || !*mesh || !parts.Fits(**mesh))
			return object.placement.origin;
		return parts.Vertices().empty() ? object.placement.origin : MedianOf(**mesh, parts, MatrixOf(object.placement));
	}

	std::string IconOf(const Object& object)
	{
		if (IsFolder(object))
			return "folder";
		if (object.entity)
		{
			const auto& name = object.entity->classname.Str();
			if (name.starts_with("light"))
				return "light";
			if (name.starts_with("trigger"))
				return "trigger";
			if (name.starts_with("info_player"))
				return "player";
			if (name.starts_with("logic"))
				return "connections";
			if (name.starts_with("ambient"))
				return "sound";
			if (name.starts_with("func_door"))
				return "door";
			return "entity";
		}
		return std::holds_alternative<CurvePtr>(object.shape) ? "curve" : std::holds_alternative<HeightmapPtr>(object.shape) ? "heightmap" : "box";
	}

	std::string TypeOf(const Object& object)
	{
		if (object.entity)
			return object.entity->classname.Str();
		// by Shape's order
		constexpr const char* names[] = {"", "Mesh", "Curve", "Heightmap", "Buildings", "Foliage", "Instances"};
		return names[object.shape.index()];
	}

	std::string TitleOf(const Object& object)
	{
		return object.name.Str().empty() ? TypeOf(object) : object.name.Str();
	}

	std::vector<TabInfo> TabsFor(const Editor& editor)
	{
		const auto* object = editor.Active();
		if (!object)
			return {};
		std::vector<TabInfo> tabs{{Tab::Object, "object", "Object"}};
		if (object->entity)
		{
			tabs.push_back({Tab::Entity, "entity", "Entity"});
			tabs.push_back({Tab::Connections, "connections", "Connections"});
		}
		if (const auto* mesh = std::get_if<MeshPtr>(&object->shape); mesh && *mesh)
			tabs.push_back({Tab::Material, "material", "Material"});
		return tabs;
	}

	Page PageFor(Editor& editor, Tab tab)
	{
		const auto* object = editor.Active();
		if (!object)
			return {};
		Page page{IconOf(*object), TitleOf(*object), {}, {}};
		const auto* info = object->entity ? editor.entities.Find(object->entity->classname) : nullptr;
		switch (tab)
		{
		case Tab::Object:
			page.top.push_back(Row({}, {Text(object->name.Str(), [&editor, id = object->id](const std::string& to) {
				editor.ChangeObject("Rename", false, id, [&](Object& changed) { changed.name = to; });
			})}, PropertyRow::Form::Wide));
			if (!IsFolder(*object))
				page.panels.push_back({"Transform", TransformRows(editor, *object, true), true, nullptr, nullptr});
			break;
		case Tab::Entity:
			if (!object->entity)
				break;
			page.top.push_back(ClassRow(editor, *object));
			page.panels.push_back(KeysPanel(editor, *object, info));
			if (info && !info->flags.empty())
				page.panels.push_back(FlagsPanel(editor, *object, *info));
			page.panels.push_back(OutputsPanel(editor, *object, info));
			page.panels.push_back(InputsPanel(editor, *object));
			break;
		case Tab::Connections:
			if (!object->entity)
				break;
			page.panels.push_back(OutputsPanel(editor, *object, info));
			page.panels.push_back(InputsPanel(editor, *object));
			page.panels.back().open = true;
			break;
		case Tab::Material:
			return MaterialPage(editor, *object, std::move(page));
		default:
			break;
		}
		return page;
	}

	PropertyPanels SidebarPanels(Editor& editor, ViewState& view, int tab)
	{
		if (tab == 0)
		{
			// as it's being changed
			editor.UpdateStage();
			const auto object = editor.ShownActive();
			if (!object || IsFolder(*object))
				return {};
			if (editor.mode == Mode::Edit)
			{
				auto row = MedianRow(editor, *object);
				if (row.fields.empty())
					return {};
				return {{"Transform", {std::move(row)}, true, nullptr, nullptr}};
			}
			auto rows = TransformRows(editor, *object, false);
			if (auto dimensions = DimensionsRow(editor, *object))
				rows.push_back(std::move(*dimensions));
			return {{"Transform", std::move(rows), true, nullptr, nullptr}};
		}
		if (tab == 1)
		{
			if (const auto own = editor.toolPanels.find(editor.tool); own != editor.toolPanels.end())
				return own->second();
			const auto* tool = editor.commands.Find(editor.tool);
			auto grid = Number({}, editor.grid, 1.0, [&editor](double to, bool) { editor.SetGrid(to); });
			grid.min = 0.125;
			return {{tool ? tool->text : "Tool", {Row("Snap to Grid", {Check(editor.snap, [&editor](bool) { editor.commands.Run("snap.toggle"); })}), Row("Grid", {std::move(grid)})},
				true, nullptr, nullptr}};
		}
		auto fov = Number({}, view.camera.fov, 1.0, [&editor, &view](double to, bool) {
			view.camera.fov = to;
			editor.Tell(Editor::What::View);
		});
		fov.min = 10.0;
		fov.max = 140.0;
		fov.unit = "\u00b0";
		PropertyPanel panel{"View", {Row("Field of View", {std::move(fov)})}, true, nullptr, nullptr};
		if (view.camera.orthographic)
		{
			panel.rows.push_back(Row("Clip Start", {Number({}, view.camera.cut.value_or(0.0), editor.grid, [&editor, &view](double to, bool) {
				view.camera.cut = to;
				editor.Tell(Editor::What::View);
			})}));
		}
		auto target = Row("Location", {}, PropertyRow::Form::Stack);
		for (std::size_t axis = 0; axis < 3; ++axis)
		{
			target.fields.push_back(Number(Axes[axis], view.camera.target[axis], 1.0, [&editor, &view, axis](double to, bool) {
				view.camera.target[axis] = to;
				editor.Tell(Editor::What::View);
			}));
			target.fields.back().atRight = true;
			target.fields.back().decimals = 1;
			target.fields.back().min = -Farthest;
			target.fields.back().max = Farthest;
		}
		panel.rows.push_back(std::move(target));
		return {std::move(panel)};
	}

	std::optional<PropertyPanel> LastOperation(Editor& editor)
	{
		// not over the one that's running
		auto* last = editor.Running() ? nullptr : editor.Last();
		auto rows = last ? last->Settings(editor, [&editor](bool again) { editor.DoAgain(again); }) : std::vector<PropertyRow>();
		if (rows.empty())
			return std::nullopt;
		return PropertyPanel{last->Name(), std::move(rows), true, nullptr, nullptr};
	}

	std::string PathOf(const Editor& editor, const Object& object)
	{
		const auto& folder = object.folder ? editor.Map().Objects().Find(object.folder) : ObjectPtr();
		return folder ? folder->name.Str() + " | " + TitleOf(object) : TitleOf(object);
	}

	std::vector<std::string> StatusOf(const Editor& editor)
	{
		std::vector<std::string> texts;
		const auto* active = editor.Active();
		if (active)
			texts.push_back(PathOf(editor, *active));
		if (editor.mode == Mode::Edit && active)
		{
			constexpr const char* names[] = {"Verts", "Edges", "Faces"};
			const auto parts = editor.Parts();
			for (const auto kind : {PartKind::Vertices, PartKind::Edges, PartKind::Faces})
			{
				if (parts && parts->Picks(kind))
					texts.push_back(std::string(names[static_cast<std::size_t>(kind)]) + " " + NumberText(static_cast<double>(parts->Count(kind))) + "/" + NumberText(static_cast<double>(parts->All(kind).size())));
			}
		}
		else if (editor.mode == Mode::Sculpt && active)
		{
			auto count = std::to_string(std::get<MeshPtr>(active->shape)->VertexCount());
			for (auto at = static_cast<int>(count.size()) - 3; at > 0; at -= 3)
				count.insert(static_cast<std::size_t>(at), ",");
			texts.push_back("Verts " + count);
		}
		else
			texts.push_back("Objects " + NumberText(static_cast<double>(editor.SelectedObjects())) + "/" + NumberText(static_cast<double>(editor.ObjectCount())));
		const auto box = editor.mode == Mode::Edit && editor.Parts() ? editor.SelectedBounds() : active ? editor.Places().BoundsOf(active->id) : Box();
		if (active && !box.Empty() && !std::holds_alternative<std::monostate>(active->shape))
		{
			const auto size = box.Size();
			texts.push_back(NumberText(size.x, 2) + " x " + NumberText(size.y, 2) + " x " + NumberText(size.z, 2));
		}
		return texts;
	}
}

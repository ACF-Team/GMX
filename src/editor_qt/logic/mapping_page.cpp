#include "editor_qt/logic/mapping_page.h"

#include "editor/bounds.h"
#include "editor/mapping.h"
#include "editor_qt/logic/edge_operations.h"

#include <cmath>
#include <deque>
#include <numeric>

namespace gmx::editor
{
	using hammermesh::MeshData;

	namespace
	{
		struct Target
		{
			Id id;
			/// All of them in Object Mode, when it's empty
			std::vector<std::uint32_t> faces;
		};
		std::vector<Target> TargetsOf(const Editor& editor)
		{
			if (editor.mode == Mode::Edit)
			{
				const auto parts = editor.Parts();
				auto faces = parts ? parts->Faces() : std::vector<std::uint32_t>();
				return faces.empty() ? std::vector<Target>() : std::vector<Target>{{editor.Editing(), std::move(faces)}};
			}
			std::vector<Target> targets;
			for (const auto& object : editor.SelectedToChange())
			{
				if (std::holds_alternative<MeshPtr>(object->shape))
					targets.push_back({object->id, {}});
			}
			return targets;
		}

		/// fn gets all of them at once
		void ChangeAll(Editor& editor, bool again, const std::function<void(std::span<const MappedFaces>)>& fn)
		{
			editor.Change("Mapping", again, [&](Document::Draft& draft) {
				std::deque<MeshData> meshes;
				std::vector<MappedFaces> on;
				std::vector<Id> ids;
				for (auto& target : TargetsOf(editor))
				{
					const auto& object = draft.Find(target.id);
					const auto* mesh = object ? std::get_if<MeshPtr>(&object->shape) : nullptr;
					if (!mesh || !*mesh)
						continue;
					auto& changed = meshes.emplace_back(**mesh);
					if (target.faces.empty())
					{
						target.faces.resize(changed.FaceCount());
						std::iota(target.faces.begin(), target.faces.end(), 0u);
					}
					on.push_back({changed, std::move(target.faces), MatrixOf(object->placement)});
					ids.push_back(target.id);
				}
				fn(on);
				for (std::size_t i = 0; i < ids.size(); ++i)
				{
					auto object = *draft.Find(ids[i]);
					const auto& before = *std::get<MeshPtr>(object.shape);
					if (meshes[i].faceMappings == before.faceMappings && meshes[i].uvs == before.uvs)
						continue;
					object.shape = std::make_shared<const MeshData>(std::move(meshes[i]));
					draft.Put(std::move(object));
				}
			});
		}

		PropertyRow Row(std::string label, std::vector<Property> fields)
		{
			PropertyRow row;
			row.label = std::move(label);
			row.fields = std::move(fields);
			return row;
		}

		Property Button(Editor& editor, std::string text, Justify how, bool usable)
		{
			Property button;
			button.kind = Property::Kind::Button;
			button.name = std::move(text);
			if (usable)
			{
				button.set = [&editor, how](const Value&, bool) {
					ChangeAll(editor, false, [&](std::span<const MappedFaces> on) { JustifyTextures(on, how, editor.treatAsOne, SizesIn(editor)); });
				};
			}
			return button;
		}
	}

	PropertyPanel MappingPanel(Editor& editor)
	{
		PropertyPanel panel{"Mapping", {}, true, nullptr, nullptr};
		const auto* object = editor.Active();
		const auto* found = object ? std::get_if<MeshPtr>(&object->shape) : nullptr;
		if (!found || !*found || (*found)->Empty())
			return panel;
		const auto& mesh = **found;
		// the last one picked's, else the first one's of the material that is
		std::uint32_t face = 0;
		bool usable = !object->locked;
		if (editor.mode == Mode::Edit)
		{
			const auto parts = editor.Parts();
			const auto faces = parts ? parts->Faces() : std::vector<std::uint32_t>();
			usable = !faces.empty();
			if (usable && parts->Fits(mesh))
				face = parts->Active(PartKind::Faces) != MeshParts::None ? parts->Active(PartKind::Faces) : faces.front();
		}
		else
		{
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				if (mesh.Material(f) == static_cast<std::uint32_t>(editor.materialSlot))
				{
					face = f;
					break;
				}
			}
		}
		const auto matrix = MatrixOf(object->placement);
		const auto sizes = SizesIn(editor);
		const auto alignment = AlignmentOf(mesh, face, matrix);
		auto texture = TextureOf(mesh.Mapping(face), matrix, SizeFor(mesh, face, sizes));
		// whole textures of it make no difference
		const auto whole = SizeFor(mesh, face, sizes);
		for (int side = 0; side < 2; ++side)
		{
			const double size = side ? whole.height : whole.width;
			auto& shift = texture.shift[side];
			shift = std::fmod(shift, size);
			if (std::abs(shift) < 1.0e-3 || size - std::abs(shift) < 1.0e-3)
				shift = 0.0;
		}

		Property align;
		align.kind = Property::Kind::Buttons;
		align.choices = {{"world", "World"}, {"face", "Face"}, {"uv", "UV"}};
		const bool both = alignment == Alignment::World && editor.alignedToFace && FacesItself(mesh, face, matrix);
		align.value = std::string(both ? "face" : alignment == Alignment::World ? "world" : alignment == Alignment::Face ? "face" : alignment == Alignment::Uv ? "uv" : "");
		if (usable)
		{
			align.set = [&editor](const Value& to, bool) {
				const auto& text = std::get<std::string>(to);
				editor.alignedToFace = text == "face";
				ChangeAll(editor, false, [&](std::span<const MappedFaces> on) {
					for (const auto& each : on)
						AlignTextures(each, text == "world" ? Alignment::World : text == "face" ? Alignment::Face : Alignment::Uv, SizesIn(editor));
				});
			};
		}
		panel.rows.push_back(Row("Align", {std::move(align)}));

		auto number = [&](double value, double step, int decimals, double most, std::function<void(FaceTexture&, double)> put) {
			Property property;
			property.kind = Property::Kind::Number;
			property.value = value;
			property.step = step;
			property.decimals = decimals;
			property.min = -most;
			property.max = most;
			if (usable && alignment != Alignment::Uv)
			{
				property.set = [&editor, put = std::move(put)](const Value& to, bool again) {
					ChangeAll(editor, again, [&](std::span<const MappedFaces> on) {
						for (const auto& each : on)
							ChangeTextures(each, SizesIn(editor), [&](FaceTexture& changed) { put(changed, std::get<double>(to)); });
					});
				};
			}
			return property;
		};
		panel.rows.push_back(Row("Scale", {number(texture.scale[0], 0.01, 4, 65536.0, [](FaceTexture& changed, double to) { changed.scale[0] = to; }),
			number(texture.scale[1], 0.01, 4, 65536.0, [](FaceTexture& changed, double to) { changed.scale[1] = to; })}));
		panel.rows.push_back(Row("Shift", {number(texture.shift[0], 1.0, 2, 1.0e6, [](FaceTexture& changed, double to) { changed.shift[0] = to; }),
			number(texture.shift[1], 1.0, 2, 1.0e6, [](FaceTexture& changed, double to) { changed.shift[1] = to; })}));
		auto rotation = number(texture.rotation, 1.0, 2, 36000.0, [](FaceTexture& changed, double to) { changed.Turn(to); });
		rotation.unit = "\u00b0";
		panel.rows.push_back(Row("Rotation", {std::move(rotation)}));
		panel.rows.push_back(Row("Justify", {Button(editor, "L", Justify::Left, usable), Button(editor, "R", Justify::Right, usable), Button(editor, "T", Justify::Top, usable),
			Button(editor, "B", Justify::Bottom, usable), Button(editor, "C", Justify::Center, usable)}));
		panel.rows.push_back(Row({}, {Button(editor, "Fit", Justify::Fit, usable)}));
		Property together;
		together.kind = Property::Kind::Check;
		together.value = editor.treatAsOne;
		together.set = [&editor](const Value& to, bool) {
			editor.treatAsOne = std::get<bool>(to);
			editor.Tell(Editor::What::Tools);
		};
		panel.rows.push_back(Row("Treat as One", {std::move(together)}));
		return panel;
	}
}

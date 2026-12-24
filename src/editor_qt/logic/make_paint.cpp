#include "editor_qt/logic/make_paint.h"

#include "editor_qt/logic/make_entity.h"
#include "editor_qt/logic/make_meshes.h"
#include "editor_qt/logic/make_view.h"

#include <algorithm>
#include <cmath>

namespace gmx::editor
{
	namespace
	{
		std::uint32_t SlotOf(hammermesh::MeshData& mesh, const std::string& material)
		{
			const auto had = std::ranges::find(mesh.materials, material);
			const auto slot = static_cast<std::uint32_t>(had - mesh.materials.begin());
			if (had == mesh.materials.end())
			{
				// faces without one show the first
				if (mesh.materials.empty() && mesh.FaceCount() > 0)
					mesh.materials.emplace_back();
				mesh.materials.push_back(material);
				return static_cast<std::uint32_t>(mesh.materials.size() - 1);
			}
			return slot;
		}

		bool Has(const hammermesh::MeshData& mesh, std::uint32_t face, const std::string& material)
		{
			const auto slot = mesh.Material(face);
			return slot < mesh.materials.size() && mesh.materials[slot] == material;
		}

		/// In Edit Mode only of the mesh that's in it
		Picked FaceAt(const Editor& editor, const Pointer& at)
		{
			auto hit = SurfaceAt(editor, at, editor.mode == Mode::Object ? Id{} : editor.Editing());
			return hit.object && std::holds_alternative<MeshPtr>(hit.object->shape) ? hit : Picked{};
		}

		bool IsLocked(const Editor& editor, const Object& object)
		{
			const auto* at = &object;
			for (int depth = 0; at && depth < 64; ++depth)
			{
				if (at->locked)
					return true;
				at = at->folder ? editor.Map().Objects().Find(at->folder).get() : nullptr;
			}
			return false;
		}
	}

	void PaintOperation::Paint(const Editor& editor, const Pointer& at)
	{
		const auto hit = FaceAt(editor, at);
		if (!hit.object || IsLocked(editor, *hit.object))
			return;
		const auto id = hit.object->id;
		if (whole_ && !done_.try_emplace(id, true).second)
			return;
		const auto had = painted_.find(id);
		const auto& mesh = had != painted_.end() ? had->second : std::get<MeshPtr>(editor.Map().Objects().Find(id)->shape);
		if (hit.part >= mesh->FaceCount() || (!whole_ && Has(*mesh, hit.part, material_)))
			return;
		auto painted = std::make_shared<hammermesh::MeshData>(*mesh);
		if (whole_)
		{
			painted->materials = {material_};
			painted->faceMaterials.clear();
			if (painted->materials == mesh->materials && mesh->faceMaterials.empty())
				return;
		}
		else
			painted->SetMaterial(hit.part, SlotOf(*painted, material_));
		painted_[id] = std::move(painted);
	}

	void PaintOperation::Do(Stage& stage, bool)
	{
		for (const auto& [id, mesh] : painted_)
		{
			const auto& found = stage.draft.Find(id);
			if (!found)
				continue;
			auto object = *found;
			object.shape = mesh;
			stage.draft.Put(std::move(object));
		}
	}

	bool PaintOperation::Begin(const Editor& editor, const Pointer& at, bool drag)
	{
		if (!at.view)
			return false;
		last_ = at;
		Paint(editor, at);
		return drag;
	}

	Operation::Step PaintOperation::On(const Editor& editor, const OperationInput& input)
	{
		const auto step = DragStep(input);
		if (step != Step::Goes)
			return step;
		// what a fast mouse went over between
		constexpr double apart = 6.0;
		const double x = input.at.x - last_.x, y = input.at.y - last_.y;
		const int count = std::clamp(static_cast<int>(std::hypot(x, y) / apart), 1, 64);
		for (int i = 1; i <= count; ++i)
		{
			auto at = input.at;
			at.x = last_.x + x * i / count;
			at.y = last_.y + y * i / count;
			Paint(editor, at);
		}
		last_ = input.at;
		return step;
	}

	bool PickMaterial(Editor& editor, const Pointer& at)
	{
		const auto hit = FaceAt(editor, at);
		if (!hit.object)
			return false;
		const auto& mesh = *std::get<MeshPtr>(hit.object->shape);
		if (const auto slot = mesh.Material(hit.part); slot < mesh.materials.size())
			editor.Pick(0, mesh.materials[slot]);
		return true;
	}

	void Drop(Editor& editor, std::size_t library, const std::string& item, const Pointer& at)
	{
		if (!at.view || item.empty())
			return;
		const auto was = std::exchange(editor.pointer, at);
		if (library == 0)
			editor.Start(std::make_unique<PaintOperation>(item, at.shift));
		else if (editor.mode == Mode::Object && (library == 1 || (library == 2 && !editor.entities.IsSolid(item))))
		{
			const bool side = SideAxesOf(at.view->camera).has_value();
			const auto spot = SpotAt(editor, at, at.view->camera.target);
			if (library == 1)
				editor.Start(PropWith(editor, item, spot, !side));
			else
				editor.Start(std::make_unique<PlaceEntityOperation>(item, spot, !side));
		}
		editor.pointer = was;
	}

	void AssignMaterial(Editor& editor)
	{
		const auto parts = editor.Parts();
		if (!parts)
			return;
		editor.ChangeObject("Assign", false, editor.Editing(), [&](Object& object) {
			auto mesh = *std::get<MeshPtr>(object.shape);
			bool any = false;
			for (const auto face : parts->Faces())
			{
				if (Has(mesh, face, editor.Material()))
					continue;
				mesh.SetMaterial(face, SlotOf(mesh, editor.Material()));
				any = true;
			}
			if (any)
				object.shape = std::make_shared<const hammermesh::MeshData>(std::move(mesh));
		});
	}

	void SelectMaterial(Editor& editor, bool selected)
	{
		const auto mesh = editor.EditedMesh();
		if (!editor.Parts() || !mesh)
			return;
		auto parts = *editor.Parts();
		const auto slot = static_cast<std::uint32_t>(std::max(editor.materialSlot, 0));
		for (std::uint32_t face = 0; face < mesh->FaceCount(); ++face)
		{
			if (mesh->Material(face) != slot || mesh->FaceHidden(face))
				continue;
			parts.faces[face] = selected;
			const auto first = mesh->FaceStart(face);
			for (auto corner = first; corner < first + mesh->FaceSize(face); ++corner)
				parts.vertices[mesh->cornerVerts[corner]] = parts.edges[mesh->cornerEdges[corner]] = selected;
		}
		parts.Follow(*mesh);
		editor.SetParts(std::move(parts));
	}
}

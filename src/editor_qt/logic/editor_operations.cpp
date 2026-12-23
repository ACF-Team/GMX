#include "editor_qt/logic/editor.h"

#include "editor/bounds.h"
#include "editor/edit_mesh.h"
#include "editor_qt/logic/motion.h"
#include "editor_qt/logic/transform.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		/// Whether both look the same, without going into what they hold
		bool Alike(const ObjectPtr& a, const ObjectPtr& b)
		{
			return a == b || (a && b && a->shape == b->shape && a->placement == b->placement && a->hidden == b->hidden && a->folder == b->folder && a->entity == b->entity);
		}
	}

	MeshPtr Stage::Mesh() const
	{
		const auto& object = draft.Find(editing);
		const auto* mesh = object ? std::get_if<MeshPtr>(&object->shape) : nullptr;
		return mesh ? *mesh : nullptr;
	}

	void Stage::SetMesh(MeshPtr mesh, MeshPartsPtr parts)
	{
		if (const auto& object = draft.Find(editing))
		{
			auto changed = *object;
			changed.shape = std::move(mesh);
			draft.Put(std::move(changed));
		}
		if (parts)
			parts_ = std::move(parts);
	}

	MeshPtr Editor::EditedMesh() const
	{
		const auto& object = editing_ ? Shown(editing_) : ObjectPtr();
		const auto* mesh = object ? std::get_if<MeshPtr>(&object->shape) : nullptr;
		return mesh ? *mesh : nullptr;
	}

	std::shared_ptr<const EditMesh> Editor::EditMeshOf() const
	{
		const auto mesh = EditedMesh();
		if (linkedMesh_ != mesh)
		{
			linked_ = mesh ? std::make_shared<const EditMesh>(EditMesh::From(*mesh)) : nullptr;
			linkedMesh_ = mesh;
		}
		return linked_;
	}

	void Editor::SetParts(MeshParts parts)
	{
		if (!keeping_)
			last_.reset();
		selectMode = static_cast<int>(parts.kind);
		selectAlso = parts.also;
		if (parts.order.empty() && parts_ && parts_->vertices.size() == parts.vertices.size())
			parts.order = parts_->order;
		const auto last = parts.Active(PartKind::Vertices);
		std::erase_if(parts.order, [&](std::uint32_t v) { return v >= parts.vertices.size() || !parts.vertices[v] || v == last; });
		if (last != MeshParts::None)
			parts.order.push_back(last);
		if (parts_ && *parts_ != parts)
			partsHistory_.Add(Map().State(), editing_, *parts_, parts);
		parts_ = std::make_shared<const MeshParts>(std::move(parts));
		Tell(What::Tools);
		Tell(What::View);
	}

	void Editor::SetSelectMode(PartKind kind, bool expand)
	{
		const auto mesh = EditedMesh();
		if (!parts_ || !mesh)
		{
			selectMode = static_cast<int>(kind);
			selectAlso = 0;
			return Tell(What::Tools);
		}
		auto parts = *parts_;
		parts.SetKind(*mesh, kind, expand);
		SetParts(std::move(parts));
	}

	void Editor::ToggleSelectMode(PartKind kind)
	{
		const auto mesh = EditedMesh();
		if (!parts_ || !mesh || parts_->Kinds() == MeshParts::Bit(kind))
			return;
		auto parts = *parts_;
		parts.SetKinds(*mesh, parts.Kinds() ^ MeshParts::Bit(kind));
		SetParts(std::move(parts));
	}

	std::vector<ObjectPtr> Editor::SelectedToChange() const
	{
		auto objects = SelectedWithInside();
		std::erase_if(objects, [](const ObjectPtr& object) { return IsFolder(*object) || object->locked; });
		return objects;
	}

	Box Editor::SelectedBounds() const
	{
		Box box;
		if (const auto parts = Parts())
		{
			const auto mesh = EditedMesh();
			if (!mesh || !parts->Fits(*mesh))
				return box;
			const auto matrix = MatrixOf(Shown(editing_)->placement);
			for (const auto vertex : parts->Vertices())
			{
				const auto& at = mesh->positions[vertex];
				box.Add(VectorTransform(Vector3d{at.x, at.y, at.z}, matrix));
			}
			return box;
		}
		for (const auto& object : SelectedToChange())
			box.Add(Places().BoundsOf(object->id));
		return box;
	}

	Editor::ShownChanges Editor::TakeShownChanges() const
	{
		auto touched = shown_.touched;
		auto changes = std::exchange(shown_, {});
		shown_.touched = std::move(touched);
		return changes;
	}

	std::vector<ObjectPtr> Editor::Added() const
	{
		std::vector<ObjectPtr> added;
		for (std::size_t i = 0; running_ && running_->draft && i < running_->draft->Changes().size(); ++i)
		{
			if (const auto& change = running_->draft->Changes()[i]; !change.before && change.after)
				added.push_back(change.after);
		}
		return added;
	}

	ObjectPtr Editor::ShownActive() const
	{
		auto object = Shown(selection.Active());
		if (!object || !running_ || !running_->carry || (mode == Mode::Object && object->locked) || IsFolder(*object))
			return object;
		auto carried = *object;
		carried.placement = gmx::editor::Carried(object->placement, *running_->carry, !std::holds_alternative<std::monostate>(object->shape));
		return std::make_shared<const Object>(std::move(carried));
	}

	void Editor::MoveSelected(const Vector3d& by, bool local)
	{
		const auto was = std::exchange(pointer, {});
		Start(std::make_unique<MoveOperation>(by, local));
		pointer = was;
	}

	void Editor::Start(OperationPtr operation, bool drag)
	{
		if (!operation)
			return;
		Cancel();
		pointer.view = pointer.view ? view : nullptr;
		running_.emplace();
		running_->operation = std::move(operation);
		running_->view = view;
		running_->before = selection;
		running_->partsBefore = parts_;
		if (!running_->operation->Begin(*this, pointer, drag))
			return Finish();
		running_->stale = true;
		Tell(What::Tools);
		Tell(What::View);
	}

	bool Editor::Input(const OperationInput& input)
	{
		if (!running_)
			return false;
		pointer = input.at;
		if (input.kind == OperationInput::Kind::Key && another)
		{
			if (auto operation = another(*running_->operation, input.key))
			{
				Start(std::move(operation));
				return true;
			}
		}
		switch (running_->operation->On(*this, input))
		{
		case Operation::Step::Goes:
			running_->stale = true;
			Tell(What::View);
			return true;
		case Operation::Step::Same:
			return true;
		case Operation::Step::Done:
			Finish();
			return true;
		case Operation::Step::Cancelled:
			Cancel();
			return true;
		case Operation::Step::Pass:
			break;
		}
		return false;
	}

	void Editor::UpdateStage()
	{
		if (!running_ || !std::exchange(running_->stale, false))
			return;
		auto& running = *running_;
		const auto before = std::exchange(running.draft, std::nullopt);
		// reads the map, not what it showed before
		Document::Draft draft(Map().Objects());
		Stage stage(*this, draft, running.before, running.partsBefore, editing_);
		running.operation->Do(stage, false);
		if (stage.selection_)
		{
			selection = std::move(*stage.selection_);
			running.selected = true;
			Tell(What::Selection);
		}
		running.carry = stage.carry_;
		running.parts = stage.parts_;
		if (const auto mesh = stage.Mesh(); running.partsBefore && mesh && !(running.parts ? running.parts : running.partsBefore)->Fits(*mesh))
			running.parts = std::make_shared<const MeshParts>(MeshParts::Of(*mesh, running.partsBefore->kind, running.partsBefore->also));
		running.draft.emplace(std::move(draft));
		for (const auto& change : running.draft->Changes())
		{
			if (!before || !Alike(before->Find(change.Of()), change.after))
				shown_.ids.push_back(change.Of());
		}
		for (std::size_t i = 0; before && i < before->Changes().size(); ++i)
		{
			const auto& change = before->Changes()[i];
			if (!Alike(change.after, running.draft->Find(change.Of())))
				shown_.ids.push_back(change.Of());
		}
	}

	void Editor::Cancel()
	{
		if (!running_)
			return;
		if (running_->draft)
		{
			for (const auto& change : running_->draft->Changes())
				shown_.ids.push_back(change.Of());
		}
		const bool selected = running_->selected;
		if (selected)
			selection = std::move(running_->before);
		running_.reset();
		if (selected)
			Tell(What::Selection);
		Tell(What::Tools);
		Tell(What::View);
	}

	void Editor::Finish()
	{
		if (!running_)
			return;
		if (running_->draft)
		{
			for (const auto& change : running_->draft->Changes())
				shown_.ids.push_back(change.Of());
		}
		LastOperation done{std::move(running_->operation), std::move(running_->before), std::move(running_->partsBefore)};
		running_.reset();
		Keep(done, false);
		last_ = std::move(done);
		Tell(What::Tools);
		Tell(What::View);
	}

	void Editor::DoAgain(bool)
	{
		if (!last_)
			return;
		auto done = std::move(*last_);
		last_.reset();
		Keep(done, true);
		last_ = std::move(done);
		Tell(What::Tools);
		Tell(What::View);
	}

	bool Editor::Keep(LastOperation& operation, bool again)
	{
		keeping_ = true;
		selection = operation.before;
		selectedObjects_.reset();
		selectedFolders_.reset();
		std::optional<Selection> selected;
		MeshPartsPtr parts;
		const auto fn = [&](Document::Draft& draft) {
			// undone first when it's done again
			parts_ = operation.partsBefore;
			Stage stage(*this, draft, operation.before, operation.partsBefore, editing_);
			operation.operation->Do(stage, true);
			selected = std::move(stage.selection_);
			parts = std::move(stage.parts_);
		};
		operation.edited = again && operation.edited ? Map().Again(fn) : Map().Do(operation.operation->Name(), fn);
		if (parts)
		{
			if (const auto mesh = EditedMesh(); mesh && parts->Fits(*mesh))
			{
				parts_ = std::move(parts);
				selectMode = static_cast<int>(parts_->kind);
				selectAlso = parts_->also;
			}
		}
		if (parts_ && operation.edited)
			partsHistory_.Start(Map().State(), editing_, *parts_);
		else if (parts_ && operation.partsBefore)
		{
			const bool changed = *parts_ != *operation.partsBefore;
			if (changed || operation.selected)
				partsHistory_.Add(Map().State(), editing_, *operation.partsBefore, *parts_, operation.selected);
			operation.selected = operation.selected || changed;
		}
		if (selected)
			selection = std::move(*selected);
		if (selected || again)
			Tell(What::Selection);
		keeping_ = false;
		return operation.edited;
	}
}

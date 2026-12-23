#pragma once

#include "editor_qt/logic/operation.h"

#include "hammer/hammermesh.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	/// Moves a mesh's places, and its textures along with them. Its faces stay the right way out when it's mirrored
	void Transform(hammermesh::MeshData& mesh, const math::Matrix3x4d& matrix);
	/// One mesh's vertices, edges and faces after another's, in the same space. Materials and vertex groups of the same
	/// name become one
	void Append(hammermesh::MeshData& to, const hammermesh::MeshData& from);
	/// Onto the stage as the mesh in Edit Mode, with only what's added selected
	void AppendSelected(Stage& stage, const hammermesh::MeshData& mesh, const hammermesh::MeshData& added);

	/// An object's mesh with others' in it, where they are in the world
	MeshPtr Joined(const Object& to, std::span<const ObjectPtr> others);

	/// Those with a mesh of what's selected and isn't locked, in order of their ids
	std::vector<ObjectPtr> SelectedMeshes(const Editor& editor);

	/// Whether a class needs a mesh, by its name
	bool IsSolidClass(std::string_view name);
	/// With what its FGD says a new one has
	std::shared_ptr<const Entity> NewEntity(const Editor& editor, std::string_view classname);

	/// The other selected meshes become part of the active one
	void JoinSelected(Editor& editor);
	/// The placement's parts put into the mesh
	void ApplySelected(Editor& editor, bool location, bool rotation, bool scale);

	/// Makes entities of meshes, several one entity unless it's told not to
	class TieOperation : public Operation
	{
	public:
		explicit TieOperation(const Editor& editor);

		std::string Name() const override { return "Tie to Entity"; }
		void Do(Stage& stage, bool last) override;
		std::vector<PropertyRow> Settings(const Editor& editor, Changed changed) override;

	private:
		std::string class_;
		bool single_ = true;
		std::size_t count_ = 0;
	};
	void MoveToWorld(Editor& editor);
}

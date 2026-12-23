#pragma once

#include "editor/object.h"
#include "gmx/math/matrix.h"

#include <cstdint>
#include <span>

namespace gmx::editor
{
	/// A brush face's mapping for a face that was moved: what it had at to * p is at p. False when it can't be, all flat
	bool MapThrough(hammermesh::FaceMapping& mapping, const math::Matrix3x4d& to);

	/// Leaves the texture of an object's brush faces where it was in the world. was is where the object was before
	void LeaveTexture(Object& object, const Placement& was);
	/// Whether an object has any
	bool HasBrushFaces(const Object& object);

	/// Puts right the mapping of whole faces of a mesh whose vertices were moved together: with lock it goes with them, else
	/// it stays, turned to face them when it lay flat on them before. moved is in the mesh's space, world from there to
	/// the world. before has the faces as they were
	void MoveTexture(hammermesh::MeshData& mesh, const hammermesh::MeshData& before, std::span<const std::uint32_t> faces, const math::Matrix3x4d& moved,
		const math::Matrix3x4d& world, bool lock);

	/// Turns faces round to look the other way, their corners keep their texture coordinates
	void TurnRound(hammermesh::MeshData& mesh, std::span<const std::uint32_t> faces);
}

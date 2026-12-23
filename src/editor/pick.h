#pragma once

#include "editor/document.h"
#include "editor/mesh_tree.h"
#include "editor/region.h"
#include "editor/spatial_index.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace gmx::editor
{
	struct PickChoice
	{
		/// Whether hidden and locked objects can be picked. An object in a hidden or locked folder is one
		bool hidden = false;
		bool locked = false;
		/// Whether faces can be picked from behind
		bool backs = true;
		/// How near a ray has to pass to a curve, in units, and how much that grows for each unit away: a few pixels
		double reach = 0.0;
		double slope = 0.004;
		/// Meshes drawn as only lines. A ray has to pass as near to one of its edges as to a curve
		std::function<bool(const Object&)> lines;
		/// Others that can't be picked, when there's one. Called from several threads at once by PickIn
		std::function<bool(const Object&)> skip;
	};

	struct Picked
	{
		ObjectPtr object;
		/// In lengths of the ray
		double along = 0.0;
		/// In the world. On the curve for one, which can be beside the ray
		math::Vector3d point;
		/// In the world, out of what was hit. Towards the ray for a curve
		math::Vector3d normal;
		/// What of the object was hit: a mesh's face, or the corner its edge starts at, a curve's point the span starts at, a heightmap's cell (y * points
		/// across + x), a building's face, a plant or a copy. 0 for an entity
		std::uint32_t part = 0;
		/// For a mesh, in its own space
		std::optional<MeshHit> mesh;
	};

	/// The nearest thing a ray hits. Null object for none
	Picked Pick(const Document& document, const SpatialIndex& index, const Ray& ray, const PickChoice& choice = {});
	/// Each object the ray hits, where it first does, the nearest first
	std::vector<Picked> PickAll(const Document& document, const SpatialIndex& index, const Ray& ray, const PickChoice& choice = {});

	/// Where a ray first hits an object, hidden or not
	std::optional<Picked> PickOn(const ObjectPtr& object, const Ray& ray, const PickChoice& choice = {}, const SizeOf& sizeOf = {});

	/// Objects any part of is in a region, or with whole all of it, by their shapes. In order of their ids
	std::vector<ObjectPtr> PickIn(const Document& document, const SpatialIndex& index, const Region& region, bool whole = false,
		const PickChoice& choice = {}, Threads threads = Threads::All);
	/// How much of an object is in a region
	Side Against(const Object& object, const Region& region, const SizeOf& sizeOf = {});
}

#pragma once

#include "editor/object.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace gmx::editor
{
	template <class T>
	bool SameBytes(const std::vector<T>& a, const std::vector<T>& b)
	{
		return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(T)));
	}

	inline bool SameTiles(const std::vector<HeightTilePtr>& a, const std::vector<HeightTilePtr>& b)
	{
		return std::ranges::equal(a, b, [](const HeightTilePtr& x, const HeightTilePtr& y) {
			return *x == *y;
		});
	}

	/// The first thing two meshes don't have the same. Empty for none
	inline std::string Difference(const hammermesh::MeshData& a, const hammermesh::MeshData& b)
	{
		if (a.groups.size() != b.groups.size())
			return "groups";
		for (std::size_t i = 0; i < a.groups.size(); ++i)
		{
			if (a.groups[i].name != b.groups[i].name || a.groups[i].weights != b.groups[i].weights)
				return "groups";
		}
#define DIFFERENT(what) \
	if (!(a.what == b.what)) \
		return #what
		DIFFERENT(materials);
		DIFFERENT(positions);
		DIFFERENT(edges);
		DIFFERENT(faceFirst);
		DIFFERENT(faceSize);
		DIFFERENT(cornerVerts);
		DIFFERENT(cornerEdges);
		DIFFERENT(colours);
		DIFFERENT(blends);
		DIFFERENT(hiddenVertices);
		DIFFERENT(faceMaterials);
		DIFFERENT(faceMappings);
		DIFFERENT(lightmapScales);
		DIFFERENT(smoothingGroups);
		DIFFERENT(hiddenFaces);
		DIFFERENT(uvs);
		DIFFERENT(defaultMapping);
#undef DIFFERENT
		return {};
	}
	inline bool Same(const hammermesh::MeshData& a, const hammermesh::MeshData& b) { return Difference(a, b).empty(); }

	inline std::string Difference(const Object& a, const Object& b)
	{
		auto same = [](const auto& x, const auto& y) { return x && y ? *x == *y : !x == !y; };
		if (a.id != b.id || a.folder != b.folder || a.name != b.name)
			return "id, folder or name";
		if (a.placement != b.placement)
			return "placement";
		if (a.hidden != b.hidden || a.locked != b.locked)
			return "hidden or locked";
		if (!same(a.entity, b.entity))
			return "entity";
		if (!same(a.settings, b.settings))
			return "settings";
		if (a.shape.index() != b.shape.index())
			return "kind of shape";
		return std::visit([&]<class T>(const T& x) -> std::string {
			if constexpr (std::is_same_v<T, std::monostate>)
				return {};
			else
			{
				const auto& y = std::get<T>(b.shape);
				bool right = false;
				if constexpr (std::is_same_v<T, MeshPtr>)
					return Difference(*x, *y);
				else if constexpr (std::is_same_v<T, CurvePtr>)
					right = x->materials == y->materials && SameBytes(x->splines, y->splines) && SameBytes(x->points.ToVector(), y->points.ToVector());
				else if constexpr (std::is_same_v<T, HeightmapPtr>)
				{
					right = !std::memcmp(&x->grid, &y->grid, sizeof(x->grid)) && x->layers.size() == y->layers.size() && SameTiles(x->result, y->result);
					for (std::size_t i = 0; right && i < x->layers.size(); ++i)
						right = x->layers[i].settings == y->layers[i].settings && SameTiles(x->layers[i].tiles, y->layers[i].tiles);
				}
				else if constexpr (std::is_same_v<T, BuildingsPtr>)
					right = Same(x->outlines, y->outlines) && x->values.styles == y->values.styles && SameBytes(x->values.faces, y->values.faces);
				else if constexpr (std::is_same_v<T, PlantsPtr>)
					right = std::ranges::equal(x->origin, y->origin) && x->kinds == y->kinds && SameBytes(x->points, y->points);
				else
					right = x->model == y->model && x->skin == y->skin && x->solid == y->solid && x->shadows == y->shadows && x->fadeMin == y->fadeMin &&
						x->fadeMax == y->fadeMax && SameBytes(x->instances, y->instances);
				return right ? "" : "shape";
			}
		}, a.shape);
	}
	inline bool Same(const Object& a, const Object& b) { return Difference(a, b).empty(); }
}

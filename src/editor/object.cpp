#include "editor/object.h"

#include <type_traits>

namespace gmx::editor
{
	namespace
	{
		template <class T>
		std::size_t PagesOf(const hammermesh::Array<T>& array, const hammermesh::Array<T>* before)
		{
			std::size_t bytes = 0;
			for (std::size_t page = 0; page < array.PageCount(); ++page)
			{
				if (before && array.SharesPage(*before, page))
					continue;
				std::size_t count = 0;
				array.Page(page, count);
				bytes += count * sizeof(T);
			}
			return bytes;
		}

		std::size_t CostOf(const hammermesh::MeshData& mesh, const hammermesh::MeshData* before)
		{
			auto bytes = sizeof(mesh);
			auto add = [&](auto member) { bytes += PagesOf(mesh.*member, before ? &(before->*member) : nullptr); };
			using Data = hammermesh::MeshData;
			add(&Data::positions);
			add(&Data::edges);
			add(&Data::faceFirst);
			add(&Data::faceSize);
			add(&Data::cornerVerts);
			add(&Data::cornerEdges);
			add(&Data::colours);
			add(&Data::blends);
			add(&Data::hiddenVertices);
			add(&Data::faceMaterials);
			add(&Data::faceMappings);
			add(&Data::lightmapScales);
			add(&Data::smoothingGroups);
			add(&Data::hiddenFaces);
			add(&Data::uvs);
			for (std::size_t i = 0; i < mesh.groups.size(); ++i)
				bytes += PagesOf(mesh.groups[i].weights, before && i < before->groups.size() ? &before->groups[i].weights : nullptr);
			return bytes;
		}

		std::size_t CostOf(const Settings& settings)
		{
			std::size_t bytes = sizeof(settings);
			for (const auto& [key, value] : settings)
				bytes += sizeof(settings[0]) + key.size() + value.size();
			return bytes;
		}

		std::size_t CostOf(const hammermesh::CurveData& curve, const hammermesh::CurveData*)
		{
			return sizeof(curve) + curve.points.size() * sizeof(hammermesh::CurvePoint) + curve.splines.size() * sizeof(hammermesh::Spline);
		}

		std::size_t CostOf(const Heightmap& heightmap, const Heightmap* before)
		{
			std::size_t bytes = sizeof(heightmap);
			auto add = [&](const std::vector<HeightTilePtr>& tiles, const std::vector<HeightTilePtr>* was) {
				for (std::size_t i = 0; i < tiles.size(); ++i)
				{
					bytes += sizeof(tiles[0]);
					if (tiles[i] && !(was && i < was->size() && (*was)[i] == tiles[i]))
						bytes += sizeof(*tiles[i]) + tiles[i]->values.size() * sizeof(float);
				}
			};
			for (std::size_t i = 0; i < heightmap.layers.size(); ++i)
			{
				bytes += CostOf(heightmap.layers[i].settings);
				add(heightmap.layers[i].tiles, before && i < before->layers.size() ? &before->layers[i].tiles : nullptr);
			}
			add(heightmap.result, before ? &before->result : nullptr);
			return bytes;
		}

		std::size_t CostOf(const Buildings& buildings, const Buildings* before)
		{
			return CostOf(buildings.outlines, before ? &before->outlines : nullptr) + buildings.values.faces.size() * sizeof(hammermesh::BuildingFace);
		}

		std::size_t CostOf(const hammermesh::MeshFoliage& plants, const hammermesh::MeshFoliage*)
		{
			return sizeof(plants) + plants.points.size() * sizeof(hammermesh::FoliagePoint);
		}

		std::size_t CostOf(const hammermesh::MeshInstancing& copies, const hammermesh::MeshInstancing*)
		{
			return sizeof(copies) + copies.instances.size() * sizeof(hammermesh::MeshInstance);
		}
	}

	std::size_t Cost(const Object& object, const Object* before)
	{
		auto bytes = sizeof(object) + object.name.size();
		if (!before || object.shape != before->shape)
		{
			std::visit([&]<class T>(const T& shape) {
				if constexpr (!std::is_same_v<T, std::monostate>)
				{
					auto* was = before ? std::get_if<T>(&before->shape) : nullptr;
					if (shape)
						bytes += CostOf(*shape, was ? was->get() : nullptr);
				}
			}, object.shape);
		}
		if (object.entity && (!before || object.entity != before->entity))
			bytes += sizeof(Entity) + CostOf(object.entity->settings) + object.entity->outputs.size() * sizeof(Output);
		if (object.settings && (!before || object.settings != before->settings))
			bytes += CostOf(*object.settings);
		return bytes;
	}
}

#include "editor/object.h"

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
	}

	std::size_t Cost(const Object& object, const Object* before)
	{
		auto bytes = sizeof(object) + object.name.size();
		if (!before || object.shape != before->shape)
		{
			if (auto* mesh = std::get_if<MeshPtr>(&object.shape); mesh && *mesh)
			{
				auto* was = before ? std::get_if<MeshPtr>(&before->shape) : nullptr;
				bytes += CostOf(**mesh, was ? was->get() : nullptr);
			}
			else if (auto* curve = std::get_if<CurvePtr>(&object.shape); curve && *curve)
				bytes += sizeof(**curve) + (*curve)->points.size() * sizeof((*curve)->points[0]) + (*curve)->splines.size() * sizeof((*curve)->splines[0]);
		}
		if (object.entity && (!before || object.entity != before->entity))
			bytes += sizeof(Entity) + CostOf(object.entity->settings) + object.entity->outputs.size() * sizeof(Output);
		if (object.settings && (!before || object.settings != before->settings))
			bytes += CostOf(*object.settings);
		return bytes;
	}
}

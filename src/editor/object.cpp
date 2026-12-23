#include "editor/object.h"

#include <algorithm>
#include <cmath>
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
			return sizeof(settings) + settings.size() * sizeof(settings[0]);
		}

		std::size_t CostOf(const Curve& curve, const Curve*)
		{
			return sizeof(curve) + curve.points.Bytes() + curve.splines.size() * sizeof(hammermesh::Spline);
		}

		std::size_t CostOf(const Heightmap& heightmap, const Heightmap* before)
		{
			std::size_t bytes = sizeof(heightmap);
			auto add = [&](const std::vector<HeightTilePtr>& tiles, const std::vector<HeightTilePtr>* was) {
				for (std::size_t i = 0; i < tiles.size(); ++i)
				{
					bytes += sizeof(tiles[0]);
					if (tiles[i] && !(was && i < was->size() && (*was)[i] == tiles[i]))
						bytes += sizeof(*tiles[i]) + tiles[i]->Size() * sizeof(std::uint16_t);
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

	HeightTile HeightTile::Of(std::uint32_t x, std::uint32_t y, std::uint16_t channel, std::span<const float> values)
	{
		HeightTile tile{x, y, channel, 0.0f, 0.0f, {}};
		float low = 0.0f, high = 0.0f;
		bool any = false;
		for (float value : values)
		{
			if (!std::isfinite(value))
				continue;
			low = any ? std::min(low, value) : value;
			high = any ? std::max(high, value) : value;
			any = true;
		}
		tile.base = low;
		// a step that's a power of two and a base that's a multiple of it, few enough of them for a float to hold each
		// value whole
		if (high > low)
		{
			const double most = std::max(std::abs(double(low)), std::abs(double(high)));
			int power = std::max(static_cast<int>(std::ceil(std::log2((double(high) - low) / 65535.0))), static_cast<int>(std::ceil(std::log2(most))) - 23);
			for (;; ++power)
			{
				const double step = std::ldexp(1.0, power), base = std::floor(low / step) * step;
				if ((high - base) / step > 65535.0)
					continue;
				tile.base = static_cast<float>(base);
				tile.step = static_cast<float>(step);
				break;
			}
		}
		tile.numbers.reserve(values.size());
		for (float value : values)
		{
			const float good = std::isfinite(value) ? value : tile.base;
			const long number = tile.step > 0.0f ? std::lround((good - tile.base) / tile.step) : 0;
			tile.numbers.push_back(static_cast<std::uint16_t>(std::clamp(number, 0L, 65535L)));
		}
		return tile;
	}

	std::size_t Cost(const Object& object, const Object* before)
	{
		auto bytes = sizeof(object);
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

	bool ShapesGround(const Object& object)
	{
		return std::holds_alternative<CurvePtr>(object.shape) && object.settings && std::ranges::any_of(*object.settings, [](const auto& setting) {
			return setting.first == "shapeground" && setting.second != "0";
		});
	}

	bool IsPlainMesh(const Object& object)
	{
		const auto* mesh = std::get_if<MeshPtr>(&object.shape);
		if (!mesh || !*mesh)
			return false;
		if (!object.settings)
			return true;
		return std::ranges::none_of(*object.settings, [](const auto& setting) {
			const auto& key = setting.first.Str();
			return key == "instancing" || (key.starts_with("side") && key.find("/dispinfo") != key.npos);
		});
	}
}

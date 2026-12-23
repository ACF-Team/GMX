#include "gmx/client/land_look.h"

#include "gmx/client/detail_objects.h"
#include "gmx/client/game_files.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/world/ground_look.h"
#include "gmx/world/vtf.h"

#include <algorithm>
#include <map>
#include <vector>

namespace gmx::client
{
	namespace
	{
		using math::Vector3d;

		/// Roads, roofs and trees are darker than the ground they're on
		constexpr double Covered = 0.85;

		std::optional<Vector3d> ColorOfMaterial(const level::Level& level, std::uint32_t material)
		{
			const auto vmt = LoadVmt("materials/" + level.MaterialName(material) + ".vmt");
			const auto base = vmt ? vmt->Get("$basetexture") : std::nullopt;
			const auto file = base ? ReadGameFile("materials/" + Normalized(*base) + ".vtf") : std::nullopt;
			if (!file)
				return std::nullopt;
			const auto image = world::ParseVtf(*file);
			if (!image)
				return std::nullopt;
			const auto mean = world::MeanColour(*image, 0.0f, 0.0f, 1.0f, 1.0f);
			const auto look = world::ReadGroundLook(*vmt);
			const auto growth = DetailGrowth(material);
			Vector3d color;
			for (std::size_t i = 0; i < 3; ++i)
			{
				color[i] = mean[i] * (look.tints[0][i] + look.tints[1][i]) * 0.5;
				if (growth)
					color[i] += (growth->colour[i] - color[i]) * growth->cover;
			}
			return color;
		}

		LandLook Make(const level::Level& level)
		{
			LandLook look;
			/// By material, how much of the edges it has
			std::map<std::uint32_t, double> shares;
			for (const auto& chunk : level.chunks)
			{
				if (chunk.record.flags & gmxmap::ChunkEmpty)
					continue;
				const auto& bounds = chunk.bounds;
				if (!look.edges)
					look.edges = {bounds.min, bounds.max};
				for (std::size_t i = 0; i < 3; ++i)
				{
					look.edges->min[i] = std::min(look.edges->min[i], bounds.min[i]);
					look.edges->max[i] = std::max(look.edges->max[i], bounds.max[i]);
				}
			}
			for (const auto& chunk : level.chunks)
			{
				if ((chunk.record.flags & gmxmap::ChunkEmpty) || chunk.view.levels.empty() || chunk.record.heightmap >= level.heightmaps.size())
					continue;
				const auto size = chunk.bounds.max - chunk.bounds.min;
				bool atEdge = false;
				for (std::size_t i = 0; i < 2; ++i)
					atEdge = atEdge || chunk.bounds.min[i] - look.edges->min[i] < size[i] * 0.5 || look.edges->max[i] - chunk.bounds.max[i] < size[i] * 0.5;
				if (!atEdge)
					continue;
				const auto& slots = level.heightmaps[chunk.record.heightmap].slots;
				const auto& points = chunk.view.levels.back();
				double first = 1.0;
				for (int slot = 1; slot < chunk.view.slotCount; ++slot)
				{
					double sum = 0.0;
					for (std::uint32_t n = 0; n < points.side * points.side; ++n)
						sum += points.Amount(slot, n % points.side, n / points.side) / 255.0;
					const double share = points.side ? sum / (points.side * points.side) : 0.0;
					first -= share;
					if (chunk.view.slots[slot] < slots.size())
						shares[slots[chunk.view.slots[slot]]] += share;
				}
				if (chunk.view.slotCount > 0 && chunk.view.slots[0] < slots.size())
					shares[slots[chunk.view.slots[0]]] += std::max(first, 0.0);
			}
			Vector3d sum;
			double all = 0.0;
			for (const auto& [material, share] : shares)
			{
				if (const auto color = ColorOfMaterial(level, material))
				{
					sum += *color * share;
					all += share;
				}
			}
			if (all > 0.0)
				look.color = sum / all * Covered;
			if (look.edges)
				Log::Info("map {}: its land goes from {:.0f} {:.0f} to {:.0f} {:.0f}, {:.3f} {:.3f} {:.3f} along its edges", level.name, look.edges->min.x, look.edges->min.y,
					look.edges->max.x, look.edges->max.y, look.color.x, look.color.y, look.color.z);
			return look;
		}
	}

	const LandLook& LandLookOf(const level::Level& level)
	{
		static const level::Level* known = nullptr;
		static std::string name;
		static LandLook look;
		if (known != &level || name != level.name)
		{
			known = &level;
			name = level.name;
			look = Make(level);
		}
		return look;
	}
}

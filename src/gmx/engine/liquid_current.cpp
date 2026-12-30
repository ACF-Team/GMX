#include "gmx/engine/liquid_current.h"

#include "gmx/level/level.h"
#include "gmx/memory/code.h"
#include "gmx/server/datadesc.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <tuple>

namespace gmx::engine
{
	namespace
	{
		/// FL_BASEVELOCITY, which trigger_push goes by too (server.dll 0x18047a01e in 2026.12.03). Without it the game turns what's
		/// left of it into velocity of the player's own
		constexpr std::uint32_t HasBaseVelocity = 1u << 24;
	}

	std::expected<PlayerMoveFields, std::string> PlayerMoveFields::Locate(const ModuleImage& image)
	{
		PlayerMoveFields fields;
		for (const auto& [name, type, offset] : {std::tuple{"m_vecBaseVelocity", server::FieldType::Vector, &fields.baseVelocity}, std::tuple{"m_fFlags", server::FieldType::Integer, &fields.flags},
				 std::tuple{"m_nWaterLevel", server::FieldType::Character, &fields.waterLevel}})
		{
			auto found = server::FindDataDescOffset(image, name, type);
			if (!found)
				found = server::FindSendPropOffset(image, name);
			if (!found)
				found = server::FindSavedAndSentOffset(image, name);
			if (!found)
				return std::unexpected(found.error());
			*offset = *found;
		}
		return fields;
	}

	math::Vector3d CurrentAt(const math::Vector3d& feet, int waterLevel)
	{
		constexpr std::array<double, 4> Share{0.0, 0.35, 0.8, 1.0};
		const auto level = waterLevel > 0 ? level::CurrentLevel() : nullptr;
		liquid::Place place;
		if (!level || level->rivers.Empty() || !level->LiquidAt(feet.x, feet.y, feet.z, place) || feet.z > place.surface)
			return {};
		const double share = Share[static_cast<std::size_t>(std::min(waterLevel, 3))];
		return {place.flow[0] * share, place.flow[1] * share, (place.flow[0] * place.slope[0] + place.flow[1] * place.slope[1]) * share};
	}

	void CarryPlayer(std::byte* player, const PlayerMoveFields& fields, const math::Vector3d& feet)
	{
		const auto current = CurrentAt(feet, ReadAt<std::uint8_t>(reinterpret_cast<std::uintptr_t>(player + fields.waterLevel)));
		if (current.x == 0.0 && current.y == 0.0)
			return;
		const auto speed = current.ToFloat();
		std::memcpy(player + fields.baseVelocity, &speed, sizeof(speed));
		auto flags = ReadAt<std::uint32_t>(reinterpret_cast<std::uintptr_t>(player + fields.flags)) | HasBaseVelocity;
		std::memcpy(player + fields.flags, &flags, sizeof(flags));
	}
}

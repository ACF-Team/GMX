#include "gmx/vphysics/liquid_fluids.h"

#include "gmx/engine/double_queries.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/memory/code.h"
#include "gmx/vphysics/event_list_sites.h"
#include "gmx/vphysics/ivp.h"
#include "gmx/vphysics/ivp_sites.h"
#include "gmx/vphysics/liquid_fluids_sites.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <optional>

namespace gmx::vphysics
{
	thread_local std::byte* buoyancyController = nullptr;

	namespace
	{
		using SurfaceFn = void (*)(void* descriptor, void* environment, std::byte* core, float* surface, float* current);

		struct Layout
		{
			std::ptrdiff_t descriptor, object, taken, corePosition, coreRadius;
			std::size_t slot, time;
		};

		const Layout* KnownLayout()
		{
			static const std::optional<Layout> known = []() -> std::optional<Layout> {
				const auto descriptor = sites::FluidDescriptor.Get(), object = sites::DescriptorObject.Get(), taken = sites::BuoyancyTaken.Get(), position = sites::IvpCorePosition.Get(),
						   radius = sites::IvpCoreRadius.Get();
				const auto slot = sites::LiquidSurfaceSlot.Get(), time = sites::EventListStepTime.Get();
				if (!descriptor || !object || !taken || !position || !radius || !slot || !time)
					return std::nullopt;
				return Layout{*descriptor, *object, *taken, *position, *radius, *slot, *time};
			}();
			return known ? &*known : nullptr;
		}

		std::uintptr_t At(const void* base, std::ptrdiff_t offset) { return reinterpret_cast<std::uintptr_t>(base) + static_cast<std::uintptr_t>(offset); }

		/// normal . place = distance in units, liquid under it, as IVP has it
		void PutSurface(float* surface, const math::Vector3d& normal, double distance)
		{
			surface[0] = static_cast<float>(-normal.x);
			surface[1] = static_cast<float>(normal.z);
			surface[2] = static_cast<float>(-normal.y);
			surface[3] = static_cast<float>(distance * MetresPerInch);
		}
	}

	/// A descriptor's own copy of its class's table, with what came before the table
	struct LiquidFluids::Table
	{
		static constexpr std::size_t Before = 2, Entries = 8;
		std::array<void*, Before + Entries> entries{};
		SurfaceFn original = nullptr;
		std::uint32_t body = 0;
		std::weak_ptr<LiquidFluids> fluids;
	};

	bool LiquidFluids::Take(void* fluid, void* object, std::uint32_t body)
	{
		// a fluid can outlast its map's level: vphysics takes them down with its environment
		static std::mutex mutex;
		static std::deque<Table> tables;
		static bool said = false;
		const auto* layout = KnownLayout();
		auto* descriptor = layout && fluid ? ReadAt<void*>(At(fluid, layout->descriptor)) : nullptr;
		if (!descriptor || ReadAt<void*>(At(descriptor, layout->object)) != object)
		{
			if (!std::exchange(said, true))
				Log::Warning("vphysics' fluids aren't laid out as known: rivers don't flow, and what's in two liquids at once floats too high");
			return false;
		}
		auto*& its = *static_cast<void***>(descriptor);
		std::scoped_lock lock(mutex);
		auto& table = tables.emplace_back();
		std::copy_n(its - Table::Before, table.entries.size(), table.entries.begin());
		table.original = reinterpret_cast<SurfaceFn>(its[layout->slot]);
		table.entries[Table::Before + layout->slot] = reinterpret_cast<void*>(&Answer);
		table.body = body;
		table.fluids = weak_from_this();
		its = table.entries.data() + Table::Before;
		return true;
	}

	void LiquidFluids::Answer(void* descriptor, void* environment, std::byte* core, float* surface, float* current)
	{
		static_assert(offsetof(Table, entries) == 0);
		const auto& table = *reinterpret_cast<const Table*>(*static_cast<void***>(descriptor) - Table::Before);
		table.original(descriptor, environment, core, surface, current);
		if (const auto fluids = table.fluids.lock())
			fluids->AnswerFor(table, descriptor, environment, core, surface, current);
	}

	void LiquidFluids::AnswerFor(const Table& table, void* descriptor, void* environment, std::byte* core, float* surface, float* current)
	{
		const auto& layout = *KnownLayout();
		const double now = ReadAt<double>(At(environment, static_cast<std::ptrdiff_t>(layout.time)));
		const auto position = ReadAt<IvpPoint>(At(core, layout.corePosition));
		const auto at = ToHlPosition(position);
		auto& said = said_[core];
		const auto nothing = [&] {
			// far under it
			PutSurface(surface, {0.0, 0.0, 1.0}, -1e6);
			std::fill_n(current, 3, 0.0f);
		};
		if (said.time == now && said.descriptor && said.descriptor != descriptor)
			return nothing();
		said = {now, descriptor};
		// cores that are gone
		if (now > swept_ + 10.0 || now < swept_)
		{
			swept_ = now;
			std::erase_if(said_, [&](const auto& each) { return each.second.time < now - 1.0; });
		}

		liquid::Place place;
		if (!level_->LiquidAt(at.x, at.y, at.z, place))
			return level_->RiseOf(table.body) != 0.0 ? nothing() : void();
		const double radius = ReadAt<float>(At(core, layout.coreRadius)) * InchesPerMetre;
		const bool rivers = !level_->rivers.Empty() && level_->rivers.Any({{at.x - radius, at.y - radius, -1e300}, {at.x + radius, at.y + radius, 1e300}});
		if (!rivers && place.body == table.body && level_->RiseOf(table.body) == 0.0)
			return;
		// one plane for all of a body: the middle of what's under it, and how that rises over its size
		double sum = place.surface, flow[2]{place.flow[0], place.flow[1]}, slope[2]{place.slope[0], place.slope[1]};
		const double reach = std::min(radius * 0.7, 1024.0);
		if (rivers && reach > 16.0)
		{
			int count = 1;
			for (int axis = 0; axis < 2; ++axis)
			{
				double heights[2]{};
				bool both = true;
				for (int side = 0; side < 2; ++side)
				{
					const double by = side ? reach : -reach;
					liquid::Place other;
					const bool found = level_->LiquidAt(at.x + (axis ? 0.0 : by), at.y + (axis ? by : 0.0), place.surface, other) && std::abs(other.surface - place.surface) < reach;
					both = both && found;
					if (!found)
						continue;
					heights[side] = other.surface;
					sum += other.surface;
					flow[0] += other.flow[0];
					flow[1] += other.flow[1];
					++count;
				}
				if (both)
					slope[axis] = (heights[1] - heights[0]) / (2.0 * reach);
			}
			sum /= count;
			flow[0] /= count;
			flow[1] /= count;
		}

		const auto frame = engine::ThreadFrame().value_or(math::Vector3d{});
		const double length = std::sqrt(slope[0] * slope[0] + slope[1] * slope[1] + 1.0);
		const math::Vector3d normal{-slope[0] / length, -slope[1] / length, 1.0 / length};
		PutSurface(surface, normal, normal.x * (at.x - frame.x) + normal.y * (at.y - frame.y) + normal.z * (sum - frame.z));
		if (flow[0] == 0.0 && flow[1] == 0.0)
		{
			std::fill_n(current, 3, 0.0f);
			return;
		}
		current[0] = static_cast<float>(flow[0] * MetresPerInch);
		current[1] = static_cast<float>(-(flow[0] * slope[0] + flow[1] * slope[1]) * MetresPerInch);
		current[2] = static_cast<float>(flow[1] * MetresPerInch);
		// what flows by is new each step. vphysics has the liquid round a body take on its speed for good, and a current would
		// stop pulling
		if (buoyancyController)
			std::fill_n(reinterpret_cast<float*>(buoyancyController + layout.taken), 3, 0.0f);
	}
}

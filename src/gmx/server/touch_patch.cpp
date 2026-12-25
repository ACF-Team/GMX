#include "gmx/server/touch_patch.h"

#include "gmx/engine/partition_patch.h"
#include "gmx/hooking/detour.h"
#include "gmx/memory/code.h"
#include "gmx/mirror/mirror.h"
#include "gmx/server/collision_property_patch.h"
#include "gmx/server/entities.h"
#include "gmx/server/entity_frame.h"
#include "gmx/server/touch_sites.h"
#include "gmx/vphysics/constraint_frames.h"

#include <algorithm>
#include <optional>
#include <vector>

namespace gmx::server
{
	namespace
	{
		// PARTITION_ENGINE_TRIGGER_EDICTS
		constexpr partition::ListMask TriggerList = 1 << 1;

		using SolidMovedFn = void (*)(void* engine, std::byte* edict, void* collideable, const math::Vector3f* previous, bool accurate);
		using TriggerMovedFn = void (*)(void* engine, std::byte* edict, bool accurate);

		struct State
		{
			std::ptrdiff_t edictUnknown = 0;
			std::vector<Detour> detours;
			SolidMovedFn originalSolid = nullptr;
			TriggerMovedFn originalTrigger = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		thread_local const std::byte* movingEntity = nullptr;
		thread_local math::Vector3d movingFrom;

		void* CallSlot(void* object, std::ptrdiff_t slotOffset)
		{
			auto* vtable = *static_cast<const std::byte* const*>(object);
			return (*reinterpret_cast<void* (*const*)(void*)>(vtable + slotOffset))(object);
		}

		std::byte* EntityOf(const std::byte* edict)
		{
			auto* entities = TrackedEntities();
			auto* unknown = entities && edict ? ReadAt<void*>(reinterpret_cast<std::uintptr_t>(edict) + Current().edictUnknown) : nullptr;
			return unknown ? static_cast<std::byte*>(CallSlot(unknown, entities->Binary().getBaseEntitySlot)) : nullptr;
		}

		/// The entity, if it's far and not in a frame already
		std::byte* IfFar(std::byte* entity)
		{
			auto* entities = TrackedEntities();
			if (!entities || !entity)
				return nullptr;
			bool dirty = entities->AbsTransformDirty(entity);
			if ((!dirty && !vphysics::IsFar(math::Vector3d(*entities->AbsOrigin(entity)))) ||
				!entities->Origins().Tracks(entities->AbsOrigin(entity)))
				return nullptr;
			auto* active = EntityFrame::Active();
			if (active && !active->Suspended())
				return nullptr;
			if (dirty)
				reinterpret_cast<void (*)(std::byte*)>(entities->Binary().calcAbsolutePosition)(entity);
			return vphysics::IsFar(entities->Origin(entity)) ? entity : nullptr;
		}

		void SolidMovedHook(void* engine, std::byte* edict, void* collideable, const math::Vector3f* previous, bool accurate)
		{
			auto original = Current().originalSolid;
			// every awake prop comes through here each tick
			auto* entity = IfFar(OuterOf(collideable));
			auto bounds = entity ? FarSurroundingBounds(entity, collideable) : std::nullopt;
			if (!bounds)
				return original(engine, edict, collideable, previous, accurate);

			auto& entities = *TrackedEntities();
			auto origin = entities.Origin(entity);
			math::Vector3d way;
			if (previous && entity == movingEntity)
				way = movingFrom - origin;
			else if (previous && !SameWithinCoarsest(*previous, origin))
				way = math::Vector3d(*previous) - math::Vector3d(*entities.AbsOrigin(entity));
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				bounds->min[axis] += std::min(way[axis], 0.0);
				bounds->max[axis] += std::max(way[axis], 0.0);
			}
			if (!engine::AnyElement(TriggerList, *bounds))
				return;

			EntityFrame frame(entities, origin);
			frame.Place(entity);
			auto relative = mirror::Narrow(way);
			original(engine, edict, collideable, previous ? &relative : nullptr, accurate);
		}

		void TriggerMovedHook(void* engine, std::byte* edict, bool accurate)
		{
			auto original = Current().originalTrigger;
			auto* entity = IfFar(EntityOf(edict));
			if (!entity)
				return original(engine, edict, accurate);
			auto& entities = *TrackedEntities();
			EntityFrame frame(entities, entities.Origin(entity));
			frame.Place(entity);
			original(engine, edict, accurate);
		}
	}

	MoveStart::MoveStart(const std::byte* entity, const math::Vector3d& origin) : outerEntity_(movingEntity), outerOrigin_(movingFrom)
	{
		movingEntity = entity;
		movingFrom = origin;
	}

	MoveStart::~MoveStart()
	{
		movingEntity = outerEntity_;
		movingFrom = outerOrigin_;
	}

	std::expected<TouchSites, std::string> TouchSites::Locate(const ModuleImage& engine)
	{
		auto solid = sites::SolidMoved.Resolve(engine);
		if (!solid)
			return std::unexpected(solid.error());
		auto trigger = sites::TriggerMoved.Resolve(engine);
		if (!trigger)
			return std::unexpected(trigger.error());
		return TouchSites{.solidMoved = solid->Address(), .triggerMoved = trigger->Address()};
	}

	std::expected<void, std::string> TouchPatch::Apply(const ModuleImage& image)
	{
		auto found = TouchSites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		auto edictUnknown = sites::EdictUnknown.Get();
		if (!edictUnknown)
			return std::unexpected(edictUnknown.error());
		auto solid = Detour::Create(reinterpret_cast<void*>(found->solidMoved), reinterpret_cast<void*>(&SolidMovedHook));
		if (!solid)
			return std::unexpected(solid.error());
		auto trigger = Detour::Create(reinterpret_cast<void*>(found->triggerMoved), reinterpret_cast<void*>(&TriggerMovedHook));
		if (!trigger)
			return std::unexpected(trigger.error());

		auto& state = Current();
		state.edictUnknown = *edictUnknown;
		state.originalSolid = solid->Original<SolidMovedFn>();
		state.originalTrigger = trigger->Original<TriggerMovedFn>();
		for (auto* detour : {&*solid, &*trigger})
		{
			if (auto enabled = detour->Enable(); !enabled)
			{
				state.detours.clear();
				return enabled;
			}
			state.detours.push_back(std::move(*detour));
		}
		return {};
	}
}

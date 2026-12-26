#include "gmx/vphysics/world_anchors.h"

#include "gmx/vphysics/client_world.h"
#include "gmx/vphysics/static_objects.h"
#include "gmx/vphysics/vphysics_patch.h"

#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <tuple>

namespace gmx::vphysics
{
	namespace
	{
		constexpr double CellSize = 1024.0;
		constexpr double AtOrigin = 0.01;
		constexpr int MaxEnvironments = 8;

		using BBoxToCollideFn = void* (*)(void* collision, const Vector3f* mins, const Vector3f* maxs);
		using GetCallbackFlagsFn = unsigned short (*)(const void* object);
		using SetCallbackFlagsFn = void (*)(void* object, unsigned short flags);

		using Cell = std::tuple<void*, double, double, double>;

		struct State
		{
			std::mutex mutex;
			std::map<Cell, void*> anchors;
			std::atomic<bool> any = false;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		void* ServerEnvironment()
		{
			auto* physics = PhysicsInterfaces().physics;
			for (int i = 0; physics && i < MaxEnvironments; ++i)
			{
				auto* environment = Virtual<GetEnvironmentFn>(physics, PhysicsSlots().getActiveEnvironmentByIndex)(physics, i);
				if (environment && !IsClientEnvironment(environment))
					return environment;
			}
			return nullptr;
		}

		/// They all have this one
		const void* AnchorShape()
		{
			static const void* shape = [] {
				auto* collision = PhysicsInterfaces().collision;
				const Vector3f mins{-1.0f, -1.0f, -1.0f}, maxs{1.0f, 1.0f, 1.0f};
				return collision ? Virtual<BBoxToCollideFn>(collision, PhysicsSlots().bBoxToCollide)(collision, &mins, &maxs) : nullptr;
			}();
			return shape;
		}
	}

	bool IsWorldObject(GamePhysicsObject* object)
	{
		auto objects = DoublePhysicsObjects();
		return object && objects && Virtual<IsStaticFn>(object, PhysicsSlots().isStatic)(object) &&
			math::Length(objects->GetPosition(object).position) < AtOrigin;
	}

	GamePhysicsObject* WorldAnchorNear(GamePhysicsObject* world, const math::Vector3d& position)
	{
		auto objects = DoublePhysicsObjects();
		auto* environment = objects && !IsClientObject(world) ? ServerEnvironment() : nullptr;
		if (!environment)
			return nullptr;
		auto snap = [](double value) { return std::round(value / CellSize) * CellSize; };
		const math::Vector3d corner{snap(position.x), snap(position.y), snap(position.z)};

		auto& state = Current();
		const Cell cell{environment, corner.x, corner.y, corner.z};
		{
			std::scoped_lock lock(state.mutex);
			if (auto found = state.anchors.find(cell); found != state.anchors.end())
				return static_cast<GamePhysicsObject*>(found->second);
		}

		auto* shape = AnchorShape();
		if (!shape)
			return nullptr;
		const auto floats = corner.ToFloat();
		const Vector3f at{floats.x, floats.y, floats.z}, angles{};
		ObjectParams params;
		params.name = "gmx_world_anchor";
		params.gameData = Virtual<GetGameDataFn>(world, PhysicsSlots().getGameData)(world);
		params.enableCollisions = false;
		WorldPlacement placement;
		auto* object = Virtual<CreatePolyObjectFn>(environment, PhysicsSlots().createPolyObjectStatic)(environment, shape, 0, &at, &angles, &params);
		if (!object)
			return nullptr;
		// the world's flags: constraints don't listen for one of these going
		auto flags = Virtual<GetCallbackFlagsFn>(world, PhysicsSlots().getCallbackFlags)(world);
		Virtual<SetCallbackFlagsFn>(object, PhysicsSlots().setCallbackFlags)(object, flags);
		auto* anchor = static_cast<GamePhysicsObject*>(object);
		objects->PlaceNew(anchor, corner);

		std::scoped_lock lock(state.mutex);
		state.anchors[cell] = object;
		state.any = true;
		return anchor;
	}

	void ForgetWorldAnchor(const void* object)
	{
		auto& state = Current();
		if (!state.any)
			return;
		std::scoped_lock lock(state.mutex);
		std::erase_if(state.anchors, [object](const auto& anchor) { return anchor.second == object; });
		state.any = !state.anchors.empty();
	}
}

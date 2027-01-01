#include "gmx/patches.h"

#include "gmx/air/air_library.h"
#if defined(_WIN32)
#include "gmx/client/bone_setup_patch.h"
#include "gmx/client/client_frame_patch.h"
#include "gmx/client/client_lua_patch.h"
#include "gmx/client/entity_lists_patch.h"
#include "gmx/client/exposure_patch.h"
#include "gmx/client/model_lighting_patch.h"
#include "gmx/client/movement_patch.h"
#include "gmx/client/far_plane_patch.h"
#include "gmx/client/frame_step_shift.h"
#include "gmx/client/shader_detail_patch.h"
#include "gmx/client/showpos_patch.h"
#include "gmx/client/sky_cubemap.h"
#include "gmx/client/world_effects_patch.h"
#include "gmx/engine/client_view_patch.h"
#include "gmx/platform/d3d9_device_patch.h"
#include "gmx/platform/shader_api_patch.h"
#include "gmx/client/sun_shadows_patch.h"
#endif
#include "gmx/engine/handshake_patch.h"
#include "gmx/engine/level_switch_patch.h"
#include "gmx/engine/map_files_patch.h"
#include "gmx/engine/origin_encoding_patch.h"
#include "gmx/engine/partition_patch.h"
#include "gmx/engine/pvs_patch.h"
#if defined(_WIN32)
#include "gmx/engine/steam_packets_patch.h"
#endif
#include "gmx/engine/trace_patch.h"
#include "gmx/lua/addon_fixes.h"
#include "gmx/lua/chunk_loader.h"
#include "gmx/lua/coordinate_enums_patch.h"
#include "gmx/lua/lua_calls_patch.h"
#include "gmx/lua/menu_status_patch.h"
#include "gmx/lua/networked_vectors_patch.h"
#include "gmx/lua/update_patch.h"
#include "gmx/lua/userdata_patch.h"
#include "gmx/platform/background_window.h"
#include "gmx/platform/process.h"
#include "gmx/server/collision_property_patch.h"
#include "gmx/server/constraint_sources_patch.h"
#include "gmx/server/coord_limit_patch.h"
#include "gmx/server/entities_patch.h"
#include "gmx/server/lua_doubles_patch.h"
#include "gmx/server/movement_patch.h"
#include "gmx/server/server_scopes_patch.h"
#include "gmx/server/player_physics_patch.h"
#include "gmx/server/simulation_patch.h"
#include "gmx/server/touch_patch.h"
#include "gmx/server/transmit_patch.h"
#include "gmx/server/water_patch.h"
#include "gmx/server/weapons_patch.h"
#include "gmx/server/explosions_patch.h"
#include "gmx/vphysics/broadphase_patch.h"
#include "gmx/vphysics/buoyancy_patch.h"
#include "gmx/vphysics/collide_bounds_patch.h"
#include "gmx/vphysics/constraint_patch.h"
#include "gmx/vphysics/constraint_solver_patch.h"
#include "gmx/vphysics/contact_point_patch.h"
#include "gmx/vphysics/contact_solver_patch.h"
#include "gmx/vphysics/creation_patch.h"
#include "gmx/vphysics/drag_patch.h"
#include "gmx/vphysics/event_list_patch.h"
#include "gmx/vphysics/hit_solver_patch.h"
#include "gmx/vphysics/position_patch.h"
#include "gmx/vphysics/shadow_patch.h"
#include "gmx/vphysics/hull_patch.h"
#include "gmx/vphysics/impact_patch.h"
#include "gmx/vphysics/mindist_patch.h"
#include "gmx/vphysics/polysoup_patch.h"
#include "gmx/vphysics/sleep_patch.h"
#include "gmx/vphysics/step_memory_patch.h"
#include "gmx/vphysics/vehicle_patch.h"
#include "gmx/vphysics/vphysics_patch.h"
#include "gmx/vphysics/weld_patch.h"

#include <memory>

namespace gmx
{
	void AddPatches(PatchRegistry& registry, Host host)
	{
		bool game = host == Host::Game;
		// on the dedicated server everything follows the switch; in the game only the server half does
		auto add = [&](std::unique_ptr<Patch> patch, bool follows) { registry.Add(std::move(patch), follows); };
		auto both = [&](std::unique_ptr<Patch> patch) { add(std::move(patch), !game); };
		auto server = [&](std::unique_ptr<Patch> patch) { add(std::move(patch), true); };

		both(std::make_unique<engine::MapFilesPatch>());
		both(std::make_unique<lua::ChunkLoaderPatch>());
		both(std::make_unique<lua::AddonFixesPatch>());
		both(std::make_unique<air::AirLuaPatch>());
		both(std::make_unique<lua::UpdatePatch>());
		both(std::make_unique<vphysics::PolysoupPatch>());
		both(std::make_unique<engine::HandshakePatch>());
		both(std::make_unique<engine::OriginEncodingPatch>());
		both(std::make_unique<lua::UserdataPatch>());
		both(std::make_unique<lua::LuaCallsPatch>());

#if defined(_WIN32)
		both(std::make_unique<engine::SteamPacketsPatch>());
		auto client = [&](std::unique_ptr<Patch> patch) { add(std::move(patch), false); };
		if (game)
		{
			// before the partition and trace patches, which hook what this one checks
			client(std::make_unique<engine::ClientViewPatch>());
			client(std::make_unique<client::ModelLightingPatch>());
			client(std::make_unique<client::ClientFramePatch>());
			client(std::make_unique<client::ClientShiftPatch>());
			client(std::make_unique<client::EngineShiftPatch>());
			client(std::make_unique<client::BoneSetupPatch>());
			client(std::make_unique<client::ShowPosPatch>());
			client(std::make_unique<client::SkyCubemapPatch>());
			client(std::make_unique<client::FarPlanePatch>());
			client(std::make_unique<client::ExposurePatch>());
			// the same pictures as stock on any map
			if (!platform::HasLaunchOption(NoEntitySpeedupsOption))
				client(std::make_unique<client::EntityListsPatch>());
			client(std::make_unique<client::SunShadowsPatch>());
			client(std::make_unique<client::WorldEffectsPatch>());
			client(std::make_unique<client::ClientLuaPatch>());
			client(std::make_unique<lua::CoordinateEnumsPatch>(true));
			client(std::make_unique<lua::MenuStatusPatch>());
			client(std::make_unique<lua::NetworkedVectorsClientPatch>());
			client(std::make_unique<platform::ShaderApiPatch>());
			client(std::make_unique<client::ShaderDetailPatch>());
			client(std::make_unique<client::MovementPatch>());
			client(std::make_unique<platform::D3D9DevicePatch>(platform::HasLaunchOption(platform::BackgroundOption)));
		}
#endif

		server(std::make_unique<engine::LevelSwitchPatch>());
		// the game's own server runs between its client's work, which is relative to the client's frame
		if (game)
		{
			server(std::make_unique<server::ServerFramePatch>());
			server(std::make_unique<server::ServerLevelPatch>());
		}
		// the game's client keeps its physics in world space too (vphysics/client_world.h), on its own as well as beside its
		// own server. These change nothing near the origin, as on a stock map. Fast impacts do, and stay with the server
		both(std::make_unique<vphysics::DoubleInterfacePatch>());
		server(std::make_unique<vphysics::FastImpactPatch>());
		both(std::make_unique<vphysics::HullPrecisionPatch>());
		both(std::make_unique<vphysics::SleepPrecisionPatch>());
		both(std::make_unique<vphysics::CreationPatch>());
		both(std::make_unique<vphysics::ConstraintPatch>());
		both(std::make_unique<vphysics::ConstraintSolverPatch>());
		both(std::make_unique<vphysics::MindistPrecisionPatch>());
		both(std::make_unique<vphysics::BroadphasePatch>());
		both(std::make_unique<vphysics::VehiclePatch>());
		both(std::make_unique<vphysics::PositionPatch>());
		both(std::make_unique<vphysics::ContactPointPatch>());
		both(std::make_unique<vphysics::ShadowPatch>());
		both(std::make_unique<vphysics::DragPatch>());
		both(std::make_unique<vphysics::BuoyancyPatch>());
		// the same results as stock, so stock maps get them too
		if (!platform::HasLaunchOption(NoPhysicsSpeedupsOption))
		{
			add(std::make_unique<vphysics::ContactSolverPatch>(), false);
#if defined(_WIN32)
			add(std::make_unique<vphysics::StepMemoryPatch>(), false);
#endif
			add(std::make_unique<vphysics::WeldPatch>(), false);
			add(std::make_unique<vphysics::EventListPatch>(), false);
			add(std::make_unique<vphysics::HitSolverPatch>(), false);
			add(std::make_unique<vphysics::CollideBoundsPatch>(), false);
		}
		server(std::make_unique<engine::PartitionPatch>());
		both(std::make_unique<engine::TracePatch>(game ? engine::TraceRole::Both : engine::TraceRole::Server));
		server(std::make_unique<engine::PvsPatch>());
		server(std::make_unique<server::CoordLimitPatch>());
		server(std::make_unique<server::EntitiesPatch>());
		server(std::make_unique<server::LuaDoublesPatch>());
		server(std::make_unique<server::ConstraintSourcesPatch>());
		server(std::make_unique<server::CollisionPropertyPatch>());
		server(std::make_unique<server::TouchPatch>());
		server(std::make_unique<server::MovementPatch>());
		server(std::make_unique<server::PlayerPhysicsPatch>());
		server(std::make_unique<server::WeaponsPatch>());
		server(std::make_unique<server::ExplosionsPatch>());
		server(std::make_unique<server::SimulationPatch>());
		server(std::make_unique<server::WaterPatch>());
		server(std::make_unique<server::TransmitPatch>());
		server(std::make_unique<lua::CoordinateEnumsPatch>(false));
		server(std::make_unique<lua::NetworkedVectorsServerPatch>());
	}
}

#include "gmx/client/client_lua_patch.h"

#include "gmx/air/air_library.h"
#include "gmx/client/bone_setup_patch.h"
#include "gmx/client/client_binary.h"
#include "gmx/client/client_frame_patch.h"
#include "gmx/client/effect_data.h"
#include "gmx/client/far_entities.h"
#include "gmx/client/frame_step_shift.h"
#include "gmx/client/own_views.h"
#include "gmx/client/render_space.h"
#include "gmx/client/world_objects.h"
#include "gmx/engine/double_queries.h"
#include "gmx/engine/origin_encoding_patch.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/lua/anchored_functions.h"
#include "gmx/lua/gmx_table.h"
#include "gmx/lua/lua_calls_patch.h"
#include "gmx/lua/matrix_library.h"
#include "gmx/lua/net_vectors.h"
#include "gmx/lua/userdata.h"
#include "gmx/lua/userdata_patch.h"
#include "gmx/lua/vector_library.h"
#include "gmx/memory/code.h"
#include "gmx/mirror/mirror.h"
#include "gmx/platform/rtti.h"
#include "gmx/server/lua_json.h"
#include "gmx/server/lua_wrapping.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gmx::client
{
	namespace
	{
		namespace wrapping = server::wrapping;

		/// When a function's positions are world positions
		enum class Space
		{
			Always,
			/// Drawn with: in a 3D view with no model matrix (client/render_space.h)
			Drawn,
			/// In a 3D view
			View3D,
			/// The model matrix, in a 3D view, when there is one
			Model,
		};

		/// Which of a function's arguments and results are positions (bit i is index i + 1), and the position fields
		/// of a table argument or of a table got back as its first result
		struct Spec
		{
			Space space = Space::Always;
			std::uint8_t arguments = 0;
			std::uint8_t results = 0;
			std::array<const char*, 2> argumentFields{};
			std::array<const char*, 3> resultFields{};
			/// Where the table argument is
			int table = 1;
			/// VMatrix arguments and results whose translation is a position
			std::uint8_t matrixArguments = 0;
			std::uint8_t matrixResults = 0;
			/// The matrix arguments go on top of the current one when this argument is true (cam.PushModelMatrix's multiply)
			int multipliedWhen = 0;
			/// Its positions are the current view's even without a Space of its own
			bool ofView = false;
			/// Zero is no position (a CTakeDamageInfo without one)
			bool zeroIsNone = false;
		};

		constexpr std::uint8_t At(int index)
		{
			return static_cast<std::uint8_t>(1u << (index - 1));
		}

		constexpr Spec Takes(std::uint8_t arguments) { return {.arguments = arguments}; }
		constexpr Spec Gives(std::uint8_t results) { return {.results = results}; }

		constexpr Spec Trace{.argumentFields = {"start", "endpos"}, .resultFields = {"HitPos", "StartPos"}};
		/// Theirs are in the current view, whatever's drawn
		constexpr Spec Seen(std::uint8_t arguments, std::uint8_t results = 0) { return {.arguments = arguments, .results = results, .ofView = true}; }
		constexpr Spec View{.argumentFields = {"origin"}};
		constexpr Spec Attachment{.resultFields = {"Pos"}};
		constexpr Spec Damage(std::uint8_t arguments, std::uint8_t results = 0) { return {.arguments = arguments, .results = results, .zeroIsNone = true}; }
		constexpr Spec TakesMatrix(std::uint8_t arguments) { return {.matrixArguments = arguments}; }
		constexpr Spec GivesMatrix(std::uint8_t results) { return {.matrixResults = results}; }
		constexpr Spec Draws(std::uint8_t arguments) { return {.space = Space::Drawn, .arguments = arguments}; }

		struct Wrapped
		{
			const char* table;
			const char* field;
			Spec spec;
		};

		/// Metatables
		constexpr Wrapped Methods[] = {
			{"Entity", "SetPos", Takes(At(2))},
			{"Entity", "SetNetworkOrigin", Takes(At(2))},
			{"Entity", "GetSurroundingBounds", Gives(At(1) | At(2))},
			{"Entity", "GetAttachment", Attachment},
			{"Entity", "SetBoneMatrix", TakesMatrix(At(3))},
			{"Entity", "SetBonePosition", Takes(At(3))},
			{"Entity", "SetRenderBoundsWS", Takes(At(2) | At(3))},
			{"Entity", "FireBullets", {.argumentFields = {"Src"}, .table = 2}},
			{"Entity", "DispatchTraceAttack", {.argumentFields = {"HitPos", "StartPos"}, .table = 3}},
			{"Entity", "GetTouchTrace", {.resultFields = {"HitPos", "StartPos"}}},
			{"Entity", "IsLineOfSightClear", Takes(At(2))},
			{"CTakeDamageInfo", "GetDamagePosition", Damage(0, At(1))},
			{"CTakeDamageInfo", "SetDamagePosition", Damage(At(2))},
			{"CTakeDamageInfo", "GetReportedPosition", Damage(0, At(1))},
			{"CTakeDamageInfo", "SetReportedPosition", Damage(At(2))},
			{"Player", "GetShootPos", Gives(At(1))},
			{"PhysObj", "GetPos", Gives(At(1))},
			{"PhysObj", "SetPos", Takes(At(2))},
			{"PhysObj", "LocalToWorld", Gives(At(1))},
			{"PhysObj", "WorldToLocal", Takes(At(2))},
			{"PhysObj", "ApplyForceOffset", Takes(At(3))},
			{"PhysObj", "CalculateForceOffset", Takes(At(3))},
			{"PhysObj", "GetVelocityAtPoint", Takes(At(2))},
			{"PhysObj", "GetPositionMatrix", GivesMatrix(At(1))},
			{"PhysObj", "GetShadowPos", Gives(At(1))},
			{"Vector", "ToScreen", Seen(At(1))},
			{"CLuaEmitter", "Add", Takes(At(3))},
			{"CLuaEmitter", "SetPos", Takes(At(2))},
			{"CLuaEmitter", "GetPos", Gives(At(1))},
			{"CLuaParticle", "SetPos", Takes(At(2))},
			{"CLuaParticle", "GetPos", Gives(At(1))},
			{"CNewParticleEffect", "SetSortOrigin", Takes(At(2))},
			{"ProjectedTexture", "SetPos", Takes(At(2))},
			{"ProjectedTexture", "GetPos", Gives(At(1))},
			// prediction moves the local player in the frame
			{"CMoveData", "GetOrigin", Gives(At(1))},
			{"CMoveData", "SetOrigin", Takes(At(2))},
			{"CMoveData", "GetConstraintCenter", Gives(At(1))},
			{"CMoveData", "SetConstraintCenter", Takes(At(2))},
		};

		/// Libraries, then globals (no table)
		constexpr Wrapped Functions[] = {
			{"util", "TraceLine", Trace},
			{"util", "TraceHull", Trace},
			{"util", "TraceEntity", Trace},
			{"util", "TraceEntityHull", Trace},
			{"util", "PointContents", Takes(At(1))},
			{"util", "Decal", Takes(At(2) | At(3))},
			{"util", "DecalEx", Takes(At(3))},
			{"util", "ScreenShake", Takes(At(1))},
			{"render", "DrawLine", Draws(At(1) | At(2))},
			{"render", "DrawBox", Draws(At(1))},
			{"render", "DrawWireframeBox", Draws(At(1))},
			{"render", "DrawSphere", Draws(At(1))},
			{"render", "DrawWireframeSphere", Draws(At(1))},
			{"render", "DrawBeam", Draws(At(1) | At(2))},
			{"render", "AddBeam", Draws(At(1))},
			{"render", "DrawSprite", Draws(At(1))},
			{"render", "DrawQuad", Draws(At(1) | At(2) | At(3) | At(4))},
			{"render", "DrawQuadEasy", Draws(At(1))},
			{"render", "SetLightingOrigin", Takes(At(1))},
			{"render", "ComputeLighting", Takes(At(1))},
			{"render", "ComputeDynamicLighting", Takes(At(1))},
			{"render", "GetLightColor", Takes(At(1))},
			{"render", "GetSurfaceColor", Takes(At(1) | At(2))},
			{"render", "ComputePixelDiameterOfSphere", Seen(At(1))},
			{"debugoverlay", "Axis", Takes(At(1))},
			{"debugoverlay", "Box", Takes(At(1))},
			{"debugoverlay", "BoxAngles", Takes(At(1))},
			{"debugoverlay", "Cross", Takes(At(1))},
			{"debugoverlay", "EntityTextAtPosition", Takes(At(1))},
			{"debugoverlay", "Grid", Takes(At(1))},
			{"debugoverlay", "Line", Takes(At(1) | At(2))},
			{"debugoverlay", "Sphere", Takes(At(1))},
			{"debugoverlay", "SweptBox", Takes(At(1) | At(2))},
			{"debugoverlay", "Text", Takes(At(1))},
			{"debugoverlay", "Triangle", Takes(At(1) | At(2) | At(3))},
			{"effects", "BeamRingPoint", Takes(At(1))},
			{"effects", "BubbleTrail", Takes(At(1) | At(2))},
			// a world box to fill
			{"effects", "Bubbles", Takes(At(1) | At(2))},
			{"effects", "TracerSound", Takes(At(1) | At(2))},
			{"cam", "Start3D2D", {.space = Space::View3D, .arguments = At(1)}},
			{"cam", "PushModelMatrix", {.space = Space::View3D, .matrixArguments = At(1), .multipliedWhen = 2}},
			{"cam", "GetModelMatrix", {.space = Space::Model, .matrixResults = At(1)}},
			{"render", "RenderView", View},
			{"render", "GetViewSetup", {.resultFields = {"origin"}}},
			{"ents", "FindInSphere", Takes(At(1))},
			{"ents", "FindInBox", Takes(At(1) | At(2))},
			{"ents", "FindInCone", Takes(At(1))},
			{"ents", "FindAlongRay", Takes(At(1) | At(2))},
			{"sound", "Play", Takes(At(2))},
			{"util", "ParticleTracer", Takes(At(2) | At(3))},
			{"util", "ParticleTracerEx", Takes(At(2) | At(3))},
			{nullptr, "ParticleEffect", Takes(At(2))},
			{nullptr, "EyePos", Seen(0, At(1))},
			{nullptr, "MainEyePos", Gives(At(1))},
			{nullptr, "ParticleEmitter", Takes(At(1))},
			{nullptr, "EmitSound", Takes(At(2))},
		};

		/// Hooks C++ runs with positions: which of their arguments are, a table argument with one, and whether the table
		/// they give back has one
		struct HookSpec
		{
			std::string_view name;
			std::uint8_t arguments = 0;
			int tableArgument = 0;
			const char* tableField = "origin";
			/// C++ reads the table argument again when the hook gives back true
			bool readBack = false;
			/// The table it gives back has an origin
			bool resultOrigin = false;
			/// The first thing it gives back is a position
			bool resultPosition = false;
		};

		constexpr HookSpec Hooks[] = {
			{.name = "CalcView", .arguments = At(2), .resultOrigin = true},
			{.name = "CalcVehicleView", .tableArgument = 3, .resultOrigin = true},
			{.name = "RenderScene", .arguments = At(1)},
			{.name = "PlayerFootstep", .arguments = At(2)},
			{.name = "DrawPhysgunBeam", .arguments = At(6)},
			{.name = "CalcViewModelView", .arguments = At(3) | At(5), .resultPosition = true},
			{.name = "EntityFireBullets", .tableArgument = 2, .tableField = "Src", .readBack = true},
			{.name = "PostEntityFireBullets", .tableArgument = 2, .tableField = "Src"},
			{.name = "EntityEmitSound", .tableArgument = 1, .tableField = "Pos", .readBack = true},
			{.name = "PlayerFireAnimationEvent", .arguments = At(2)},
		};

		/// Functions C++ calls on the entity itself, with a position as their first argument. ACF's scalable entities
		/// return GetPos() from CalcAbsolutePosition
		constexpr HookSpec EntityHooks[] = {
			{.name = "CalcAbsolutePosition", .arguments = At(2), .resultPosition = true},
			{.name = "FireAnimationEvent", .arguments = At(2)},
		};
		/// SWEP:GetTracerOrigin(), where the weapon's tracers start
		constexpr HookSpec TracerOrigin{.name = "GetTracerOrigin", .resultPosition = true};

		/// In the registry, the tables calls read back, by how deep the call is
		constexpr const char* ReadBack = "gmx.client_read_back";

		struct State
		{
			ClientBinary binary;
			std::optional<Detour> detour;
			using InitLuaClassesFn = void (*)(void* luaInterface);
			InitLuaClassesFn original = nullptr;
			std::atomic<lua::lua_State*> client = nullptr;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		/// The frame, when it's away from the origin
		std::optional<math::Vector3d> Moved()
		{
			auto frame = engine::ClientFrame();
			if (!frame || (frame->x == 0.0 && frame->y == 0.0 && frame->z == 0.0))
				return std::nullopt;
			return frame;
		}

		/// Where the first argument's floats are measured from: the frame, or its own origin while its bones are set up
		std::optional<math::Vector3d> FrameOf(const lua::Api& api, lua::lua_State* L)
		{
			if (Placing())
			{
				if (auto handle = lua::EntityHandleAt(api, L, 1))
				{
					if (auto origin = PlacedOrigin(*handle))
						return origin;
				}
			}
			return Moved();
		}

		bool IsIdentity(const math::Matrix4x4d& matrix)
		{
			constexpr auto identity = math::Matrix4x4d::Identity();
			return std::equal(&matrix.m[0][0], &matrix.m[0][0] + 16, &identity.m[0][0]);
		}

		/// Whether the positions of a function of this space are world positions now
		bool InWorld(Space space)
		{
			if (space == Space::Always)
				return true;
			auto current = CurrentRenderSpace();
			switch (space)
			{
			case Space::Drawn: return current.World();
			case Space::View3D: return current.view3D;
			case Space::Model: return current.view3D && !current.modelIdentity;
			default: return true;
			}
		}

		/// Pushes a Vector from outside a wrapper, where its metatable isn't an upvalue
		void PushVector(const lua::Api& api, lua::lua_State* L, const math::Vector3d& value)
		{
			api.getfield(L, lua::RegistryIndex, "Vector");
			lua::PushVector(api, L, value, api.gettop(L));
			api.remove(L, -2);
		}

		/// table[field] += shift, for a Vector field of the table at an absolute index
		void ShiftField(const lua::Api& api, lua::lua_State* L, int table, const char* field, const math::Vector3d& shift)
		{
			if (!field || api.type(L, table) != lua::Table)
				return;
			api.getfield(L, table, field);
			auto vector = lua::VectorRef::At(api, L, -1);
			api.settop(L, -2);
			if (!vector)
				return;
			PushVector(api, L, vector->Get() + shift);
			api.setfield(L, table, field);
		}

		/// Replaces the table at an absolute index with a shallow copy, so the caller's own table isn't changed
		void CopyTable(const lua::Api& api, lua::lua_State* L, int index)
		{
			api.createtable(L, 0, 8);
			int copy = api.gettop(L);
			api.pushnil(L);
			while (api.next(L, index))
			{
				api.pushvalue(L, -2);
				api.insert(L, -2);
				api.rawset(L, copy);
			}
			api.insert(L, index);
			api.remove(L, index + 1);
		}

		int PositionsWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = FrameOf(api, L);
			if (!frame)
				return wrapping::CallOriginal(L);
			const auto& spec = *static_cast<const Spec*>(api.touserdata(L, wrapping::Data));
			if (!InWorld(spec.space))
				return wrapping::CallOriginal(L);
			if (spec.space != Space::Always || spec.ofView)
				frame = DrawingOrigin(*frame);

			int arguments = api.gettop(L);
			for (int i = 1; i <= arguments && i <= 8; ++i)
			{
				if (!(spec.arguments & At(i)))
					continue;
				if (auto vector = wrapping::VectorArgument(L, i); vector && !(spec.zeroIsNone && *vector == math::Vector3d{}))
					wrapping::ReplaceVector(L, i, *vector - *frame);
			}
			if (spec.argumentFields[0] && arguments >= spec.table && api.type(L, spec.table) == lua::Table)
			{
				CopyTable(api, L, spec.table);
				for (const auto* field : spec.argumentFields)
					ShiftField(api, L, spec.table, field, -*frame);
			}
			// the caller's matrices get themselves back afterwards
			std::array<std::optional<std::pair<lua::MatrixRef, math::Matrix4x4d>>, 2> matrices{};
			std::size_t moved = 0;
			// on top of no matrix, a multiplied one is a world matrix like any other
			bool multiplied = spec.multipliedWhen && spec.multipliedWhen <= arguments && api.toboolean(L, spec.multipliedWhen);
			bool relative = multiplied && !CurrentRenderSpace().modelIdentity;
			for (int i = 1; i <= arguments && i <= 8 && !relative && moved < matrices.size(); ++i)
			{
				if (!(spec.matrixArguments & At(i)))
					continue;
				if (auto matrix = lua::MatrixRef::At(api, L, i))
				{
					auto value = matrix->Get();
					// nothing on top of nothing: what's drawn stays in world space
					if (multiplied && IsIdentity(value))
						continue;
					matrices[moved++].emplace(*matrix, value);
					matrix->SetTranslation(value.Translation() - *frame);
				}
			}

			auto argumentVectors = spec.results ? wrapping::VectorArguments(L) : wrapping::ArgumentVectors{};
			int results = wrapping::CallOriginal(L);
			for (std::size_t i = 0; i < moved; ++i)
				matrices[i]->first.Set(matrices[i]->second);
			for (int i = 1; i <= results && i <= 8; ++i)
			{
				if (!(spec.matrixResults & At(i)))
					continue;
				if (auto matrix = lua::MatrixRef::At(api, L, i))
					matrix->SetTranslation(matrix->Translation() + *frame);
			}
			for (int i = 1; i <= results && i <= 8; ++i)
			{
				if (!(spec.results & At(i)))
					continue;
				if (auto vector = wrapping::VectorArgument(L, i); vector && !(spec.zeroIsNone && *vector == math::Vector3d{}))
					wrapping::SetResultVector(L, i, *vector + *frame, argumentVectors);
			}
			if (results >= 1)
			{
				for (const auto* field : spec.resultFields)
					ShiftField(api, L, 1, field, *frame);
			}
			return results;
		}

		/// The double the server sent, while the entity is still there, else where the client has it
		int GetPosWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = engine::ClientFrame();
			if (!frame)
				return wrapping::CallOriginal(L);
			auto handle = lua::EntityHandleAt(api, L, 1);
			int results = wrapping::CallOriginal(L);
			auto vector = results >= 1 ? lua::VectorRef::At(api, L, 1) : std::nullopt;
			if (!vector)
				return results;
			auto placedAt = handle && Placing() ? PlacedOrigin(*handle) : std::nullopt;
			auto position = vector->Get() + (placedAt ? *placedAt : *frame);
			if (handle && !placedAt)
				position = ExactOrigin(*handle, vector->Floats(), *frame);
			wrapping::SetResultVector(L, 1, position, {});
			return results;
		}

		/// A bone's translation from Entity:GetBoneMatrix or GetBonePosition in world space: the double kept from
		/// setting up a far entity's bones, else the floats from where they're measured
		math::Vector3d BoneInWorld(std::optional<std::uint32_t> handle, int bone, const math::Vector3d& floats,
			const std::optional<math::Vector3d>& from)
		{
			if (handle)
			{
				if (auto exact = ExactBone(*handle, bone, mirror::Narrow(floats)))
					return *exact;
			}
			return from ? floats + *from : floats;
		}

		int BoneMatrixWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			if (!engine::ClientFrame())
				return wrapping::CallOriginal(L);
			auto handle = lua::EntityHandleAt(api, L, 1);
			int bone = static_cast<int>(api.tonumber(L, 2));
			auto from = FrameOf(api, L);
			int results = wrapping::CallOriginal(L);
			if (auto matrix = results >= 1 ? lua::MatrixRef::At(api, L, 1) : std::nullopt)
				matrix->SetTranslation(BoneInWorld(handle, bone, matrix->Translation(), from));
			return results;
		}

		/// Entity:CopyBoneMatrix(bone, matrix) writes into the matrix, and leaves it alone without that bone
		int CopyBoneMatrixWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto matrix = engine::ClientFrame() ? lua::MatrixRef::At(api, L, 3) : std::nullopt;
			if (!matrix)
				return wrapping::CallOriginal(L);
			auto handle = lua::EntityHandleAt(api, L, 1);
			int bone = static_cast<int>(api.tonumber(L, 2));
			auto from = FrameOf(api, L);
			auto before = matrix->FloatBits();
			int results = wrapping::CallOriginal(L);
			if (matrix->FloatBits() != before)
				matrix->SetTranslation(BoneInWorld(handle, bone, matrix->Translation(), from));
			return results;
		}

		/// Entity:GetParentWorldTransformMatrix(), the identity without a parent
		int ParentTransformWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto from = FrameOf(api, L);
			if (!from)
				return wrapping::CallOriginal(L);
			int top = api.gettop(L);
			bool parented = wrapping::CallMethod(L, "GetMoveParent", 1) && lua::EntityHandleAt(api, L, -1).value_or(InvalidHandle) != InvalidHandle;
			api.settop(L, top);
			int results = wrapping::CallOriginal(L);
			if (auto matrix = parented && results >= 1 ? lua::MatrixRef::At(api, L, 1) : std::nullopt)
				matrix->SetTranslation(matrix->Translation() + *from);
			return results;
		}

		/// cam.GetViewMatrix() turns world positions into the view's
		int ViewMatrixWrapper(lua::lua_State* L)
		{
			auto frame = Moved();
			int results = wrapping::CallOriginal(L);
			if (!frame || !InWorld(Space::View3D))
				return results;
			auto origin = DrawingOrigin(*frame);
			if (auto matrix = results >= 1 ? lua::MatrixRef::At(wrapping::Lua(), L, 1) : std::nullopt)
			{
				auto value = matrix->Get();
				math::Vector3d turned;
				for (std::size_t row = 0; row < 3; ++row)
					turned[row] = value.m[row][0] * origin.x + value.m[row][1] * origin.y + value.m[row][2] * origin.z;
				matrix->SetTranslation(value.Translation() - turned);
			}
			return results;
		}

		int BonePositionWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			if (!engine::ClientFrame())
				return wrapping::CallOriginal(L);
			auto handle = lua::EntityHandleAt(api, L, 1);
			int bone = static_cast<int>(api.tonumber(L, 2));
			auto from = FrameOf(api, L);
			int results = wrapping::CallOriginal(L);
			if (auto vector = results >= 1 ? wrapping::VectorArgument(L, 1) : std::nullopt)
				wrapping::ReplaceVector(L, 1, BoneInWorld(handle, bone, *vector, from));
			return results;
		}

		/// Where each particle effect Lua made is, in world space, by its userdata
		std::unordered_map<const void*, math::Vector3d>& EffectOrigins()
		{
			static std::unordered_map<const void*, math::Vector3d> origins;
			return origins;
		}

		constexpr std::size_t MaxEffectOrigins = 4096;

		void RememberEffect(const void* effect, const math::Vector3d& origin)
		{
			auto& origins = EffectOrigins();
			if (origins.size() >= MaxEffectOrigins)
				origins.clear();
			origins[effect] = origin;
		}

		/// CreateParticleSystemNoEntity(name, pos, ang)
		int CreateEffectWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = Moved();
			auto position = frame ? wrapping::VectorArgument(L, 2) : std::nullopt;
			if (position)
				wrapping::ReplaceVector(L, 2, *position - *frame);
			int results = wrapping::CallOriginal(L);
			if (position && results >= 1 && api.type(L, 1) == lua::Userdata)
				RememberEffect(api.topointer(L, 1), *position);
			return results;
		}

		/// CNewParticleEffect:SetControlPoint(id, value). Control point 0 is where the effect is. The others hold positions
		/// or values (colours, sizes), which the system's functions tell apart. Without them, one nearer the effect than
		/// the world's origin is a position
		int SetControlPointWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = Moved();
			auto value = frame ? wrapping::VectorArgument(L, 3) : std::nullopt;
			if (!value)
				return wrapping::CallOriginal(L);
			const void* effect = api.topointer(L, 1);
			auto point = static_cast<int>(api.tonumber(L, 2));
			bool position = true;
			if (point == 0)
				RememberEffect(effect, *value);
			else if (auto values = ValueControlPoints(lua::ValueAt(api, L, 1, lua::TypeParticleSystem)))
				position = point < 0 || point > 63 || !((*values >> point) & 1);
			else
			{
				const auto& origins = EffectOrigins();
				auto found = origins.find(effect);
				auto anchor = found != origins.end() ? found->second : *frame;
				position = math::LengthSqr(*value - anchor) < math::LengthSqr(*value);
			}
			if (position)
				wrapping::ReplaceVector(L, 3, *value - *frame);
			return wrapping::CallOriginal(L);
		}

		/// IMesh:DrawSkinned(bones, relative). Without relative the bones are world-space matrices
		int DrawSkinnedWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = Moved();
			if (!frame || api.type(L, 2) != lua::Table || api.toboolean(L, 3))
				return wrapping::CallOriginal(L);
			frame = DrawingOrigin(*frame);
			// the caller's matrices get themselves back afterwards
			std::vector<std::pair<lua::MatrixRef, math::Matrix4x4d>> moved;
			for (int i = 1;; ++i)
			{
				api.pushnumber(L, i);
				api.rawget(L, 2);
				auto matrix = lua::MatrixRef::At(api, L, -1);
				api.settop(L, -2);
				if (!matrix)
					break;
				auto value = matrix->Get();
				moved.emplace_back(*matrix, value);
				matrix->SetTranslation(value.Translation() - *frame);
			}
			int results = wrapping::CallOriginal(L);
			for (const auto& [matrix, value] : moved)
				matrix.Set(value);
			return results;
		}

		/// Entity's __newindex. Entity:SetRenderOrigin is Lua setting ent.m_RenderOrigin, which keeps the Vector in the
		/// entity's table and copies it in for C++. C++ gets it from the frame, and the table keeps the caller's own
		int EntityNewIndexWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto frame = Moved();
			std::size_t length = 0;
			const char* key = api.type(L, 2) == lua::String ? api.tolstring(L, 2, &length) : nullptr;
			auto world = frame && key && std::string_view(key, length) == "m_RenderOrigin" ? wrapping::VectorArgument(L, 3)
																						  : std::nullopt;
			if (!world)
				return wrapping::CallOriginal(L);
			api.settop(L, 3);
			api.pushvalue(L, wrapping::Original);
			api.pushvalue(L, 1);
			api.pushvalue(L, 2);
			PushVector(api, L, *world - *frame);
			api.call(L, 3, 0);
			if (wrapping::CallMethod(L, "GetTable", 1) && api.type(L, -1) == lua::Table)
			{
				api.pushvalue(L, 2);
				api.pushvalue(L, 3);
				api.rawset(L, -3);
			}
			return 0;
		}

		/// Entity:GetLocalPos, GetNetworkOrigin and SetLocalPos. Without a parent the local position is the world one,
		/// and with one it's left as it is. A client-only entity has no network origin
		enum class LocalPosition
		{
			Get,
			Network,
			Set,
		};
		constexpr LocalPosition GetLocal = LocalPosition::Get;
		constexpr LocalPosition GetNetwork = LocalPosition::Network;
		constexpr LocalPosition SetLocal = LocalPosition::Set;

		bool HasParent(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			int top = api.gettop(L);
			bool parent = false;
			if (wrapping::CallMethod(L, "GetParent", 1) && wrapping::CallMethodOn(L, api.gettop(L), "IsValid", 1))
				parent = api.toboolean(L, -1) != 0;
			api.settop(L, top);
			return parent;
		}

		int LocalPositionWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			auto which = *static_cast<const LocalPosition*>(api.touserdata(L, wrapping::Data));
			auto frame = Moved();
			auto handle = lua::EntityHandleAt(api, L, 1);
			if (!frame || !handle || HasParent(L))
				return wrapping::CallOriginal(L);
			if (which == LocalPosition::Network && static_cast<int>(*handle & (EntityEntries - 1)) >= NetworkedEntries)
				return wrapping::CallOriginal(L);
			if (which == LocalPosition::Set)
			{
				if (auto position = wrapping::VectorArgument(L, 2))
					wrapping::ReplaceVector(L, 2, *position - *frame);
				return wrapping::CallOriginal(L);
			}
			int results = wrapping::CallOriginal(L);
			if (auto vector = results >= 1 ? lua::VectorRef::At(api, L, 1) : std::nullopt)
				vector->Set(ExactOrigin(*handle, vector->Floats(), *frame));
			return results;
		}

		/// GMod's type for an IMesh
		constexpr std::uint8_t TypeMesh = 28;

		/// The frame a mesh being built has its positions from, decided at mesh.Begin. Its vertices are all drawn at
		/// mesh.End, in the same space. An IMesh built with mesh.Begin(imesh, ...) is drawn later, in whatever space
		/// it's drawn in, so its positions go in as they are
		std::optional<math::Vector3d> meshFrame;

		int MeshBeginWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			bool stored = api.type(L, 1) == lua::Userdata && lua::TypeOf(api.touserdata(L, 1)) == TypeMesh;
			auto frame = Moved();
			meshFrame = !stored && frame && CurrentRenderSpace().World() ? std::optional(DrawingOrigin(*frame)) : std::nullopt;
			return wrapping::CallOriginal(L);
		}

		int MeshPositionWrapper(lua::lua_State* L)
		{
			auto position = meshFrame ? wrapping::VectorArgument(L, 1) : std::nullopt;
			if (position)
				wrapping::ReplaceVector(L, 1, *position - *meshFrame);
			return wrapping::CallOriginal(L);
		}

		/// Where a clip plane's normal is: Entity:SetRenderClipPlane(normal, distance), render.PushCustomClipPlane(normal,
		/// distance). The distance follows it
		constexpr int MethodPlane = 2;
		constexpr int LibraryPlane = 1;

		/// A world plane's distance, from the frame
		int ClipPlaneWrapper(lua::lua_State* L)
		{
			const auto& api = wrapping::Lua();
			int normalAt = *static_cast<const int*>(api.touserdata(L, wrapping::Data));
			auto frame = Moved();
			auto normal = frame ? wrapping::VectorArgument(L, normalAt) : std::nullopt;
			if (!normal || api.type(L, normalAt + 1) != lua::Number)
				return wrapping::CallOriginal(L);
			if (normalAt == LibraryPlane)
				frame = DrawingOrigin(*frame);
			api.pushnumber(L, api.tonumber(L, normalAt + 1) - math::Dot(*normal, *frame));
			api.insert(L, normalAt + 1);
			api.remove(L, normalAt + 2);
			return wrapping::CallOriginal(L);
		}

		/// Per thread, what each call into Lua still has to convert on its way out
		thread_local std::vector<const HookSpec*> calls;

		const HookSpec* HookNamed(std::string_view name)
		{
			for (const auto& hook : Hooks)
			{
				if (hook.name == name)
					return &hook;
			}
			return nullptr;
		}

		/// The function being called is the entity's own of that name
		bool CallsOwn(const lua::Api& api, lua::lua_State* L, int function, std::string_view name)
		{
			api.getfield(L, function + 1, name.data());
			bool same = api.rawequal(L, -1, function) != 0;
			api.settop(L, -2);
			return same;
		}

		bool IsWeapon(std::uint32_t handle)
		{
			static std::unordered_map<const void*, bool> weapons;
			auto* entity = ClientEntity(handle);
			if (!entity)
				return false;
			auto [found, added] = weapons.try_emplace(*reinterpret_cast<const void* const*>(entity), false);
			if (added)
				found->second = platform::DerivesFrom(entity, "C_BaseCombatWeapon");
			return found->second;
		}

		const HookSpec* EntityHook(const lua::Api& api, lua::lua_State* L, int function, int arguments, int results)
		{
			auto handle = arguments >= 1 && api.type(L, function + 1) == lua::Userdata ? lua::EntityHandleAt(api, L, function + 1) : std::nullopt;
			if (!handle)
				return nullptr;
			if (arguments == 1)
				return results == 1 && IsWeapon(*handle) && CallsOwn(api, L, function, TracerOrigin.name) ? &TracerOrigin : nullptr;
			if (arguments < 3 || !lua::VectorRef::At(api, L, function + 2))
				return nullptr;
			for (const auto& hook : EntityHooks)
			{
				if (CallsOwn(api, L, function, hook.name))
					return &hook;
			}
			return nullptr;
		}

		/// The positions of a table C++ made: a trace (a bullet's callback, SWEP:DoImpactEffect), or a collision
		void TraceToWorld(const lua::Api& api, lua::lua_State* L, int index, const math::Vector3d& frame)
		{
			for (const char* field : {"HitPos", "StartPos"})
				ShiftField(api, L, index, field, frame);
		}

		void KeepForReadBack(const lua::Api& api, lua::lua_State* L, int index, int slot)
		{
			api.getfield(L, lua::RegistryIndex, ReadBack);
			if (api.type(L, -1) != lua::Table)
			{
				api.settop(L, -2);
				api.createtable(L, 0, 0);
				api.pushvalue(L, -1);
				api.setfield(L, lua::RegistryIndex, ReadBack);
			}
			api.pushvalue(L, index);
			api.rawseti(L, -2, slot);
			api.settop(L, -2);
		}

		void PutBackInFrame(const lua::Api& api, lua::lua_State* L, int slot, const char* field, const math::Vector3d& frame)
		{
			int top = api.gettop(L);
			api.getfield(L, lua::RegistryIndex, ReadBack);
			api.pushnumber(L, slot);
			api.rawget(L, top + 1);
			ShiftField(api, L, top + 2, field, -frame);
			api.pushnil(L);
			api.rawseti(L, top + 1, slot);
			api.settop(L, top);
		}

		constexpr std::string_view PreOpaque = "PreDrawOpaqueRenderables", PostOpaque = "PostDrawOpaqueRenderables";

		/// render.SetScissorRect(0, 0, 0, 0, enable)
		void DrawNothing(const lua::Api& api, lua::lua_State* L, bool enable)
		{
			int top = api.gettop(L);
			api.getfield(L, lua::GlobalsIndex, "render");
			if (api.type(L, -1) == lua::Table)
			{
				api.getfield(L, -1, "SetScissorRect");
				for (int i = 0; i < 4; ++i)
					api.pushnumber(L, 0.0);
				api.pushboolean(L, enable);
				lua::PCallInFrame(L, 5, 0);
			}
			api.settop(L, top);
		}

		/// PreDrawOpaqueRenderables(depth, skybox, skybox3D) and its Post. Without a 3D skybox the engine calls the world's
		/// own drawing the skybox's, and scripts skip that. A GMX map runs them as one with a 3D skybox does: once for the
		/// skybox, where nothing shows, then for the world
		void SkyArguments(const lua::Api& api, lua::lua_State* L, int name, int arguments, std::string_view hook)
		{
			int first = name + 2;
			if (arguments != 5 || !api.toboolean(L, first + 1) || api.toboolean(L, first + 2) || !level::CurrentLevel())
				return;
			api.pushboolean(L, false);
			api.insert(L, first + 1);
			api.remove(L, first + 2);
			if (hook != PreOpaque)
				return;
			int top = api.gettop(L);
			DrawNothing(api, L, true);
			for (auto sky : {PreOpaque, PostOpaque})
			{
				api.pushvalue(L, name - 1);
				api.pushlstring(L, sky.data(), sky.size());
				api.pushvalue(L, name + 1);
				api.pushvalue(L, first);
				api.pushboolean(L, true);
				api.pushboolean(L, true);
				if (lua::PCallInFrame(L, arguments, 0) != 0)
				{
					api.pushlstring(L, "\n", 1);
					api.getfield(L, lua::GlobalsIndex, "ErrorNoHalt");
					api.insert(L, top + 1);
					lua::PCallInFrame(L, 2, 0);
				}
				api.settop(L, top);
			}
			DrawNothing(api, L, false);
		}

		/// hook.Call(name, gamemode, ...) from C++
		void ObserveCall(bool entering, lua::lua_State* L, int arguments, int results, int status)
		{
			if (L != Current().client.load())
				return;
			const auto* api = lua::LoadedApi();
			if (!entering)
			{
				if (calls.empty())
					return;
				const auto* hook = calls.back();
				calls.pop_back();
				auto frame = Moved();
				// on an error there's only the error on top
				if (!hook || !frame || status != 0 || results < 1)
					return;
				int first = api->gettop(L) - results + 1;
				if (first < 1)
					return;
				if (hook->readBack && api->type(L, first) == lua::Boolean && api->toboolean(L, first))
					PutBackInFrame(*api, L, static_cast<int>(calls.size()) + 1, hook->tableField, *frame);
				if (hook->resultOrigin && api->type(L, first) == lua::Table)
				{
					// the table may be one Lua keeps: the frame's copy goes back to C++
					CopyTable(*api, L, first);
					ShiftField(*api, L, first, "origin", -*frame);
				}
				if (hook->resultPosition)
				{
					if (auto vector = lua::VectorRef::At(*api, L, first))
					{
						PushVector(*api, L, vector->Get() - *frame);
						api->insert(L, first);
						api->remove(L, first + 1);
					}
				}
				return;
			}

			const HookSpec* hook = nullptr;
			auto frame = Moved();
			int name = api->gettop(L) - arguments + 1;
			// the hook's own arguments come after its name and the gamemode
			int first = name + 2;
			if (arguments >= 2 && api->type(L, name) == lua::String && api->type(L, name + 1) == lua::Table)
			{
				std::size_t length = 0;
				const char* text = api->tolstring(L, name, &length);
				std::string_view called(text, length);
				if (called == PreOpaque || called == PostOpaque)
					SkyArguments(*api, L, name, arguments, called);
				else if (called == "NotifyShouldTransmit")
					EntityTransmitted();
				else if (frame)
					hook = HookNamed(called);
			}
			else if (frame)
			{
				hook = EntityHook(*api, L, name - 1, arguments, results);
				// a method: the entity, then its arguments
				first = name;
			}
			calls.push_back(hook);
			if (!frame)
				return;
			for (int index = std::max(first, 1), top = api->gettop(L); index <= top; ++index)
			{
				if (api->type(L, index) == lua::Table)
					TraceToWorld(*api, L, index, *frame);
			}
			if (!hook)
				return;
			for (int i = 1; i <= 8 && first + i - 1 <= api->gettop(L); ++i)
			{
				if (!(hook->arguments & At(i)))
					continue;
				int index = first + i - 1;
				if (auto vector = lua::VectorRef::At(*api, L, index))
				{
					PushVector(*api, L, vector->Get() + *frame);
					api->insert(L, index);
					api->remove(L, index + 1);
				}
			}
			int table = first + hook->tableArgument - 1;
			if (!hook->tableArgument || table > api->gettop(L) || api->type(L, table) != lua::Table)
				return;
			ShiftField(*api, L, table, hook->tableField, *frame);
			// PostEntityFireBullets has the trace in its table
			api->getfield(L, table, "Trace");
			if (api->type(L, -1) == lua::Table)
				TraceToWorld(*api, L, api->gettop(L), *frame);
			api->settop(L, -2);
			if (hook->readBack)
				KeepForReadBack(*api, L, table, static_cast<int>(calls.size()));
		}

		std::expected<void, std::string> Install(lua::lua_State* L)
		{
			const auto* api = lua::LoadedApi();
			if (!api)
				return std::unexpected("lua_shared.dll's API isn't loaded");
			if (auto vectors = lua::InstallVectorLibrary(*api, L); !vectors)
				return std::unexpected(std::format("Vector: {}", vectors.error()));
			// world-space matrices are far out like positions are
			if (auto matrices = lua::InstallMatrixLibrary(*api, L); !matrices)
				Log::Warning("client lua: VMatrix: {}", matrices.error());
			lua::InstallGmxTable(*api, L);
			air::InstallAirLibrary(*api, L, air::Realm::Client);
			if (auto wrapped = wrapping::Wrap(*api, L, "Entity", "GetPos", &GetPosWrapper); !wrapped)
				return wrapped;
			int missing = 0;
			for (const auto& method : Methods)
			{
				if (auto wrapped = wrapping::WrapWith(*api, L, method.table, method.field, &PositionsWrapper, &method.spec); !wrapped)
				{
					Log::Warning("client lua: not wrapped: {}", wrapped.error());
					++missing;
				}
			}
			for (const auto& function : Functions)
			{
				auto wrapped = function.table
					? wrapping::WrapLibraryWith(*api, L, function.table, function.field, &PositionsWrapper, &function.spec)
					: wrapping::WrapGlobalWith(*api, L, function.field, &PositionsWrapper, &function.spec);
				if (!wrapped)
				{
					Log::Warning("client lua: not wrapped: {}", wrapped.error());
					++missing;
				}
			}
			if (auto wrapped = wrapping::WrapGlobalWith(*api, L, "CreateParticleSystemNoEntity", &CreateEffectWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapWith(*api, L, "CNewParticleEffect", "SetControlPoint", &SetControlPointWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapWith(*api, L, "IMesh", "DrawSkinned", &DrawSkinnedWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapWith(*api, L, "Entity", "GetBoneMatrix", &BoneMatrixWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapWith(*api, L, "Entity", "CopyBoneMatrix", &CopyBoneMatrixWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapWith(*api, L, "Entity", "GetParentWorldTransformMatrix", &ParentTransformWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapLibraryWith(*api, L, "cam", "GetViewMatrix", &ViewMatrixWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapWith(*api, L, "Entity", "GetBonePosition", &BonePositionWrapper, nullptr); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			for (auto [name, which] : {std::pair{"GetLocalPos", &GetLocal}, std::pair{"GetNetworkOrigin", &GetNetwork},
					 std::pair{"SetLocalPos", &SetLocal}})
			{
				if (auto wrapped = wrapping::WrapWith(*api, L, "Entity", name, &LocalPositionWrapper, which); !wrapped)
				{
					Log::Warning("client lua: not wrapped: {}", wrapped.error());
					++missing;
				}
			}
			for (auto functions : {lua::SharedAnchoredFunctions(), lua::ClientAnchoredFunctions()})
			{
				if (auto anchored = lua::InstallAnchoredFunctions(*api, L, functions); !anchored)
				{
					Log::Warning("client lua: not wrapped: {}", anchored.error());
					++missing;
				}
			}
			if (auto views = InstallOwnViews(*api, L, Current().binary); !views)
			{
				Log::Warning("client lua: not wrapped: {}", views.error());
				++missing;
			}
			if (auto objects = InstallWorldObjects(*api, L); !objects)
			{
				Log::Warning("client lua: not wrapped: {}", objects.error());
				++missing;
			}
			if (auto effects = InstallEffectData(*api, L, Current().binary); !effects)
			{
				Log::Warning("client lua: not wrapped: {}", effects.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapLibrary(*api, L, "mesh", "Begin", &MeshBeginWrapper); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapLibrary(*api, L, "mesh", "Position", &MeshPositionWrapper); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::Wrap(*api, L, "Entity", "__newindex", &EntityNewIndexWrapper); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapWith(*api, L, "Entity", "SetRenderClipPlane", &ClipPlaneWrapper, &MethodPlane); !wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto wrapped = wrapping::WrapLibraryWith(*api, L, "render", "PushCustomClipPlane", &ClipPlaneWrapper, &LibraryPlane);
				!wrapped)
			{
				Log::Warning("client lua: not wrapped: {}", wrapped.error());
				++missing;
			}
			if (auto far = InstallFarEntityFunctions(*api, L); !far)
			{
				Log::Warning("client lua: not wrapped: {}", far.error());
				++missing;
			}
			if (auto json = server::InstallJsonFunctions(*api, L); !json)
			{
				Log::Warning("client lua: not wrapped: {}", json.error());
				++missing;
			}
			if (auto net = lua::InstallWideNetVectors(*api, L); !net)
			{
				Log::Warning("client lua: not wrapped: {}", net.error());
				++missing;
			}
			Log::Info("client lua: world space, {} functions not found", missing);
			return {};
		}

		void FrameMoved(const math::Vector3d&, const math::Vector3d& to)
		{
			ShiftLights(to);
			PlaceAudioChannels(Current().client.load());
		}

		void Rendered(const math::Vector3d& frame, const math::Vector3d& player)
		{
			ForgetOwnViews();
			PlaceProjectedTextures(Current().client.load(), frame, player);
		}

		void InitLuaClassesHook(void* luaInterface)
		{
			auto& state = Current();
			state.original(luaInterface);
			state.client = nullptr;
			air::ForgetHeavens(air::Realm::Client);
			if (!engine::WideOrigins())
				return;
			auto* L = lua::StateOf(ReadAt<void*>(state.binary.luaInterfaceGlobal));
			if (!L)
				return Log::Warning("client lua: no client lua_State");
			if (auto installed = Install(L); !installed)
				return Log::Warning("client lua: {}", installed.error());
			state.client = L;
		}
	}

	lua::lua_State* ClientLuaState()
	{
		return Current().client.load();
	}

	std::expected<void, std::string> ClientLuaPatch::Apply(const ModuleImage& image)
	{
		auto binary = ClientBinary::Shared(image);
		if (!binary)
			return std::unexpected(binary.error());
		auto& state = Current();
		state.binary = *binary;
		SetRenderSpace(reinterpret_cast<void* const*>(binary->materialSystemGlobal), binary->getRenderContextSlot, binary->getMatrixSlot);
		SetFarEntitiesBinary(*binary, image);
		OnFrameMoved(&FrameMoved);
		OnRendered(&Rendered);
		auto detour = Detour::Create(reinterpret_cast<void*>(binary->initLuaClasses), reinterpret_cast<void*>(&InitLuaClassesHook));
		if (!detour)
			return std::unexpected(detour.error());
		state.original = detour->Original<State::InitLuaClassesFn>();
		if (auto enabled = detour->Enable(); !enabled)
			return enabled;
		state.detour.emplace(std::move(*detour));
		lua::SetClientCallObserver(&ObserveCall);
		return {};
	}
}

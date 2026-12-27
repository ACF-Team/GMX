#include "gmx/client/frame_step_shift.h"

#include "gmx/client/client_frame_patch.h"
#include "gmx/client/frame_step_shift_sites.h"
#include "gmx/log.h"
#include "gmx/memory/code.h"
#include "gmx/memory/signature.h"
#include "gmx/mirror/mirror.h"
#include "gmx/platform/rtti.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gmx::client
{
	namespace
	{
		/// A CUtlLinkedList's "no element"
		constexpr std::uint16_t InvalidIndex = 0xFFFF;
		/// CParticleCollection's control points go up to MAX_PARTICLE_CONTROL_POINTS - 1
		constexpr int MaxControlPoint = 63;
		/// XYZ, PREV_XYZ, TRACE_P0 and TRACE_P1. Positions only when the stride is a vec3's
		constexpr int PositionAttributes[] = {0, 2, 17, 18};
		constexpr std::size_t Vec3Stride = 12;
		/// Beam_t's attachment points
		constexpr int BeamAttachmentCount = 10;
		/// MAX_CHANNELS
		constexpr int MaxChannels = 128;
		/// DmAttributeType_t's AT_INT
		constexpr int AttributeInt = 2;

		/// The one operator that remembers where its control point was, and moves its particles by the change
		constexpr std::string_view PositionLock = "Movement Lock to Control Point";

		/// A function's attribute naming a control point
		struct FunctionAttribute
		{
			std::string_view function;
			std::string_view attribute;
		};

		/// Control points these read or write as values (counts, sizes, colours, speeds, durations), not positions.
		/// Every other attribute naming a control point is taken as a position
		constexpr FunctionAttribute ValueAttributes[] = {
			{"emit_continuously", "emission count scale control point"},
			{"emit_instantaneously", "emission count scale control point"},
			{"emit to maintain count", "maintain count scale control point"},
			{"Lifespan Maintain Count Decay", "maintain count scale control point"},
			{"Position Along Ring", "Override CP (X/Y/Z *= Radius/Thickness/Speed)"},
			{"Position Along Ring", "Override CP 2 (X/Y/Z *= Pitch/Yaw/Roll)"},
			{"Position Within Sphere Random", "scale cp (distance/speed/local speed)"},
			{"Remap Control Point to Scalar", "input control point number"},
			{"Sequence From Control Point", "control point"},
			{"Movement Lag Compensation", "Desired Velocity CP"},
			{"Movement Lag Compensation", "Latency CP"},
			{"Movement Max Velocity", "Override Max Velocity from this CP"},
			// Valve's spelling
			{"Movement Place On Ground", "interploation distance tolerance cp"},
			{"Movement Match Particle Velocities", "Control Point to Broadcast Speed and Direction To"},
			{"Remap Average Scalar Value to CP", "output control point"},
			{"Remap CP Speed to CP", "output control point"},
			{"Remap Distance Between Two Control Points to CP", "output control point"},
			{"Remap Particle BBox Volume to CP", "output control point"},
			{"Set CP Offset to CP Percentage Between Two Control Points", "offset control point"},
			{"Restart Effect after Duration", "Control Point to Scale Duration"},
			{"Stop Effect after Duration", "Control Point to Scale Duration"},
			{"render_rope", "scale CP start"},
			{"render_rope", "scale CP end"},
		};

		/// A value unless it goes into the particles' position
		constexpr FunctionAttribute RemapToVector = {"Remap Control Point to Vector", "input control point number"};
		/// A velocity, unless it's compared with another point: then both are positions
		constexpr FunctionAttribute VelocityFromPoint = {"Velocity Set from Control Point", "control point number"};

		/// The game's numbers the shifts use (frame_step_shift_sites.h), for this build
		struct ClientLayout
		{
			std::ptrdiff_t effectsElements = 0;
			std::ptrdiff_t effectsHead = 0;
			std::ptrdiff_t newEffectsHead = 0;
			std::ptrdiff_t elementSize = 0;
			std::ptrdiff_t elementNext = 0;
			std::array<std::ptrdiff_t, 3> localTransformTranslation{};
			std::ptrdiff_t localTransformIdentity = 0;
			std::ptrdiff_t bindingMin = 0;
			std::ptrdiff_t bindingMax = 0;
			std::ptrdiff_t bindingSim = 0;
			std::ptrdiff_t materialsElements = 0;
			std::ptrdiff_t materialsHead = 0;
			std::ptrdiff_t materialSentinel = 0;
			std::ptrdiff_t particleNext = 0;
			std::ptrdiff_t particlePosition = 0;
			std::ptrdiff_t newEffectRenderHandle = 0;
			std::ptrdiff_t newEffectCollection = 0;
			std::ptrdiff_t newEffectNext = 0;
			std::ptrdiff_t activeParticles = 0;
			std::ptrdiff_t definition = 0;
			std::ptrdiff_t controlPoints = 0;
			std::ptrdiff_t controlPointSize = 0;
			std::array<std::ptrdiff_t, 2> controlPointPositions{};
			std::ptrdiff_t hitBoxes = 0;
			std::ptrdiff_t hitBoxesSize = 0;
			std::ptrdiff_t previousBoxCount = 0;
			std::ptrdiff_t previousBoxes = 0;
			std::ptrdiff_t boxSize = 0;
			std::array<std::ptrdiff_t, 3> boxTranslation{};
			std::ptrdiff_t childNext = 0;
			std::ptrdiff_t childrenHead = 0;
			std::ptrdiff_t center = 0;
			std::ptrdiff_t boundsValid = 0;
			std::ptrdiff_t minBounds = 0;
			std::ptrdiff_t maxBounds = 0;
			std::ptrdiff_t highestControlPoint = 0;
			std::ptrdiff_t attributes = 0;
			std::ptrdiff_t initialAttributes = 0;
			std::ptrdiff_t strides = 0;
			std::ptrdiff_t initialStrides = 0;
			std::ptrdiff_t contextData = 0;
			std::ptrdiff_t operatorContexts = 0;
			std::ptrdiff_t lockPosition = 0;
			std::array<std::ptrdiff_t, 3> lockTranslation{};
			std::ptrdiff_t definitionScreenSpace = 0;
			std::array<std::ptrdiff_t, 6> functionLists{};
			std::ptrdiff_t vectorSize = 0;
			std::ptrdiff_t functionFactory = 0;
			int factoryGetNameSlot = 0;
			int factoryGetUnpackSlot = 0;
			std::ptrdiff_t unpackEntrySize = 0;
			std::ptrdiff_t unpackType = 0;
			std::ptrdiff_t unpackOffset = 0;
			std::ptrdiff_t activeBeams = 0;
			std::ptrdiff_t beamNext = 0;
			std::ptrdiff_t beamAttachments = 0;
			std::ptrdiff_t beamTrail = 0;
			std::ptrdiff_t trailOrigin = 0;
			int getSortOriginSlot = 0;
		};

		struct EngineLayout
		{
			std::ptrdiff_t channelSize = 0;
			std::ptrdiff_t channelSfx = 0;
			std::ptrdiff_t channelOrigin = 0;
			std::ptrdiff_t overlayType = 0;
			std::ptrdiff_t overlayNext = 0;
			std::ptrdiff_t textUseOrigin = 0;
			std::ptrdiff_t textNext = 0;
		};

		/// Takes each value for this build into its field; the first one not known is the error
		class Taker
		{
		public:
			template <class T, class Into>
			void operator()(const Value<T>& value, Into& into)
			{
				if (auto got = value.Get())
					into = *got;
				else if (missing_.empty())
					missing_ = got.error();
			}

			std::expected<void, std::string> Result() const
			{
				if (!missing_.empty())
					return std::unexpected(missing_);
				return {};
			}

		private:
			std::string missing_;
		};

		std::expected<ClientLayout, std::string> ResolveClientLayout()
		{
			ClientLayout layout;
			Taker take;
			take(sites::ParticleMgrEffectsElements, layout.effectsElements);
			take(sites::ParticleMgrEffectsHead, layout.effectsHead);
			take(sites::ParticleMgrNewEffectsHead, layout.newEffectsHead);
			take(sites::LinkedListElementSize, layout.elementSize);
			take(sites::LinkedListElementNext, layout.elementNext);
			take(sites::BindingLocalTransformTranslation, layout.localTransformTranslation);
			take(sites::BindingLocalTransformIdentity, layout.localTransformIdentity);
			take(sites::BindingMin, layout.bindingMin);
			take(sites::BindingMax, layout.bindingMax);
			take(sites::BindingSim, layout.bindingSim);
			take(sites::BindingMaterialsElements, layout.materialsElements);
			take(sites::BindingMaterialsHead, layout.materialsHead);
			take(sites::EffectMaterialSentinel, layout.materialSentinel);
			take(sites::ParticleNext, layout.particleNext);
			take(sites::ParticlePosition, layout.particlePosition);
			take(sites::NewEffectRenderHandle, layout.newEffectRenderHandle);
			take(sites::NewEffectCollection, layout.newEffectCollection);
			take(sites::NewEffectNext, layout.newEffectNext);
			take(sites::CollectionActiveParticles, layout.activeParticles);
			take(sites::CollectionDefinition, layout.definition);
			take(sites::CollectionControlPoints, layout.controlPoints);
			take(sites::ControlPointSize, layout.controlPointSize);
			take(sites::ControlPointPositions, layout.controlPointPositions);
			take(sites::CollectionHitBoxes, layout.hitBoxes);
			take(sites::HitBoxesSize, layout.hitBoxesSize);
			take(sites::HitBoxesPreviousCount, layout.previousBoxCount);
			take(sites::HitBoxesPrevious, layout.previousBoxes);
			take(sites::HitBoxSize, layout.boxSize);
			take(sites::HitBoxTranslation, layout.boxTranslation);
			take(sites::CollectionChildNext, layout.childNext);
			take(sites::CollectionChildrenHead, layout.childrenHead);
			take(sites::CollectionCenter, layout.center);
			take(sites::CollectionBoundsValid, layout.boundsValid);
			take(sites::CollectionMinBounds, layout.minBounds);
			take(sites::CollectionMaxBounds, layout.maxBounds);
			take(sites::CollectionHighestControlPoint, layout.highestControlPoint);
			take(sites::CollectionAttributes, layout.attributes);
			take(sites::CollectionInitialAttributes, layout.initialAttributes);
			take(sites::CollectionStrides, layout.strides);
			take(sites::CollectionInitialStrides, layout.initialStrides);
			take(sites::CollectionContextData, layout.contextData);
			take(sites::DefinitionOperatorContexts, layout.operatorContexts);
			take(sites::PositionLockPosition, layout.lockPosition);
			take(sites::PositionLockTranslation, layout.lockTranslation);
			take(sites::DefinitionScreenSpace, layout.definitionScreenSpace);
			take(sites::DefinitionFunctionLists, layout.functionLists);
			take(sites::UtlVectorSize, layout.vectorSize);
			take(sites::FunctionFactory, layout.functionFactory);
			take(sites::FactoryGetNameSlot, layout.factoryGetNameSlot);
			take(sites::FactoryGetUnpackSlot, layout.factoryGetUnpackSlot);
			take(sites::UnpackEntrySize, layout.unpackEntrySize);
			take(sites::UnpackType, layout.unpackType);
			take(sites::UnpackOffset, layout.unpackOffset);
			take(sites::BeamsActive, layout.activeBeams);
			take(sites::BeamNext, layout.beamNext);
			take(sites::BeamAttachments, layout.beamAttachments);
			take(sites::BeamTrail, layout.beamTrail);
			take(sites::BeamTrailOrigin, layout.trailOrigin);
			take(sites::GetSortOriginSlot, layout.getSortOriginSlot);
			if (auto taken = take.Result(); !taken)
				return std::unexpected(taken.error());
			return layout;
		}

		std::expected<EngineLayout, std::string> ResolveEngineLayout()
		{
			EngineLayout layout;
			Taker take;
			take(sites::ChannelSize, layout.channelSize);
			take(sites::ChannelSfx, layout.channelSfx);
			take(sites::ChannelOrigin, layout.channelOrigin);
			take(sites::OverlayType, layout.overlayType);
			take(sites::OverlayNext, layout.overlayNext);
			take(sites::OverlayTextUseOrigin, layout.textUseOrigin);
			take(sites::OverlayTextNext, layout.textNext);
			if (auto taken = take.Result(); !taken)
				return std::unexpected(taken.error());
			return layout;
		}

		using RenderableChangedFn = void (*)(void* leafSystem, unsigned short handle);
		using FactoryGetNameFn = const char* (*)(const void* factory);
		using FactoryGetUnpackFn = const std::byte* (*)(const void* factory);

		/// What a system's functions do with its control points: bit n for point n
		struct ControlPointRoles
		{
			std::uint64_t values = 0;
			std::uint64_t positions = 0;
		};

		/// A definition's roles, with its function lists as they were when they were worked out
		struct KnownRoles
		{
			std::array<std::pair<const void*, int>, 6> lists{};
			ControlPointRoles roles;
			/// Which of its operators are position locks
			std::vector<int> locks;
		};

		struct ClientState
		{
			ClientLayout layout;
			ModuleImage image;
			std::byte* particleMgr = nullptr;
			/// CParticleEffect::GetSortOrigin, and where it keeps the origin
			std::uintptr_t storedSortOrigin = 0;
			std::ptrdiff_t sortOrigin = 0;
			std::ptrdiff_t newEffectSortOrigin = 0;
			void** leafSystem = nullptr;
			int renderableChangedSlot = 0;
			std::uintptr_t beamsVTable = 0;
			/// The static CViewRenderBeams, found once it's constructed
			std::byte* beams = nullptr;
			/// By CParticleSystemDefinition. Main thread only
			std::unordered_map<const std::byte*, KnownRoles> roles;
		};

		struct EngineState
		{
			EngineLayout layout;
			std::byte* channels = nullptr;
			const int* totalChannels = nullptr;
			std::byte** overlays = nullptr;
			std::byte** overlayText = nullptr;
		};

		ClientState& Client()
		{
			static ClientState state;
			return state;
		}

		EngineState& Engine()
		{
			static EngineState state;
			return state;
		}

		template <class T>
		T& Field(void* object, std::ptrdiff_t offset)
		{
			return *reinterpret_cast<T*>(static_cast<std::byte*>(object) + offset);
		}

		template <class T>
		const T& Field(const void* object, std::ptrdiff_t offset)
		{
			return *reinterpret_cast<const T*>(static_cast<const std::byte*>(object) + offset);
		}

		std::uint64_t PointBit(int point)
		{
			return point >= 0 && point <= MaxControlPoint ? std::uint64_t{1} << point : 0;
		}

		/// "control point" or "cp" in it, but not a field of one or a count of them
		bool NamesControlPoint(std::string_view name)
		{
			std::string lower(name);
			std::ranges::transform(lower, lower.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
			if (lower.find("field") != std::string::npos || lower.starts_with('#'))
				return false;
			if (lower.find("control point") != std::string::npos)
				return true;
			auto letter = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; };
			for (auto at = lower.find("cp"); at != std::string::npos; at = lower.find("cp", at + 1))
			{
				if ((at == 0 || !letter(lower[at - 1])) && (at + 2 == lower.size() || !letter(lower[at + 2])))
					return true;
			}
			return false;
		}

		/// An int attribute of a function by its name
		std::optional<int> IntAttribute(const std::byte* function, const std::byte* table, std::string_view name)
		{
			const auto& layout = Client().layout;
			for (const auto* entry = table; entry && Field<const char*>(entry, 0); entry += layout.unpackEntrySize)
			{
				if (Field<int>(entry, layout.unpackType) == AttributeInt && name == Field<const char*>(entry, 0))
					return Field<int>(function, Field<int>(entry, layout.unpackOffset));
			}
			return std::nullopt;
		}

		std::string_view FunctionName(const std::byte* function)
		{
			const auto& layout = Client().layout;
			const auto* factory = Field<const std::byte*>(function, layout.functionFactory);
			if (!factory)
				return {};
			const auto* vtable = Field<const std::uintptr_t*>(factory, 0);
			return reinterpret_cast<FactoryGetNameFn>(vtable[layout.factoryGetNameSlot])(factory);
		}

		void AddFunctionRoles(const std::byte* function, ControlPointRoles& roles)
		{
			const auto& layout = Client().layout;
			const auto* factory = Field<const std::byte*>(function, layout.functionFactory);
			if (!factory)
				return;
			const auto* vtable = Field<const std::uintptr_t*>(factory, 0);
			auto name = FunctionName(function);
			const auto* table = reinterpret_cast<FactoryGetUnpackFn>(vtable[layout.factoryGetUnpackSlot])(factory);
			for (const auto* entry = table; entry && Field<const char*>(entry, 0); entry += layout.unpackEntrySize)
			{
				std::string_view attribute = Field<const char*>(entry, 0);
				if (Field<int>(entry, layout.unpackType) != AttributeInt || !NamesControlPoint(attribute))
					continue;
				auto bit = PointBit(Field<int>(function, Field<int>(entry, layout.unpackOffset)));
				bool value = std::ranges::any_of(ValueAttributes,
					[&](const FunctionAttribute& known) { return known.function == name && known.attribute == attribute; });
				if (name == RemapToVector.function && attribute == RemapToVector.attribute)
				{
					auto output = IntAttribute(function, table, "output field");
					value = !output || !std::ranges::contains(PositionAttributes, *output);
				}
				else if (name == VelocityFromPoint.function && attribute == VelocityFromPoint.attribute)
					value = IntAttribute(function, table, "comparison control point number").value_or(-1) < 0;
				(value ? roles.values : roles.positions) |= bit;
			}
		}

		const KnownRoles& DefinitionRoles(const std::byte* definition)
		{
			auto& state = Client();
			const auto& layout = state.layout;
			KnownRoles now;
			for (std::size_t i = 0; i < layout.functionLists.size(); ++i)
			{
				now.lists[i] = {Field<const void*>(definition, layout.functionLists[i]),
					Field<int>(definition, layout.functionLists[i] + layout.vectorSize)};
			}
			// a reloaded definition has new lists
			auto known = state.roles.find(definition);
			if (known != state.roles.end() && known->second.lists == now.lists)
				return known->second;
			for (const auto& [functions, count] : now.lists)
			{
				for (int i = 0; functions && i < count; ++i)
				{
					if (const auto* function = static_cast<const std::byte* const*>(functions)[i])
						AddFunctionRoles(function, now.roles);
				}
			}
			// the first list is m_Operators
			const auto& [operators, operatorCount] = now.lists[0];
			for (int i = 0; operators && i < operatorCount; ++i)
			{
				const auto* function = static_cast<const std::byte* const*>(operators)[i];
				if (function && FunctionName(function) == PositionLock)
					now.locks.push_back(i);
			}
			return state.roles[definition] = std::move(now);
		}

		void AddCollectionRoles(const std::byte* collection, ControlPointRoles& roles)
		{
			const auto& layout = Client().layout;
			if (const auto* definition = Field<const std::byte*>(collection, layout.definition))
			{
				const auto& own = DefinitionRoles(definition).roles;
				roles.values |= own.values;
				roles.positions |= own.positions;
			}
			for (const auto* child = Field<const std::byte*>(collection, layout.childrenHead); child;
				 child = Field<const std::byte*>(child, layout.childNext))
				AddCollectionRoles(child, roles);
		}

		/// Points the collection or its children read as values and none reads as a position. A child gets its points
		/// from its parent, so it's the whole tree's
		std::uint64_t ValuePoints(const std::byte* collection)
		{
			ControlPointRoles roles;
			AddCollectionRoles(collection, roles);
			return roles.values & ~(roles.positions | PointBit(0));
		}

		void ShiftFloat(float& value, double by)
		{
			value = mirror::Narrow(static_cast<double>(value) - by);
		}

		void Shift(void* object, std::ptrdiff_t offset, const math::Vector3d& delta)
		{
			auto& value = Field<math::Vector3f>(object, offset);
			value = mirror::Narrow(math::Vector3d(value) - delta);
		}

		/// Where a pattern from the sites header matches, and the parsed pattern to read its captures with
		std::expected<std::pair<Signature, std::vector<std::size_t>>, std::string> FindEvery(std::span<const std::byte> code,
			const Value<std::string_view>& pattern)
		{
			auto text = pattern.Get();
			if (!text)
				return std::unexpected(text.error());
			auto signature = Signature::Parse(*text);
			if (!signature)
				return std::unexpected(signature.error());
			auto found = signature->FindAll(code);
			return std::pair{std::move(*signature), std::move(found)};
		}

		void RenderableChanged(unsigned short handle)
		{
			const auto& state = Client();
			if (handle == InvalidIndex || !state.leafSystem || !*state.leafSystem)
				return;
			void* leafSystem = *state.leafSystem;
			(*reinterpret_cast<RenderableChangedFn**>(leafSystem))[state.renderableChangedSlot](leafSystem, handle);
		}

		/// Its particles, or its local space, and its bounds. m_LastMin and m_LastMax stay, so the next update sees it
		/// moved and places it again
		void ShiftEffect(std::byte* binding, const math::Vector3d& delta)
		{
			const auto& state = Client();
			const auto& layout = state.layout;
			if (Field<bool>(binding, layout.localTransformIdentity))
			{
				auto* elements = Field<std::byte*>(binding, layout.materialsElements);
				for (auto i = Field<std::uint16_t>(binding, layout.materialsHead); elements && i != InvalidIndex;
					 i = Field<std::uint16_t>(elements, i * layout.elementSize + layout.elementNext))
				{
					auto* sentinel = Field<std::byte*>(elements, i * layout.elementSize) + layout.materialSentinel;
					for (auto* particle = Field<std::byte*>(sentinel, layout.particleNext); particle && particle != sentinel;
						 particle = Field<std::byte*>(particle, layout.particleNext))
						Shift(particle, layout.particlePosition, delta);
				}
			}
			else
			{
				for (std::size_t axis = 0; axis < 3; ++axis)
					ShiftFloat(Field<float>(binding, layout.localTransformTranslation[axis]), delta[axis]);
			}
			Shift(binding, layout.bindingMin, delta);
			Shift(binding, layout.bindingMax, delta);
			// an entity's sim gives its own origin, which the entity shift already moved
			auto* sim = Field<std::byte*>(binding, layout.bindingSim);
			if (sim && (*reinterpret_cast<std::uintptr_t**>(sim))[layout.getSortOriginSlot] == state.storedSortOrigin)
				Shift(sim, state.sortOrigin, delta);
		}

		/// Blocks of four particles: the x of each, then the y, then the z. The stride is floats per block
		void ShiftAttribute(std::byte* collection, std::ptrdiff_t pointers, std::ptrdiff_t strides, int attribute, int count,
			const math::Vector3d& delta)
		{
			const auto& layout = Client().layout;
			auto* data = Field<float*>(collection, pointers + attribute * 8);
			auto stride = Field<std::size_t>(collection, strides + attribute * 8);
			if (!data || stride != Vec3Stride)
				return;
			// initial values that are the live ones
			if (pointers == layout.initialAttributes && data == Field<float*>(collection, layout.attributes + attribute * 8))
				return;
			for (int block = 0; block < (count + 3) / 4; ++block)
			{
				auto* lanes = data + block * stride;
				for (int lane = 0; lane < 4; ++lane)
				{
					ShiftFloat(lanes[lane], delta.x);
					ShiftFloat(lanes[4 + lane], delta.y);
					ShiftFloat(lanes[8 + lane], delta.z);
				}
			}
		}

		/// Where its position locks last saw their control points. Left behind, they'd carry every particle off by the step
		void ShiftLocks(std::byte* collection, const std::byte* definition, const math::Vector3d& delta)
		{
			const auto& layout = Client().layout;
			auto* contexts = Field<std::byte*>(collection, layout.contextData);
			const auto* offsets = Field<const std::size_t*>(definition, layout.operatorContexts);
			int count = Field<int>(definition, layout.operatorContexts + layout.vectorSize);
			if (!contexts || !offsets)
				return;
			for (int lock : DefinitionRoles(definition).locks)
			{
				if (lock >= count)
					continue;
				auto* context = contexts + offsets[lock];
				// it hasn't run yet
				if (Field<math::Vector3f>(context, layout.lockPosition) == math::Vector3f{})
					continue;
				Shift(context, layout.lockPosition, delta);
				for (std::size_t axis = 0; axis < 3; ++axis)
					ShiftFloat(Field<float>(context, layout.lockTranslation[axis]), delta[axis]);
			}
		}

		/// false for a collection that isn't in world space. values: control points that aren't positions
		bool ShiftCollection(std::byte* collection, const math::Vector3d& delta, std::uint64_t values)
		{
			const auto& layout = Client().layout;
			auto* definition = Field<std::byte*>(collection, layout.definition);
			if (definition && Field<bool>(definition, layout.definitionScreenSpace))
				return false;
			int count = Field<int>(collection, layout.activeParticles);
			for (int attribute : PositionAttributes)
			{
				ShiftAttribute(collection, layout.attributes, layout.strides, attribute, count, delta);
				ShiftAttribute(collection, layout.initialAttributes, layout.initialStrides, attribute, count, delta);
			}
			if (definition)
				ShiftLocks(collection, definition, delta);
			int highest = std::min(Field<int>(collection, layout.highestControlPoint), MaxControlPoint);
			for (int point = 0; point <= highest; ++point)
			{
				for (auto position : layout.controlPointPositions)
				{
					if (!(values & PointBit(point)))
						Shift(collection, layout.controlPoints + point * layout.controlPointSize + position, delta);
				}
				// last frame's boxes. Bone-locked particles move by the change from them
				auto* hitBoxes = collection + layout.hitBoxes + point * layout.hitBoxesSize;
				auto* boxes = Field<std::byte*>(hitBoxes, layout.previousBoxes);
				for (int box = 0; boxes && box < Field<int>(hitBoxes, layout.previousBoxCount); ++box)
				{
					for (std::size_t axis = 0; axis < 3; ++axis)
						ShiftFloat(Field<float>(boxes, box * layout.boxSize + layout.boxTranslation[axis]), delta[axis]);
				}
			}
			if (Field<bool>(collection, layout.boundsValid))
			{
				Shift(collection, layout.minBounds, delta);
				Shift(collection, layout.maxBounds, delta);
				Shift(collection, layout.center, delta);
			}
			for (auto* child = Field<std::byte*>(collection, layout.childrenHead); child;
				 child = Field<std::byte*>(child, layout.childNext))
				ShiftCollection(child, delta, values);
			return true;
		}

		/// The static that starts with the vtable. Its constructor runs after the patches apply
		std::byte* FindBeams(const ModuleImage& image, std::uintptr_t vtable)
		{
			const auto* words = reinterpret_cast<const std::uintptr_t*>(image.image.data());
			const auto* end = words + image.image.size() / sizeof(std::uintptr_t);
			const auto* found = std::find(words, end, vtable);
			return found == end ? nullptr : reinterpret_cast<std::byte*>(const_cast<std::uintptr_t*>(found));
		}

		int ShiftBeams(const math::Vector3d& delta)
		{
			auto& state = Client();
			if (!state.beams)
			{
				state.beams = FindBeams(state.image, state.beamsVTable);
				if (state.beams)
					Log::Info("client frame: beams at +{:#x}", state.beams - state.image.image.data());
			}
			if (!state.beams)
				return 0;
			const auto& layout = state.layout;
			int shifted = 0;
			for (auto* beam = Field<std::byte*>(state.beams, layout.activeBeams); beam; beam = Field<std::byte*>(beam, layout.beamNext))
			{
				for (int i = 0; i < BeamAttachmentCount; ++i)
					Shift(beam, layout.beamAttachments + i * 12, delta);
				for (auto* node = Field<std::byte*>(beam, layout.beamTrail); node; node = Field<std::byte*>(node, 0))
					Shift(node, layout.trailOrigin, delta);
				++shifted;
			}
			return shifted;
		}

		void ClientFrameMoved(const math::Vector3d& from, const math::Vector3d& to)
		{
			const auto& state = Client();
			const auto& layout = state.layout;
			auto delta = to - from;
			auto* manager = state.particleMgr;
			int effects = 0;
			auto* elements = Field<std::byte*>(manager, layout.effectsElements);
			for (auto i = Field<std::uint16_t>(manager, layout.effectsHead); elements && i != InvalidIndex;
				 i = Field<std::uint16_t>(elements, i * layout.elementSize + layout.elementNext))
			{
				if (auto* binding = Field<std::byte*>(elements, i * layout.elementSize))
				{
					ShiftEffect(binding, delta);
					++effects;
				}
			}
			int systems = 0;
			int skipped = 0;
			int kept = 0;
			for (auto* effect = Field<std::byte*>(manager, layout.newEffectsHead); effect;
				 effect = Field<std::byte*>(effect, layout.newEffectNext))
			{
				auto* collection = effect + layout.newEffectCollection;
				auto values = ValuePoints(collection);
				if (!ShiftCollection(collection, delta, values))
				{
					++skipped;
					continue;
				}
				kept += std::popcount(values);
				Shift(effect, state.newEffectSortOrigin, delta);
				// a sleeping effect doesn't see every control point moving as a move
				RenderableChanged(Field<unsigned short>(effect, layout.newEffectRenderHandle));
				++systems;
			}
			int beams = ShiftBeams(delta);
			Log::Info("client frame: {} particle effects, {} particle systems ({} not in world space, {} value control points "
					  "kept) and {} beams shifted",
				effects, systems, skipped, kept, beams);
		}

		void EngineFrameMoved(const math::Vector3d& from, const math::Vector3d& to)
		{
			const auto& state = Engine();
			const auto& layout = state.layout;
			auto delta = to - from;
			int sounds = 0;
			int total = std::min(*state.totalChannels, MaxChannels);
			for (int i = 0; i < total; ++i)
			{
				auto* channel = state.channels + i * layout.channelSize;
				if (Field<void*>(channel, layout.channelSfx))
				{
					Shift(channel, layout.channelOrigin, delta);
					++sounds;
				}
			}
			// overlays are added on the main thread, same as this
			int overlays = 0;
			for (auto* overlay = *state.overlays; overlay; overlay = Field<std::byte*>(overlay, layout.overlayNext))
			{
				// box, sphere and box2 have one position, line and swept box two, triangle three
				switch (Field<int>(overlay, layout.overlayType))
				{
				case 3:
					Shift(overlay, 0x30, delta);
					[[fallthrough]];
				case 2:
				case 4:
					Shift(overlay, 0x24, delta);
					[[fallthrough]];
				case 0:
				case 1:
				case 5:
					Shift(overlay, 0x18, delta);
					++overlays;
					break;
				default:
					break;
				}
			}
			for (auto* text = *state.overlayText; text; text = Field<std::byte*>(text, layout.textNext))
			{
				if (Field<bool>(text, layout.textUseOrigin))
				{
					Shift(text, 0, delta);
					++overlays;
				}
			}
			Log::Info("client frame: {} sounds and {} overlays shifted", sounds, overlays);
		}
	}

	std::optional<std::uint64_t> ValueControlPoints(const void* effect)
	{
		const auto& state = Client();
		if (!effect || !state.particleMgr)
			return std::nullopt;
		const auto* collection = static_cast<const std::byte*>(effect) + state.layout.newEffectCollection;
		if (!Field<const void*>(collection, state.layout.definition))
			return std::nullopt;
		return ValuePoints(collection);
	}

	std::expected<void, std::string> ClientShiftPatch::Apply(const ModuleImage& image)
	{
		auto layout = ResolveClientLayout();
		if (!layout)
			return std::unexpected(layout.error());
		auto& state = Client();
		state.layout = *layout;
		state.image = image;

		for (const auto* pattern : {&sites::UpdateAllEffectsLayout, &sites::UpdateAllEffectsBindingLayout,
				 &sites::RecalculateBoundingBoxLayout, &sites::RemoveEffectLayout, &sites::RecomputeBoundsLayout,
				 &sites::RecomputeBoundsAttributesLayout, &sites::SetControlPointLayout, &sites::UpdateTempEntBeamsLayout,
				 &sites::ReadFunctionListsLayout, &sites::CreateInstanceLayout, &sites::OperatorContextLayout,
				 &sites::PositionLockLayout})
		{
			auto found = FindEvery(image.code, *pattern);
			if (!found)
				return std::unexpected(found.error());
			if (found->second.empty())
				return std::unexpected(std::format("{} doesn't look as expected", pattern->Name()));
		}

		auto ctor = sites::ParticleMgrCtor.Resolve(image);
		if (!ctor)
			return std::unexpected(ctor.error());
		auto statics = FindEvery(image.code, sites::ParticleMgrStatic);
		if (!statics)
			return std::unexpected(statics.error());
		auto code = reinterpret_cast<std::uintptr_t>(image.code.data());
		const auto& [staticPattern, staticMatches] = *statics;
		for (auto at : staticMatches)
		{
			auto target = staticPattern.Read(code + at, "ctor");
			if (target && static_cast<std::uintptr_t>(*target) == ctor->Address())
				state.particleMgr = reinterpret_cast<std::byte*>(staticPattern.Read(code + at, "manager").value_or(0));
		}
		if (!state.particleMgr)
			return std::unexpected("no g_ParticleMgr");

		auto changed = sites::RenderableChanged.Resolve(image);
		if (!changed)
			return std::unexpected(changed.error());
		auto leafSystem = changed->Capture<std::uintptr_t>("leafSystem");
		if (!leafSystem)
			return std::unexpected(leafSystem.error());
		state.leafSystem = reinterpret_cast<void**>(*leafSystem);
		state.renderableChangedSlot = ReadAt<std::uint8_t>(changed->Match() + sites::RenderableChangedSlotByte) / 8;

		for (auto [name, offset] :
			{std::pair{"CParticleEffect", &state.sortOrigin}, std::pair{"CNewParticleEffect", &state.newEffectSortOrigin}})
		{
			auto vtable = platform::FindVTable(image, name);
			if (!vtable)
				return std::unexpected(vtable.error());
			auto getSortOrigin = (*vtable)[state.layout.getSortOriginSlot];
			auto sortOrigin = sites::StoredSortOrigin.ResolveAt(getSortOrigin);
			auto stored = sortOrigin ? sortOrigin->Capture<std::ptrdiff_t>("sortOrigin") : std::unexpected(sortOrigin.error());
			if (!stored)
				return std::unexpected(std::format("{}::GetSortOrigin doesn't look as expected", name));
			*offset = *stored;
			if (offset == &state.sortOrigin)
				state.storedSortOrigin = getSortOrigin;
		}

		auto beams = platform::FindVTable(image, "CViewRenderBeams");
		if (!beams)
			return std::unexpected(beams.error());
		state.beamsVTable = reinterpret_cast<std::uintptr_t>(*beams);

		OnFrameMoved(&ClientFrameMoved);
		return {};
	}

	std::expected<void, std::string> EngineShiftPatch::Apply(const ModuleImage& image)
	{
		auto layout = ResolveEngineLayout();
		if (!layout)
			return std::unexpected(layout.error());
		auto& state = Engine();
		state.layout = *layout;
		auto code = reinterpret_cast<std::uintptr_t>(image.code.data());

		auto channels = sites::Channels.Resolve(image);
		if (!channels)
			return std::unexpected(channels.error());
		auto channelSfx = channels->Capture<std::uintptr_t>("channels");
		if (!channelSfx)
			return std::unexpected(channelSfx.error());
		auto firstStatic = ReadAt<std::int32_t>(channels->Match() + sites::FirstStaticChannel);
		state.channels = reinterpret_cast<std::byte*>(*channelSfx - state.layout.channelSfx) -
			static_cast<std::ptrdiff_t>(firstStatic) * state.layout.channelSize;
		auto total = sites::TotalChannels.Resolve(image);
		if (!total)
			return std::unexpected(total.error());
		auto totalChannels = total->Capture<std::uintptr_t>("totalChannels");
		if (!totalChannels)
			return std::unexpected(totalChannels.error());
		state.totalChannels = reinterpret_cast<const int*>(*totalChannels);
		auto origin = FindEvery(image.code, sites::ChannelOriginLayout);
		if (!origin)
			return std::unexpected(origin.error());
		if (origin->second.empty())
			return std::unexpected("channel_t doesn't look as expected");

		auto pushes = FindEvery(image.code, sites::OverlayPush);
		if (!pushes)
			return std::unexpected(pushes.error());
		const auto& [pushPattern, pushMatches] = *pushes;
		if (pushMatches.empty())
			return std::unexpected("no overlay push");
		auto pushedOn = [&](std::size_t at) { return static_cast<std::uintptr_t>(pushPattern.Read(code + at, "overlays").value_or(0)); };
		state.overlays = reinterpret_cast<std::byte**>(pushedOn(pushMatches.front()));
		for (auto at : pushMatches)
		{
			if (pushedOn(at) != reinterpret_cast<std::uintptr_t>(state.overlays))
				return std::unexpected("overlays pushed on more than one list");
		}
		auto getFirst = sites::GetFirstText.Resolve(image);
		if (!getFirst)
			return std::unexpected(getFirst.error());
		auto overlayText = getFirst->Capture<std::uintptr_t>("overlayText");
		if (!overlayText)
			return std::unexpected(overlayText.error());
		state.overlayText = reinterpret_cast<std::byte**>(*overlayText);

		OnFrameMoved(&EngineFrameMoved);
		return {};
	}
}

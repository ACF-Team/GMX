#include "gmx/vphysics/constraint_patch.h"

#include "gmx/hooking/detour.h"
#include "gmx/math/transform.h"
#include "gmx/memory/code.h"
#include "gmx/memory/signature.h"
#include "gmx/vphysics/constraint_sites.h"
#include "gmx/vphysics/ivp.h"
#include "gmx/vphysics/pulley_points.h"
#include "gmx/vphysics/vphysics_patch.h"
#include "gmx/vphysics/world_anchors.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <optional>
#include <utility>
#include <vector>

namespace gmx::vphysics
{
	namespace
	{
		struct Setup
		{
			const char* name;
			const Site* site;
			std::uintptr_t ConstraintSites::* creator;
		};

		constexpr Setup Setups[] = {
			{"ballsocket", &sites::BallsocketSetup, &ConstraintSites::ballsocket},
			{"fixed", &sites::FixedSetup, &ConstraintSites::fixed},
			{"hinge", &sites::HingeSetup, &ConstraintSites::hinge},
			{"length", &sites::LengthSetup, &ConstraintSites::length},
			{"ragdoll", &sites::RagdollSetup, &ConstraintSites::ragdoll},
			{"sliding", &sites::SlidingSetup, &ConstraintSites::sliding},
			{"pulley", &sites::PulleySetup, &ConstraintSites::pulley},
		};

		// parameter layouts, from the shipped DLL's use of them
		constexpr std::size_t Breakable = 24;
		namespace Fixed { constexpr std::size_t Relative = 0; }
		namespace Sliding
		{
			constexpr std::size_t Relative = 0;
			constexpr std::size_t Axis = 48;
			constexpr std::size_t LimitMin = 48 + 12 + Breakable;
			constexpr std::size_t LimitMax = LimitMin + 4;
		}
		namespace Ballsocket { constexpr std::size_t Positions = 0; }
		namespace Length
		{
			constexpr std::size_t Positions = Breakable;
			constexpr std::size_t Total = Breakable + 24;
			constexpr std::size_t Minimum = Total + 4;
		}
		namespace Ragdoll
		{
			constexpr std::size_t ToReference = Breakable;
			constexpr std::size_t ToAttached = Breakable + 48;
		}
		namespace Hinge
		{
			constexpr std::size_t WorldPosition = 0;
			constexpr std::size_t WorldAxis = 12;
		}
		namespace Pulley
		{
			constexpr std::size_t PulleyPositions = Breakable;
			constexpr std::size_t ObjectPositions = Breakable + 24;
			constexpr std::size_t Total = Breakable + 48;
		}
		namespace Spring
		{
			constexpr std::size_t NaturalLength = 4;
			constexpr std::size_t Start = 16;
			constexpr std::size_t End = 28;
			constexpr std::size_t UseLocal = 40;
		}

		using CreatorFn = void* (*)(void* world, GamePhysicsObject* reference, GamePhysicsObject* attached, void* group, std::byte* params);
		using SpringFn = void* (*)(void* world, GamePhysicsObject* start, GamePhysicsObject* end, std::byte* params);
		using AnchorFn = void (*)(void* hinge, int index, const float* local);
#if defined(_WIN32)
		using PulleyInitFn = void (*)(void* pulley, const void* blueprint);
#else
		/// hk_Pulley_Constraint's constructors, the init inlined in both
		using PulleyInitFn = void (*)(void* pulley, void* environment, const void* blueprint, void* first, void* second);
#endif

		enum Kind
		{
			KindFixed,
			KindBallsocket,
			KindHinge,
			KindLength,
			KindRagdoll,
			KindSliding,
			KindPulley,
			Kinds,
		};

		struct State
		{
			std::vector<Detour> detours;
			std::array<CreatorFn, Kinds> originals{};
			SpringFn originalSpring = nullptr;
			AnchorFn originalAnchor = nullptr;
			PulleyInitFn originalPulleyInit = nullptr;
			/// Linux: the second constructor
			PulleyInitFn originalPulleyInitInSystem = nullptr;
			std::atomic<ConstraintSourceProvider> provider = nullptr;
			/// sites::HavanaConstraint
			std::ptrdiff_t havanaConstraintOffset = 0;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		/// While a hinge is being made, where its anchors really are
		struct HingeAnchors
		{
			std::array<math::Matrix3x4d, 2> objects;
			math::Vector3d world;
		};
		thread_local std::optional<HingeAnchors> hingeAnchors;

		/// While a far pulley is being made: its points, and the Havana pulley once made
		struct PendingPulley
		{
			std::array<IvpPoint, 2> points;
			void* pulley = nullptr;
		};
		thread_local std::optional<PendingPulley> pendingPulley;

		template <class T>
		T Get(const std::byte* params, std::size_t offset)
		{
			T value;
			std::memcpy(&value, params + offset, sizeof(T));
			return value;
		}

		template <class T>
		void Put(std::byte* params, std::size_t offset, const T& value)
		{
			std::memcpy(params + offset, &value, sizeof(T));
		}

		/// Only its origin: the game's rotation doesn't depend on how far out it is, and what's a bit off it isn't at rest
		void PutOrigin(std::byte* params, std::size_t offset, const math::Matrix3x4d& ours)
		{
			auto game = Get<math::Matrix3x4f>(params, offset);
			for (int row = 0; row < 3; ++row)
				game.m[row][3] = static_cast<float>(ours.m[row][3]);
			Put(params, offset, game);
		}

		std::optional<math::Matrix3x4d> Frame(GamePhysicsObject* object)
		{
			auto objects = DoublePhysicsObjects();
			if (!objects || !object)
				return std::nullopt;
			return objects->GetMatrix(object);
		}

		struct Pair
		{
			math::Matrix3x4d reference;
			math::Matrix3x4d attached;
			/// What they're attached by, which isn't the world itself far out (world_anchors.h)
			math::Matrix3x4d referenceAnchor;
			math::Matrix3x4d attachedAnchor;

			double Distance() const
			{
				auto far = [](const math::Vector3d& v) { return std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}); };
				return std::max(far(reference.Origin()), far(attached.Origin()));
			}
		};

		/// Both frames, when at least one of them is out where the game's floats fall short
		std::optional<Pair> FarPair(GamePhysicsObject* reference, GamePhysicsObject* attached)
		{
			auto r = Frame(reference);
			auto a = Frame(attached);
			if (!r || !a || (!IsFar(r->Origin()) && !IsFar(a->Origin())))
				return std::nullopt;
			return Pair{*r, *a, *r, *a};
		}

		std::optional<ConstraintSource> Source()
		{
			auto provider = Current().provider.load();
			return provider ? provider() : std::nullopt;
		}

		// Each of these is false when it left what the game says about places, which is relative to the objects themselves

		bool FixRelative(std::byte* params, std::size_t offset, const Pair& pair)
		{
			if (!CloseEnough(Get<math::Matrix3x4f>(params, offset), Relative(pair.reference, pair.attached), pair.Distance()))
				return false;
			PutOrigin(params, offset, Relative(pair.referenceAnchor, pair.attachedAnchor));
			return true;
		}

		bool FixFixed(const Pair& pair, std::byte* params)
		{
			return FixRelative(params, Fixed::Relative, pair);
		}

		bool FixSliding(const Pair& pair, std::byte* params)
		{
			const bool fixed = FixRelative(params, Sliding::Relative, pair);

			auto source = Source();
			if (!source || !source->slideAxis)
				return fixed;
			auto axis = SnapToAxis(UnitDirection(*source->slideAxis - source->Origin()));
			Put(params, Sliding::Axis, math::VectorIRotate(axis, pair.reference).ToFloat());

			if (!source->slideLimited)
				return fixed;
			auto limits = SlideEnds(axis, source->Origin(), *source->slideAxis, pair.attached.Origin());
			Put(params, Sliding::LimitMin, static_cast<float>(limits.min));
			Put(params, Sliding::LimitMax, static_cast<float>(limits.max));
			return fixed;
		}

		/// Two points on the objects, a on the reference one, that the game has as it means them
		bool FixPoints(const Pair& pair, std::byte* params, std::size_t offset, const math::Vector3d& a, const math::Vector3d& b)
		{
			auto game = Get<std::array<math::Vector3f, 2>>(params, offset);
			if (!CloseEnough(game[0], math::VectorITransform(a, pair.reference), pair.Distance()) ||
				!CloseEnough(game[1], math::VectorITransform(b, pair.attached), pair.Distance()))
				return false;
			Put(params, offset,
				std::array{math::VectorITransform(a, pair.referenceAnchor).ToFloat(), math::VectorITransform(b, pair.attachedAnchor).ToFloat()});
			return true;
		}

		bool FixBallsocket(const Pair& pair, std::byte* params)
		{
			auto source = Source();
			return source && FixPoints(pair, params, Ballsocket::Positions, source->Origin(), source->Origin());
		}

		bool FixLength(const Pair& pair, std::byte* params)
		{
			auto source = Source();
			if (!source || !source->attachPoint)
				return false;

			auto a = source->Origin();
			auto b = *source->attachPoint;
			if (source->swapped.value_or(false))
				std::swap(a, b);

			if (!FixPoints(pair, params, Length::Positions, a, b))
				return false;

			// an explicit length wins; a measured one is the float distance plus addlength
			if (source->length && *source->length > 0.0)
				return true;
			auto total = Get<float>(params, Length::Total);
			auto measured = math::Length(math::Vector3d(a.ToFloat()) - math::Vector3d(b.ToFloat()));
			auto corrected = static_cast<float>(total - measured + math::Length(a - b));
			if (Get<float>(params, Length::Minimum) == total)
				Put(params, Length::Minimum, corrected);
			Put(params, Length::Total, corrected);
			return true;
		}

		bool FixRagdoll(const Pair& pair, std::byte* params)
		{
			auto source = Source();
			if (!source)
				return false;
			if (!CloseEnough(Get<math::Matrix3x4f>(params, Ragdoll::ToReference), Relative(pair.reference, source->frame), pair.Distance()) ||
				!CloseEnough(Get<math::Matrix3x4f>(params, Ragdoll::ToAttached), Relative(pair.attached, source->frame), pair.Distance()))
				return false;
			PutOrigin(params, Ragdoll::ToReference, Relative(pair.referenceAnchor, source->frame));
			PutOrigin(params, Ragdoll::ToAttached, Relative(pair.attachedAnchor, source->frame));
			return true;
		}

		/// The axis is fixed here, the anchors in AnchorHook while the original runs
		std::optional<HingeAnchors> FixHinge(const Pair& pair, std::byte* params)
		{
			auto source = Source();
			if (!source || !source->hingeAxis)
				return std::nullopt;
			if (!CloseEnough(Get<math::Vector3f>(params, Hinge::WorldPosition), source->Origin(), pair.Distance()))
				return std::nullopt;

			auto axis = SnapToAxis(UnitDirection(*source->hingeAxis - source->Origin()));
			Put(params, Hinge::WorldAxis, axis.ToFloat());
			return HingeAnchors{{pair.referenceAnchor, pair.attachedAnchor}, source->Origin()};
		}

		/// CPhysPulley's points are the entity's origin and its position2. Its length is addlength plus both sides measured
		/// in float, the second times the entity's own gearratio, which is 0 unless set (the params carry 1)
		std::optional<PendingPulley> FixPulley(const Pair& pair, std::byte* params)
		{
			auto source = Source();
			if (!source || !source->position2)
				return std::nullopt;

			auto game = Get<std::array<math::Vector3f, 2>>(params, Pulley::PulleyPositions);
			std::array<math::Vector3d, 2> points = {source->Origin(), *source->position2};
			if (!CloseEnough(game[0], points[0], pair.Distance()) || !CloseEnough(game[1], points[1], pair.Distance()))
				return std::nullopt;

			auto objects = Get<std::array<math::Vector3f, 2>>(params, Pulley::ObjectPositions);
			std::array<math::Vector3d, 2> ends;
			for (std::size_t i = 0; i < 2; ++i)
			{
				// on the world it's a place far out itself
				auto& offset = source->objectOffsets[i];
				const bool known = offset && CloseEnough(objects[i], *offset, math::Length(*offset));
				ends[i] = math::VectorTransform(known ? *offset : math::Vector3d(objects[i]), i == 0 ? pair.reference : pair.attached);
			}
			Put(params, Pulley::ObjectPositions, std::array{math::VectorITransform(ends[0], pair.referenceAnchor).ToFloat(),
				math::VectorITransform(ends[1], pair.attachedAnchor).ToFloat()});
			double gear = source->gearRatio.value_or(0.0);
			double total = source->addLength.value_or(0.0) + math::Length(ends[0] - points[0]) + gear * math::Length(ends[1] - points[1]);
			if (std::abs(Get<float>(params, Pulley::Total) - total) <= FloatSlack(pair.Distance()) * (2.0 + gear))
				Put(params, Pulley::Total, static_cast<float>(total));

			return PendingPulley{.points = {ToIvpPosition(points[0]), ToIvpPosition(points[1])}};
		}

		/// A far pair's constraint with what stands in for the world, when one of them is that. The game gets the world back
		/// from it: the constraint's own pointers are put right again
		struct Anchored
		{
			GamePhysicsObject* reference;
			GamePhysicsObject* attached;
			GamePhysicsObject* world = nullptr;
			GamePhysicsObject* anchor = nullptr;

			Anchored(GamePhysicsObject* first, GamePhysicsObject* second, std::optional<Pair>& pair) : reference(first), attached(second)
			{
				if (!pair)
					return;
				const bool firstIsWorld = IsWorldObject(first);
				if (!firstIsWorld && !IsWorldObject(second))
					return;
				world = firstIsWorld ? first : second;
				anchor = WorldAnchorNear(world, (firstIsWorld ? pair->attached : pair->reference).Origin());
				auto frame = anchor ? Frame(anchor) : std::nullopt;
				if (!frame)
				{
					anchor = nullptr;
					return;
				}
				(firstIsWorld ? reference : attached) = anchor;
				(firstIsWorld ? pair->referenceAnchor : pair->attachedAnchor) = *frame;
			}

			/// CPhysicsConstraint's m_pObjReference or m_pObjAttached: past two vtables, within the pointers it starts with
			void* PutBack(void* constraint) const
			{
				constexpr std::size_t First = 2, End = 6;
				if (!constraint || !anchor)
					return constraint;
				auto** fields = static_cast<GamePhysicsObject**>(constraint);
				for (std::size_t i = First; i < End; ++i)
				{
					if (fields[i] == anchor)
						fields[i] = world;
				}
				return constraint;
			}
		};

		void* VTableOf(const void* object)
		{
			return ReadAt<void*>(reinterpret_cast<std::uintptr_t>(object));
		}

		void* PulleyCreatorHook(void* world, GamePhysicsObject* reference, GamePhysicsObject* attached, void* group, std::byte* params)
		{
			auto& state = Current();
			auto original = state.originals[KindPulley];
			auto pair = params ? FarPair(reference, attached) : std::nullopt;
			Anchored anchored(reference, attached, pair);
			pendingPulley = pair ? FixPulley(*pair, params) : std::nullopt;
			auto constraint = pendingPulley ? anchored.PutBack(original(world, anchored.reference, anchored.attached, group, params))
											: original(world, reference, attached, group, params);
			auto pending = std::exchange(pendingPulley, std::nullopt);

			auto listed = constraint ? ReadAt<void*>(reinterpret_cast<std::uintptr_t>(constraint) + state.havanaConstraintOffset) : nullptr;
			if (!listed)
				return constraint;
			if (!pending || !pending->pulley)
			{
				ForgetPulley(listed);
				return constraint;
			}
			RegisterPulley(listed, {.pulley = pending->pulley, .owner = constraint, .listedVTable = VTableOf(listed),
				.pulleyVTable = VTableOf(pending->pulley), .points = pending->points});
			return constraint;
		}

#if defined(_WIN32)
		void PulleyInitHook(void* pulley, const void* blueprint)
		{
			Current().originalPulleyInit(pulley, blueprint);
			if (pendingPulley)
				pendingPulley->pulley = pulley;
		}
#else
		void PulleyInitHook(void* pulley, void* environment, const void* blueprint, void* first, void* second)
		{
			Current().originalPulleyInit(pulley, environment, blueprint, first, second);
			if (pendingPulley)
				pendingPulley->pulley = pulley;
		}

		void PulleyInitInSystemHook(void* pulley, void* system, const void* blueprint, void* first, void* second)
		{
			Current().originalPulleyInitInSystem(pulley, system, blueprint, first, second);
			if (pendingPulley)
				pendingPulley->pulley = pulley;
		}
#endif

		template <Kind kind>
		void* CreatorHook(void* world, GamePhysicsObject* reference, GamePhysicsObject* attached, void* group, std::byte* params)
		{
			auto& state = Current();
			auto original = state.originals[kind];
			auto pair = params ? FarPair(reference, attached) : std::nullopt;
			if (!pair)
				return original(world, reference, attached, group, params);

			Anchored anchored(reference, attached, pair);
			if constexpr (kind == KindHinge)
			{
				hingeAnchors = FixHinge(*pair, params);
				// its place is in the world, whatever it's attached to
				auto constraint = anchored.PutBack(original(world, anchored.reference, anchored.attached, group, params));
				hingeAnchors.reset();
				return constraint;
			}
			else
			{
				bool fixed = false;
				if constexpr (kind == KindFixed)
					fixed = FixFixed(*pair, params);
				else if constexpr (kind == KindBallsocket)
					fixed = FixBallsocket(*pair, params);
				else if constexpr (kind == KindLength)
					fixed = FixLength(*pair, params);
				else if constexpr (kind == KindRagdoll)
					fixed = FixRagdoll(*pair, params);
				else if constexpr (kind == KindSliding)
					fixed = FixSliding(*pair, params);
				if (!fixed)
					return original(world, reference, attached, group, params);
				if constexpr (kind == KindRagdoll)
				{
					// which axis it twists about comes from the float places of the bodies and the joint
					auto objects = DoublePhysicsObjects();
					auto near = pair->attached.Origin();
					auto first = objects->RelativeTo(anchored.reference, near);
					auto second = objects->RelativeTo(anchored.attached, near);
					return anchored.PutBack(original(world, anchored.reference, anchored.attached, group, params));
				}
				return anchored.PutBack(original(world, anchored.reference, anchored.attached, group, params));
			}
		}

		void AnchorHook(void* hinge, int index, const float* local)
		{
			auto& state = Current();
			if (!hingeAnchors || index < 0 || index > 1)
				return state.originalAnchor(hinge, index, local);

			auto ours = math::VectorITransform(hingeAnchors->world, hingeAnchors->objects[static_cast<std::size_t>(index)]);
			auto metres = ToIvpPosition(ours);
			std::array<float, 3> exact{static_cast<float>(metres.x), static_cast<float>(metres.y), static_cast<float>(metres.z)};

			// the game's anchor is in metres, so is its slack
			double slack = FloatSlack(math::Length(hingeAnchors->world)) * MetresPerInch;
			for (std::size_t i = 0; i < 3; ++i)
			{
				if (std::abs(local[i] - exact[i]) > slack)
					return state.originalAnchor(hinge, index, local);
			}
			state.originalAnchor(hinge, index, exact.data());
		}

		/// phys_spring passes world ends; given in local space vphysics keeps them exact.
		/// NOTE: the SDK swaps ends that look the wrong way round, GMod doesn't (CPhysicsSpring::Activate, server.dll
		/// 0x1803e8270 in 2026.09.17)
		void* SpringHook(void* world, GamePhysicsObject* start, GamePhysicsObject* end, std::byte* params)
		{
			auto& state = Current();
			auto pair = params ? FarPair(start, end) : std::nullopt;
			auto source = pair ? Source() : std::nullopt;
			if (!pair || !source || !source->springAxis || Get<bool>(params, Spring::UseLocal))
				return state.originalSpring(world, start, end, params);

			auto gameStart = Get<math::Vector3f>(params, Spring::Start);
			auto gameEnd = Get<math::Vector3f>(params, Spring::End);
			const auto a = source->Origin(), b = *source->springAxis;
			if (!CloseEnough(gameStart, a, pair->Distance()) || !CloseEnough(gameEnd, b, pair->Distance()))
				return state.originalSpring(world, start, end, params);

			// without a length of its own it's measured in float when it spawns
			if (source->length.value_or(0.0) <= 0.0)
			{
				auto length = math::Length(a - b);
				if (std::abs(Get<float>(params, Spring::NaturalLength) - length) <= 2.0 * FloatSlack(pair->Distance()))
					Put(params, Spring::NaturalLength, static_cast<float>(length));
			}

			Anchored anchored(start, end, pair);
			Put(params, Spring::Start, math::VectorITransform(a, pair->referenceAnchor).ToFloat());
			Put(params, Spring::End, math::VectorITransform(b, pair->attachedAnchor).ToFloat());
			Put(params, Spring::UseLocal, true);
			return state.originalSpring(world, anchored.reference, anchored.attached, params);
		}

		/// The E8 call targets in the first bytes of a function
		std::vector<std::uintptr_t> CallsFrom(std::uintptr_t function, std::size_t reach)
		{
			std::vector<std::uintptr_t> targets;
			for (std::size_t at = 0; at + 5 <= reach; ++at)
			{
				if (ReadAt<std::uint8_t>(function + at) == 0xE8)
					targets.push_back(RelativeTarget(function + at + 1));
			}
			return targets;
		}

		template <class Fn>
		std::expected<void, std::string> Hook(State& state, std::uintptr_t target, Fn hook, Fn& original)
		{
			auto detour = Detour::Create(reinterpret_cast<void*>(target), reinterpret_cast<void*>(hook));
			if (!detour)
				return std::unexpected(detour.error());
			original = detour->Original<Fn>();
			state.detours.push_back(std::move(*detour));
			return {};
		}
	}

	void SetConstraintSourceProvider(ConstraintSourceProvider provider)
	{
		Current().provider = provider;
	}

	std::expected<ConstraintSites, std::string> ConstraintSites::Locate(const ModuleImage& image)
	{
		auto creatorPattern = sites::ConstraintCreatorPattern.Get();
		if (!creatorPattern)
			return std::unexpected(creatorPattern.error());
		auto creatorReach = sites::ConstraintCreatorReach.Get();
		if (!creatorReach)
			return std::unexpected(creatorReach.error());
		auto creatorSignature = Signature::Parse(*creatorPattern);
		if (!creatorSignature)
			return std::unexpected(creatorSignature.error());
		auto code = reinterpret_cast<std::uintptr_t>(image.code.data());
		std::vector<std::uintptr_t> creators;
		for (auto offset : creatorSignature->FindAll(image.code))
			creators.push_back(code + offset);

		ConstraintSites found;
		for (const auto& setup : Setups)
		{
			auto function = setup.site->Resolve(image);
			if (!function)
				return std::unexpected(function.error());

			std::vector<std::uintptr_t> callers;
			for (auto creator : creators)
			{
				auto calls = CallsFrom(creator, *creatorReach);
				if (std::ranges::find(calls, function->Address()) != calls.end())
					callers.push_back(creator);
			}
			if (callers.size() != 1)
				return std::unexpected(std::format("{} creators call the {} setup, expected one", callers.size(), setup.name));
			found.*setup.creator = callers.front();
		}

		auto spring = sites::SpringCreator.Resolve(image);
		if (!spring)
			return std::unexpected(spring.error());
		found.spring = spring->Address();

		auto anchor = sites::HingeAnchor.Resolve(image);
		if (!anchor)
			return std::unexpected(anchor.error());
		found.hingeAnchor = anchor->Address();

		auto pulleyInit = sites::PulleyInit.Resolve(image);
		if (!pulleyInit)
			return std::unexpected(pulleyInit.error());
		found.pulleyInit = pulleyInit->Address();
#if !defined(_WIN32)
		auto pulleyInitInSystem = sites::PulleyInitInSystem.Resolve(image);
		if (!pulleyInitInSystem)
			return std::unexpected(pulleyInitInSystem.error());
		found.pulleyInitInSystem = pulleyInitInSystem->Address();
#endif
		return found;
	}

	std::expected<void, std::string> ConstraintPatch::Apply(const ModuleImage& image)
	{
		auto found = ConstraintSites::Locate(image);
		if (!found)
			return std::unexpected(found.error());
		auto havanaConstraint = sites::HavanaConstraint.Get();
		if (!havanaConstraint)
			return std::unexpected(havanaConstraint.error());

		auto& state = Current();
		state.havanaConstraintOffset = *havanaConstraint;
		auto& o = state.originals;
		for (auto hooked : {
				 Hook(state, found->fixed, &CreatorHook<KindFixed>, o[KindFixed]),
				 Hook(state, found->ballsocket, &CreatorHook<KindBallsocket>, o[KindBallsocket]),
				 Hook(state, found->hinge, &CreatorHook<KindHinge>, o[KindHinge]),
				 Hook(state, found->length, &CreatorHook<KindLength>, o[KindLength]),
				 Hook(state, found->ragdoll, &CreatorHook<KindRagdoll>, o[KindRagdoll]),
				 Hook(state, found->sliding, &CreatorHook<KindSliding>, o[KindSliding]),
				 Hook(state, found->pulley, &PulleyCreatorHook, o[KindPulley]),
				 Hook(state, found->pulleyInit, &PulleyInitHook, state.originalPulleyInit),
				 Hook(state, found->spring, &SpringHook, state.originalSpring),
				 Hook(state, found->hingeAnchor, &AnchorHook, state.originalAnchor),
			 })
		{
			if (!hooked)
			{
				state.detours.clear();
				return hooked;
			}
		}
#if !defined(_WIN32)
		if (auto hooked = Hook(state, found->pulleyInitInSystem, &PulleyInitInSystemHook, state.originalPulleyInitInSystem); !hooked)
		{
			state.detours.clear();
			return hooked;
		}
#endif
		for (auto& detour : state.detours)
		{
			if (auto enabled = detour.Enable(); !enabled)
			{
				state.detours.clear();
				return enabled;
			}
		}
		return {};
	}
}

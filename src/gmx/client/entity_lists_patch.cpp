#include "gmx/client/entity_lists_patch.h"

#include "gmx/client/entity_lists.h"
#include "gmx/client/entity_lists_sites.h"
#include "gmx/hooking/detour.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <vector>

namespace gmx::client
{
	namespace
	{
		using Handle = std::uint16_t;
		using IntoLeafFn = void (*)(std::byte* set, int leaf, Handle element);
		using OutOfLeavesFn = void (*)(std::byte* set, Handle element);
		using ProjectFn = void (*)(std::byte* system, Handle shadow, int leafCount, const int* leaves);
		using AddRenderableFn = void (*)(std::byte* system, int leaf, Handle renderable);
		using AddShadowFn = void (*)(std::byte* system, Handle renderable, Handle shadow);
		using ShutdownFn = void (*)(void* system);

		struct Vec3
		{
			float x = 0.0f, y = 0.0f, z = 0.0f;
		};
		/// CClientRenderablesList::CEntry
		struct Entry
		{
			void* renderable;
			std::uint64_t rest;
		};
		static_assert(sizeof(Entry) == 16);
		using SortFn = void (*)(void* system, const Vec3* eye, const Vec3* forward, Entry* entries, int count);

		/// RenderableInfo_t's flags: a static prop, a brush entity and a model
		enum Kind : std::uint8_t
		{
			StaticProp = 2,
			BrushModel = 4,
			StudioModel = 8,
		};
		constexpr std::size_t RenderableSize = 48, ShadowSize = 16, ShadowSeen = 4;
		/// The game's sort is as quick for this few
		constexpr int FewEntities = 48;

		struct State
		{
			std::vector<Detour> detours;
			ProjectFn projectFlashlight = nullptr;
			OutOfLeavesFn shadowOutOfLeaves = nullptr, renderableOutOfLeaves = nullptr;
			OutOfLeavesFn shadowOffRenderables = nullptr;
			IntoLeafFn shadowIntoLeaf = nullptr, renderableIntoLeaf = nullptr;
			AddRenderableFn addRenderable = nullptr;
			AddShadowFn addShadow = nullptr;
			ShutdownFn shutdown = nullptr;
			SortFn sort = nullptr;
			std::ptrdiff_t shadowsInLeaf = 0, shadowsOnRenderable = 0, renderablesInLeaf = 0, shadowEnum = 0;
			std::ptrdiff_t renderables = 0, shadows = 0, seen = 0, flags = 0;
			int originSlot = 0, boundsSlot = 0;
			/// What can have a shadow on it, by leaf: brush entities and static props. A model only takes a light
			LeafMembers receivers;
			/// The flashlights and other lights with a texture
			LeafMembers lights;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		template <class T>
		T& At(std::byte* base, std::ptrdiff_t offset)
		{
			return *reinterpret_cast<T*>(base + offset);
		}

		std::byte* RenderableInfo(const State& state, std::byte* system, Handle renderable)
		{
			return At<std::byte*>(system, state.renderables) + renderable * RenderableSize;
		}

		/// Each once for each count of m_ShadowEnum, as the game does
		template <class Work>
		void Once(const State& state, std::byte* system, std::byte* info, std::ptrdiff_t seen, Work&& work)
		{
			if (At<int>(info, seen) == At<int>(system, state.shadowEnum))
				return;
			work();
			At<int>(info, seen) = At<int>(system, state.shadowEnum);
		}

		void ProjectShadowHook(std::byte* system, Handle shadow, int leafCount, const int* leaves)
		{
			auto& state = Current();
			state.shadowOutOfLeaves(system + state.shadowsInLeaf, shadow);
			state.shadowOffRenderables(system + state.shadowsOnRenderable, shadow);
			++At<int>(system, state.shadowEnum);
			for (int i = 0; i < leafCount; ++i)
			{
				state.shadowIntoLeaf(system + state.shadowsInLeaf, leaves[i], shadow);
				for (const auto renderable : std::views::reverse(state.receivers.In(leaves[i])))
					Once(state, system, RenderableInfo(state, system, renderable), state.seen, [&] { state.addShadow(system, renderable, shadow); });
			}
		}

		void ProjectFlashlightHook(std::byte* system, Handle shadow, int leafCount, const int* leaves)
		{
			auto& state = Current();
			state.projectFlashlight(system, shadow, leafCount, leaves);
			for (int i = 0; i < leafCount; ++i)
				state.lights.Add(leaves[i], shadow);
		}

		void ShadowOutOfLeavesHook(std::byte* set, Handle shadow)
		{
			auto& state = Current();
			state.lights.Remove(shadow);
			state.shadowOutOfLeaves(set, shadow);
		}

		void RenderableOutOfLeavesHook(std::byte* set, Handle renderable)
		{
			auto& state = Current();
			state.receivers.Remove(renderable);
			state.renderableOutOfLeaves(set, renderable);
		}

		void AddRenderableHook(std::byte* system, int leaf, Handle renderable)
		{
			auto& state = Current();
			const auto kind = At<std::uint8_t>(RenderableInfo(state, system, renderable), state.flags);
			if (kind & (StaticProp | BrushModel))
				state.receivers.Add(leaf, renderable);
			if ((kind & (StaticProp | BrushModel | StudioModel)) != StudioModel)
				return state.addRenderable(system, leaf, renderable);
			state.renderableIntoLeaf(system + state.renderablesInLeaf, leaf, renderable);
			for (const auto light : std::views::reverse(state.lights.In(leaf)))
				Once(state, system, At<std::byte*>(system, state.shadows) + light * ShadowSize, ShadowSeen, [&] { state.addShadow(system, renderable, light); });
		}

		void ShutdownHook(void* system)
		{
			auto& state = Current();
			state.receivers.Clear();
			state.lights.Clear();
			state.shutdown(system);
		}

		void SortHook(void* system, const Vec3* eye, const Vec3* forward, Entry* entries, int count)
		{
			auto& state = Current();
			if (count <= FewEntities)
				return state.sort(system, eye, forward, entries, count);
			thread_local std::vector<float> distances;
			distances.resize(static_cast<std::size_t>(count));
			const std::span all(entries, static_cast<std::size_t>(count));
			for (std::size_t i = 0; i < all.size(); ++i)
			{
				auto* renderable = all[i].renderable;
				auto* const* table = *static_cast<void***>(renderable);
				Vec3 mins, maxs;
				reinterpret_cast<void (*)(void*, Vec3*, Vec3*)>(table[state.boundsSlot])(renderable, &mins, &maxs);
				const auto& origin = *reinterpret_cast<const Vec3* (*)(void*)>(table[state.originSlot])(renderable);
				// in the game's order, to the last bit
				const float x = ((maxs.x + mins.x) * 0.5f + origin.x - eye->x) * forward->x, y = ((maxs.y + mins.y) * 0.5f + origin.y - eye->y) * forward->y,
							z = ((maxs.z + mins.z) * 0.5f + origin.z - eye->z) * forward->z;
				distances[i] = y + x + z;
			}
			if (!SortLikeTheGame(std::span(distances), all))
				state.sort(system, eye, forward, entries, count);
		}
	}

	std::expected<void, std::string> EntityListsPatch::Apply(const ModuleImage& image)
	{
		auto& state = Current();
		std::array<std::expected<Found, std::string>, 8> found{sites::LeafProjectShadow.Resolve(image), sites::LeafProjectShadowIntoLeaf.Resolve(image),
			sites::LeafProjectFlashlight.Resolve(image), sites::AddRenderableToLeaf.Resolve(image), sites::AddShadowToRenderable.Resolve(image),
			sites::RemoveFromTree.Resolve(image), sites::LeafSystemShutdown.Resolve(image), sites::SortEntities.Resolve(image)};
		for (const auto& site : found)
		{
			if (!site)
				return std::unexpected(site.error());
		}
		const auto &project = *found[0], &projectLeaf = *found[1], &addRenderable = *found[3], &addShadow = *found[4], &remove = *found[5];
		std::string missing;
		auto read = [&](const Found& site, std::string_view name, auto& value) {
			if constexpr (std::is_pointer_v<std::remove_reference_t<decltype(value)>>)
			{
				if (const auto address = site.Capture<std::uintptr_t>(name))
					value = reinterpret_cast<std::remove_reference_t<decltype(value)>>(*address);
				else
					missing = address.error();
			}
			else if (const auto number = site.Capture<std::int32_t>(name))
				value = *number;
			else
				missing = number.error();
		};
		void *shadowOutOfLeaves = nullptr, *renderableOutOfLeaves = nullptr;
		read(project, "shadowsInLeaf", state.shadowsInLeaf);
		read(project, "shadowsOnRenderable", state.shadowsOnRenderable);
		read(project, "shadowEnum", state.shadowEnum);
		read(project, "outOfLeaves", shadowOutOfLeaves);
		read(project, "offRenderables", state.shadowOffRenderables);
		read(projectLeaf, "intoLeaf", state.shadowIntoLeaf);
		read(projectLeaf, "renderables", state.renderables);
		read(projectLeaf, "seen", state.seen);
		read(projectLeaf, "flags", state.flags);
		read(addRenderable, "renderablesInLeaf", state.renderablesInLeaf);
		read(addRenderable, "intoLeaf", state.renderableIntoLeaf);
		read(addShadow, "shadows", state.shadows);
		read(remove, "outOfLeaves", renderableOutOfLeaves);
		for (const auto& [slot, to] : {std::pair{&sites::RenderOriginSlot, &state.originSlot}, std::pair{&sites::RenderBoundsOwnSlot, &state.boundsSlot}})
		{
			if (const auto value = slot->Get())
				*to = *value;
			else
				missing = value.error();
		}
		if (!missing.empty())
			return std::unexpected(missing);
		state.addShadow = reinterpret_cast<AddShadowFn>(addShadow.Address());

		auto hook = [&](void* target, auto* replacement, auto& original) -> std::expected<void, std::string> {
			auto detour = Detour::Create(target, reinterpret_cast<void*>(replacement));
			if (!detour)
				return std::unexpected(detour.error());
			original = detour->template Original<std::remove_reference_t<decltype(original)>>();
			state.detours.push_back(std::move(*detour));
			return {};
		};
		auto address = [&](int i) { return reinterpret_cast<void*>(found[static_cast<std::size_t>(i)]->Address()); };
		ProjectFn projectShadow = nullptr;
		for (const auto& done : {hook(address(0), &ProjectShadowHook, projectShadow), hook(address(2), &ProjectFlashlightHook, state.projectFlashlight),
				 hook(shadowOutOfLeaves, &ShadowOutOfLeavesHook, state.shadowOutOfLeaves), hook(renderableOutOfLeaves, &RenderableOutOfLeavesHook, state.renderableOutOfLeaves),
				 hook(address(3), &AddRenderableHook, state.addRenderable), hook(address(6), &ShutdownHook, state.shutdown), hook(address(7), &SortHook, state.sort)})
		{
			if (!done)
			{
				state.detours.clear();
				return done;
			}
		}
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

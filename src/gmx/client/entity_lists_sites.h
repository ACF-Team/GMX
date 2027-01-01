#pragma once

#include "gmx/patching/site.h"

#include <cstddef>

// client.dll's sites for which leaves entities and shadows are in, CClientLeafSystem's (entity_lists_patch.h)

namespace gmx::client::sites
{
	/// CClientLeafSystem::ProjectShadow(shadow, leafCount, leaves), which puts a shadow into leaves, on all that's in them (client.dll
	/// 0x180213d70 in 2026.12.03): out of m_ShadowsInLeaf and m_ShadowsOnRenderable first, then m_ShadowEnum is counted up
	inline constexpr Site LeafProjectShadow = Site("CClientLeafSystem::ProjectShadow")
		.WithSignature(Windows64,
			"4C 89 4C 24 20 53 56 57 41 54 41 56 48 83 EC 40 44 0F B7 E2 48 8D B1 {shadowsInLeaf:i32} 48 8B D9 49 63 F8 41 0F B7 D4 48 8B CE 4D 8B F1 "
			"E8 {outOfLeaves:rel32} 48 8D 8B {shadowsOnRenderable:i32} 41 0F B7 D4 E8 {offRenderables:rel32} FF 83 {shadowEnum:i32}");
	/// In it, for a leaf: into m_ShadowsInLeaf, then all m_RenderablesInLeaf has, a RenderableInfo_t of 48 bytes each
	inline constexpr Site LeafProjectShadowIntoLeaf = Site("CClientLeafSystem::ProjectShadow, a leaf")
		.WithSignature(Windows64,
			"43 8B 3C AE 45 0F B7 C4 8B D7 48 8B CE E8 {intoLeaf:rel32} 8B CF FF 93 ?? ?? ?? ?? 8B 08 83 F9 FF 0F 84 ?? ?? ?? ?? 48 8B 83 ?? ?? ?? ?? "
			"0F 1F 40 00 4C 8B 73 {renderables:i8} 44 8B F9 4D 03 FF 42 0F B7 2C F8 8B 83 ?? ?? ?? ?? 48 8D 34 6D 00 00 00 00 48 03 F5 48 C1 E6 04 "
			"4C 03 F6 41 39 46 {seen:i8} 0F 84 ?? ?? ?? ?? 41 F6 46 {flags:i8} 0E");
	/// The same for a flashlight or another light with a texture (client.dll 0x180213c90 in 2026.12.03)
	inline constexpr Site LeafProjectFlashlight = Site("CClientLeafSystem::ProjectFlashlight")
		.WithSignature(Windows64,
			"48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 41 56 41 57 48 83 EC 30 48 8B F9 49 63 D8 48 8B 0D ?? ?? ?? ?? 4D 8B F1 0F B7 F2 44 8B B9 ?? ?? ?? ?? "
			"45 85 FF 74 24");
	/// AddRenderableToLeaf(leaf, renderable): into m_RenderablesInLeaf, then under every shadow that's in the leaf (client.dll
	/// 0x18020fd90 in 2026.12.03)
	inline constexpr Site AddRenderableToLeaf = Site("CClientLeafSystem::AddRenderableToLeaf")
		.WithSignature(Windows64,
			"48 89 5C 24 18 48 89 6C 24 20 57 48 83 EC 20 41 0F B7 E8 48 8B D9 44 0F B7 C5 48 81 C1 {renderablesInLeaf:i32} 8B FA E8 {intoLeaf:rel32}");
	/// AddShadowToRenderable(renderable, shadow), which asks it whether it takes that kind (client.dll 0x180210140 in 2026.12.03).
	/// A ShadowInfo_t is 16 bytes, its count of when it was last seen 4 in
	inline constexpr Site AddShadowToRenderable = Site("CClientLeafSystem::AddShadowToRenderable")
		.WithSignature(Windows64,
			"48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 8B 41 ?? 48 8B D9 44 0F B7 F2 41 0F B7 E8 8B FD 4B 8D 34 76 48 C1 E6 04 "
			"F6 44 06 ?? 0E 74 ?? 48 8B 0C 06 48 03 FF 48 8B 43 {shadows:i8} 0F B7 54 F8 0A");
	/// RemoveFromTree(renderable) (client.dll 0x180214830 in 2026.12.03)
	inline constexpr Site RemoveFromTree = Site("CClientLeafSystem::RemoveFromTree")
		.WithSignature(Windows64, "48 89 5C 24 08 57 48 83 EC 20 0F B7 DA 48 8B F9 0F B7 D3 48 81 C1 ?? ?? ?? ?? E8 {outOfLeaves:rel32} 48 8D 8F");
	/// LevelShutdownPostEntity, which empties all of them (client.dll 0x1802131a0 in 2026.12.03)
	inline constexpr Site LeafSystemShutdown = Site("CClientLeafSystem::LevelShutdownPostEntity")
		.WithSignature(Windows64, "48 89 5C 24 20 41 56 48 83 EC 20 45 33 F6 48 89 6C 24 30 48 8B D9 44 89 B1 ?? ?? ?? ?? 48 8B 81 ?? ?? ?? ?? 48 89 7C 24 40");
	/// SortEntities(eye, forward, entries, count), a leaf's see-through entities by how far off they are (client.dll 0x180214ce0 in
	/// 2026.12.03)
	inline constexpr Site SortEntities = Site("CClientLeafSystem::SortEntities")
		.WithSignature(Windows64, "40 56 57 41 54 41 57 B8 88 00 01 00 E8 ?? ?? ?? ?? 48 2B E0 48 63 B4 24 D0 00 01 00 49 8B F9 4D 8B F8 4C 8B E2 83 FE 01");
	inline constexpr Value<int> RenderOriginSlot = Value<int>("IClientRenderable::GetRenderOrigin slot").With(Windows64, 1);
	inline constexpr Value<int> RenderBoundsOwnSlot = Value<int>("IClientRenderable::GetRenderBounds slot").With(Windows64, 20);
}

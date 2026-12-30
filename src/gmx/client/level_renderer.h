#pragma once

#include "gmx/client/lamp_shadows.h"
#include "gmx/level/surface_patches.h"
#include "gmx/math/frustum.h"
#include "gmx/math/vector.h"

#include <expected>
#include <optional>
#include <string>
#include <string_view>

// The world of a GMX map (level/level.h) drawn by GMX after the map's own world lists: the tiles' meshes merged into
// static meshes, one for each material and lightmap page in a square of tiles, and the instances as static props
// (client/static_props.h). Each heightmap is a quadtree over its chunks: the nearer a node, the more it gives way to
// its children, a level-L node drawn from its chunks' level-L copies, with the four slots it has most of blended by
// the Lightmapped_4WayBlend material the compiler made for them (gmxmap::BlendMaterialName). Node meshes are made as
// they're needed, a few a frame, and the least recently drawn let go past a budget. A map with a LOD tree (gmxmap::LodNode) draws a node as its own simplified
// meshes once the eye is past its switch distance, and its children nearer, its tiles' meshes batched by level 1 node.
// Sweeps (level/sweeps.h) are drawn a cell at a time near the eye, their meshes made as it comes near, each triangle with
// the light of the ground under it. Further off they're flat strips in squares of cells, coarser with distance and raised
// over the coarse ground drawn there.
// Water's reflections and refractions switch sooner. A sea is a water quad over each drawn node that dips under it, facing up
// or down by which side the eye is on, drawn in the view's water surface pass, or by client/water.h from over it.
// Tiles and nodes outside the view's frustum are skipped, and in a view of one side of its water (the engine's reflection
// and refraction), those wholly on the other side.
// Light is what vrad baked into the map (level::Light), in the range the material system draws: the chunks' lightmaps
// and the meshes' charts packed into lightmap pages, a bumped one's four maps side by side as the engine lays them out,
// and coarser ground nodes a luxel per vertex, the level below's light filtered as a mip is, without bump maps. Light
// styles are added up, each as if it's on. Instances take the baked ambient light at the middle of their bounds. A map without baked light
// is drawn as the engine draws an unlit map: the white lightmap pages, and the instances fullbright.
// Decals and shadows go over the surfaces (client/world_overlays.h). Flashlights, projected textures and the dynamic
// lights that light the world light them as the engine lights a BSP's: the meshes and ground they reach drawn again in
// the material system's flashlight mode, a dynamic light as six flashlights from its middle with the engine's falloff,
// constant -minlight and quadratic minlight * radius^2

namespace gmx::client
{
	/// Once, after SetDrawHost and before a level's loaded
	std::expected<void, std::string> StartLevelRenderer();

	/// Main thread, once a frame: makes the host's level's graphics when it changes
	void UpdateLevelRenderer();
	/// Whether the last views had to do without some of the level that's still being made. Main thread
	bool LevelStillComing();

	/// Of the engine's DrawWorldLists flags, DRAWWORLDLISTS_DRAW_WATERSURFACE and DRAWWORLDLISTS_DRAW_SHADOWDEPTH
	inline constexpr unsigned long WaterSurfacePass = 0x8;
	inline constexpr unsigned long ShadowDepthPass = 0x40;

	/// The level in the render context's view and projection. flags are the engine's DrawWorldLists', view the eye in the
	/// frame, frustum the view's in the frame, null when it isn't known. orthographic is for a view of SpaceOf's
	/// (client/level_view.h) without perspective. Any number of views a frame. Main thread
	void DrawLevel(unsigned long flags, const math::Vector3d& view, const math::Vector3d& frame, const std::optional<math::Frustum>& frustum,
		bool orthographic = false);

	/// Takes from the render context's view how much detail its shadows need, for those drawn before it. Main thread
	void TakeViewDetail(bool orthographic);

	/// 1 / the tangent of half the angle up the game's usual field of view has: a view's detail goes by how much bigger
	/// than there things are
	double UsualHeightScale();

	/// HDRType_t: 0 none, 1 integer, 2 float. Main thread
	int CurrentHdrType();

	/// Where the current map's light is on its lightmap pages. Null before its graphics are made. Main thread
	const level::LightLayout* CurrentLightLayout();

	/// The shadows of the lamps near a main view, before it. Main thread
	void DrawLampShadows(const SunView& view, const LampPass& pass);

	/// How bright the map's lights of that name are, 1 for on. Nullopt when it has none. Main thread
	std::optional<double> LightNamed(std::string_view name);

	/// How many meshes of the ground were made since the map loaded, coarse ones giving way to finer. Main thread
	std::uint64_t GroundMeshesMade();

	/// Binds a lightmap page for what's drawn next with material, the engine's white page for page -1. Main thread
	void BindLightPage(void* context, void* material, int page);

	/// The GMX map's seas as the view's water (client/sea_water.h), from this id up. Then its rivers, by Level::liquidBodies
	inline constexpr int SeaWaterIds = 1 << 20;

	/// A sea as a view sees it
	struct SeenWater
	{
		/// Which, as SeaById takes it
		int id = -1;
		bool eyeIn = false;
		/// From the eye to its surface
		double distance = 0.0;
		/// Its surface's height, in the frame
		double height = 0.0;
		/// Its surface's material
		std::string material;
		/// In place of that one's, 0 to 255
		std::optional<std::array<float, 3>> color;
	};

	/// The sea or river an eye in the frame is in, else the nearest sea. Main thread
	std::optional<SeenWater> SeaSeenFrom(const math::Vector3d& eye, const math::Vector3d& frame);
	std::optional<SeenWater> SeaById(int id, const math::Vector3d& frame);
	/// How far an eye can be from the last view's and still go by what that view saw of the seas
	inline constexpr double SeaSightMove = 512.0;
	/// False when the last view the map was drawn into, from near an eye in the frame, had no sea's surface in or near
	/// it. Main thread
	bool SeaMaybeInView(const math::Vector3d& eye, const math::Vector3d& frame);
	/// How high over a sea, or how far from the nearest of it in view, what it mirrors isn't drawn any more. The second is
	/// GmxWaterFar's in dx9.slang
	inline constexpr double SeaMirrorHigh = 6000.0, SeaMirrorFar = 16384.0;
	/// How much of what the seas in view mirror is only the sky, 1 for all of it. Main thread
	double SeaMirrorsSky(const math::Vector3d& eye, const math::Vector3d& frame);
	/// Whether a box in the frame reaches into that sea, under its surface. Main thread
	bool BoxInSea(int id, const math::Vector3d& mins, const math::Vector3d& maxs, const math::Vector3d& frame);
}

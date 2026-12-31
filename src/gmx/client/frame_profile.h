#pragma once

#include <span>
#include <string>

// What GMX's drawing takes of a frame, for finding slow ones. It starts with the memory tally, then once a second the
// log gets each part's time and count a frame, and the slowest frame's. The GPU's parts are a frame or more behind the
// others

namespace gmx::client
{
	enum class ProfilePart
	{
		/// Main thread: making the ground meshes, world meshes and sweep cells' meshes asked for, and the passes drawing the
		/// world's meshes, ground and props
		GroundMeshes,
		DrawnMeshes,
		SweepMeshes,
		Meshes,
		Ground,
		Props,
		/// Render thread: the props' quadtree, choosing the models drawn, drawing them, drawing impostors and making them
		PropWalk,
		PropChoose,
		PropModels,
		PropImpostors,
		ImpostorsMade,
		/// Main thread: decals and shadows on the world, the lights' passes and the detail sprites
		Overlays,
		Lights,
		Details,
		/// Main thread: what water a view has. Render thread: giving it to the GPU
		Water,
		WaterDrawn,
		/// Main thread: rendering the sun's shadow cascades and the lamps' maps
		SunCascades,
		/// Counts only: the triangles of the world's meshes drawn, LOD nodes' own, tiles' and sweeps'
		LodTriangles,
		TileTriangles,
		SweepTriangles,
		/// The ground's nodes drawn and their triangles
		GroundNodes,
		GroundTriangles,
		/// On the GPU, with gmx_shaderapi: the whole frame, then what ProfileGpuTimers took of it
		GpuFrame,
		GpuGround,
		GpuMeshes,
		GpuProps,
		GpuCascades,
		/// What finds the hidden pieces of roads and buildings, and drawing the ones seen the last time and the new ones,
		/// in GpuMeshes too
		GpuCull,
		GpuSeen,
		GpuNewlySeen,
		/// Trees and bushes, picking them too
		GpuPlants,
		/// Haze and the sky, but for looking the haze up in every draw
		GpuAir,
		GpuClouds,
		GpuWater,
		/// gmx_shaderapi's counts a frame: draws, rendering scopes begun, image layout changes and submits
		Draws,
		RenderingScopes,
		LayoutChanges,
		Submits,
		Count,
	};

	bool Profiling();

	/// For so many seconds, unless it's on already. skips leaves parts undrawn meanwhile: nomeshes, noground, noprops.
	/// Main thread
	void StartProfile(int seconds, std::span<const std::string> skips);

	/// Whether StartProfile left out Meshes, Ground or Props
	bool ProfileSkips(ProfilePart part);

	/// Any thread
	void ProfileAdd(ProfilePart part, double milliseconds, long long count = 0);

	/// Main thread, once a frame
	void ProfileFrame();

	/// Adds its lifetime to a part while profiling
	class ProfileTimer
	{
	public:
		explicit ProfileTimer(ProfilePart part, long long count = 0);
		~ProfileTimer();
		ProfileTimer(const ProfileTimer&) = delete;
		ProfileTimer& operator=(const ProfileTimer&) = delete;

		long long count;

	private:
		ProfilePart part_;
		bool on_;
		long long started_;
	};

	/// Adds what's drawn in its lifetime to a GPU part from GpuGround on while profiling. Main thread, in order
	/// with the drawing
	class ProfileGpuTimer
	{
	public:
		explicit ProfileGpuTimer(ProfilePart part);
		~ProfileGpuTimer();
		ProfileGpuTimer(const ProfileGpuTimer&) = delete;
		ProfileGpuTimer& operator=(const ProfileGpuTimer&) = delete;

	private:
		int part_ = -1;
	};
}

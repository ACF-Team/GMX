#pragma once

// What GMX's drawing takes of a frame, for finding slow ones. gmx_profile.request beside gmx.dll starts it for as many
// seconds as it holds (10 when it's empty) and is deleted. It starts with the memory tally, then once a second gmx.log gets
// each part's time and count a frame, and the slowest frame's. The GPU's parts are a frame or more behind the others.
// Words after the seconds leave parts undrawn meanwhile: nomeshes, noground, noprops.
// gmx_command.request's lines go into the console's command buffer, for test runs, and it's deleted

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
		/// Main thread: rendering the sun's shadow cascades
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
		/// gmx_shaderapi's counts a frame: draws, rendering scopes begun, image layout changes and submits
		Draws,
		RenderingScopes,
		LayoutChanges,
		Submits,
		Count,
	};

	bool Profiling();

	/// Whether the request left out Meshes, Ground or Props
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

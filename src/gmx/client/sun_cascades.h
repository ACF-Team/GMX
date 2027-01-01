#pragma once

#include "gmx/math/vector.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

// Where the sun's cascades (sun_shadows.h) are, which of them are drawn in a frame, and what they can go without.
// A point is looked up in the first cascade whose square it's in, and near the square's edge in the next one too. So the
// further ones are never asked about what's well inside a nearer one's, and none of them about what can't throw a shadow
// into the view. Lua draws the parts of a contraption one by one, again for every cascade

namespace gmx::client
{
	inline constexpr int SunCascades = 4;
	/// How far up the sun a cascade reaches past its sphere, for what casts into it from above
	inline constexpr double SunCasterReach = 65536.0;

	struct SunCascade
	{
		/// The shadow view's eye, in the world, and its axes: forward along the sun
		math::Vector3d origin;
		math::Vector3d forward;
		math::Vector3d right;
		math::Vector3d up;
		/// Half the square's side, in units
		double extent = 0.0;
		double zNear = 0.0;
		double zFar = 0.0;
		/// The slice of the main view it covers, along its forward axis
		double sliceNear = 0.0;
		double sliceFar = 0.0;
		/// Its texels a side, and one's size in units
		int resolution = 0;
		double texel = 0.0;
		/// For a view that widens from its eye, a lamp's (client/lamp_shadows.h): the tangent of how far to its sides, in extent's
		/// place
		double spread = 0.0;
	};

	/// The view the cascades are fitted to
	struct SunView
	{
		/// Its eye, in the frame
		math::Vector3d origin;
		math::Vector3d frame;
		/// Pitch, yaw and roll in degrees
		float angles[3] = {};
		/// Its half angles' tangents, across and up
		double tanAcross = 1.0;
		double tanUp = 1.0;
	};

	/// Source's AngleVectors with no roll, from a forward axis
	void SunBasis(const math::Vector3d& forward, float angles[3], math::Vector3d& right, math::Vector3d& up);
	/// A view's forward axis from its angles, as AngleVectors gives it
	math::Vector3d ViewForward(const float angles[3]);

	/// The cascades for a view under a sun, its light going that way. sharedEnd: they all reach as far down the sun as the last.
	/// Their texels line up with those of the ones before, or with the map's origin: far from what they line up with, the smallest
	/// turn of the sun moves them by many texels
	std::array<SunCascade, SunCascades> FitSunCascades(const SunView& view, const math::Vector3d& sun, int resolution, bool sharedEnd,
		const std::array<std::optional<SunCascade>, SunCascades>& before = {});

	/// How much of its square a cascade can be off by before it's drawn again, and the ones that were drawn without what's in it
	inline constexpr double SunSlack = 0.2;
	/// How much of a cascade's half side, in from its edge, goes over into the next one. Less than SunSlack
	inline constexpr double SunBlend = 0.1;
	/// How far outside its bounds an entity may draw
	inline constexpr double SunLooseBounds = 64.0;
	/// A lookup is this many texels off its point at most: 2.5 along the normal, 1.5 of taps, and one between texels
	inline constexpr double SunLookupTexels = 5.0;

	/// How far the view can turn, in degrees, and move before cascades that were drawn without what it doesn't see are drawn again
	inline constexpr double SunSpareTurn = 10.0;
	inline constexpr double SunSpareMove = 256.0;
	/// The view's own weapon and hands are this near to its eye, and can be outside of it
	inline constexpr double SunHandsReach = 64.0;

	/// Where a view looks from above, a wedge of the ground from its eye, with some to spare. Its reflection in water looks the same
	/// ways, so what's in that is in here too
	class SunWedge
	{
	public:
		/// All round
		SunWedge() = default;
		explicit SunWedge(const SunView& view);

		bool AllRound() const { return allRound_; }
		/// Whether something with these bounds stays out of it all along a way
		bool Misses(const math::Vector3d& middle, const math::Vector3d& half, const math::Vector3d& way, double around) const;
		/// Whether all that view and its reflections see is in it
		bool Holds(const SunView& view) const;

	private:
		bool allRound_ = true;
		math::Vector3d eye_;
		/// Level, and into it from its two sides
		std::array<math::Vector3d, 2> sides_{};
	};

	/// What a cascade is drawn without
	class SunLeftOut
	{
	public:
		/// Nothing
		SunLeftOut() = default;
		/// For cascades[index], with the nearer ones as they are when it's drawn. wedge: what it's going to be looked at from
		SunLeftOut(const std::array<SunCascade, SunCascades>& cascades, std::size_t index, bool nearer, const SunWedge& wedge);

		/// Whether something with these bounds, in the world, isn't needed in it
		bool LeavesOut(const math::Vector3d& middle, const math::Vector3d& half) const;
		/// Whether it can still be used beside these, for a view
		bool Fits(const std::array<SunCascade, SunCascades>& now, const SunView& view) const;
		bool Shows(const SunView& view) const { return wedge_.Holds(view); }
		/// Whether every view can look at it
		bool AllRound() const { return wedge_.AllRound(); }

	private:
		struct Square
		{
			math::Vector3d middle;
			/// Half its side, without the slack. 0 for none
			double half = 0.0;
		};

		std::array<Square, SunCascades> squares_{};
		math::Vector3d forward_;
		math::Vector3d right_;
		math::Vector3d up_;
		double end_ = 0.0;
		/// How far from its bounds something still changes a lookup
		double around_ = 0.0;
		SunWedge wedge_;
	};

	/// What a frame has to do with which cascades are drawn
	struct SunMoment
	{
		SunView view;
		/// Counts the frames
		int frame = 0;
		/// Changes with the ground's meshes and the device's resets
		std::uint64_t ground = 0;
		int resets = 0;
		/// The cascades there are, the first ones
		int count = SunCascades;
		/// Cascades go without what they don't need
		bool leavesOut = false;
		/// and without what can't throw a shadow into the view
		bool leavesUnseen = false;
	};

	/// The cascades as last drawn. The further ones are drawn every few frames and kept in between
	struct SunKept
	{
		std::array<std::optional<SunCascade>, SunCascades> cascades;
		std::array<SunLeftOut, SunCascades> leftOut;
		/// The eye the last cascade was fitted to, and the ground and the frame it was drawn with
		math::Vector3d farEye;
		std::uint64_t farGround = 0, farFrame = 0;
		int resets = 0;
		/// The way the sun's light went in the last frame
		std::optional<math::Vector3d> sun;

		/// Whether they have everything a view shows
		bool Show(const SunView& view) const;
		/// Which of the cascades fitted for this frame to draw. The others become what's kept of them
		std::array<bool, SunCascades> Choose(std::array<SunCascade, SunCascades>& cascades, const SunMoment& now) const;
		/// They're being drawn
		void Keep(const std::array<SunCascade, SunCascades>& cascades, const std::array<bool, SunCascades>& drawn, const SunMoment& now);
	};
}

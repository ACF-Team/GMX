#include "gmx/client/sun_cascades.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace gmx::client
{
	namespace
	{
		/// Where each cascade's slice of the view ends, along its forward axis
		constexpr std::array<double, SunCascades> SliceEnds = {2048.0, 12288.0, 73728.0, 524288.0};
		/// Frames the last cascade is kept for at least while the ground it has is loading
		constexpr std::uint64_t FarFrames = 30;
		/// How much further down the sun a cascade reaches than the next, which may be kept from where the eye was before
		constexpr double EndStep = 32768.0;

		double Reach(const math::Vector3d& axis, const math::Vector3d& half)
		{
			return std::abs(axis.x) * half.x + std::abs(axis.y) * half.y + std::abs(axis.z) * half.z;
		}

		bool Same(const math::Vector3d& a, const math::Vector3d& b)
		{
			return a.x == b.x && a.y == b.y && a.z == b.z;
		}

		/// Whether a kept cascade is still about where it would be now. A turn or another view's can take it elsewhere
		bool StillThere(const SunCascade& kept, const SunCascade& fitted)
		{
			const auto moved = fitted.origin - kept.origin;
			const double room = kept.extent - fitted.extent * (1.0 - SunSlack);
			return std::abs(math::Dot(moved, kept.right)) <= room && std::abs(math::Dot(moved, kept.up)) <= room;
		}

		double RangeEnd(const SunCascade& cascade)
		{
			return math::Dot(cascade.origin, cascade.forward) + cascade.zFar;
		}
	}

	void SunBasis(const math::Vector3d& forward, float angles[3], math::Vector3d& right, math::Vector3d& up)
	{
		double pitch = std::atan2(-forward.z, std::hypot(forward.x, forward.y));
		double yaw = std::atan2(forward.y, forward.x);
		angles[0] = static_cast<float>(pitch * 180.0 / std::numbers::pi);
		angles[1] = static_cast<float>(yaw * 180.0 / std::numbers::pi);
		angles[2] = 0.0f;
		double sp = std::sin(pitch), cp = std::cos(pitch), sy = std::sin(yaw), cy = std::cos(yaw);
		right = {sy, -cy, 0.0};
		up = {sp * cy, sp * sy, cp};
	}

	math::Vector3d ViewForward(const float angles[3])
	{
		double pitch = angles[0] * std::numbers::pi / 180.0, yaw = angles[1] * std::numbers::pi / 180.0;
		return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch)};
	}

	std::array<SunCascade, SunCascades> FitSunCascades(const SunView& view, const math::Vector3d& sun, int resolution, bool sharedEnd)
	{
		std::array<SunCascade, SunCascades> cascades;
		math::Vector3d eye = view.origin + view.frame;
		math::Vector3d forward = ViewForward(view.angles);
		double tanAcross = view.tanAcross, tanUp = view.tanUp;
		float angles[3];
		math::Vector3d right, up;
		SunBasis(sun, angles, right, up);
		double sliceNear = 0.0;
		for (int c = 0; c < SunCascades; ++c)
		{
			double sliceFar = SliceEnds[c];
			// the sphere round the slice: centred on the axis where the near and far corners are equally far
			double nearCorner2 = sliceNear * sliceNear * (tanAcross * tanAcross + tanUp * tanUp);
			double farCorner2 = sliceFar * sliceFar * (tanAcross * tanAcross + tanUp * tanUp);
			double centre = std::clamp((sliceFar * sliceFar + farCorner2 - sliceNear * sliceNear - nearCorner2) / (2.0 * (sliceFar - sliceNear)), sliceNear,
				sliceFar);
			double radius = std::sqrt(std::max((sliceFar - centre) * (sliceFar - centre) + farCorner2, (centre - sliceNear) * (centre - sliceNear) + nearCorner2));
			// the last one round the eye, all ways, so turning doesn't move it
			if (c == SunCascades - 1)
			{
				centre = 0.0;
				radius = sliceFar;
			}
			// whole units, so the texel stays the same size
			radius = std::ceil(radius);
			auto middle = eye + forward * centre;
			double texel = 2.0 * radius / resolution;
			double across = math::Dot(middle, right), along = math::Dot(middle, up);
			middle += right * (std::floor(across / texel) * texel - across) + up * (std::floor(along / texel) * texel - along);
			auto& cascade = cascades[static_cast<std::size_t>(c)];
			cascade.forward = sun;
			cascade.right = right;
			cascade.up = up;
			cascade.extent = radius;
			cascade.zNear = 1.0;
			cascade.zFar = SunCasterReach + 2.0 * radius;
			cascade.origin = middle - sun * (SunCasterReach + radius);
			cascade.sliceNear = sliceNear;
			cascade.sliceFar = sliceFar;
			cascade.resolution = resolution;
			cascade.texel = texel;
			sliceNear = sliceFar;
		}
		if (sharedEnd)
		{
			// a point in a nearer one's square is never past its end then, and looked up in a further one after all
			for (std::size_t c = 0; c + 1 < cascades.size(); ++c)
			{
				const double end = RangeEnd(cascades.back()) + EndStep * static_cast<double>(cascades.size() - 1 - c);
				cascades[c].zFar = end - math::Dot(cascades[c].origin, cascades[c].forward);
			}
		}
		return cascades;
	}

	SunLeftOut::SunLeftOut(const std::array<SunCascade, SunCascades>& cascades, std::size_t index)
		: forward_(cascades[index].forward), right_(cascades[index].right), up_(cascades[index].up), end_(RangeEnd(cascades[index]))
	{
		for (std::size_t i = 0; i < index; ++i)
		{
			const auto& nearer = cascades[i];
			if (Same(nearer.forward, forward_) && RangeEnd(nearer) >= end_)
				squares_[i] = {nearer.origin, nearer.extent * (1.0 - SunSlack), SunLooseBounds + SunLookupTexels * cascades[index].texel};
		}
	}

	bool SunLeftOut::LeavesOut(const math::Vector3d& middle, const math::Vector3d& half) const
	{
		for (const auto& square : squares_)
		{
			if (square.half <= 0.0)
				continue;
			// a NaN isn't inside
			const auto from = middle - square.middle;
			if (std::abs(math::Dot(from, right_)) + Reach(right_, half) + square.around <= square.half &&
				std::abs(math::Dot(from, up_)) + Reach(up_, half) + square.around <= square.half)
				return true;
		}
		return false;
	}

	bool SunLeftOut::Fits(const std::array<SunCascade, SunCascades>& now) const
	{
		for (std::size_t i = 0; i < squares_.size(); ++i)
		{
			const auto& square = squares_[i];
			if (square.half <= 0.0)
				continue;
			// all of the square is still in the nearer one's
			const auto& nearer = now[i];
			const auto moved = nearer.origin - square.middle;
			const double room = nearer.extent - SunLookupTexels * nearer.texel - square.half;
			if (!Same(nearer.forward, forward_) || RangeEnd(nearer) < end_ || !(std::abs(math::Dot(moved, right_)) <= room) ||
				!(std::abs(math::Dot(moved, up_)) <= room))
				return false;
		}
		return true;
	}

	std::array<bool, SunCascades> SunKept::Choose(std::array<SunCascade, SunCascades>& fitted, const SunMoment& now) const
	{
		// the second is drawn every other frame, the third every fourth, the last when the eye moves a sixteenth of its reach
		// or there's finer ground than it had. Any of them when the sun turns a tenth of a degree
		constexpr std::array<int, SunCascades> Every = {1, 2, 4, 0};
		std::array<bool, SunCascades> draw{};
		for (int c = 0; c < SunCascades; ++c)
		{
			const auto at = static_cast<std::size_t>(c);
			auto& cascade = fitted[at];
			const auto& last = cascades[at];
			bool fresh = !last || now.resets != resets || math::Dot(last->forward, cascade.forward) < std::cos(0.1 * std::numbers::pi / 180.0) ||
				!StillThere(*last, cascade) || !leftOut[at].Fits(fitted);
			draw[at] = Every[at] > 0 ? fresh || (now.frame + c) % Every[at] == 0
									 : fresh || math::Distance(now.eye, farEye) > cascade.extent / 16.0 ||
										 (now.ground != farGround && static_cast<std::uint64_t>(now.frame) - farFrame >= FarFrames);
			if (!draw[at])
				cascade = *last;
		}
		return draw;
	}

	void SunKept::Keep(const std::array<SunCascade, SunCascades>& now, const std::array<bool, SunCascades>& drawn, const SunMoment& moment)
	{
		// a sun that moves turns every nearer square away from the ones that are kept
		const bool still = sun && Same(*sun, now[0].forward);
		for (int c = 0; c < SunCascades; ++c)
		{
			const auto at = static_cast<std::size_t>(c);
			if (c >= moment.count)
				cascades[at].reset();
			else if (drawn[at])
				cascades[at] = now[at];
			else
				continue;
			// the last one is kept for too long
			leftOut[at] = moment.leavesOut && still && c + 1 < SunCascades && c < moment.count ? SunLeftOut(now, at) : SunLeftOut();
		}
		if (drawn[SunCascades - 1])
		{
			farEye = moment.eye;
			farGround = moment.ground;
			farFrame = static_cast<std::uint64_t>(moment.frame);
		}
		resets = moment.resets;
		sun = now[0].forward;
	}
}

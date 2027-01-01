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

	std::array<SunCascade, SunCascades> FitSunCascades(const SunView& view, const math::Vector3d& sun, int resolution, bool sharedEnd,
		const std::array<std::optional<SunCascade>, SunCascades>& before)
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
			const auto& last = before[static_cast<std::size_t>(c)];
			const auto corner = last ? last->origin + last->forward * (SunCasterReach + last->extent) : math::Vector3d{};
			double across = math::Dot(middle - corner, right), along = math::Dot(middle - corner, up);
			// as many as the leaves' map has in one of its own
			const double step = std::max(2.0, resolution / 1024.0) * texel;
			middle += right * (std::floor(across / step) * step - across) + up * (std::floor(along / step) * step - along);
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

	namespace
	{
		math::Vector3d Eye(const SunView& view)
		{
			return view.origin + view.frame;
		}

		/// The ways to a view's corners
		std::array<math::Vector3d, 4> Corners(const SunView& view)
		{
			const auto forward = ViewForward(view.angles);
			// AngleVectors', with the roll
			const double yaw = view.angles[1] * std::numbers::pi / 180.0, roll = view.angles[2] * std::numbers::pi / 180.0;
			const math::Vector3d level{std::sin(yaw), -std::cos(yaw), 0.0};
			const auto above = math::Cross(level, forward);
			const auto right = level * std::cos(roll) - above * std::sin(roll), up = above * std::cos(roll) + level * std::sin(roll);
			std::array<math::Vector3d, 4> corners;
			for (int i = 0; i < 4; ++i)
				corners[static_cast<std::size_t>(i)] = forward + right * (view.tanAcross * (i & 1 ? 1.0 : -1.0)) + up * (view.tanUp * (i & 2 ? 1.0 : -1.0));
			return corners;
		}
	}

	SunWedge::SunWedge(const SunView& view) : eye_(Eye(view))
	{
		// how far to the left and right of where it looks its corners are, from above
		const double yaw = view.angles[1] * std::numbers::pi / 180.0;
		const math::Vector3d ahead{std::cos(yaw), std::sin(yaw), 0.0}, left{-std::sin(yaw), std::cos(yaw), 0.0};
		double most = 0.0, least = 0.0;
		for (const auto& corner : Corners(view))
		{
			// straight up or down in it, or nearly: it's all round
			if (!(math::Dot(corner, ahead) > 1e-3))
				return;
			const double angle = std::atan2(math::Dot(corner, left), math::Dot(corner, ahead));
			most = std::max(most, angle);
			least = std::min(least, angle);
		}
		const double spare = SunSpareTurn * std::numbers::pi / 180.0;
		most += spare;
		least -= spare;
		// two planes don't hold more than half a turn
		if (!(most - least < std::numbers::pi * 0.95))
			return;
		sides_[0] = {std::sin(yaw + most), -std::cos(yaw + most), 0.0};
		sides_[1] = {-std::sin(yaw + least), std::cos(yaw + least), 0.0};
		allRound_ = false;
	}

	bool SunWedge::Misses(const math::Vector3d& middle, const math::Vector3d& half, const math::Vector3d& way, double around) const
	{
		if (allRound_)
			return false;
		for (const auto& side : sides_)
		{
			const double from = math::Dot(middle - eye_, side), out = -SunSpareMove - around - Reach(side, half);
			if (from < out && from + math::Dot(way, side) < out)
				return true;
		}
		return false;
	}

	bool SunWedge::Holds(const SunView& view) const
	{
		if (allRound_)
			return true;
		const auto corners = Corners(view);
		return std::ranges::all_of(sides_, [&](const math::Vector3d& side) {
			return math::Dot(Eye(view) - eye_, side) >= SunHandsReach - SunSpareMove &&
				std::ranges::all_of(corners, [&](const math::Vector3d& corner) { return math::Dot(corner, side) >= 0.0; });
		});
	}

	SunLeftOut::SunLeftOut(const std::array<SunCascade, SunCascades>& cascades, std::size_t index, bool nearerOnes, const SunWedge& wedge)
		: forward_(cascades[index].forward), right_(cascades[index].right), up_(cascades[index].up), end_(RangeEnd(cascades[index])),
		  around_(SunLooseBounds + SunLookupTexels * cascades[index].texel), wedge_(wedge)
	{
		for (std::size_t i = 0; i < index && nearerOnes; ++i)
		{
			const auto& nearer = cascades[i];
			if (Same(nearer.forward, forward_) && RangeEnd(nearer) >= end_)
				squares_[i] = {nearer.origin, nearer.extent * (1.0 - SunSlack)};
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
			if (std::abs(math::Dot(from, right_)) + Reach(right_, half) + around_ <= square.half &&
				std::abs(math::Dot(from, up_)) + Reach(up_, half) + around_ <= square.half)
				return true;
		}
		// its shadow goes on to the cascade's end
		return wedge_.Misses(middle, half, forward_ * (end_ - math::Dot(middle, forward_)), around_);
	}

	bool SunLeftOut::Fits(const std::array<SunCascade, SunCascades>& now, const SunView& view) const
	{
		if (!wedge_.Holds(view))
			return false;
		for (std::size_t i = 0; i < squares_.size(); ++i)
		{
			const auto& square = squares_[i];
			if (square.half <= 0.0)
				continue;
			// all of the square is still in the nearer one's, where that's the only one asked
			const auto& nearer = now[i];
			const auto moved = nearer.origin - square.middle;
			const double room = nearer.extent * (1.0 - SunBlend) - SunLookupTexels * nearer.texel - square.half;
			if (!Same(nearer.forward, forward_) || RangeEnd(nearer) < end_ || !(std::abs(math::Dot(moved, right_)) <= room) ||
				!(std::abs(math::Dot(moved, up_)) <= room))
				return false;
		}
		return true;
	}

	bool SunKept::Show(const SunView& view) const
	{
		return std::ranges::all_of(leftOut, [&](const SunLeftOut& one) { return one.Shows(view); });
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
				!StillThere(*last, cascade) ||
				!leftOut[at].Fits(fitted, now.view) || (!now.leavesUnseen && !leftOut[at].AllRound());
			draw[at] = Every[at] > 0 ? fresh || (now.frame + c) % Every[at] == 0
									 : fresh || math::Distance(Eye(now.view), farEye) > cascade.extent / 16.0 ||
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
			const bool some = c + 1 < SunCascades && c < moment.count;
			leftOut[at] = some ? SunLeftOut(now, at, moment.leavesOut && still, moment.leavesUnseen ? SunWedge(moment.view) : SunWedge()) : SunLeftOut();
		}
		if (drawn[SunCascades - 1])
		{
			farEye = Eye(moment.view);
			farGround = moment.ground;
			farFrame = static_cast<std::uint64_t>(moment.frame);
		}
		resets = moment.resets;
		sun = now[0].forward;
	}
}

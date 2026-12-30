#pragma once

#include "gmx/client/light_above.h"
#include "gmx/math/vector.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// Which of a map's lamps throw shadows (client/lamp_shadows.h): the few that light the most of what's near the eye. Each keeps
// its map for as long as it's one of them, and its shadows come and go slowly

namespace gmx::client
{
	class NearLamps
	{
	public:
		static constexpr std::size_t Most = GMX_LAMP_SHADOWS_MOST;

		/// A map and the lamp that has it
		struct Place
		{
			/// Of Lamps::lamps
			std::optional<unsigned> lamp;
			/// How much of its shadows there are, 0 to 1
			float shows = 0.0f;
			/// It's among those that should have one. If not they're going
			bool stays = false;
			/// How much it lights of what's near, against the other ones
			double worth = 0.0;
			/// When what stands still was drawn into its map, and how the world was then
			std::optional<std::uint64_t> still;
			std::uint64_t world = 0;
			/// When what moves was, what that was, and how many frames it can wait until it's looked for again
			std::uint64_t moved = 0;
			double movedAt = 0.0;
			std::uint64_t movers = 0;
			unsigned wait = 1;
		};

		explicit NearLamps(std::shared_ptr<const LightAbove::Lamps> lamps);
		/// The maps are gone
		void Forget() { places_ = {}; }

		/// Once a frame. amounts: what's lit of each kind. count: how many can have shadows. seconds: since the last time
		void Choose(const math::Vector3d& eye, std::span<const GmxLampAmount> amounts, std::size_t count, double seconds);
		/// The maps whose standing things have to be drawn, those without any first, this many at most
		std::vector<std::size_t> StillToDraw(std::uint64_t frame, std::uint64_t world, std::size_t most) const;
		void StillDrawn(std::size_t map, std::uint64_t frame, std::uint64_t world);
		/// The ones to look for moving things in, this many at most. The rest have to wait, those that light least the longest. seen:
		/// whether what's lit from there, this far round it, is in view
		std::vector<std::size_t> MovesToDraw(std::uint64_t frame, std::size_t most, const std::function<bool(const math::Vector3d& light, double around)>& seen) const;
		/// movers: the same number for as long as nothing in it moves, 0 for nothing there
		void MovesDrawn(std::size_t map, std::uint64_t frame, std::uint64_t movers);
		/// One of the two that light most, whose moving shadows would be seen to lag if it waited any longer
		bool CantWait(std::size_t map) const;

		const std::array<Place, Most>& Places() const { return places_; }
		math::Vector3d LightOf(unsigned lamp) const;
		const GmxLampKind& KindOf(unsigned lamp) const;
		const LightAbove::Lamps::Head& HeadOf(unsigned lamp) const;
		static GmxLampAmount AmountOf(const GmxLamp& lamp, std::span<const GmxLampAmount> amounts) { return amounts.empty() ? GmxLampAmount{} : amounts[lamp.what & 0xFFFFu]; }
		GmxLampAmount AmountOf(unsigned lamp, std::span<const GmxLampAmount> amounts) const { return AmountOf(lamps_->lamps[lamp], amounts); }
		/// How far it is over the ground
		float HighOf(unsigned lamp) const;
		/// How far along the ground its light goes
		float ReachOf(unsigned lamp) const;
		/// Which way its front is, in radians
		double FrontOf(unsigned lamp) const;

	private:
		std::shared_ptr<const LightAbove::Lamps> lamps_;
		std::array<Place, Most> places_;
		/// Seconds
		double now_ = 0.0;
	};
}

#pragma once

#include "gmx/math/vector.h"

#include "shaderapi/gmx_shaderapi.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// The light of a map's lamps and glowing walls, which gmx_shaderapi keeps a map of from above for the world's shaders. What
// gives light goes in as lamps (GmxLamp) or walls (GmxGlowWall), wherever it comes from

namespace gmx::client
{
	class LightAbove
	{
	public:
		LightAbove() = default;
		~LightAbove();
		LightAbove(const LightAbove&) = delete;
		LightAbove& operator=(const LightAbove&) = delete;

		struct Lamps
		{
			std::vector<GmxLampKind> kinds;
			/// By kind, which of the LightSwitches it's on
			std::vector<std::size_t> switches;
			/// What a lamp looks like itself: its light's colour, how big it is, and how much of it shows from above
			struct Head
			{
				float colour[3]{};
				float size = 0.0f;
				float above = 1.0f;
				/// How bright it is, 1 for as bright as white can be on what faces it 500 units away
				float strength = 1.0f;
				std::size_t onSwitch = 0;
			};
			std::vector<Head> heads;
			/// By kind
			std::vector<unsigned> headOf;
			std::vector<GmxLamp> lamps;
			std::vector<GmxLampCell> cells;
			/// GmxLampView::streets
			bool streets = false;
		};
		void SetLamps(std::shared_ptr<const Lamps> lamps);

		/// Once a frame, before what's drawn in it. switches: LightSwitches::Amounts
		void Switch(std::span<const GmxLampAmount> switches);
		/// What's lit of each kind in this frame
		std::span<const GmxLampAmount> Amounts() const { return amounts_; }

		struct Walls
		{
			GmxGlowWalls walls{};
			/// GmxGlowWalls::first
			std::shared_ptr<const std::vector<unsigned>> first;
		};
		/// All there are. They have to stay on the GPU until they've been left out. changes: where they aren't what they were. lights:
		/// what they glow like
		void SetWalls(std::vector<Walls> walls, std::vector<GmxGlowLight> lights, std::vector<GmxLightChange> changes);
		/// Whether any of them gives light now
		static bool Gives(const std::vector<GmxGlowLight>& lights);
		/// Whether SetWalls' last ones do
		bool Glows() const { return glows_; }

		/// What's drawn from here on is lit by them, until the view is over. unit is how high one is, one ahead, over the view's
		/// height. frameCount goes up every frame, and water's views only see the light there is
		void Light(const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::uint64_t frameCount, bool water);

	private:
		/// Where near the eye the lamps on a switch are whose numbers are in between. False for too many of them
		bool ChangesNear(std::size_t of, float from, float to, std::vector<GmxLightChange>& changes) const;

		std::shared_ptr<const Lamps> lamps_;
		std::vector<GmxLampAmount> amounts_;
		/// By switch, where its lamps are
		std::vector<std::vector<GmxLightChange>> around_;
		std::vector<Walls> walls_;
		std::vector<GmxGlowLight> lights_;
		bool glows_ = false;
		/// The view the light is kept around, and when it was last drawn
		math::Vector3d eye_{};
		std::optional<std::uint64_t> seen_;
	};

	/// Before a view and after it: what a level's light is on goes back to what it was before. Views can be drawn in each other. Main
	/// thread
	void BeginLitView();
	void EndLitView();
}

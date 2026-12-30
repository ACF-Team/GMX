#pragma once

#include "gmx/client/light_above.h"
#include "gmx/math/vector.h"
#include "gmx/partition/spatial_grid.h"

#include <functional>
#include <memory>
#include <span>
#include <vector>

struct IDirect3DVertexBuffer9;

// A map's lamps from further off, as dots where their lamps are: up close their models' glass glows ($selfillummask), and these
// take over where that's a few pixels. Further and further off fewer are drawn, each as bright as those it stands for

namespace gmx::client
{
	class LampHeads
	{
	public:
		/// Those without a size have none
		explicit LampHeads(std::shared_ptr<const LightAbove::Lamps> lamps);
		~LampHeads();
		LampHeads(const LampHeads&) = delete;
		LampHeads& operator=(const LampHeads&) = delete;

		/// eye is in the world, frame where the view's positions are measured from. unit is how high one is, one ahead, over the
		/// view's height. switches: LightSwitches::Amounts. Main thread
		void Draw(const math::Vector3d& eye, const math::Vector3d& frame, float unit, std::span<const GmxLampAmount> switches,
			const std::function<bool(const partition::Bounds&)>& visible);

	private:
		/// A square of them, by their numbers
		struct Square
		{
			partition::Bounds bounds;
			std::vector<unsigned> lamps;
			/// The numbers, 0 to 1
			std::vector<float> numbers;
			struct Buffer;
			/// What's on the GPU, the render thread's. given: the lamps are on their way there
			std::shared_ptr<Buffer> buffer;
			bool given = false;
		};
		std::size_t HeadOf(const GmxLamp& lamp) const;
		static float TopOf(const GmxLamp& lamp);

		std::shared_ptr<const LightAbove::Lamps> lamps_;
		std::vector<LightAbove::Lamps::Head> heads_;
		std::vector<std::size_t> headOf_;
		std::vector<Square> squares_;
		int resets_ = -1;
	};
}

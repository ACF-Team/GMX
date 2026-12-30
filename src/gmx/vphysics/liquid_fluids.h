#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace gmx::level
{
	struct Level;
}

// A map's liquids are many fluids to vphysics: a sea's squares, a river's pieces. Each asks where its surface is and how fast it
// goes once a physics step for each body in it (CLiquidSurfaceDescriptor::calc_liquid_surface), and lifts it by the answer. A
// body in two of them would be lifted twice. These answer by the liquid that's at the body's own place, tilted and flowing as
// that is, and only the first that asks in a step: the others have none for it. In a level one that stands still it's vphysics'
// own answer. Fluids of others, func_water_analog's say, aren't touched

namespace gmx::vphysics
{
	/// While a body's buoyancy is worked out on this thread: vphysics' controller for it (IVP_Controller_Buoyancy), else null
	extern thread_local std::byte* buoyancyController;

	class LiquidFluids : public std::enable_shared_from_this<LiquidFluids>
	{
	public:
		explicit LiquidFluids(std::shared_ptr<const level::Level> level) : level_(std::move(level)) {}

		/// Has a fluid of the map's answer by it. body: Level::liquidBodies'. False where vphysics isn't laid out as known
		bool Take(void* fluid, void* object, std::uint32_t body);

	private:
		struct Table;
		static void Answer(void* descriptor, void* environment, std::byte* core, float* surface, float* current);
		void AnswerFor(const Table& table, void* descriptor, void* environment, std::byte* core, float* surface, float* current);

		std::shared_ptr<const level::Level> level_;
		/// By IVP core: the time of the last step it was answered in, and by which descriptor
		struct Said
		{
			double time;
			const void* descriptor;
		};
		std::unordered_map<const void*, Said> said_;
		double swept_ = 0.0;
	};
}

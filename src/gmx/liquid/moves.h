#pragma once

#include "recipe/liquid.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

// How far a map's liquids stand from where they're drawn, and how fast its rivers flow: a func_water_analog's doing. For a
// server and its client in one process the server's. Any thread

namespace gmx::liquid
{
	class Moves
	{
	public:
		explicit Moves(const std::vector<recipe::LiquidBody>& bodies);

		/// Up from where it's drawn. 0 for one that nothing moves
		double Rise(std::uint32_t body) const { return any_.load(std::memory_order_relaxed) ? bodies_[body].rise.load(std::memory_order_relaxed) : 0.0; }
		/// Times how fast it flows as it's drawn
		double Flow(std::uint32_t body) const { return any_.load(std::memory_order_relaxed) ? bodies_[body].flow.load(std::memory_order_relaxed) : 1.0; }
		/// As far down as it goes: it isn't there
		bool Empty(std::uint32_t body) const { return any_.load(std::memory_order_relaxed) && bodies_[body].empty.load(std::memory_order_relaxed); }
		/// The furthest up any can be
		double Highest() const { return highest_; }
		/// Counts up when one stands elsewhere than it did
		std::uint32_t Changes() const { return changes_.load(std::memory_order_relaxed); }
		/// Counts up when one becomes empty, or isn't any more
		std::uint32_t EmptyChanges() const { return emptyChanges_.load(std::memory_order_relaxed); }

		/// The bodies of a brush model, "*12" is 12. flow: in units a second
		void Set(std::uint32_t model, double rise, double flow);
		/// The same by the height of its entity's origin, once DrawnAt has said which that is where they're drawn
		void Place(std::uint32_t model, double height, double flow);
		void DrawnAt(std::uint32_t model, double height);
		/// How far up from where they're drawn a model's origin can take its bodies, and down. False when it has none
		bool RangeOf(std::uint32_t model, double& low, double& high) const;
		/// As its liquids flow when nobody says otherwise
		double FlowOf(std::uint32_t model) const;

	private:
		struct Body
		{
			std::uint32_t model = 0;
			double low = 0.0, high = 0.0, drawnFlow = 0.0, drawnAt = 0.0;
			std::atomic<double> rise{0.0}, flow{1.0};
			std::atomic<bool> empty{false};
		};
		std::vector<Body> bodies_;
		std::atomic<bool> any_{false};
		std::atomic<std::uint32_t> changes_{0}, emptyChanges_{0};
		double highest_ = 0.0;
	};
}

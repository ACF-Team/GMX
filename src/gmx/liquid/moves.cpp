#include "gmx/liquid/moves.h"

#include <algorithm>
#include <cmath>

namespace gmx::liquid
{
	Moves::Moves(const std::vector<recipe::LiquidBody>& bodies) : bodies_(bodies.size())
	{
		for (std::size_t b = 0; b < bodies.size(); ++b)
		{
			auto& body = bodies_[b];
			body.model = bodies[b].model;
			body.low = bodies[b].low;
			body.high = bodies[b].high;
			body.drawnFlow = bodies[b].flow;
			highest_ = std::max(highest_, body.high);
		}
	}

	void Moves::Set(std::uint32_t model, double rise, double flow)
	{
		if (!std::isfinite(rise) || !std::isfinite(flow))
			return;
		for (auto& body : bodies_)
		{
			if (!model || body.model != model)
				continue;
			const double its = std::clamp(rise, -body.low, body.high);
			// within what a float origin is off by
			const bool empty = body.low > 0.0 && its <= -body.low + 0.5;
			if (body.rise.exchange(its, std::memory_order_relaxed) != its)
				changes_.fetch_add(1, std::memory_order_relaxed);
			body.flow.store(body.drawnFlow != 0.0 ? flow / body.drawnFlow : 1.0, std::memory_order_relaxed);
			if (body.empty.exchange(empty, std::memory_order_relaxed) != empty)
				emptyChanges_.fetch_add(1, std::memory_order_relaxed);
			any_.store(true, std::memory_order_relaxed);
		}
	}

	void Moves::Place(std::uint32_t model, double height, double flow)
	{
		const auto body = std::ranges::find(bodies_, model, &Body::model);
		if (model && body != bodies_.end())
			Set(model, height - body->drawnAt, flow);
	}

	void Moves::DrawnAt(std::uint32_t model, double height)
	{
		for (auto& body : bodies_)
		{
			if (model && body.model == model)
				body.drawnAt = height;
		}
	}

	bool Moves::RangeOf(std::uint32_t model, double& low, double& high) const
	{
		const auto body = std::ranges::find(bodies_, model, &Body::model);
		if (!model || body == bodies_.end())
			return false;
		low = body->low;
		high = body->high;
		return true;
	}

	double Moves::FlowOf(std::uint32_t model) const
	{
		for (const auto& body : bodies_)
		{
			if (model && body.model == model && body.drawnFlow != 0.0)
				return body.drawnFlow;
		}
		return 0.0;
	}
}

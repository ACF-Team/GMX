#include "recipe/sandbox.h"

#include "recipe/parallel.h"
#include "recipe/steps.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>

namespace gmx::recipe
{
	namespace
	{
		using Place = std::pair<std::int64_t, std::int64_t>;

		struct Part
		{
			Square square;
			/// In their order: which of two goes first can matter
			std::vector<std::uint32_t> curves;
			std::vector<curvegeometry::CurveJoins> made;
		};

		/// Every square with a curve in it, and the curves in or around each
		std::vector<Part> PartsOf(const std::vector<curvegeometry::JoinCurve>& curves, double size)
		{
			/// Further out than any curve is wide
			constexpr double Beside = 2048.0;
			/// A curve that's longer than this many squares is no road
			constexpr double MostSquares = 4096.0;

			struct Members
			{
				std::vector<std::uint32_t> curves;
				bool in = false;
			};
			std::map<Place, Members> squares;
			for (std::uint32_t c = 0; c < curves.size(); ++c)
			{
				const auto& data = *curves[c].pData;
				auto add = [&](double x0, double y0, double x1, double y1, bool in) {
					auto place = [size](double v) { return std::floor(v / size); };
					const double left = place(x0), right = place(x1), low = place(y0), high = place(y1);
					if (!((right - left + 1.0) * (high - low + 1.0) < MostSquares) || !(std::abs(left) < 1e9 && std::abs(low) < 1e9))
						return;
					for (double y = low; y <= high; ++y)
					{
						for (double x = left; x <= right; ++x)
						{
							Members& members = squares[{static_cast<std::int64_t>(x), static_cast<std::int64_t>(y)}];
							if (members.curves.empty() || members.curves.back() != c)
								members.curves.push_back(c);
							members.in = members.in || in;
						}
					}
				};
				for (const auto& spline : data.splines)
				{
					for (std::uint32_t p = 0; p + 1 < spline.pointCount && spline.pointFirst + p + 1 < data.points.size(); ++p)
					{
						// a stretch and its handles: it doesn't go outside them
						double low[2] = {HUGE_VAL, HUGE_VAL}, high[2] = {-HUGE_VAL, -HUGE_VAL};
						for (std::uint32_t k = 0; k < 2; ++k)
						{
							const auto& point = data.points[spline.pointFirst + p + k];
							for (const double* at : {point.position, point.handles[0], point.handles[1]})
							{
								for (int axis = 0; axis < 2; ++axis)
								{
									low[axis] = std::min(low[axis], at[axis]);
									high[axis] = std::max(high[axis], at[axis]);
								}
							}
						}
						add(low[0] - Around, low[1] - Around, high[0] + Around, high[1] + Around, false);
						add(low[0] - Beside, low[1] - Beside, high[0] + Beside, high[1] + Beside, true);
					}
				}
			}

			std::vector<Part> parts;
			for (auto& [place, members] : squares)
			{
				if (!members.in)
					continue;
				const double x = static_cast<double>(place.first) * size, y = static_cast<double>(place.second) * size;
				parts.push_back({{x, y, x + size, y + size}, std::move(members.curves), {}});
			}
			return parts;
		}

		void Join(curvegeometry::CurveJoins& to, curvegeometry::CurveJoins&& from)
		{
			auto joined = [](auto& lists, auto& more) {
				lists.resize(std::max(lists.size(), more.size()));
				for (std::size_t i = 0; i < more.size(); ++i)
					lists[i].insert(lists[i].end(), more[i].begin(), more[i].end());
			};
			joined(to.cuts, from.cuts);
			joined(to.gaps, from.gaps);
			to.ends.resize(std::max(to.ends.size(), from.ends.size()));
			for (std::size_t i = 0; i < from.ends.size(); ++i)
			{
				for (int last = 0; last < 2; ++last)
				{
					if (from.ends[i][last].up.Length() > 0.0)
						to.ends[i][last] = from.ends[i][last];
				}
			}
			to.surfaces.insert(to.surfaces.end(), std::make_move_iterator(from.surfaces.begin()), std::make_move_iterator(from.surfaces.end()));
		}
	}

	bool DecideInSquares(const std::vector<curvegeometry::JoinCurve>& curves, const std::vector<Script>& scripts, const std::vector<std::string>& functions,
		const Limits& limits, std::vector<curvegeometry::CurveJoins>& out, std::string& error, double size)
	{
		std::vector<Part> parts = PartsOf(curves, size);
		// the biggest first: none is left to do alone at the end
		std::vector<std::size_t> order(parts.size());
		for (std::size_t i = 0; i < parts.size(); ++i)
			order[i] = i;
		std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return parts[a].curves.size() > parts[b].curves.size(); });

		const Budget all(limits.stepBytes);
		// a few squares are done one after another, each on every thread
		const bool few = parts.size() < all.Threads() / 2;
		const unsigned each = few ? all.Threads() : 1;
		const Budget outer(limits.stepBytes, few ? 1 : all.Threads());
		std::mutex mutex;
		std::optional<std::pair<std::size_t, std::string>> wrong;
		ForEach(outer, parts.size(), 1, [&](std::size_t i) {
			Part& part = parts[order[i]];
			{
				std::lock_guard lock(mutex);
				if (wrong)
					return;
			}
			std::vector<curvegeometry::JoinCurve> near;
			for (const auto c : part.curves)
				near.push_back(curves[c]);
			std::string why;
			if (Decide(near, scripts, functions, limits, part.made, why, &part.square, each))
				return;
			std::lock_guard lock(mutex);
			if (!wrong || order[i] < wrong->first)
				wrong.emplace(order[i], why);
		});
		if (wrong)
		{
			const Square& square = parts[wrong->first].square;
			error = wrong->second + " (between " + std::to_string(std::llround(square.x0)) + " " + std::to_string(std::llround(square.y0)) + " and " +
				std::to_string(std::llround(square.x1)) + " " + std::to_string(std::llround(square.y1)) + ")";
			return false;
		}

		out.assign(curves.size(), {});
		for (Part& part : parts)
		{
			for (std::size_t i = 0; i < part.curves.size(); ++i)
				Join(out[part.curves[i]], std::move(part.made[i]));
			part = {};
		}
		ForEach(all, out.size(), 64, [&](std::size_t c) {
			out[c].gaps.resize(std::max(out[c].gaps.size(), curves[c].pData->splines.size()));
			Tidy(out[c]);
		});
		return true;
	}
}

#include "recipe/steps.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gmx::recipe
{
	namespace
	{
		/// In order, with those that touch as one
		void MergeGaps(std::vector<curvegeometry::CurveJoins::Gap>& gaps)
		{
			using Gap = curvegeometry::CurveJoins::Gap;
			std::sort(gaps.begin(), gaps.end(), [](const Gap& a, const Gap& b) { return a.nSection != b.nSection ? a.nSection < b.nSection : a.d0 < b.d0; });
			std::vector<Gap> merged;
			for (const Gap& gap : gaps)
			{
				if (!merged.empty() && merged.back().nSection == gap.nSection && gap.d0 <= merged.back().d1 + 32.0)
					merged.back().d1 = std::max(merged.back().d1, gap.d1);
				else
					merged.push_back(gap);
			}
			gaps.swap(merged);
		}

		constexpr std::size_t MostGroups = 8000000;
	}

	Run::Run(const std::vector<curvegeometry::JoinCurve>& curves, std::int64_t bytes, const Square* only, unsigned threads)
		: budget(bytes, threads), lists(budget), roads(curves, budget, only), made_(curves.size()), only_(only)
	{
	}

	std::uint32_t Run::Do(int step, const double* numbers, List* const* given)
	{
		if (budget.Stopped())
			return Fail(budget.Why());
		budget.StartStep();
		const auto made = DoStep(step, numbers, given);
		LetGo();
		return made;
	}

	std::uint32_t Run::DoStep(int step, const double* n, List* const* l)
	{
		switch (static_cast<Step>(step))
		{
		case Step::Strips: return Strips(*l[0], n[0] != 0.0);
		case Step::Rings: return Rings(*l[0]);
		case Step::Join:
		case Step::Cut:
		case Step::Common: return Combine(static_cast<Step>(step), n[0], n[1]);
		case Step::Round: return Round(n[0], n[1], l[0]);
		case Step::Simple: return Simple(n[0], n[1]);
		case Step::Corners: return Edges(n[0], 0.0, *l[0], true, nullptr);
		case Step::Edges: return Edges(n[0], n[1], *l[0], false, l[1]);
		case Step::Outside: return Sides(*l[0], n[0], n[1], *l[1], false);
		case Step::Inside: return Sides(*l[0], n[0], n[1], *l[1], true);
		case Step::Triangles: return Triangles(n[0], n[1], *l[0], *l[1], l[2], l[3]);
		case Step::Meets: return Meets(*l[0], n[0]);
		case Step::Near: return Near(n[0], n[1], *l[0]);
		case Step::Along: return Along(*l[0]);
		case Step::Rows: return Rows(*l[0]);
		case Step::Lengths: return Lengths(n[0], *l[0], *l[1]);
		case Step::Middles: return Middles(*l[0], *l[1]);
		case Step::Profile: return Profile(*l[0]);
		case Step::Heights: return Heights(*l[0], *l[1]);
		case Step::Pairs: return Pairs(*l[0], n[0], *l[1]);
		case Step::Sort: return Sort(*l[0], n);
		case Step::Surfaces: return Surfaces(*l[0], *l[1], *l[2]);
		case Step::Cuts: return Cuts(*l[0]);
		case Step::Gaps: return Gaps(*l[0]);
		case Step::Ends: return Ends(*l[0]);
		case Step::Count: break;
		}
		return Fail("no such step");
	}

	std::uint32_t Run::Fail(const char* why)
	{
		error = why;
		return Failed;
	}

	bool Run::Index(double number, double first, std::size_t count, std::size_t& index)
	{
		const double at = number - first;
		// also false for what's no number
		if (!(at >= 0.0 && at < static_cast<double>(count)) || at != std::floor(at))
			return false;
		index = static_cast<std::size_t>(at);
		return true;
	}

	const Road* Run::RoadOf(double number)
	{
		std::size_t index;
		if (Index(number, 1.0, roads.Count(), index))
			return &roads[index];
		Fail("no such road");
		return nullptr;
	}

	const Shapes* Run::ShapesOf(double number)
	{
		std::size_t index;
		if (Index(number, 0.0, shapes_.size(), index) && shapes_[index].shapes)
			return shapes_[index].shapes.get();
		Fail("no such shape");
		return nullptr;
	}

	std::uint32_t Run::Keep(Shapes shapes)
	{
		std::uint64_t bytes = shapes.size() * sizeof(Shape);
		for (const auto& shape : shapes)
		{
			for (const auto& path : shape.paths)
				bytes += path.capacity() * sizeof(Clipper2Lib::Point64) + sizeof(path);
		}
		budget.Take(bytes);
		if (budget.Stopped())
			return Fail(budget.Why());
		shapes_.push_back({std::make_unique<Shapes>(std::move(shapes)), bytes});
		return static_cast<std::uint32_t>(shapes_.size() - 1);
	}

	void Run::LetGo()
	{
		for (const auto shape : dropped_)
		{
			if (shape >= shapes_.size() || !shapes_[shape].shapes)
				continue;
			budget.Give(shapes_[shape].bytes);
			shapes_[shape].shapes.reset();
		}
		dropped_.clear();
		for (List* list : droppedLists_)
			lists.Drop(*list);
		droppedLists_.clear();
	}

	bool Run::GroupsOf(const List& in, std::size_t& count)
	{
		count = 0;
		for (std::uint32_t i = 0; i < in.count; ++i)
		{
			std::size_t group;
			if (!Index(in.At(i)[0], 0.0, MostGroups, group))
				return false;
			count = std::max(count, group + 1);
		}
		return true;
	}

	Run::ByGroup Run::Sorted(const List& in, std::size_t groups)
	{
		ByGroup out;
		out.first.assign(groups + 1, 0);
		out.order.resize(in.count);
		auto groupOf = [&](std::uint32_t i) { return static_cast<std::size_t>(in.At(i)[0]); };
		for (std::uint32_t i = 0; i < in.count; ++i)
			++out.first[groupOf(i) + 1];
		for (std::size_t g = 0; g < groups; ++g)
			out.first[g + 1] += out.first[g];
		std::vector<std::uint32_t> at(out.first.begin(), out.first.end() - 1);
		for (std::uint32_t i = 0; i < in.count; ++i)
			out.order[at[groupOf(i)]++] = i;
		return out;
	}

	std::uint32_t Run::Gather(std::vector<Records>& parts, std::uint32_t wide, List& out)
	{
		if (budget.Stopped())
			return Fail(budget.Why());
		std::uint64_t count = 0;
		for (const auto& part : parts)
			count += part.size() / wide;
		out.count = 0;
		if (wide > out.stride || !lists.Need(out, count))
			return Fail("out of memory");
		for (const auto& part : parts)
		{
			for (std::size_t i = 0; i + wide <= part.size(); i += wide)
			{
				double* record = out.At(out.count++);
				std::copy_n(&part[i], wide, record);
				std::fill(record + wide, record + out.stride, 0.0);
			}
		}
		return out.count;
	}

	void Tidy(curvegeometry::CurveJoins& curve)
	{
		for (auto& cuts : curve.cuts)
		{
			std::sort(cuts.begin(), cuts.end());
			std::vector<std::pair<double, double>> merged;
			for (const auto& cut : cuts)
			{
				if (!merged.empty() && cut.first <= merged.back().second + 1e-6)
					merged.back().second = std::max(merged.back().second, cut.second);
				else
					merged.push_back(cut);
			}
			cuts.swap(merged);
		}
		for (auto& gaps : curve.gaps)
			MergeGaps(gaps);
		std::stable_sort(curve.surfaces.begin(), curve.surfaces.end(),
			[](const curvegeometry::JoinSurface& a, const curvegeometry::JoinSurface& b) { return a.nSpline < b.nSpline; });
	}

	std::vector<curvegeometry::CurveJoins> Run::Finish()
	{
		for (std::size_t r = 0; r < roads.Count(); ++r)
		{
			auto& gaps = made_[roads[r].curve].gaps;
			gaps.resize(std::max(gaps.size(), roads.CurveOf(roads[r]).pData->splines.size()));
		}
		for (auto& curve : made_)
			Tidy(curve);
		return std::move(made_);
	}
}

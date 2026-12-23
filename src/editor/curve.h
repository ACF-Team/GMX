#pragma once

#include "editor/shared_text.h"

#include "hammer/hammermesh.h"

#include <cstddef>
#include <vector>

namespace gmx::editor
{
	/// A point with nothing set but its place: its handles on it, its radius 1
	hammermesh::CurvePoint PlainPoint(const hammermesh::Double3& place);

	/// A curve's points. While they're all plain ones only their places are kept, a quarter of the memory
	class CurvePoints
	{
	public:
		CurvePoints() = default;
		explicit CurvePoints(std::vector<hammermesh::CurvePoint> points);

		std::size_t size() const { return whole_.empty() ? places_.size() : whole_.size(); }
		bool empty() const { return size() == 0; }
		hammermesh::CurvePoint operator[](std::size_t i) const { return whole_.empty() ? PlainPoint(places_[i]) : whole_[i]; }
		/// Without the rest of the point
		hammermesh::Double3 PlaceOf(std::size_t i) const
		{
			if (whole_.empty())
				return places_[i];
			const auto& at = whole_[i].position;
			return {at[0], at[1], at[2]};
		}
		std::vector<hammermesh::CurvePoint> ToVector() const;
		std::size_t Bytes() const { return places_.size() * sizeof(places_[0]) + whole_.size() * sizeof(whole_[0]); }

	private:
		// one of them is empty
		std::vector<hammermesh::Double3> places_;
		std::vector<hammermesh::CurvePoint> whole_;
	};

	struct Curve
	{
		std::vector<SharedText> materials;
		std::vector<hammermesh::Spline> splines;
		CurvePoints points;

		Curve() = default;
		explicit Curve(hammermesh::CurveData data);
		/// As the compiler takes it
		hammermesh::CurveData Data() const;
	};
}

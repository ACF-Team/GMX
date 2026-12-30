#pragma once

#include "gmxmap.h"

#include <array>
#include <cstdint>
#include <vector>

// Seas, lakes and pools: a liquid with a level surface inside an outline. No game, engine or renderer in here: the client,
// the server and the tools ask the same

namespace gmx::liquid
{
	/// A convex part of an area seen from above, anticlockwise. A triangle has its last corner twice
	using Piece = std::array<std::array<double, 2>, 4>;

	/// SEAS' record, whose rectangle is what it's all in, and its outline
	class Area : public gmxmap::Sea
	{
	public:
		using Ring = std::vector<std::array<double, 2>>;

		/// All of its rectangle
		explicit Area(const gmxmap::Sea& sea) : gmxmap::Sea(sea) {}
		/// Inside is what an odd number of rings go round. The rectangle is worked out
		Area(const gmxmap::Sea& sea, const std::vector<Ring>& rings);

		/// Of Level::liquidBodies
		std::uint32_t body = 0;

		/// Whether it's all of its rectangle
		bool Whole() const { return edges_.empty(); }
		bool Inside(double x, double y) const;

		enum class Cover
		{
			None,
			Some,
			All,
		};
		Cover Over(double x0, double y0, double x1, double y1) const;
		/// What's in a box, in pieces that don't overlap
		std::vector<Piece> In(double x0, double y0, double x1, double y1) const;

		std::size_t Bytes() const { return edges_.capacity() * sizeof(Edge) + (bandFirst_.capacity() + banded_.capacity()) * sizeof(std::uint32_t); }

	private:
		/// y0 is under y1, level ones aren't kept
		struct Edge
		{
			double x0, y0, x1, y1;
			double At(double y) const { return x0 + (x1 - x0) * ((y - y0) / (y1 - y0)); }
		};

		void SortIntoBands();
		/// Edges that cross end where they do
		void SplitCrossing();
		std::size_t BandOf(double y) const;
		/// The edges that reach into a stretch of y, each once
		std::vector<std::uint32_t> Between(double y0, double y1) const;

		std::vector<Edge> edges_;
		/// Its height in even bands, and the edges in each: banded_ from bandFirst_[b] to bandFirst_[b + 1]
		std::vector<std::uint32_t> bandFirst_, banded_;
	};
}

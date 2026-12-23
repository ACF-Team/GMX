#pragma once

#include "editor/region.h"
#include "editor/runs.h"

#include <emmintrin.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace gmx::editor
{
	/// A tree over numbered boxes. It's in pieces, a small tree each, with a tree of the pieces on top: a changed box
	/// costs its piece, and copies share the pieces that are the same.
	/// Searches give every item whose box may be wanted and some that aren't. What asks checks the item itself
	class BoxTree
	{
	public:
		static constexpr std::uint32_t PieceItems = 1024;
		static constexpr std::uint32_t LeafItems = 4;
		static constexpr std::uint32_t None = ~0u;

		/// Called from several threads at once. A box that isn't finite spoils the tree
		using BoxOf = std::function<Box(std::uint32_t)>;

		/// Four children side by side. Unused ones have an inside out box
		template <class T>
		struct NodeOf
		{
			T low[3][4];
			T high[3][4];
			/// Another node, or with Leaf set how many items less one, then the first
			std::uint32_t child[4];
		};
		using Node = NodeOf<float>;
		static constexpr std::uint32_t Leaf = 1u << 31;
		static constexpr std::uint32_t FirstBits = 28;

		struct Piece
		{
			/// What its nodes' boxes are from
			math::Vector3d origin;
			Box box;
			/// How much a search costs that goes in it, and what it was when its nodes were made
			double cost = 0.0;
			double made = 0.0;
			std::vector<Node> nodes;
			std::vector<std::uint32_t> items;
		};
		using PiecePtr = std::shared_ptr<const Piece>;

		/// Items cut into runs for a piece each, near each other and alike in size. Puts them in order, and gives where each
		/// run ends. around is around all their boxes
		static std::vector<std::uint32_t> Group(std::vector<std::uint32_t>& items, const Box& around, const BoxOf& boxOf, Threads threads);
		/// A box each item
		static PiecePtr Make(std::span<const std::uint32_t> items, std::span<const Box> boxes);
		/// The same items with other boxes, made again when they don't suit its nodes any more. Its items may then be in
		/// another order
		static PiecePtr Refit(const Piece& piece, std::span<const Box> boxes);

		void Build(std::vector<std::uint32_t> items, const Box& around, const BoxOf& boxOf, Threads threads);
		void SetPieces(std::vector<PiecePtr> pieces);
		/// Pieces in place of some of its own, with the same numbers
		void ChangePieces(std::span<const std::uint32_t> which, std::span<const PiecePtr> pieces);

		const std::vector<PiecePtr>& Pieces() const { return pieces_; }
		const Box& Bounds() const { return bounds_; }
		/// Its pieces have moved so far over each other that making it again is worth it
		bool Worn() const { return spread_ > 3.0 * madeSpread_; }

		/// What a ray passes within reach of. reach grows by slope for each unit it's away.
		/// item(item, piece, place in it) may lower most, in lengths of the ray
		template <class Fn>
		void Cast(const Ray& ray, double reach, double slope, double& most, Fn&& item) const;

		/// Within the root of mostSqr of a point, nearest first, distances measured after scale.
		/// item(item, piece, place in it) may lower mostSqr
		template <class Fn>
		void Near(const math::Vector3d& point, const math::Vector3d& scale, double& mostSqr, Fn&& item) const;

		/// fn(piece) for each whose box touches one
		template <class Fn>
		void PiecesAt(const Box& box, Fn&& fn) const;

		/// A piece a region touches, and the planes that cut through it, a bit each. None when it's all inside
		struct Cut
		{
			std::uint32_t piece;
			std::uint64_t planes;
		};
		std::vector<Cut> CutBy(const Region& region) const;
		/// item(item, piece, place in it, whether it's sure to be inside) goes on while it gives true
		template <class Fn>
		bool Walk(const Region& region, const Cut& cut, Fn&& item) const;
		template <class Fn>
		bool Walk(const Region& region, Fn&& item) const
		{
			for (const auto& cut : CutBy(region))
			{
				if (!Walk(region, cut, item))
					return false;
			}
			return true;
		}

	private:
		using TopNode = NodeOf<double>;
		// no tree is deep enough for more: past MostDepth they're cut in halves
		static constexpr std::size_t StackSize = 192;

		struct Waiting
		{
			std::uint32_t child;
			double at;
		};

		template <class Fn>
		static void CastPiece(const Piece& piece, const Ray& ray, double enter, double pad, double& most, Fn&& item);

		void MeasureTop();

		std::vector<PiecePtr> pieces_;
		std::vector<TopNode> top_;
		Box bounds_;
		double spread_ = 0.0;
		double madeSpread_ = 0.0;
		double topCost_ = 0.0;
		double topMade_ = 0.0;
	};

	template <class Fn>
	void BoxTree::Cast(const Ray& ray, double reach, double slope, double& most, Fn&& item) const
	{
		double enter, leave;
		const double length = math::Length(ray.along);
		if (top_.empty() || !(length > 0.0))
			return;
		auto padOf = [&](const Box& box) {
			if (reach == 0.0 && slope == 0.0)
				return 0.0;
			return reach + slope * (math::Distance(ray.from, box.Centre()) + math::Length(box.Size()) * 0.5);
		};
		// a little loose for rounding
		auto crosses = [&](Box box, double pad) {
			for (int i = 0; i < 3; ++i)
			{
				double loose = pad + 1e-14 * (std::abs(box.low[i]) + std::abs(box.high[i]) + std::abs(ray.from[i]));
				box.low[i] -= loose;
				box.high[i] += loose;
			}
			if (!Cross(box, {ray.from, ray.along, most * (1.0 + 1e-14)}, enter, leave))
				return false;
			enter *= 1.0 - 1e-14;
			return true;
		};

		Waiting stack[StackSize];
		std::size_t waiting = 0;
		stack[waiting++] = {0, 0.0};
		while (waiting)
		{
			auto [child, at] = stack[--waiting];
			if (at > most)
				continue;
			if (child & Leaf)
			{
				const auto& piece = *pieces_[child & ~Leaf];
				CastPiece(piece, ray, at, padOf(piece.box), most, [&](std::uint32_t i, std::uint32_t place) { item(i, child & ~Leaf, place); });
				continue;
			}
			const auto& node = top_[child];
			const std::size_t first = waiting;
			for (int k = 0; k < 4 && node.child[k] != None; ++k)
			{
				const Box box{{node.low[0][k], node.low[1][k], node.low[2][k]}, {node.high[0][k], node.high[1][k], node.high[2][k]}};
				if (!crosses(box, padOf(box)))
					continue;
				// the nearest last, on top
				std::size_t place = waiting++;
				for (; place > first && stack[place - 1].at < enter; --place)
					stack[place] = stack[place - 1];
				stack[place] = {node.child[k], enter};
			}
		}
	}

	template <class Fn>
	void BoxTree::CastPiece(const Piece& piece, const Ray& ray, double enter, double pad, double& most, Fn&& item)
	{
		// from where the ray comes in, in the piece's own space, with distances in units
		const double length = math::Length(ray.along);
		const auto start = ray.At(enter), local = start - piece.origin;
		const auto size = piece.box.Size();
		const double extent = std::max({size.x, size.y, size.z});
		const double rough = 1e-14 * (math::Length(ray.from) + math::Length(start) + math::Length(piece.origin)) + pad;
		__m128 nearFrom[3], farFrom[3], inverse[3];
		bool back[3];
		for (int i = 0; i < 3; ++i)
		{
			const double way = ray.along[i] / length;
			back[i] = way < 0.0;
			const double loose = rough + 5e-7 * (std::abs(local[i]) + extent) + 1e-30;
			nearFrom[i] = _mm_set1_ps(static_cast<float>(back[i] ? local[i] - loose : local[i] + loose));
			farFrom[i] = _mm_set1_ps(static_cast<float>(back[i] ? local[i] + loose : local[i] - loose));
			inverse[i] = _mm_set1_ps(static_cast<float>(std::abs(way) < 1e-20 ? (back[i] ? -1e20 : 1e20) : 1.0 / way));
		}
		auto limit = [&] {
			return static_cast<float>(std::clamp((most - enter) * length * (1.0 + 1e-6) + 1e-30, -1.0, 1e35));
		};
		float left = limit();

		struct
		{
			std::uint32_t child;
			float at;
		} stack[StackSize];
		std::size_t waiting = 0;
		stack[waiting++] = {0, 0.0f};
		while (waiting)
		{
			auto [child, at] = stack[--waiting];
			if (at > left)
				continue;
			if (child & Leaf)
			{
				const std::uint32_t first = child & ((1u << FirstBits) - 1), count = ((child & ~Leaf) >> FirstBits) + 1;
				for (std::uint32_t i = first; i < first + count; ++i)
					item(piece.items[i], i);
				left = limit();
				continue;
			}
			const auto& node = piece.nodes[child];
			__m128 from = _mm_setzero_ps(), to = _mm_set1_ps(left);
			for (int i = 0; i < 3; ++i)
			{
				const __m128 low = _mm_loadu_ps(node.low[i]), high = _mm_loadu_ps(node.high[i]);
				from = _mm_max_ps(_mm_mul_ps(_mm_sub_ps(back[i] ? high : low, nearFrom[i]), inverse[i]), from);
				to = _mm_min_ps(_mm_mul_ps(_mm_sub_ps(back[i] ? low : high, farFrom[i]), inverse[i]), to);
			}
			from = _mm_mul_ps(from, _mm_set1_ps(1.0f - 1e-6f));
			to = _mm_mul_ps(to, _mm_set1_ps(1.0f + 1e-6f));
			unsigned hits = static_cast<unsigned>(_mm_movemask_ps(_mm_cmple_ps(from, to)));
			alignas(16) float enters[4];
			_mm_store_ps(enters, from);
			const std::size_t bottom = waiting;
			for (; hits; hits &= hits - 1)
			{
				const int k = std::countr_zero(hits);
				if (node.child[k] == None)
					continue;
				std::size_t place = waiting++;
				for (; place > bottom && stack[place - 1].at < enters[k]; --place)
					stack[place] = stack[place - 1];
				stack[place] = {node.child[k], enters[k]};
			}
		}
	}

	template <class Fn>
	void BoxTree::Near(const math::Vector3d& point, const math::Vector3d& scale, double& mostSqr, Fn&& item) const
	{
		if (top_.empty())
			return;
		// both kinds of node the same way, their boxes' nearest places to the point
		auto children = [&](const auto& node, const math::Vector3d& from, double loose, Waiting* stack, std::size_t& waiting) {
			const std::size_t first = waiting;
			for (int k = 0; k < 4 && node.child[k] != None; ++k)
			{
				double sum = 0.0;
				for (int i = 0; i < 3; ++i)
				{
					double off = std::max({double(node.low[i][k]) - from[i], from[i] - double(node.high[i][k]), 0.0}) - loose;
					off = std::max(off, 0.0) * scale[i];
					sum += off * off;
				}
				sum *= 1.0 - 1e-14;
				if (sum > mostSqr)
					continue;
				std::size_t place = waiting++;
				for (; place > first && stack[place - 1].at < sum; --place)
					stack[place] = stack[place - 1];
				stack[place] = {node.child[k], sum};
			}
		};

		Waiting stack[StackSize], inner[StackSize];
		std::size_t waiting = 0;
		stack[waiting++] = {0, 0.0};
		while (waiting)
		{
			auto [child, at] = stack[--waiting];
			if (at > mostSqr)
				continue;
			if (!(child & Leaf))
			{
				children(top_[child], point, 0.0, stack, waiting);
				continue;
			}
			const std::uint32_t number = child & ~Leaf;
			const auto& piece = *pieces_[number];
			const auto from = point - piece.origin;
			const double loose = 1e-14 * (math::Length(point) + math::Length(piece.origin));
			std::size_t left = 0;
			inner[left++] = {0, 0.0};
			while (left)
			{
				auto [node, distance] = inner[--left];
				if (distance > mostSqr)
					continue;
				if (!(node & Leaf))
				{
					children(piece.nodes[node], from, loose, inner, left);
					continue;
				}
				const std::uint32_t first = node & ((1u << FirstBits) - 1), count = ((node & ~Leaf) >> FirstBits) + 1;
				for (std::uint32_t i = first; i < first + count; ++i)
					item(piece.items[i], number, i);
			}
		}
	}

	template <class Fn>
	void BoxTree::PiecesAt(const Box& box, Fn&& fn) const
	{
		std::uint32_t stack[StackSize];
		std::size_t waiting = 0;
		if (!top_.empty())
			stack[waiting++] = 0;
		while (waiting)
		{
			const auto child = stack[--waiting];
			if (child & Leaf)
			{
				fn(child & ~Leaf);
				continue;
			}
			const auto& node = top_[child];
			for (int k = 0; k < 4 && node.child[k] != None; ++k)
			{
				if (box.Touches({{node.low[0][k], node.low[1][k], node.low[2][k]}, {node.high[0][k], node.high[1][k], node.high[2][k]}}))
					stack[waiting++] = node.child[k];
			}
		}
	}

	template <class Fn>
	bool BoxTree::Walk(const Region& region, const Cut& cut, Fn&& item) const
	{
		const auto& piece = *pieces_[cut.piece];
		// planes past the 64th are left to who asks
		const bool sure = region.Planes().size() <= 64;
		if (!cut.planes)
		{
			for (std::uint32_t i = 0; i < piece.items.size(); ++i)
			{
				if (!item(piece.items[i], cut.piece, i, sure))
					return false;
			}
			return true;
		}

		// the planes from the piece's origin
		__m128 normals[64][3], outs[64], ins[64];
		bool backs[64][3];
		const auto size = piece.box.Size();
		const double extent = size.x + size.y + size.z;
		for (auto bits = cut.planes; bits; bits &= bits - 1)
		{
			const int p = std::countr_zero(bits);
			const auto& plane = region.Planes()[p];
			const double distance = plane.distance - math::Dot(plane.normal, piece.origin);
			const double loose = 1e-6 * (extent + std::abs(distance)) + 1e-14 * (std::abs(plane.distance) + math::Length(piece.origin));
			for (int i = 0; i < 3; ++i)
			{
				normals[p][i] = _mm_set1_ps(static_cast<float>(plane.normal[i]));
				backs[p][i] = plane.normal[i] < 0.0;
			}
			outs[p] = _mm_set1_ps(static_cast<float>(distance - loose));
			ins[p] = _mm_set1_ps(static_cast<float>(distance + loose));
		}

		struct
		{
			std::uint32_t child;
			std::uint64_t planes;
		} stack[StackSize];
		std::size_t waiting = 0;
		stack[waiting++] = {0, cut.planes};
		while (waiting)
		{
			auto [child, cutting] = stack[--waiting];
			if (child & Leaf)
			{
				const std::uint32_t first = child & ((1u << FirstBits) - 1), count = ((child & ~Leaf) >> FirstBits) + 1;
				for (std::uint32_t i = first; i < first + count; ++i)
				{
					if (!item(piece.items[i], cut.piece, i, sure && !cutting))
						return false;
				}
				continue;
			}
			const auto& node = piece.nodes[child];
			std::uint64_t still[4] = {cutting, cutting, cutting, cutting};
			unsigned left = 0;
			for (int k = 0; k < 4 && node.child[k] != None; ++k)
				left |= 1u << k;
			for (auto bits = cutting; bits && left; bits &= bits - 1)
			{
				const int p = std::countr_zero(bits);
				__m128 nearest = _mm_setzero_ps(), farthest = _mm_setzero_ps();
				for (int i = 0; i < 3; ++i)
				{
					const __m128 low = _mm_loadu_ps(node.low[i]), high = _mm_loadu_ps(node.high[i]);
					nearest = _mm_add_ps(nearest, _mm_mul_ps(normals[p][i], backs[p][i] ? low : high));
					farthest = _mm_add_ps(farthest, _mm_mul_ps(normals[p][i], backs[p][i] ? high : low));
				}
				left &= static_cast<unsigned>(_mm_movemask_ps(_mm_cmpge_ps(nearest, outs[p])));
				for (auto in = left & static_cast<unsigned>(_mm_movemask_ps(_mm_cmpge_ps(farthest, ins[p]))); in; in &= in - 1)
					still[std::countr_zero(in)] &= ~(std::uint64_t(1) << p);
			}
			for (; left; left &= left - 1)
			{
				const int k = std::countr_zero(left);
				stack[waiting++] = {node.child[k], still[k]};
			}
		}
		return true;
	}
}

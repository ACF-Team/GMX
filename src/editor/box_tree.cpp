#include "editor/box_tree.h"

#include "editor/runs.h"

#include <cassert>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;

		// ---- Making a small tree ----

		// a box and its item, in what's left over beside low
		struct alignas(16) Entry
		{
			float low[3];
			std::uint32_t item;
			float high[3];
			std::uint32_t unused;
		};

		struct Around
		{
			__m128 low = _mm_set1_ps(std::numeric_limits<float>::infinity());
			__m128 high = _mm_set1_ps(-std::numeric_limits<float>::infinity());

			void Add(const Entry& entry)
			{
				low = _mm_min_ps(_mm_load_ps(entry.low), low);
				high = _mm_max_ps(_mm_load_ps(entry.high), high);
			}
			void Add(const Around& other)
			{
				low = _mm_min_ps(other.low, low);
				high = _mm_max_ps(other.high, high);
			}
			float Area() const
			{
				alignas(16) float size[4];
				_mm_store_ps(size, _mm_sub_ps(high, low));
				return size[0] * size[1] + size[1] * size[2] + size[2] * size[0];
			}
		};

		// deeper than this and what's left is cut in halves
		constexpr int MostDepth = 24;

		class Maker
		{
		public:
			Maker(std::vector<Entry>& entries, std::uint32_t leafItems, std::vector<BoxTree::Node>& nodes)
				: entries_(entries), leafItems_(leafItems), nodes_(nodes)
			{
			}

			void Make()
			{
				nodes_.clear();
				Part all{0, static_cast<std::uint32_t>(entries_.size()), 0.0f, 0};
				MakeNode(all);
			}

		private:
			struct Part
			{
				std::uint32_t first;
				std::uint32_t count;
				float area;
				int depth;
			};

			static constexpr int Bins = 16;

			// puts what goes on the first side first
			std::pair<Part, Part> Split(const Part& part)
			{
				auto* entries = entries_.data() + part.first;
				__m128 low = _mm_set1_ps(std::numeric_limits<float>::infinity()), high = _mm_set1_ps(-std::numeric_limits<float>::infinity());
				for (std::uint32_t i = 0; i < part.count; ++i)
				{
					const __m128 centre = _mm_add_ps(_mm_load_ps(entries[i].low), _mm_load_ps(entries[i].high));
					low = _mm_min_ps(centre, low);
					high = _mm_max_ps(centre, high);
				}
				alignas(16) float size[4], scale[4] = {};
				_mm_store_ps(size, _mm_sub_ps(high, low));
				// few are only cut across the way they're spread out
				const bool few = part.count < 32;
				const int bins = few ? 8 : Bins;
				const int widest = size[0] > size[1] ? (size[0] > size[2] ? 0 : 2) : (size[1] > size[2] ? 1 : 2);
				const int firstAxis = few ? widest : 0, endAxis = few ? widest + 1 : 3;
				for (int axis = firstAxis; axis < endAxis; ++axis)
					scale[axis] = size[axis] > 0.0f ? bins * 0.99999f / size[axis] : 0.0f;

				int axis = -1, at = 0;
				std::pair<Part, Part> parts{{part.first, 0, 0.0f, part.depth + 1}, {part.first, 0, 0.0f, part.depth + 1}};
				if (part.depth < MostDepth)
				{
					Around boxes[3][Bins];
					std::uint32_t counts[3][Bins] = {};
					const __m128 scales = _mm_load_ps(scale);
					for (std::uint32_t i = 0; i < part.count; ++i)
					{
						const __m128 centre = _mm_add_ps(_mm_load_ps(entries[i].low), _mm_load_ps(entries[i].high));
						alignas(16) std::int32_t bin[4];
						_mm_store_si128(reinterpret_cast<__m128i*>(bin), _mm_cvttps_epi32(_mm_mul_ps(_mm_sub_ps(centre, low), scales)));
						for (int a = firstAxis; a < endAxis; ++a)
						{
							boxes[a][bin[a]].Add(entries[i]);
							++counts[a][bin[a]];
						}
					}
					float best = std::numeric_limits<float>::infinity();
					for (int a = firstAxis; a < endAxis; ++a)
					{
						if (!(scale[a] > 0.0f))
							continue;
						float after[Bins];
						std::uint32_t countAfter[Bins];
						Around box;
						std::uint32_t count = 0;
						for (int b = bins - 1; b > 0; --b)
						{
							box.Add(boxes[a][b]);
							count += counts[a][b];
							after[b] = count ? box.Area() : 0.0f;
							countAfter[b] = count;
						}
						box = {};
						count = 0;
						for (int b = 1; b < bins; ++b)
						{
							box.Add(boxes[a][b - 1]);
							count += counts[a][b - 1];
							if (!count || !countAfter[b])
								continue;
							const float area = box.Area(), cost = area * count + after[b] * countAfter[b];
							if (cost < best)
							{
								best = cost;
								axis = a;
								at = b;
								parts.first.count = count;
								parts.first.area = area;
								parts.second.area = after[b];
							}
						}
					}
				}
				if (axis < 0)
				{
					// all in one place, or too deep
					parts.first.count = part.count / 2;
					Around first, second;
					for (std::uint32_t i = 0; i < part.count; ++i)
						(i < parts.first.count ? first : second).Add(entries[i]);
					parts.first.area = first.Area();
					parts.second.area = second.Area();
				}
				else
				{
					alignas(16) float lows[4];
					_mm_store_ps(lows, low);
					auto middle = std::partition(entries, entries + part.count, [&](const Entry& entry) {
						return static_cast<int>((entry.low[axis] + entry.high[axis] - lows[axis]) * scale[axis]) < at;
					});
					parts.first.count = static_cast<std::uint32_t>(middle - entries);
				}
				parts.second.first = part.first + parts.first.count;
				parts.second.count = part.count - parts.first.count;
				return parts;
			}

			std::uint32_t MakeNode(const Part& part)
			{
				Part parts[4] = {part};
				int count = 1;
				while (count < 4)
				{
					int widest = -1;
					for (int k = 0; k < count; ++k)
					{
						if (parts[k].count < 2)
							continue;
						const bool must = parts[k].count > leafItems_;
						const bool than = widest >= 0 && parts[widest].count > leafItems_;
						if (widest < 0 || (must && !than) || (must == than && parts[k].area > parts[widest].area))
							widest = k;
					}
					if (widest < 0)
						break;
					auto [first, second] = Split(parts[widest]);
					for (int k = count++; k > widest + 1; --k)
						parts[k] = parts[k - 1];
					parts[widest] = first;
					parts[widest + 1] = second;
				}

				const auto number = static_cast<std::uint32_t>(nodes_.size());
				auto& node = nodes_.emplace_back();
				for (int k = 0; k < 4; ++k)
				{
					Around box;
					for (std::uint32_t i = 0; k < count && i < parts[k].count; ++i)
						box.Add(entries_[parts[k].first + i]);
					alignas(16) float low[4], high[4];
					_mm_store_ps(low, box.low);
					_mm_store_ps(high, box.high);
					for (int i = 0; i < 3; ++i)
					{
						node.low[i][k] = low[i];
						node.high[i][k] = high[i];
					}
					node.child[k] = k < count ? BoxTree::Leaf | (parts[k].count - 1) << BoxTree::FirstBits | parts[k].first : BoxTree::None;
				}
				for (int k = 0; k < count; ++k)
				{
					if (parts[k].count > leafItems_)
					{
						const auto child = MakeNode(parts[k]);
						nodes_[number].child[k] = child;
					}
				}
				return number;
			}

			std::vector<Entry>& entries_;
			std::uint32_t leafItems_;
			std::vector<BoxTree::Node>& nodes_;
		};

		// a little out from what's nearest to it in float
		Entry EntryOf(const Box& box, const Vector3d& origin, std::uint32_t item)
		{
			auto load = [&](const Vector3d& corner) {
				const __m128d from = _mm_set_pd(origin.y, origin.x);
				return _mm_movelh_ps(_mm_cvtpd_ps(_mm_sub_pd(_mm_set_pd(corner.y, corner.x), from)), _mm_cvtpd_ps(_mm_set_sd(corner.z - origin.z)));
			};
			const __m128 sign = _mm_set1_ps(-0.0f), low = load(box.low), high = load(box.high);
			auto loose = [&](__m128 v) { return _mm_add_ps(_mm_mul_ps(_mm_andnot_ps(sign, v), _mm_set1_ps(1.2e-7f)), _mm_set1_ps(1e-37f)); };
			Entry entry;
			_mm_store_ps(entry.low, _mm_sub_ps(low, loose(low)));
			_mm_store_ps(entry.high, _mm_add_ps(high, loose(high)));
			entry.item = item;
			return entry;
		}

		// what a search of random places inside its box looks at, for its size
		double CostOf(const BoxTree::Piece& piece)
		{
			const double area = piece.box.Area();
			if (!(area > 0.0))
				return 1.0;
			double sum = 0.0;
			for (const auto& node : piece.nodes)
			{
				for (int k = 0; k < 4 && node.child[k] != BoxTree::None; ++k)
				{
					const double x = double(node.high[0][k]) - node.low[0][k], y = double(node.high[1][k]) - node.low[1][k],
								 z = double(node.high[2][k]) - node.low[2][k];
					const std::uint32_t child = node.child[k];
					sum += (x * y + y * z + z * x) * (child & BoxTree::Leaf ? ((child & ~BoxTree::Leaf) >> BoxTree::FirstBits) + 1 : 1);
				}
			}
			return sum / area;
		}

		// ---- Cutting items into runs ----

		struct Key
		{
			std::uint64_t code;
			std::uint32_t item;

			bool operator<(const Key& other) const { return code < other.code || (code == other.code && item < other.item); }
		};

		constexpr int CellBits = 20;

		// a bit in every third place
		std::uint64_t Spread(std::uint64_t v)
		{
			v = (v | v << 32) & 0x1f00000000ffffull;
			v = (v | v << 16) & 0x1f0000ff0000ffull;
			v = (v | v << 8) & 0x100f00f00f00f00full;
			v = (v | v << 4) & 0x10c30c30c30c30c3ull;
			return (v | v << 2) & 0x1249249249249249ull;
		}

		int Exponent(double v)
		{
			return static_cast<int>(std::bit_cast<std::uint64_t>(v) >> 52 & 0x7ff);
		}

		// not filled with anything, which for millions takes as long as working them out
		struct Keys
		{
			std::unique_ptr<Key[]> all;
			std::size_t count;

			explicit Keys(std::size_t count) : all(std::make_unique_for_overwrite<Key[]>(count)), count(count) {}
		};

		// The same whatever the threads: the keys are all different
		void Sort(Keys& given, Threads threads)
		{
			const std::size_t run = 1 << 14, count = given.count;
			const Key* keys = given.all.get();
			if (count <= run)
			{
				std::sort(given.all.get(), given.all.get() + count);
				return;
			}
			// by the highest bits that differ, then each part by itself
			std::uint64_t all = 0, first = keys[0].code;
			std::vector<std::uint64_t> differ((count + run - 1) / run);
			ForEach(differ.size(), 1, threads, [&](std::size_t r) {
				for (std::size_t i = r * run; i < std::min(count, (r + 1) * run); ++i)
					differ[r] |= keys[i].code ^ first;
			});
			for (auto bits : differ)
				all |= bits;
			constexpr int DigitBits = 11;
			constexpr std::size_t Digits = std::size_t(1) << DigitBits;
			const int shift = std::max(0, std::bit_width(all) - DigitBits);
			auto digit = [&](const Key& key) { return static_cast<std::size_t>(key.code >> shift) & (Digits - 1); };
			const std::size_t wide = std::max<std::size_t>(run, count / 64 + 1), parts = (count + wide - 1) / wide;
			std::vector<std::array<std::uint32_t, Digits>> starts(parts);
			ForEach(parts, 1, threads, [&](std::size_t p) {
				starts[p].fill(0);
				for (std::size_t i = p * wide; i < std::min(count, (p + 1) * wide); ++i)
					++starts[p][digit(keys[i])];
			});
			std::vector<std::uint32_t> bounds(Digits + 1);
			std::uint32_t sum = 0;
			for (std::size_t d = 0; d < Digits; ++d)
			{
				bounds[d] = sum;
				for (auto& part : starts)
				{
					const auto here = part[d];
					part[d] = sum;
					sum += here;
				}
			}
			bounds[Digits] = sum;
			Keys result(count);
			Key* sorted = result.all.get();
			ForEach(parts, 1, threads, [&](std::size_t p) {
				for (std::size_t i = p * wide; i < std::min(count, (p + 1) * wide); ++i)
					sorted[starts[p][digit(keys[i])]++] = keys[i];
			});
			ForEach(Digits, 1, threads, [&](std::size_t d) {
				const std::size_t size = bounds[d + 1] - bounds[d];
				if (size <= run || size == count)
					std::sort(sorted + bounds[d], sorted + bounds[d + 1]);
			});
			// lots in one place: that part the same way again
			for (std::size_t d = 0; d < Digits; ++d)
			{
				const std::size_t size = bounds[d + 1] - bounds[d];
				if (size <= run || size == count)
					continue;
				Keys part(size);
				std::copy(sorted + bounds[d], sorted + bounds[d + 1], part.all.get());
				Sort(part, threads);
				std::copy(part.all.get(), part.all.get() + size, sorted + bounds[d]);
			}
			given = std::move(result);
		}

		class Grouper
		{
		public:
			Grouper(const BoxTree::BoxOf& boxOf, Threads threads, std::vector<std::uint32_t>& ends) : boxOf_(boxOf), threads_(threads), ends_(ends) {}

			// base is where the items are among all of them
			void Group(std::span<std::uint32_t> items, const Box& around, std::uint32_t base, int again)
			{
				constexpr std::size_t Run = 4096;
				const auto size = around.Size();
				const double extent = std::max({size.x, size.y, size.z});
				if (items.size() <= BoxTree::PieceItems || !(extent > 0.0) || again > 3)
				{
					// in one place, any order does
					std::ranges::sort(items);
					for (std::size_t i = 0; i < items.size();)
					{
						i = std::min(items.size(), i + BoxTree::PieceItems);
						ends_.push_back(base + static_cast<std::uint32_t>(i));
					}
					return;
				}

				Keys made(items.size());
				Key* keys = made.all.get();
				const double cells = ((1 << CellBits) - 1) / extent;
				ForEach(items.size(), Run, threads_, [&](std::size_t i) {
					const auto box = boxOf_(items[i]);
					const auto from = (box.Centre() - around.low) * cells;
					auto cell = [](double v) { return Spread(static_cast<std::uint64_t>(std::clamp(v, 0.0, double((1 << CellBits) - 1)))); };
					const auto wide = box.Size();
					// big ones apart from small ones, each 16 times the next
					const int level = std::clamp((Exponent(extent) - Exponent(std::max({wide.x, wide.y, wide.z}))) / 4, 0, 15);
					keys[i] = {std::uint64_t(level) << 60 | cell(from.x) << 2 | cell(from.y) << 1 | cell(from.z), items[i]};
				});
				Sort(made, threads_);
				keys = made.all.get();
				ForEach(items.size(), Run, threads_, [&](std::size_t i) { items[i] = keys[i].item; });
				Cut(keys, 0, items.size(), items, base, again);
			}

		private:
			void Cut(const Key* keys, std::size_t first, std::size_t last, std::span<std::uint32_t> items, std::uint32_t base, int again)
			{
				if (last - first <= BoxTree::PieceItems)
				{
					ends_.push_back(base + static_cast<std::uint32_t>(last));
					return;
				}
				const auto differ = keys[first].code ^ keys[last - 1].code;
				if (!differ)
				{
					// too close together for these cells
					const auto close = items.subspan(first, last - first);
					Box centres;
					for (auto item : close)
						centres.Add(boxOf_(item).Centre());
					Group(close, centres, base + static_cast<std::uint32_t>(first), again + 1);
					return;
				}
				const auto bit = std::bit_floor(differ);
				auto middle = std::partition_point(keys + first, keys + last, [&](const Key& key) { return !(key.code & bit); });
				const auto at = static_cast<std::size_t>(middle - keys);
				Cut(keys, first, at, items, base, again);
				Cut(keys, at, last, items, base, again);
			}

			const BoxTree::BoxOf& boxOf_;
			Threads threads_;
			std::vector<std::uint32_t>& ends_;
		};
	}

	std::vector<std::uint32_t> BoxTree::Group(std::vector<std::uint32_t>& items, const Box& around, const BoxOf& boxOf, Threads threads)
	{
		std::vector<std::uint32_t> ends;
		if (!items.empty())
			Grouper(boxOf, threads, ends).Group(items, around, 0, 0);
		return ends;
	}

	BoxTree::PiecePtr BoxTree::Make(std::span<const std::uint32_t> items, std::span<const Box> boxes)
	{
		assert(!items.empty() && items.size() <= PieceItems && items.size() == boxes.size());
		auto piece = std::make_shared<Piece>();
		thread_local std::vector<Entry> entries;
		thread_local std::vector<Node> nodes;
		entries.clear();
		for (const auto& box : boxes)
			piece->box.Add(box);
		piece->origin = piece->box.Centre();
		for (std::size_t i = 0; i < items.size(); ++i)
			entries.push_back(EntryOf(boxes[i], piece->origin, items[i]));
		Maker(entries, LeafItems, nodes).Make();
		piece->nodes.assign(nodes.begin(), nodes.end());
		piece->items.reserve(items.size());
		for (const auto& entry : entries)
			piece->items.push_back(entry.item);
		piece->cost = piece->made = CostOf(*piece);
		return piece;
	}

	BoxTree::PiecePtr BoxTree::Refit(const Piece& old, std::span<const Box> boxes)
	{
		auto piece = std::make_shared<Piece>(old);
		piece->box = {};
		for (const auto& box : boxes)
			piece->box.Add(box);
		piece->origin = piece->box.Centre();
		// children come after their parents
		for (auto n = piece->nodes.size(); n-- > 0;)
		{
			auto& node = piece->nodes[n];
			for (int k = 0; k < 4 && node.child[k] != None; ++k)
			{
				Around box;
				if (node.child[k] & Leaf)
				{
					const std::uint32_t first = node.child[k] & ((1u << FirstBits) - 1), count = ((node.child[k] & ~Leaf) >> FirstBits) + 1;
					for (std::uint32_t i = first; i < first + count; ++i)
						box.Add(EntryOf(boxes[i], piece->origin, 0));
				}
				else
				{
					const auto& child = piece->nodes[node.child[k]];
					for (int c = 0; c < 4 && child.child[c] != None; ++c)
					{
						box.low = _mm_min_ps(_mm_setr_ps(child.low[0][c], child.low[1][c], child.low[2][c], 0.0f), box.low);
						box.high = _mm_max_ps(_mm_setr_ps(child.high[0][c], child.high[1][c], child.high[2][c], 0.0f), box.high);
					}
				}
				alignas(16) float low[4], high[4];
				_mm_store_ps(low, box.low);
				_mm_store_ps(high, box.high);
				for (int i = 0; i < 3; ++i)
				{
					node.low[i][k] = low[i];
					node.high[i][k] = high[i];
				}
			}
		}
		piece->cost = CostOf(*piece);
		if (piece->cost > 2.0 * piece->made)
			return Make(piece->items, boxes);
		return piece;
	}

	void BoxTree::Build(std::vector<std::uint32_t> items, const Box& around, const BoxOf& boxOf, Threads threads)
	{
		const auto ends = Group(items, around, boxOf, threads);
		std::vector<PiecePtr> pieces(ends.size());
		ForEach(ends.size(), 4, threads, [&](std::size_t p) {
			const std::uint32_t first = p ? ends[p - 1] : 0;
			Box boxes[PieceItems];
			for (std::uint32_t i = first; i < ends[p]; ++i)
				boxes[i - first] = boxOf(items[i]);
			pieces[p] = Make(std::span(items).subspan(first, ends[p] - first), std::span(boxes, ends[p] - first));
		});
		SetPieces(std::move(pieces));
		madeSpread_ = spread_;
	}

	void BoxTree::SetPieces(std::vector<PiecePtr> pieces)
	{
		pieces_ = std::move(pieces);
		top_.clear();
		bounds_ = {};
		if (!pieces_.empty())
		{
			for (const auto& piece : pieces_)
				bounds_.Add(piece->box);
			std::vector<Entry> entries;
			std::vector<Node> nodes;
			entries.reserve(pieces_.size());
			for (std::size_t p = 0; p < pieces_.size(); ++p)
				entries.push_back(EntryOf(pieces_[p]->box, bounds_.Centre(), static_cast<std::uint32_t>(p)));
			Maker(entries, 1, nodes).Make();
			// a piece each leaf, by its number
			for (const auto& node : nodes)
			{
				auto& top = top_.emplace_back();
				for (int k = 0; k < 4; ++k)
				{
					const auto child = node.child[k];
					top.child[k] = child != None && child & Leaf ? Leaf | entries[child & ((1u << FirstBits) - 1)].item : child;
				}
			}
		}
		MeasureTop();
		topMade_ = topCost_;
	}

	void BoxTree::MeasureTop()
	{
		double cost = 0.0;
		for (auto n = top_.size(); n-- > 0;)
		{
			auto& node = top_[n];
			for (int k = 0; k < 4; ++k)
			{
				Box box;
				if (node.child[k] != None && node.child[k] & Leaf)
					box = pieces_[node.child[k] & ~Leaf]->box;
				else if (node.child[k] != None)
				{
					const auto& child = top_[node.child[k]];
					for (int c = 0; c < 4 && child.child[c] != None; ++c)
						box.Add(Box{{child.low[0][c], child.low[1][c], child.low[2][c]}, {child.high[0][c], child.high[1][c], child.high[2][c]}});
				}
				cost += box.Empty() ? 0.0 : box.Area();
				for (int i = 0; i < 3; ++i)
				{
					node.low[i][k] = box.low[i];
					node.high[i][k] = box.high[i];
				}
			}
		}
		bounds_ = {};
		double sum = 0.0;
		for (const auto& piece : pieces_)
		{
			bounds_.Add(piece->box);
			sum += piece->box.Area();
		}
		const double area = pieces_.empty() ? 0.0 : bounds_.Area();
		spread_ = area > 0.0 ? sum / area : 0.0;
		topCost_ = area > 0.0 ? cost / area : 0.0;
	}

	void BoxTree::ChangePieces(std::span<const std::uint32_t> which, std::span<const PiecePtr> pieces)
	{
		for (std::size_t i = 0; i < which.size(); ++i)
			pieces_[which[i]] = pieces[i];
		MeasureTop();
		if (topCost_ > 1.5 * topMade_)
			SetPieces(std::move(pieces_));
	}

	std::vector<BoxTree::Cut> BoxTree::CutBy(const Region& region) const
	{
		std::vector<Cut> cuts;
		if (top_.empty() || region.Bounds().Empty())
			return cuts;
		const auto& planes = region.Planes();
		struct
		{
			std::uint32_t child;
			std::uint64_t planes;
		} stack[StackSize];
		std::size_t waiting = 0;
		const std::size_t count = std::min<std::size_t>(planes.size(), 64);
		stack[waiting++] = {0, count == 64 ? ~std::uint64_t(0) : (std::uint64_t(1) << count) - 1};
		while (waiting)
		{
			auto [number, cutting] = stack[--waiting];
			if (number & Leaf)
			{
				cuts.push_back({number & ~Leaf, cutting});
				continue;
			}
			const auto& node = top_[number];
			for (int k = 0; k < 4 && node.child[k] != None; ++k)
			{
				const Box box{{node.low[0][k], node.low[1][k], node.low[2][k]}, {node.high[0][k], node.high[1][k], node.high[2][k]}};
				if (!region.Bounds().Touches(box))
					continue;
				auto still = cutting;
				bool out = false;
				for (auto bits = cutting; bits && !out; bits &= bits - 1)
				{
					const int p = std::countr_zero(bits);
					const auto& n = planes[p].normal;
					const Vector3d nearest{n.x > 0.0 ? box.high.x : box.low.x, n.y > 0.0 ? box.high.y : box.low.y, n.z > 0.0 ? box.high.z : box.low.z};
					const Vector3d farthest{n.x > 0.0 ? box.low.x : box.high.x, n.y > 0.0 ? box.low.y : box.high.y, n.z > 0.0 ? box.low.z : box.high.z};
					const double loose = 1e-14 * (math::Length(box.low) + math::Length(box.high) + std::abs(planes[p].distance));
					out = planes[p].Above(nearest) < -loose;
					if (planes[p].Above(farthest) >= loose)
						still &= ~(std::uint64_t(1) << p);
				}
				if (!out)
					stack[waiting++] = {node.child[k], still};
			}
		}
		std::ranges::sort(cuts, {}, &Cut::piece);
		return cuts;
	}
}

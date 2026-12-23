#include "editor/terrain_brush.h"

#include "editor/runs.h"
#include "gmxmaplib.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>
#include <set>

namespace gmx::editor
{
	using hammermesh::ChannelHeight;
	using hammermesh::ChannelHoles;
	using hammermesh::ChannelMaterial;
	using math::Vector3d;

	namespace
	{
		/// Rows, past which a brush is on every core
		constexpr int ManyRows = 256;

		Threads For(int rows) { return rows > ManyRows ? Threads::All : Threads::One; }

		/// Each value the middle of those round it, by points each way
		void Blur(std::vector<float>& values, const PointRect& rect, int by)
		{
			const int width = rect.Width(), height = rect.Height();
			auto line = [by](const float* from, float* to, int count, std::ptrdiff_t stride) {
				const auto at = [&](int i) { return static_cast<double>(from[std::clamp(i, 0, count - 1) * stride]); };
				double sum = 0.0;
				for (int i = -by; i <= by; ++i)
					sum += at(i);
				const double part = 1.0 / (2 * by + 1);
				for (int i = 0; i < count; ++i)
				{
					to[i * stride] = static_cast<float>(sum * part);
					sum += at(i + by + 1) - at(i - by);
				}
			};
			std::vector<float> other(values.size());
			// twice is near enough to a bell
			for (int pass = 0; pass < 2; ++pass)
			{
				ForEach(static_cast<std::size_t>(height), 32, For(height), [&](std::size_t y) { line(values.data() + y * static_cast<std::size_t>(width), other.data() + y * static_cast<std::size_t>(width), width, 1); });
				ForEach(static_cast<std::size_t>(width), 32, For(width), [&](std::size_t x) { line(other.data() + x, values.data() + x, height, width); });
			}
		}

		struct Dice
		{
			std::uint32_t state;

			double Roll()
			{
				state ^= state << 13;
				state ^= state >> 17;
				state ^= state << 5;
				return state * (1.0 / 4294967296.0);
			}
		};

		/// Drops of water run down, take ground where they're fast and leave it where they slow down. heights are in steps
		/// between points, mask is how much of it there is at each
		void Erode(std::vector<float>& heights, const std::vector<float>& mask, const PointRect& rect, int drops, float strength, Dice dice)
		{
			constexpr int Life = 48;
			constexpr double Inertia = 0.15, Capacity = 5.0, LeastSlope = 0.01, Takes = 0.35, Leaves = 0.3, Dries = 0.03, Gravity = 4.0;
			constexpr int Wide = 2;
			const int width = rect.Width(), height = rect.Height();
			struct Near
			{
				int x, y;
				float part;
			};
			static const auto around = [] {
				std::vector<Near> made;
				float sum = 0.0f;
				for (int y = -Wide; y <= Wide; ++y)
				{
					for (int x = -Wide; x <= Wide; ++x)
					{
						const auto part = static_cast<float>(std::max(Wide + 0.5 - std::hypot(x, y), 0.0));
						if (part > 0.0f)
							made.push_back({x, y, part});
						sum += part;
					}
				}
				for (auto& each : made)
					each.part /= sum;
				return made;
			}();
			auto at = [&](int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x); };
			if (width < 2 * Wide + 3 || height < 2 * Wide + 3)
				return;
			for (int drop = 0; drop < drops; ++drop)
			{
				double x = Wide + dice.Roll() * (width - 2 * Wide - 2), y = Wide + dice.Roll() * (height - 2 * Wide - 2);
				if (dice.Roll() > mask[at(static_cast<int>(x), static_cast<int>(y))])
					continue;
				double alongX = 0.0, alongY = 0.0, speed = 1.0, water = 1.0, carries = 0.0;
				for (int step = 0; step < Life; ++step)
				{
					const int ix = static_cast<int>(x), iy = static_cast<int>(y);
					const double u = x - ix, v = y - iy;
					const auto here = at(ix, iy);
					const double a = heights[here], b = heights[here + 1], c = heights[here + static_cast<std::size_t>(width)], d = heights[here + static_cast<std::size_t>(width) + 1];
					const double downX = (a - b) * (1.0 - v) + (c - d) * v, downY = (a - c) * (1.0 - u) + (b - d) * u;
					alongX = alongX * Inertia + downX * (1.0 - Inertia);
					alongY = alongY * Inertia + downY * (1.0 - Inertia);
					const double length = std::hypot(alongX, alongY);
					if (length < 1.0e-9)
						break;
					alongX /= length;
					alongY /= length;
					const double nextX = x + alongX, nextY = y + alongY;
					if (nextX < Wide || nextY < Wide || nextX >= width - Wide - 1 || nextY >= height - Wide - 1)
						break;
					const double level = std::lerp(std::lerp(a, b, u), std::lerp(c, d, u), v);
					const int jx = static_cast<int>(nextX), jy = static_cast<int>(nextY);
					const auto there = at(jx, jy);
					const double nu = nextX - jx, nv = nextY - jy;
					const double next = std::lerp(std::lerp<double>(heights[there], heights[there + 1], nu),
						std::lerp<double>(heights[there + static_cast<std::size_t>(width)], heights[there + static_cast<std::size_t>(width) + 1], nu), nv);
					const double rises = next - level;
					const double holds = std::max(-rises, LeastSlope) * speed * water * Capacity;
					if (rises > 0.0 || carries > holds)
					{
						const double drops_ = rises > 0.0 ? std::min(rises, carries) : (carries - holds) * Leaves;
						carries -= drops_;
						const std::pair<std::size_t, double> corners[] = {{here, (1.0 - u) * (1.0 - v)}, {here + 1, u * (1.0 - v)}, {here + static_cast<std::size_t>(width), (1.0 - u) * v},
							{here + static_cast<std::size_t>(width) + 1, u * v}};
						for (const auto& [corner, part] : corners)
							heights[corner] += static_cast<float>(drops_ * part) * std::min(mask[corner] * 2.0f, 1.0f);
					}
					else
					{
						const double takes = std::min((holds - carries) * Takes * strength, -rises);
						for (const auto& near : around)
						{
							const auto corner = at(ix + near.x, iy + near.y);
							const double part = takes * near.part * mask[corner];
							heights[corner] -= static_cast<float>(part);
							carries += part;
						}
					}
					speed = std::sqrt(std::max(speed * speed - rises * Gravity, 0.0));
					water *= 1.0 - Dries;
					x = nextX;
					y = nextY;
				}
			}
		}
	}

	struct GroundStroke::Work
	{
		PointRect rect;
		/// As it's shown
		GroundPatch shown;
		/// What it had that its layers don't give, as when another program put them together
		bool off = false;
		GroundPatch more;
		/// The layer's own, by channel, once they're needed, and as they were at the start
		std::map<std::uint16_t, std::vector<float>> layer;
		std::map<std::uint16_t, std::vector<float>> start;
		/// How much a material was painted here in this stroke
		std::vector<float> mask;
		/// Where the layer changed
		PointRect dirty;
		/// Where it has to be put together again
		PointRect again;
		std::set<std::uint16_t> written;
		/// Since the last Now, and at all
		bool changed = false;
		bool touched = false;

		std::vector<float>& Layer(const TileIndex& before, std::uint16_t channel)
		{
			auto [place, fresh] = layer.try_emplace(channel);
			if (fresh)
			{
				before.Read(channel, rect, place->second);
				start[channel] = place->second;
			}
			written.insert(channel);
			return place->second;
		}
	};

	class GroundStroke::Values final : public LayerValues
	{
	public:
		explicit Values(const GroundStroke& stroke) : stroke_(stroke) {}

		bool Has(std::uint16_t channel) const override { return stroke_.before_.Has(channel) || channels.contains(channel); }
		bool Read(std::uint16_t channel, const PointRect& rect, std::vector<float>& out) const override
		{
			bool any = stroke_.before_.Read(channel, rect, out);
			EachRow(stroke_.grid_, rect, [&](std::uint32_t tile, std::size_t from, std::size_t to, std::size_t count) {
				const auto* work = stroke_.work_[tile].get();
				if (!work)
					return;
				const auto found = work->layer.find(channel);
				if (found == work->layer.end())
					return;
				any = true;
				std::copy_n(found->second.begin() + static_cast<std::ptrdiff_t>(from), count, out.begin() + static_cast<std::ptrdiff_t>(to));
			});
			return any;
		}

		/// Written in any tile
		std::set<std::uint16_t> channels;

	private:
		const GroundStroke& stroke_;
	};

	GroundStroke::GroundStroke(HeightmapPtr heightmap, const GroundSize& size, int slots, std::size_t layer, const GroundBrush& brush)
		: was_(std::move(heightmap)), grid_(was_->grid), size_(size), slots_(static_cast<std::size_t>(std::max(slots, 1))), layer_(layer), brush_(brush), radius_(brush.radius), strength_(brush.strength), before_(grid_, was_->layers[layer].tiles),
		  stackBefore_(*was_, size, slots), stack_(*was_, size, slots), values_(std::make_unique<Values>(*this)), now_(was_)
	{
		stack_.Use(layer_, *values_);
		const auto settings = GroundLayer::Of(was_->layers[layer_].settings);
		shows_ = settings.affects & GroundLayer::Heights ? settings.strength : 0.0;
		work_.resize(static_cast<std::size_t>(hammermesh::TilesAcross(grid_.pointsX, grid_.tilePoints)) * hammermesh::TilesAcross(grid_.pointsY, grid_.tilePoints));
	}

	GroundStroke::~GroundStroke() = default;

	void GroundStroke::Ready(const PointRect& rect)
	{
		std::vector<std::uint32_t> fresh;
		for (const auto tile : TilesOn(grid_, rect))
		{
			if (!work_[tile])
				fresh.push_back(tile);
		}
		if (fresh.empty())
			return;
		const TileIndex shown(grid_, was_->result);
		ForEach(fresh.size(), 1, fresh.size() > 1 ? Threads::All : Threads::One, [&](std::size_t i) {
			auto work = std::make_unique<Work>();
			work->rect = work->shown.rect = PointsOfTile(grid_, fresh[i]);
			shown.Read(ChannelHeight, work->rect, work->shown.heights);
			if (!shown.Read(ChannelHoles, work->rect, work->shown.holes))
				work->shown.holes.clear();
			work->shown.amounts.resize(slots_);
			for (std::size_t slot = 1; slot < slots_; ++slot)
			{
				if (!shown.Read(static_cast<std::uint16_t>(ChannelMaterial + slot), work->rect, work->shown.amounts[slot]))
					work->shown.amounts[slot].clear();
			}
			const auto made = stackBefore_.Patch(work->rect);
			auto& more = work->more;
			more.amounts.resize(slots_);
			auto beside = [&](const std::vector<float>& had, const std::vector<float>& gives, float near, std::vector<float>& to) {
				if (had.empty() && gives.empty())
					return;
				bool same = true;
				to.resize(work->rect.Size());
				for (std::size_t p = 0; p < to.size(); ++p)
				{
					to[p] = (had.empty() ? 0.0f : had[p]) - (gives.empty() ? 0.0f : gives[p]);
					same = same && std::abs(to[p]) <= near;
				}
				if (same)
					to.clear();
				work->off = work->off || !same;
			};
			const auto* heights = shown.Find(ChannelHeight, fresh[i]);
			beside(work->shown.heights, made.heights, heights ? heights->step * 0.51f + 1.0e-6f : 1.0e-6f, more.heights);
			beside(work->shown.holes, made.holes, 1.0f / 500.0f, more.holes);
			for (std::size_t slot = 1; slot < slots_; ++slot)
				beside(work->shown.amounts[slot], made.amounts[slot], 1.0f / 500.0f, more.amounts[slot]);
			work_[fresh[i]] = std::move(work);
		});
		ready_.insert(ready_.end(), fresh.begin(), fresh.end());
	}

	void GroundStroke::Dirty(const PointRect& rect)
	{
		for (const auto tile : TilesOn(grid_, rect))
			At(tile).dirty.Add(rect.Within(At(tile).rect));
	}

	void GroundStroke::Refresh()
	{
		std::vector<PointRect> rects;
		for (const auto tile : ready_)
		{
			if (auto& dirty = At(tile).dirty; !dirty.Empty())
				rects.push_back(dirty.Grown(stack_.Reach()).Within(PointsOf(grid_)));
			At(tile).dirty = {};
			values_->channels.insert(At(tile).written.begin(), At(tile).written.end());
		}
		for (const auto& rect : rects)
			Ready(rect);
		for (const auto& rect : rects)
		{
			for (const auto tile : TilesOn(grid_, rect))
				At(tile).again.Add(rect.Within(At(tile).rect));
		}
		std::vector<Work*> again;
		for (const auto tile : ready_)
		{
			if (!At(tile).again.Empty())
				again.push_back(&At(tile));
		}
		ForEach(again.size(), 1, again.size() > 1 ? Threads::All : Threads::One, [&](std::size_t i) {
			auto& work = *again[i];
			const auto patch = stack_.Patch(work.again);
			auto put = [&](const std::vector<float>& from, const std::vector<float>& more, bool part, std::vector<float>& to) {
				if (from.empty() && to.empty())
					return;
				if (to.empty())
					to.assign(work.rect.Size(), 0.0f);
				for (int y = patch.rect.y; y < patch.rect.endY; ++y)
				{
					for (int x = patch.rect.x; x < patch.rect.endX; ++x)
					{
						const auto at = work.rect.At(x, y);
						const float value = (from.empty() ? 0.0f : from[patch.rect.At(x, y)]) + (more.empty() ? 0.0f : more[at]);
						to[at] = part ? std::clamp(value, 0.0f, 1.0f) : value;
					}
				}
			};
			put(patch.heights, work.more.heights, false, work.shown.heights);
			put(patch.holes, work.more.holes, true, work.shown.holes);
			for (std::size_t slot = 1; slot < slots_; ++slot)
				put(patch.amounts[slot], work.more.amounts[slot], true, work.shown.amounts[slot]);
			work.again = {};
			work.changed = work.touched = true;
		});
	}

	int GroundChunkCells(const GroundSize& size)
	{
		return static_cast<int>(gmxmap::ChunkCellsFor(std::max(size.stepX, size.stepY), gmxmap::DefaultTileSize));
	}

	void GroundStroke::KeepToFew()
	{
		// where the brush was, before that's forgotten
		std::set<std::pair<int, int>> chunks;
		const int cells = GroundChunkCells(size_);
		for (const auto tile : ready_)
		{
			const auto& dirty = At(tile).dirty;
			if (dirty.Empty())
				continue;
			for (int y = std::max(dirty.y - 1, 0) / cells; y * cells < dirty.endY; ++y)
			{
				for (int x = std::max(dirty.x - 1, 0) / cells; x * cells < dirty.endX; ++x)
					chunks.emplace(x, y);
			}
		}
		Refresh();
		if (slots_ <= MostChunkMaterials)
			return;
		for (const auto& [cx, cy] : chunks)
		{
			const auto rect = PointRect{cx * cells, cy * cells, (cx + 1) * cells + 1, (cy + 1) * cells + 1}.Within(PointsOf(grid_));
			if (rect.Empty())
				continue;
			Ready(rect);
			std::vector<std::vector<float>> amounts(slots_);
			std::vector<double> totals(slots_);
			std::vector<float> first(rect.Size(), 1.0f);
			for (std::size_t slot = 1; slot < slots_; ++slot)
			{
				auto& of = amounts[slot];
				of.assign(rect.Size(), 0.0f);
				EachRow(grid_, rect, [&](std::uint32_t tile, std::size_t from, std::size_t to, std::size_t count) {
					const auto& shown = At(tile).shown.amounts[slot];
					if (!shown.empty())
						std::copy_n(shown.begin() + static_cast<std::ptrdiff_t>(from), count, of.begin() + static_cast<std::ptrdiff_t>(to));
				});
				for (std::size_t p = 0; p < of.size(); ++p)
				{
					first[p] -= of[p];
					totals[slot] += of[p] >= 1.0f / 512.0f ? of[p] : 0.0f;
				}
			}
			for (auto& value : first)
			{
				value = value >= 1.0f / 512.0f ? value : 0.0f;
				totals[0] += value;
			}
			amounts[0] = std::move(first);
			std::vector<std::size_t> used;
			for (std::size_t slot = 0; slot < slots_; ++slot)
			{
				if (totals[slot] > 0.0)
					used.push_back(slot);
			}
			if (used.size() <= MostChunkMaterials)
				continue;
			// the most of them stay, and what's being painted
			std::ranges::stable_sort(used, [&](std::size_t a, std::size_t b) {
				const auto painted = static_cast<std::size_t>(brush_.slot);
				return a != b && b != painted && (a == painted || totals[a] > totals[b]);
			});
			std::vector<std::uint8_t> stays(slots_);
			for (std::size_t i = 0; i < MostChunkMaterials; ++i)
				stays[used[i]] = 1;
			PointRect moved;
			std::vector<float> keep(slots_);
			for (int y = rect.y; y < rect.endY; ++y)
			{
				for (int x = rect.x; x < rect.endX; ++x)
				{
					const auto at = rect.At(x, y);
					float goes = 0.0f, kept = 0.0f;
					for (std::size_t slot = 0; slot < slots_; ++slot)
					{
						const float value = amounts[slot][at];
						keep[slot] = stays[slot] ? value : 0.0f;
						(stays[slot] ? kept : goes) += value;
					}
					if (goes <= 0.0f)
						continue;
					if (kept <= 0.0f)
						keep[used.front()] = kept = 1.0f;
					const auto tile = static_cast<std::uint32_t>(y) / grid_.tilePoints * hammermesh::TilesAcross(grid_.pointsX, grid_.tilePoints) + static_cast<std::uint32_t>(x) / grid_.tilePoints;
					auto& work = At(tile);
					for (std::size_t slot = 0; slot < slots_; ++slot)
					{
						const auto channel = static_cast<std::uint16_t>(ChannelMaterial + slot);
						if (keep[slot] > 0.0f || work.layer.contains(channel) || before_.Find(channel, tile))
							work.Layer(before_, channel)[work.rect.At(x, y)] = keep[slot] / kept;
					}
					moved.Add({x, y, x + 1, y + 1});
				}
			}
			if (!moved.Empty())
				Dirty(moved);
		}
		Refresh();
	}

	PointRect GroundStroke::Round(double x, double y, double radius) const
	{
		const double u = (x + size_.sizeX * 0.5) / size_.stepX, v = (y + size_.sizeY * 0.5) / size_.stepY, across = radius / size_.stepX, down = radius / size_.stepY;
		auto whole = [](double at) { return static_cast<int>(std::clamp(at, -1.0e6, 1.0e6)); };
		return PointRect{whole(std::ceil(u - across)), whole(std::ceil(v - down)), whole(std::floor(u + across)) + 1, whole(std::floor(v + down)) + 1}.Within(PointsOf(grid_));
	}

	double GroundStroke::From(double x, double y, int px, int py) const
	{
		return std::hypot(px * size_.stepX - size_.sizeX * 0.5 - x, py * size_.stepY - size_.sizeY * 0.5 - y) / brush_.radius;
	}

	void GroundStroke::Gather(const PointRect& rect, std::vector<float>& out)
	{
		out.resize(rect.Size());
		EachRow(grid_, rect, [&](std::uint32_t tile, std::size_t from, std::size_t to, std::size_t count) {
			std::copy_n(At(tile).shown.heights.begin() + static_cast<std::ptrdiff_t>(from), count, out.begin() + static_cast<std::ptrdiff_t>(to));
		});
	}

	void GroundStroke::Scatter(const PointRect& rect, const std::vector<float>& from)
	{
		const auto part = static_cast<float>(1.0 / shows_);
		EachRow(grid_, rect, [&](std::uint32_t tile, std::size_t to, std::size_t at, std::size_t count) {
			auto& work = At(tile);
			auto& layer = work.Layer(before_, ChannelHeight);
			for (std::size_t i = 0; i < count; ++i)
			{
				auto& height = work.shown.heights[to + i];
				layer[to + i] += (from[at + i] - height) * part;
				height = from[at + i];
			}
		});
		Dirty(rect);
	}

	void GroundStroke::To(double x, double y, double size, double strength)
	{
		const double apart = std::max(radius_ * size * 0.2, std::min(size_.stepX, size_.stepY) * 0.5);
		auto dab = [&](double part) {
			brush_.radius = std::max(radius_ * std::lerp(sizeAt_, size, part), 1.0e-3);
			brush_.strength = strength_ * std::lerp(strengthAt_, strength, part);
			Dab(std::lerp(x_, x, part), std::lerp(y_, y, part));
		};
		if (!started_)
		{
			started_ = true;
			x_ = x;
			y_ = y;
			left_ = apart;
			dab(1.0);
			sizeAt_ = size;
			strengthAt_ = strength;
			return;
		}
		const double long_ = std::hypot(x - x_, y - y_);
		if (long_ <= 0.0)
			return;
		double at = left_;
		for (; at <= long_; at += apart)
			dab(at / long_);
		left_ = at - long_;
		x_ = x;
		y_ = y;
		sizeAt_ = size;
		strengthAt_ = strength;
	}

	void GroundStroke::Dab(double x, double y)
	{
		const auto dab = dabs_++;
		const auto rect = Round(x, y, brush_.radius);
		if (brush_.tool == GroundTool::Holes && !brush_.smooths)
			return DabHoles(x, y);
		if (brush_.tool == GroundTool::Paint)
			return brush_.smooths ? SmoothMaterial(x, y) : DabMaterial(x, y);
		if (rect.Empty() || shows_ <= 0.0)
			return;
		const double step = std::sqrt(size_.stepX * size_.stepY);
		const bool smooths = brush_.smooths || brush_.tool == GroundTool::Smooth;
		const int wide = std::clamp(static_cast<int>(std::lround(brush_.radius * 0.12 / step)), 1, 24);
		const auto around = rect.Grown(smooths ? 2 * wide : 3).Within(PointsOf(grid_));
		Ready(around);
		std::vector<float> heights;
		Gather(around, heights);
		if (!dab && brush_.tool == GroundTool::Flatten)
		{
			double sum = 0.0, parts = 0.0;
			for (int py = rect.y; py < rect.endY; ++py)
			{
				for (int px = rect.x; px < rect.endX; ++px)
				{
					const double part = std::max(0.25 - From(x, y, px, py), 0.0) + 1.0e-9;
					sum += heights[around.At(px, py)] * part;
					parts += part;
				}
			}
			level_ = sum / parts;
		}
		std::vector<float> beside;
		if (smooths)
		{
			beside = heights;
			Blur(beside, around, wide);
		}
		std::vector<float> mask;
		const bool erodes = brush_.tool == GroundTool::Erode && !smooths;
		if (erodes)
			mask.assign(around.Size(), 0.0f);
		// a flat middle, but a round edge
		const bool flat = brush_.tool == GroundTool::Flatten && !smooths;
		ForEach(static_cast<std::size_t>(rect.Height()), 16, For(rect.Height()), [&](std::size_t row) {
			const int py = rect.y + static_cast<int>(row);
			for (int px = rect.x; px < rect.endX; ++px)
			{
				const double from = From(x, y, px, py);
				const double part = FalloffAt(brush_.falloff, 1.0 - (flat ? (from - 0.4) / 0.6 : from));
				if (part <= 0.0)
					continue;
				const auto at = around.At(px, py);
				auto& height = heights[at];
				if (smooths)
				{
					const double by = (beside[at] - height) * part * brush_.strength;
					height += static_cast<float>(brush_.turned && !brush_.smooths ? -by * 0.5 : by);
				}
				else if (flat)
					height += static_cast<float>((level_ - height) * part * brush_.strength * (brush_.turned ? -0.1 : 0.6));
				else if (erodes)
					mask[at] = static_cast<float>(part);
				else
					height += static_cast<float>(brush_.radius * 0.08 * brush_.strength * part * (brush_.turned ? -1.0 : 1.0));
			}
		});
		if (erodes && brush_.turned)
		{
			// what's worn away comes back up to the ground round it
			beside = heights;
			Blur(beside, around, std::min(wide, 3));
			for (std::size_t i = 0; i < heights.size(); ++i)
				heights[i] += static_cast<float>(std::max(beside[i] - heights[i], 0.0f) * mask[i] * brush_.strength);
		}
		else if (erodes)
		{
			const auto down = static_cast<float>(1.0 / step), up = static_cast<float>(step);
			for (auto& height : heights)
				height *= down;
			const int drops = static_cast<int>(std::clamp(static_cast<double>(rect.Size()) * (0.05 + 0.2 * brush_.strength), 4.0, 8000.0));
			Erode(heights, mask, around, drops, static_cast<float>(0.3 + 0.7 * brush_.strength), {dab * 2654435761u + 97u});
			std::vector<float> was;
			Gather(around, was);
			for (std::size_t i = 0; i < heights.size(); ++i)
				heights[i] = mask[i] > 0.0f ? heights[i] * up : was[i];
			Scatter(around, heights);
			return;
		}
		if (around == rect)
			return Scatter(rect, heights);
		std::vector<float> inside(rect.Size());
		for (int py = rect.y; py < rect.endY; ++py)
			std::copy_n(heights.begin() + static_cast<std::ptrdiff_t>(around.At(rect.x, py)), rect.Width(), inside.begin() + static_cast<std::ptrdiff_t>(rect.At(rect.x, py)));
		Scatter(rect, inside);
	}

	void GroundStroke::DabMaterial(double x, double y)
	{
		const auto rect = Round(x, y, brush_.radius);
		if (rect.Empty() || static_cast<std::size_t>(brush_.slot) >= slots_)
			return;
		Ready(rect);
		const auto painted = static_cast<std::uint16_t>(ChannelMaterial + brush_.slot);
		for (const auto tile : TilesOn(grid_, rect))
		{
			auto& work = At(tile);
			if (work.mask.empty())
				work.mask.assign(work.rect.Size(), 0.0f);
			std::vector<std::pair<std::vector<float>*, const std::vector<float>*>> others;
			std::vector<float>* own = nullptr;
			for (std::size_t slot = 0; slot < slots_; ++slot)
			{
				const auto channel = static_cast<std::uint16_t>(ChannelMaterial + slot);
				const bool is = channel == painted && !brush_.turned;
				if (!is && !work.layer.contains(channel) && !before_.Find(channel, tile))
					continue;
				auto& layer = work.Layer(before_, channel);
				others.emplace_back(&layer, &work.start.at(channel));
				if (is)
					own = &layer;
			}
			if (others.empty())
				continue;
			const auto part = rect.Within(work.rect);
			Dirty(part);
			for (int py = part.y; py < part.endY; ++py)
			{
				for (int px = part.x; px < part.endX; ++px)
				{
					const auto here = static_cast<float>(FalloffAt(brush_.falloff, 1.0 - (From(x, y, px, py) - 0.4) / 0.6) * brush_.strength);
					const auto at = work.rect.At(px, py);
					if (here <= work.mask[at])
						continue;
					work.mask[at] = here;
					for (const auto& [layer, start] : others)
						(*layer)[at] = (*start)[at] * (1.0f - here);
					if (own)
						(*own)[at] += here;
				}
			}
		}
	}

	void GroundStroke::SmoothMaterial(double x, double y)
	{
		const auto rect = Round(x, y, brush_.radius);
		if (rect.Empty())
			return;
		const int wide = std::clamp(static_cast<int>(std::lround(brush_.radius * 0.12 / std::sqrt(size_.stepX * size_.stepY))), 1, 24);
		const auto around = rect.Grown(2 * wide).Within(PointsOf(grid_));
		Ready(around);
		for (std::size_t slot = 0; slot < slots_; ++slot)
		{
			const auto channel = static_cast<std::uint16_t>(ChannelMaterial + slot);
			std::vector<float> values;
			if (!values_->Read(channel, around, values))
				continue;
			Blur(values, around, wide);
			for (const auto tile : TilesOn(grid_, rect))
			{
				auto& work = At(tile);
				auto& layer = work.Layer(before_, channel);
				const auto part = rect.Within(work.rect);
				for (int py = part.y; py < part.endY; ++py)
				{
					for (int px = part.x; px < part.endX; ++px)
					{
						auto& value = layer[work.rect.At(px, py)];
						value += (values[around.At(px, py)] - value) * static_cast<float>(FalloffAt(brush_.falloff, 1.0 - From(x, y, px, py)) * brush_.strength);
					}
				}
			}
		}
		Dirty(rect);
	}

	void GroundStroke::DabHoles(double x, double y)
	{
		const auto rect = Round(x, y, brush_.radius);
		if (rect.Empty())
			return;
		Ready(rect);
		for (const auto tile : TilesOn(grid_, rect))
		{
			auto& work = At(tile);
			auto& layer = work.Layer(before_, ChannelHoles);
			const auto& start = work.start.at(ChannelHoles);
			const auto& holes = work.shown.holes;
			const auto part = rect.Within(work.rect);
			for (int py = part.y; py < part.endY; ++py)
			{
				for (int px = part.x; px < part.endX; ++px)
				{
					const auto at = work.rect.At(px, py);
					if (From(x, y, px, py) > 1.0 || layer[at] != start[at])
						continue;
					// one from a layer under this is filled in
					if (!brush_.turned)
						layer[at] = 1.0f;
					else if (start[at] > 0.0f)
						layer[at] = 0.0f;
					else if (!holes.empty() && holes[at] > 0.0f)
						layer[at] = -1.0f;
				}
			}
		}
		Dirty(rect);
	}

	void GroundStroke::Ramp(const Vector3d& from, const Vector3d& to)
	{
		auto rect = Round(from.x, from.y, brush_.radius);
		rect.Add(Round(to.x, to.y, brush_.radius));
		if (rect.Empty() || shows_ <= 0.0)
			return;
		Ready(rect);
		std::vector<float> heights;
		Gather(rect, heights);
		const double alongX = to.x - from.x, alongY = to.y - from.y, square = alongX * alongX + alongY * alongY;
		ForEach(static_cast<std::size_t>(rect.Height()), 16, For(rect.Height()), [&](std::size_t row) {
			const int py = rect.y + static_cast<int>(row);
			for (int px = rect.x; px < rect.endX; ++px)
			{
				const double x = px * size_.stepX - size_.sizeX * 0.5, y = py * size_.stepY - size_.sizeY * 0.5;
				const double along = square > 0.0 ? std::clamp(((x - from.x) * alongX + (y - from.y) * alongY) / square, 0.0, 1.0) : 0.0;
				const double beside = std::hypot(x - from.x - alongX * along, y - from.y - alongY * along) / brush_.radius;
				const double part = FalloffAt(brush_.falloff, 1.0 - (beside - 0.5) / 0.5);
				auto& height = heights[rect.At(px, py)];
				height += static_cast<float>((std::lerp(from.z, to.z, along) - height) * part * brush_.strength);
			}
		});
		Scatter(rect, heights);
	}

	HeightmapPtr GroundStroke::Now()
	{
		if (brush_.tool == GroundTool::Paint)
			KeepToFew();
		else
			Refresh();
		std::vector<std::uint32_t> changed;
		for (const auto tile : ready_)
		{
			if (At(tile).changed)
				changed.push_back(tile);
		}
		if (changed.empty())
			return now_;
		std::vector<std::vector<MadeTile>> layers(changed.size()), results(changed.size());
		ForEach(changed.size(), 1, changed.size() > 1 ? Threads::All : Threads::One, [&](std::size_t i) {
			auto& work = At(changed[i]);
			work.changed = false;
			for (const auto channel : work.written)
				layers[i].push_back({changed[i], channel, TileOf(grid_, changed[i], channel, work.layer.at(channel))});
			AddResult(grid_, changed[i], GroundPatch(work.shown), results[i]);
		});
		auto heightmap = *now_;
		auto put = [&](std::vector<HeightTilePtr>& tiles, std::vector<std::vector<MadeTile>>& made) {
			std::vector<MadeTile> all;
			for (auto& some : made)
				std::ranges::move(some, std::back_inserter(all));
			PutTiles(grid_, tiles, all);
		};
		put(LayerTiles(heightmap), layers);
		put(heightmap.result, results);
		now_ = std::make_shared<const Heightmap>(std::move(heightmap));
		return now_;
	}

	HeightmapPtr GroundStroke::Done()
	{
		Now();
		auto heightmap = *now_;
		// from the tiles as they're kept: a tile's numbers aren't quite what was painted
		std::set<std::uint32_t> tiles;
		for (const auto tile : std::vector(ready_))
		{
			if (At(tile).touched)
				tiles.insert(tile);
			if (At(tile).written.empty())
				continue;
			for (const auto each : TilesOn(grid_, At(tile).rect.Grown(stack_.Reach())))
				tiles.insert(each);
			Ready(At(tile).rect.Grown(stack_.Reach()));
		}
		const std::vector<std::uint32_t> all(tiles.begin(), tiles.end());
		const GroundStack stack(heightmap, size_, static_cast<int>(slots_));
		std::vector<std::vector<MadeTile>> made(all.size());
		ForEach(all.size(), 1, all.size() > 1 ? Threads::All : Threads::One, [&](std::size_t i) {
			auto& work = At(all[i]);
			auto patch = stack.Patch(work.rect);
			auto add = [&](std::vector<float>& to, const std::vector<float>& more) {
				if (more.empty())
					return;
				to.resize(more.size());
				for (std::size_t p = 0; p < more.size(); ++p)
					to[p] += more[p];
			};
			add(patch.heights, work.more.heights);
			add(patch.holes, work.more.holes);
			for (std::size_t slot = 1; slot < slots_; ++slot)
				add(patch.amounts[slot], work.more.amounts[slot]);
			AddResult(grid_, all[i], std::move(patch), made[i]);
		});
		std::vector<MadeTile> flat;
		for (auto& some : made)
			std::ranges::move(some, std::back_inserter(flat));
		PutTiles(grid_, heightmap.result, flat);
		now_ = std::make_shared<const Heightmap>(std::move(heightmap));
		if (KnownWhole(was_))
			KnowWhole(now_);
		return now_;
	}
}

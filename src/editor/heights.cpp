#include "editor/heights.h"

#include "editor/kept.h"
#include "editor/runs.h"

#include <algorithm>
#include <cstdlib>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;
		using Range = std::pair<float, float>;

		const std::string* Find(const Object& object, std::string_view key)
		{
			for (const auto* settings : {object.settings.get(), object.entity ? &object.entity->settings : nullptr})
			{
				for (std::size_t i = 0; settings && i < settings->size(); ++i)
				{
					if ((*settings)[i].first == key)
						return &(*settings)[i].second.Str();
				}
			}
			return nullptr;
		}

		Range RangeOf(const HeightTilePtr& tile)
		{
			static Kept<HeightTile, Range> ranges;
			return *ranges.Of(tile, [&] {
				if (tile->numbers.empty())
					return Range{0.0f, 0.0f};
				const auto [low, high] = std::ranges::minmax(tile->numbers);
				Range range{tile->base + static_cast<float>(low) * tile->step, tile->base + static_cast<float>(high) * tile->step};
				return range;
			});
		}

		// where a ray meets a triangle's plane inside it, both sides
		bool Meet(const Vector3d& a, const Vector3d& b, const Vector3d& c, const Ray& ray, double& along)
		{
			const auto ab = b - a, ac = c - a, p = math::Cross(ray.along, ac);
			const double turn = math::Dot(ab, p);
			if (turn == 0.0)
				return false;
			// a little loose, for rays down the line between two cells
			constexpr double Loose = 1e-9;
			const auto from = ray.from - a;
			const double u = math::Dot(from, p) / turn;
			if (!(u >= -Loose && u <= 1.0 + Loose))
				return false;
			const auto q = math::Cross(from, ab);
			const double v = math::Dot(ray.along, q) / turn;
			if (!(v >= -Loose && u + v <= 1.0 + Loose))
				return false;
			along = math::Dot(ac, q) / turn;
			return along >= 0.0 && along <= ray.most;
		}
	}

	GroundSize GroundSizeOf(const Object& object, const hammermesh::HeightGrid& grid)
	{
		const double cellsX = std::max(grid.pointsX, 2u) - 1, cellsY = std::max(grid.pointsY, 2u) - 1;
		GroundSize size;
		double spacing = 64.0;
		if (auto* text = Find(object, "spacing"))
			spacing = std::max(std::strtod(text->c_str(), nullptr), 1e-6);
		if (auto* text = Find(object, "size"))
		{
			char* end;
			size.sizeX = std::strtod(text->c_str(), &end);
			size.sizeY = std::strtod(end, nullptr);
		}
		else
		{
			size.sizeX = spacing * cellsX;
			size.sizeY = spacing * cellsY;
		}
		size.stepX = size.sizeX / cellsX;
		size.stepY = size.sizeY / cellsY;
		return size;
	}

	std::shared_ptr<const Heights> HeightsOf(const Object& object, const HeightmapPtr& heightmap)
	{
		const auto size = GroundSizeOf(object, heightmap->grid);
		static Kept<Heightmap, Heights> made;
		auto heights = made.Find(heightmap);
		return heights && heights->IsSize(size.sizeX, size.sizeY) ? heights : made.Put(heightmap, Heights(*heightmap, size.sizeX, size.sizeY));
	}

	Heights::Heights(const Heightmap& heightmap, double sizeX, double sizeY) : grid_(heightmap.grid), sizeX_(sizeX), sizeY_(sizeY)
	{
		using namespace hammermesh;
		if (grid_.pointsX < 2 || grid_.pointsY < 2 || !grid_.tilePoints)
		{
			grid_ = {};
			return;
		}
		stepX_ = sizeX_ / (grid_.pointsX - 1);
		stepY_ = sizeY_ / (grid_.pointsY - 1);
		across_ = TilesAcross(grid_.pointsX, grid_.tilePoints);
		down_ = TilesAcross(grid_.pointsY, grid_.tilePoints);
		heights_.assign(std::size_t(across_) * down_, nullptr);
		holes_ = heights_;
		ranges_.assign(heights_.size(), {0.0f, 0.0f});
		std::vector<const HeightTilePtr*> tiles;
		for (const auto& tile : heightmap.result)
		{
			std::uint32_t width = 0, height = 0;
			if (tile)
				TileSize(grid_, tile->x, tile->y, width, height);
			if (!width || tile->Size() < std::size_t(width) * height)
				continue;
			const std::size_t at = std::size_t(tile->y) * across_ + tile->x;
			if (tile->channel == ChannelHeight)
			{
				heights_[at] = tile.get();
				tiles.push_back(&tile);
			}
			else if (tile->channel == ChannelHoles)
				holes_[at] = tile.get();
		}
		ForEach(tiles.size(), 64, Threads::All, [&](std::size_t i) { ranges_[std::size_t((*tiles[i])->y) * across_ + (*tiles[i])->x] = RangeOf(*tiles[i]); });
	}

	const HeightTile* Heights::TileAt(const std::vector<const HeightTile*>& tiles, std::uint32_t x, std::uint32_t y) const
	{
		return tiles[std::size_t(y / grid_.tilePoints) * across_ + x / grid_.tilePoints];
	}

	double Heights::HeightAt(std::uint32_t x, std::uint32_t y) const
	{
		const auto* tile = TileAt(heights_, x, y);
		if (!tile)
			return 0.0;
		const auto points = grid_.tilePoints, width = std::min(points, grid_.pointsX - x / points * points);
		return (*tile)[std::size_t(y % points) * width + x % points];
	}

	Vector3d Heights::At(std::uint32_t x, std::uint32_t y) const
	{
		return {x * stepX_ - sizeX_ * 0.5, y * stepY_ - sizeY_ * 0.5, HeightAt(x, y)};
	}

	double Heights::Over(double x, double y) const
	{
		if (!across_ || !(stepX_ > 0.0) || !(stepY_ > 0.0))
			return 0.0;
		const double u = std::clamp((x + sizeX_ * 0.5) / stepX_, 0.0, grid_.pointsX - 1.0), v = std::clamp((y + sizeY_ * 0.5) / stepY_, 0.0, grid_.pointsY - 1.0);
		const auto i = std::min(static_cast<std::uint32_t>(u), grid_.pointsX - 2), j = std::min(static_cast<std::uint32_t>(v), grid_.pointsY - 2);
		const double fu = u - i, fv = v - j, low = HeightAt(i, j), high = HeightAt(i + 1, j + 1);
		if (fu >= fv)
		{
			const double beside = HeightAt(i + 1, j);
			return low + (beside - low) * fu + (high - beside) * fv;
		}
		const double beside = HeightAt(i, j + 1);
		return low + (beside - low) * fv + (high - beside) * fu;
	}

	bool Heights::Hole(std::uint32_t x, std::uint32_t y) const
	{
		float sum = 0.0f;
		for (int i = 0; i < 4; ++i)
		{
			const auto px = x + (i & 1), py = y + (i >> 1);
			const auto* tile = TileAt(holes_, px, py);
			if (!tile)
				continue;
			const auto points = grid_.tilePoints, width = std::min(points, grid_.pointsX - px / points * points);
			sum += (*tile)[std::size_t(py % points) * width + px % points];
		}
		return sum > 2.0f;
	}

	Box Heights::Bounds() const
	{
		if (ranges_.empty())
			return {};
		Box box{{-sizeX_ * 0.5, -sizeY_ * 0.5, Box::Infinity}, {sizeX_ * 0.5, sizeY_ * 0.5, -Box::Infinity}};
		for (const auto& [low, high] : ranges_)
		{
			box.low.z = std::min(box.low.z, double(low));
			box.high.z = std::max(box.high.z, double(high));
		}
		return box;
	}

	Heights::Cells Heights::CellsOf(std::uint32_t tileX, std::uint32_t tileY) const
	{
		Cells cells;
		cells.x = tileX * grid_.tilePoints;
		cells.y = tileY * grid_.tilePoints;
		cells.endX = std::min(cells.x + grid_.tilePoints, grid_.pointsX - 1);
		cells.endY = std::min(cells.y + grid_.tilePoints, grid_.pointsY - 1);
		cells.box.low = {cells.x * stepX_ - sizeX_ * 0.5, cells.y * stepY_ - sizeY_ * 0.5, Box::Infinity};
		cells.box.high = {cells.endX * stepX_ - sizeX_ * 0.5, cells.endY * stepY_ - sizeY_ * 0.5, -Box::Infinity};
		for (std::uint32_t y = tileY; y < std::min(tileY + 2, down_); ++y)
		{
			for (std::uint32_t x = tileX; x < std::min(tileX + 2, across_); ++x)
			{
				const auto& [low, high] = ranges_[std::size_t(y) * across_ + x];
				cells.box.low.z = std::min(cells.box.low.z, double(low));
				cells.box.high.z = std::max(cells.box.high.z, double(high));
			}
		}
		return cells;
	}

	std::optional<Heights::Hit> Heights::Cast(const Ray& given) const
	{
		auto bounds = Bounds();
		if (bounds.Empty() || !(stepX_ > 0.0) || !(stepY_ > 0.0))
			return std::nullopt;
		std::optional<Hit> best;
		Ray ray = given;
		auto test = [&](std::uint32_t x, std::uint32_t y) {
			if (Hole(x, y))
				return;
			const Vector3d a = At(x, y), b = At(x + 1, y), c = At(x + 1, y + 1), d = At(x, y + 1);
			for (const auto& [p, q] : {std::pair{b, c}, std::pair{c, d}})
			{
				double along;
				if (!Meet(a, p, q, ray, along) || (best && along >= best->along))
					continue;
				const auto normal = math::Normalized(math::Cross(p - a, q - a));
				best = Hit{along, normal, x, y, math::Dot(normal, ray.along) > 0.0};
				ray.most = along;
			}
		};

		// tiles it crosses, then the cells it crosses in each
		struct Crossing
		{
			double enter, leave;
			Cells cells;
		};
		std::vector<Crossing> crossings;
		double enter, leave;
		const double loose = 1e-9 * (std::abs(ray.from.x) + std::abs(ray.from.y) + std::abs(ray.from.z) + sizeX_ + sizeY_);
		auto widened = [&](Box box) {
			box.low = box.low - Vector3d{loose, loose, loose};
			box.high = box.high + Vector3d{loose, loose, loose};
			return box;
		};
		if (!Cross(widened(bounds), ray, enter, leave))
			return std::nullopt;
		// a row of tiles at a time
		for (std::uint32_t y = 0; y < down_; ++y)
		{
			const double low = y * grid_.tilePoints * stepY_ - sizeY_ * 0.5, high = low + grid_.tilePoints * stepY_;
			if (!Cross(widened({{bounds.low.x, low, bounds.low.z}, {bounds.high.x, high, bounds.high.z}}), ray, enter, leave))
				continue;
			const double x0 = ray.At(enter).x, x1 = ray.At(leave).x, wide = grid_.tilePoints * stepX_;
			auto column = [&](double at) { return std::clamp((at + sizeX_ * 0.5) / wide, 0.0, double(across_ - 1)); };
			const auto first = static_cast<std::uint32_t>(column(std::min(x0, x1) - loose)), last = static_cast<std::uint32_t>(column(std::max(x0, x1) + loose));
			for (std::uint32_t x = first; x <= last; ++x)
			{
				Crossing crossing{0.0, 0.0, CellsOf(x, y)};
				if (Cross(widened(crossing.cells.box), ray, crossing.enter, crossing.leave))
					crossings.push_back(crossing);
			}
		}
		std::ranges::sort(crossings, {}, &Crossing::enter);
		for (const auto& [from, to, cells] : crossings)
		{
			if (from > ray.most)
				break;
			// the same by rows and then cells in it
			const double y0 = ray.At(from).y, y1 = ray.At(to).y;
			auto row = [&](double at) { return std::clamp((at + sizeY_ * 0.5) / stepY_, double(cells.y), double(cells.endY - 1)); };
			const auto firstRow = static_cast<std::uint32_t>(row(std::min(y0, y1) - loose)), lastRow = static_cast<std::uint32_t>(row(std::max(y0, y1) + loose));
			for (std::uint32_t y = firstRow; y <= lastRow && cells.y < cells.endY; ++y)
			{
				auto strip = cells.box;
				strip.low.y = y * stepY_ - sizeY_ * 0.5;
				strip.high.y = strip.low.y + stepY_;
				if (!Cross(widened(strip), ray, enter, leave))
					continue;
				const double x0 = ray.At(enter).x, x1 = ray.At(leave).x;
				auto cell = [&](double at) { return std::clamp((at + sizeX_ * 0.5) / stepX_, double(cells.x), double(cells.endX - 1)); };
				const auto first = static_cast<std::uint32_t>(cell(std::min(x0, x1) - loose)), last = static_cast<std::uint32_t>(cell(std::max(x0, x1) + loose));
				for (std::uint32_t x = first; x <= last && cells.x < cells.endX; ++x)
					test(x, y);
			}
		}
		return best;
	}

	Side Heights::Against(const Region& region) const
	{
		const auto bounds = Bounds();
		if (region.Roughly(bounds) == Side::Out || !(stepX_ > 0.0) || !(stepY_ > 0.0))
			return Side::Out;
		bool all = true, any = false;
		for (std::uint32_t ty = 0; ty < down_ && (all || !any); ++ty)
		{
			for (std::uint32_t tx = 0; tx < across_ && (all || !any); ++tx)
			{
				auto cells = CellsOf(tx, ty);
				const auto side = region.Roughly(cells.box);
				if (side == Side::Out)
				{
					all = false;
					continue;
				}
				// only the cells around it
				const auto whole = cells;
				auto clamp = [](double at, double size, double step, std::uint32_t low, std::uint32_t high) {
					return static_cast<std::uint32_t>(std::clamp((at + size * 0.5) / step, double(low), double(high)));
				};
				const auto& near = region.Bounds();
				cells.x = clamp(near.low.x - stepX_, sizeX_, stepX_, whole.x, whole.endX);
				cells.y = clamp(near.low.y - stepY_, sizeY_, stepY_, whole.y, whole.endY);
				cells.endX = clamp(near.high.x + 2.0 * stepX_, sizeX_, stepX_, whole.x, whole.endX);
				cells.endY = clamp(near.high.y + 2.0 * stepY_, sizeY_, stepY_, whole.y, whole.endY);
				all = all && cells.x == whole.x && cells.y == whole.y && cells.endX == whole.endX && cells.endY == whole.endY;
				for (std::uint32_t y = cells.y; y < cells.endY && (all || !any); ++y)
				{
					for (std::uint32_t x = cells.x; x < cells.endX && (all || !any); ++x)
					{
						if (Hole(x, y))
							continue;
						if (side == Side::In)
						{
							any = true;
							x = cells.endX;
							y = cells.endY;
							break;
						}
						const Vector3d a = At(x, y), b = At(x + 1, y), c = At(x + 1, y + 1), d = At(x, y + 1);
						const bool in = region.Contains(a) && region.Contains(b) && region.Contains(c) && region.Contains(d);
						all &= in;
						any = any || in || region.Touches(std::array{a, b, c}) || region.Touches(std::array{a, c, d});
					}
				}
			}
		}
		return !any ? Side::Out : all ? Side::In : Side::Touches;
	}
}

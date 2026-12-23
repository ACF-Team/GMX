#include "editor/terrain.h"

#include "editor/kept.h"
#include "editor/runs.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <tuple>
#include <unordered_map>

namespace gmx::editor
{
	using hammermesh::ChannelHeight;
	using hammermesh::ChannelHoles;
	using hammermesh::ChannelMaterial;
	using hammermesh::ChannelWeight;
	using hammermesh::HeightGrid;

	namespace
	{
		/// How soft the ends of a layer's slopes are, and how ragged noise makes them, in degrees
		constexpr double SlopeSoft = 5.0;
		constexpr double SlopeRagged = 8.0;

		double SmoothStep(double t)
		{
			t = std::clamp(t, 0.0, 1.0);
			return t * t * (3.0 - 2.0 * t);
		}

		std::string TextOf(double value)
		{
			char text[64];
			const auto end = std::to_chars(text, text + sizeof(text), value).ptr;
			return {text, end};
		}

		double NumberOf(const Settings& settings, std::string_view key, double fallback)
		{
			const auto* text = FindSetting(settings, key);
			if (!text)
				return fallback;
			char* end;
			const double value = std::strtod(text->c_str(), &end);
			return end != text->c_str() && std::isfinite(value) ? value : fallback;
		}

		/// Noise a tile had, for the next time
		class NoiseTiles
		{
		public:
			using Values = std::shared_ptr<const std::vector<float>>;
			using Key = std::tuple<bool, double, int, std::uint32_t, double, double, double, double, std::uint32_t, std::uint32_t>;

			template <class Fn>
			Values Of(const Key& key, Fn&& make)
			{
				{
					const std::scoped_lock lock(mutex_);
					if (const auto found = kept_.find(key); found != kept_.end())
					{
						found->second.used = ++uses_;
						return found->second.values;
					}
				}
				auto values = std::make_shared<const std::vector<float>>(make());
				const std::scoped_lock lock(mutex_);
				if (kept_.size() >= Most)
					std::erase_if(kept_, [this](const auto& each) { return each.second.used + Most / 2 < uses_; });
				kept_.insert_or_assign(key, Kept{values, ++uses_});
				return values;
			}

		private:
			/// 256 KB each
			static constexpr std::size_t Most = 512;
			struct Kept
			{
				Values values;
				std::uint64_t used = 0;
			};
			std::mutex mutex_;
			std::map<Key, Kept> kept_;
			std::uint64_t uses_ = 0;
		};

		float CubicBetween(float a, float b, float c, float d, float t)
		{
			return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
		}

		/// Values between points: at(x, y) is a point's, for places in it or up to two past it
		template <class At>
		float Between(double x, double y, bool curved, At&& at)
		{
			const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
			const auto fx = static_cast<float>(x - ix), fy = static_cast<float>(y - iy);
			if (fx == 0.0f && fy == 0.0f)
				return at(ix, iy);
			if (!curved)
				return std::lerp(std::lerp(at(ix, iy), at(ix + 1, iy), fx), std::lerp(at(ix, iy + 1), at(ix + 1, iy + 1), fx), fy);
			float rows[4];
			for (int j = 0; j < 4; ++j)
				rows[j] = CubicBetween(at(ix - 1, iy + j - 1), at(ix, iy + j - 1), at(ix + 1, iy + j - 1), at(ix + 2, iy + j - 1), fx);
			return CubicBetween(rows[0], rows[1], rows[2], rows[3], fy);
		}
	}

	const std::string* FindSetting(const Settings& settings, std::string_view key)
	{
		const auto found = std::ranges::find_if(settings, [&](const auto& setting) { return setting.first == key; });
		return found != settings.end() ? &found->second.Str() : nullptr;
	}

	void SetSetting(Settings& settings, std::string_view key, std::string_view value)
	{
		const auto found = std::ranges::find_if(settings, [&](const auto& setting) { return setting.first == key; });
		if (found != settings.end())
			found->second = value;
		else
			settings.emplace_back(key, value);
	}

	GroundLayer GroundLayer::Of(const Settings& settings)
	{
		GroundLayer layer;
		auto text = [&](std::string_view key) {
			const auto* found = FindSetting(settings, key);
			return found ? *found : std::string();
		};
		const auto kind = text("kind");
		layer.kind = kind == "paint" ? LayerKind::Paint : kind == "noise" ? LayerKind::Noise : kind == "elevation" ? LayerKind::Elevation : LayerKind::Other;
		layer.name = text("name");
		layer.shown = NumberOf(settings, "shown", 1.0) != 0.0;
		layer.strength = std::clamp(NumberOf(settings, "opacity", 1.0), 0.0, 1.0);
		layer.replaces = text("blend") == "replace";
		layer.affects = static_cast<unsigned>(std::clamp(NumberOf(settings, "affects", 7.0), 0.0, 7.0));
		if (const auto* slopes = FindSetting(settings, "slope"))
		{
			char* end;
			layer.steepFrom = std::strtod(slopes->c_str(), &end);
			const char* second = end;
			layer.steepTo = std::strtod(second, &end);
			if (end == second)
				layer.steepTo = 90.0;
		}
		layer.slot = static_cast<int>(std::clamp(NumberOf(settings, "material", 0.0), 0.0, 254.0));
		layer.ridged = text("noise") == "ridged";
		layer.noiseSize = std::max(NumberOf(settings, "noisesize", 4096.0), 1.0e-3);
		layer.noiseHeight = NumberOf(settings, "noiseheight", 256.0);
		layer.noiseDetail = static_cast<int>(std::clamp(NumberOf(settings, "noisedetail", 5.0), 1.0, 12.0));
		layer.noiseSeed = static_cast<std::uint32_t>(static_cast<std::int64_t>(std::clamp(NumberOf(settings, "noiseseed", 0.0), -2147483648.0, 4294967295.0)));
		layer.ranged = FindSetting(settings, "low") && FindSetting(settings, "high");
		layer.low = NumberOf(settings, "low", 0.0);
		layer.high = NumberOf(settings, "high", 0.0);
		return layer;
	}

	Settings LayerSettings(LayerKind kind, int id)
	{
		constexpr const char* kinds[] = {"paint", "noise", "elevation", "other"};
		constexpr const char* names[] = {"Paint", "Noise", "Elevation", "Layer"};
		const auto which = static_cast<std::size_t>(kind);
		Settings settings{{"id", std::to_string(id)}, {"name", names[which]}, {"kind", kinds[which]}, {"shown", "1"}, {"opacity", "1"}, {"blend", kind == LayerKind::Elevation ? "replace" : "add"},
			{"affects", kind == LayerKind::Paint ? "7" : "1"}, {"slope", "0 90"}};
		if (kind == LayerKind::Noise)
		{
			for (const auto& [key, value] : std::initializer_list<std::pair<const char*, const char*>>{
					 {"material", "0"}, {"noise", "smooth"}, {"noisesize", "8192"}, {"noiseheight", "512"}, {"noisedetail", "6"}, {"noiseseed", "0"}})
				settings.emplace_back(key, value);
		}
		return settings;
	}

	int NextLayerId(const Heightmap& heightmap)
	{
		double most = 0.0;
		for (const auto& layer : heightmap.layers)
			most = std::max(most, NumberOf(layer.settings, "id", 0.0));
		return static_cast<int>(std::min(most, 2.0e9)) + 1;
	}

	namespace
	{
		std::string MaterialKey(std::size_t slot) { return slot ? "material" + std::to_string(slot) : "material"; }
	}

	std::vector<std::string> GroundMaterials(const Object& object)
	{
		std::vector<std::string> materials;
		while (object.settings)
		{
			const auto* material = FindSetting(*object.settings, MaterialKey(materials.size()));
			if (!material)
				break;
			materials.push_back(*material);
		}
		// as the compiler has it
		if (materials.empty())
			materials.emplace_back("dev/dev_blendmeasure");
		return materials;
	}

	void SetGroundMaterials(Settings& settings, std::span<const std::string> materials)
	{
		for (std::size_t slot = 0; slot < materials.size(); ++slot)
			SetSetting(settings, MaterialKey(slot), materials[slot]);
		for (auto slot = materials.size(); FindSetting(settings, MaterialKey(slot)); ++slot)
			std::erase_if(settings, [&](const auto& setting) { return setting.first == MaterialKey(slot); });
	}

	PointRect PointRect::Within(const PointRect& other) const
	{
		return {std::max(x, other.x), std::max(y, other.y), std::min(endX, other.endX), std::min(endY, other.endY)};
	}

	void PointRect::Add(const PointRect& other)
	{
		if (other.Empty())
			return;
		*this = Empty() ? other : PointRect{std::min(x, other.x), std::min(y, other.y), std::max(endX, other.endX), std::max(endY, other.endY)};
	}

	PointRect PointsOf(const HeightGrid& grid)
	{
		return {0, 0, static_cast<int>(grid.pointsX), static_cast<int>(grid.pointsY)};
	}

	PointRect PointsOfTile(const HeightGrid& grid, std::uint32_t tile)
	{
		const auto across = hammermesh::TilesAcross(grid.pointsX, grid.tilePoints);
		const int points = static_cast<int>(grid.tilePoints);
		const int x = static_cast<int>(tile % across) * points, y = static_cast<int>(tile / across) * points;
		return PointRect{x, y, x + points, y + points}.Within(PointsOf(grid));
	}

	std::vector<std::uint32_t> TilesOn(const HeightGrid& grid, const PointRect& rect)
	{
		std::vector<std::uint32_t> tiles;
		const auto in = rect.Within(PointsOf(grid));
		if (in.Empty() || !grid.tilePoints)
			return tiles;
		const int points = static_cast<int>(grid.tilePoints);
		const auto across = hammermesh::TilesAcross(grid.pointsX, grid.tilePoints);
		for (int y = in.y / points; y * points < in.endY; ++y)
		{
			for (int x = in.x / points; x * points < in.endX; ++x)
				tiles.push_back(static_cast<std::uint32_t>(y) * across + static_cast<std::uint32_t>(x));
		}
		return tiles;
	}

	TileIndex::TileIndex(const HeightGrid& grid, const std::vector<HeightTilePtr>& tiles) : grid_(grid)
	{
		const auto across = hammermesh::TilesAcross(grid.pointsX, grid.tilePoints), down = hammermesh::TilesAcross(grid.pointsY, grid.tilePoints);
		for (const auto& tile : tiles)
		{
			if (!tile || tile->x >= across || tile->y >= down)
				continue;
			const auto at = tile->y * across + tile->x;
			if (tile->Size() < PointsOfTile(grid, at).Size())
				continue;
			auto& places = tiles_[tile->channel];
			if (places.empty())
				places.assign(static_cast<std::size_t>(across) * down, nullptr);
			places[at] = tile.get();
		}
	}

	const HeightTile* TileIndex::Find(std::uint16_t channel, std::uint32_t tile) const
	{
		const auto found = tiles_.find(channel);
		return found != tiles_.end() && tile < found->second.size() ? found->second[tile] : nullptr;
	}

	bool TileIndex::Read(std::uint16_t channel, const PointRect& rect, std::vector<float>& out) const
	{
		out.assign(rect.Size(), 0.0f);
		const auto found = tiles_.find(channel);
		if (found == tiles_.end())
			return false;
		bool any = false;
		EachRow(grid_, rect, [&](std::uint32_t at, std::size_t from, std::size_t to, std::size_t count) {
			const auto* tile = found->second[at];
			if (!tile)
				return;
			any = true;
			const float base = tile->base, step = tile->step;
			const auto* numbers = tile->numbers.data() + from;
			auto* values = out.data() + to;
			for (std::size_t i = 0; i < count; ++i)
				values[i] = base + static_cast<float>(numbers[i]) * step;
		});
		return any;
	}

	std::vector<std::uint16_t> TileIndex::Channels() const
	{
		std::vector<std::uint16_t> channels;
		for (const auto& [channel, tiles] : tiles_)
			channels.push_back(channel);
		return channels;
	}

	void GroundNoise(const GroundLayer& layer, double x, double y, double step, int first, int count, float* out)
	{
		// plain loops over a few points at once, which compilers make wide
		constexpr int Run = 64;
		for (int from = 0; from < count; from += Run)
		{
			const int start = first + from;
			float sum[Run] = {}, steepX[Run] = {}, steepY[Run] = {}, before[Run];
			std::fill_n(before, Run, 1.0f);
			// an octave's places are a line along the row
			double atX = x / layer.noiseSize + 113.37, atY = y / layer.noiseSize - 71.93, alongX = step / layer.noiseSize, alongY = 0.0;
			float size = 1.0f, whole = 0.0f;
			for (int octave = 0; octave < layer.noiseDetail; ++octave)
			{
				const std::uint32_t seed = (layer.noiseSeed * 31u + static_cast<std::uint32_t>(octave)) * 0xcb1ab31fu;
				const double cellX = std::floor(atX), cellY = std::floor(atY), inX = atX - cellX, inY = atY - cellY;
				const auto wholeX = static_cast<std::uint32_t>(static_cast<std::int64_t>(cellX)), wholeY = static_cast<std::uint32_t>(static_cast<std::int64_t>(cellY));
				std::int32_t cellsX[Run], cellsY[Run];
				float us[Run], vs[Run];
				auto places = [start](double in, double along, std::int32_t* cells, float* parts) {
					for (int i = 0; i < Run; ++i)
					{
						const double place = in + (start + i) * along;
						int cell = static_cast<int>(place);
						cell -= place < cell;
						cells[i] = cell;
						parts[i] = static_cast<float>(place - cell);
					}
				};
				places(inX, alongX, cellsX, us);
				places(inY, alongY, cellsY, vs);
				float values[Run], risesX[Run], risesY[Run];
				for (int i = 0; i < Run; ++i)
				{
					const std::uint32_t px = static_cast<std::uint32_t>(cellsX[i]) + wholeX, py = static_cast<std::uint32_t>(cellsY[i]) + wholeY;
					auto mixed = [seed](std::uint32_t a, std::uint32_t b) {
						std::uint32_t h = a * 0x8da6b343u ^ b * 0xd8163841u ^ seed;
						h ^= h >> 15;
						h *= 0x2c1b3c6du;
						h ^= h >> 12;
						h *= 0x297a2d39u;
						return h ^ h >> 15;
					};
					// a way at each of its cell's corners
					auto wayX = [](std::uint32_t h) { return static_cast<float>(static_cast<std::int32_t>(h & 0xffff)) * (1.6f / 32768.0f) - 1.6f; };
					auto wayY = [](std::uint32_t h) { return static_cast<float>(static_cast<std::int32_t>(h >> 16)) * (1.6f / 32768.0f) - 1.6f; };
					const auto ha = mixed(px, py), hb = mixed(px + 1, py), hc = mixed(px, py + 1), hd = mixed(px + 1, py + 1);
					const float ax = wayX(ha), ay = wayY(ha), bx = wayX(hb), by = wayY(hb), cx = wayX(hc), cy = wayY(hc), dx = wayX(hd), dy = wayY(hd);
					const float u = us[i], v = vs[i];
					const float a = ax * u + ay * v, b = bx * (u - 1.0f) + by * v, c = cx * u + cy * (v - 1.0f), d = dx * (u - 1.0f) + dy * (v - 1.0f);
					const float fadeU = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f), fadeV = v * v * v * (v * (v * 6.0f - 15.0f) + 10.0f);
					const float riseU = 30.0f * u * u * (u * (u - 2.0f) + 1.0f), riseV = 30.0f * v * v * (v * (v - 2.0f) + 1.0f);
					const float low = a + (b - a) * fadeU, high = c + (d - c) * fadeU, both = a - b - c + d;
					const float lowX = ax + (bx - ax) * fadeU, highX = cx + (dx - cx) * fadeU, lowY = ay + (by - ay) * fadeU, highY = cy + (dy - cy) * fadeU;
					values[i] = low + (high - low) * fadeV;
					risesX[i] = lowX + (highX - lowX) * fadeV + riseU * (fadeV * both + b - a);
					risesY[i] = lowY + (highY - lowY) * fadeV + riseV * (fadeU * both + c - a);
				}
				if (layer.ridged)
				{
					// finer ridges only on the ones before them
					for (int i = 0; i < Run; ++i)
					{
						const float ridge = 1.0f - std::min(std::abs(values[i]), 1.0f);
						before[i] *= ridge * ridge;
						sum[i] += before[i] * size;
						before[i] = std::min(before[i] * 1.5f, 1.0f);
					}
				}
				else
				{
					// less of the finer ones where it's steep, as on slopes water ran down
					for (int i = 0; i < Run; ++i)
					{
						const float sx = steepX[i] + risesX[i], sy = steepY[i] + risesY[i];
						sum[i] += values[i] * size / (1.0f + 0.35f * (sx * sx + sy * sy));
						steepX[i] = sx * 0.8f - sy * 0.6f;
						steepY[i] = sx * 0.6f + sy * 0.8f;
					}
				}
				whole += size;
				size *= 0.5f;
				// turned each time, or the cells' lines show
				const double turnedX = atX * 0.8 - atY * 0.6, turnedAlong = alongX * 0.8 - alongY * 0.6;
				atY = (atX * 0.6 + atY * 0.8) * 2.03 + 17.17;
				alongY = (alongX * 0.6 + alongY * 0.8) * 2.03;
				atX = turnedX * 2.03 + 5.71;
				alongX = turnedAlong * 2.03;
			}
			const float all = layer.ridged ? 1.0f / whole : 2.0f / whole;
			for (int i = 0; i < std::min(Run, count - from); ++i)
				out[from + i] = sum[i] * all;
		}
	}

	GroundStack::GroundStack(const Heightmap& heightmap, const GroundSize& size, int slots, bool keeps) : grid_(heightmap.grid), size_(size), keeps_(keeps), slots_(static_cast<std::size_t>(std::max(slots, 1)))
	{
		for (const auto& layer : heightmap.layers)
		{
			auto& made = layers_.emplace_back(GroundLayer::Of(layer.settings), TileIndex(grid_, layer.tiles));
			reach_ += made.settings.shown && made.settings.OnSlopes();
		}
	}

	void GroundStack::Use(std::size_t layer, const LayerValues& values)
	{
		layers_[layer].values = &values;
	}

	void GroundStack::Lay(const Layer& layer, GroundPatch& patch) const
	{
		const auto& settings = layer.settings;
		const auto& rect = patch.rect;
		const auto count = rect.Size();
		auto read = [&](std::uint16_t channel, std::vector<float>& out) { return layer.values ? layer.values->Read(channel, rect, out) : layer.tiles.Read(channel, rect, out); };
		auto has = [&](std::uint16_t channel) { return layer.values ? layer.values->Has(channel) : layer.tiles.Has(channel); };
		const auto strength = static_cast<float>(settings.strength);
		const bool noisy = settings.kind == LayerKind::Noise;
		std::vector<float> noise;
		if (noisy)
		{
			noise.resize(count);
			auto row = [&](int y, int first, int points, float* out) { GroundNoise(settings, size_.sizeX * -0.5, y * size_.stepY - size_.sizeY * 0.5, size_.stepX, first, points, out); };
			static NoiseTiles kept;
			for (const auto tile : keeps_ ? TilesOn(grid_, rect) : std::vector<std::uint32_t>())
			{
				const auto whole = PointsOfTile(grid_, tile), part = rect.Within(whole);
				const auto values = kept.Of({settings.ridged, settings.noiseSize, settings.noiseDetail, settings.noiseSeed, size_.sizeX, size_.sizeY, size_.stepX, size_.stepY, grid_.tilePoints, tile}, [&] {
					std::vector<float> made(whole.Size());
					for (int y = whole.y; y < whole.endY; ++y)
						row(y, whole.x, whole.Width(), made.data() + whole.At(whole.x, y));
					return made;
				});
				for (int y = part.y; y < part.endY; ++y)
					std::copy_n(values->begin() + static_cast<std::ptrdiff_t>(whole.At(part.x, y)), part.Width(), noise.begin() + static_cast<std::ptrdiff_t>(rect.At(part.x, y)));
			}
			for (int y = rect.y; y < rect.endY && !keeps_; ++y)
				row(y, rect.x, rect.Width(), noise.data() + rect.At(rect.x, y));
		}

		// how much of it there is at each point, empty for all
		std::vector<float> cover;
		if (has(ChannelWeight))
			read(ChannelWeight, cover);
		if (settings.OnSlopes())
		{
			if (cover.empty())
				cover.assign(count, 1.0f);
			for (int y = rect.y; y < rect.endY; ++y)
			{
				const int below = std::max(y - 1, rect.y), above = std::min(y + 1, rect.endY - 1);
				for (int x = rect.x; x < rect.endX; ++x)
				{
					const int left = std::max(x - 1, rect.x), right = std::min(x + 1, rect.endX - 1);
					const double dx = right > left ? (patch.heights[rect.At(right, y)] - patch.heights[rect.At(left, y)]) / ((right - left) * size_.stepX) : 0.0;
					const double dy = above > below ? (patch.heights[rect.At(x, above)] - patch.heights[rect.At(x, below)]) / ((above - below) * size_.stepY) : 0.0;
					const auto at = rect.At(x, y);
					const double steep = std::atan(std::hypot(dx, dy)) * 180.0 / std::numbers::pi + (noisy ? noise[at] * SlopeRagged : 0.0);
					double here = 1.0;
					if (settings.steepFrom > 0.0)
						here *= SmoothStep((steep - settings.steepFrom) / SlopeSoft + 0.5);
					if (settings.steepTo < 90.0)
						here *= 1.0 - SmoothStep((steep - settings.steepTo) / SlopeSoft + 0.5);
					cover[at] *= static_cast<float>(here);
				}
			}
		}
		auto covered = [&](std::size_t at) { return cover.empty() ? strength : cover[at] * strength; };

		std::vector<float> values;
		if (settings.affects & GroundLayer::Heights)
		{
			bool any = false;
			if (noisy)
			{
				values.resize(count);
				const auto height = static_cast<float>(settings.noiseHeight);
				for (std::size_t i = 0; i < count; ++i)
					values[i] = noise[i] * height;
				any = true;
			}
			else
			{
				any = read(ChannelHeight, values);
				// all of an elevation or of what's painted in place of what's below it, the tiles it hasn't are flat
				any = any || (settings.replaces && settings.kind != LayerKind::Other && has(ChannelHeight));
				if (settings.ranged)
				{
					const auto low = static_cast<float>(settings.low), range = static_cast<float>(settings.high - settings.low);
					for (auto& value : values)
						value = low + value * range;
				}
			}
			if (any)
			{
				for (std::size_t i = 0; i < count; ++i)
				{
					auto& height = patch.heights[i];
					height += (settings.replaces ? values[i] - height : values[i]) * covered(i);
				}
			}
		}
		if ((settings.affects & GroundLayer::Holes) && !noisy && strength > 0.0f && has(ChannelHoles) && read(ChannelHoles, values))
		{
			if (patch.holes.empty())
				patch.holes.assign(count, 0.0f);
			for (std::size_t i = 0; i < count; ++i)
				patch.holes[i] = std::clamp(patch.holes[i] + values[i], 0.0f, 1.0f);
		}
		if (!(settings.affects & GroundLayer::Materials))
			return;
		std::vector<std::pair<std::size_t, std::vector<float>>> laid;
		if (noisy)
		{
			auto& amounts = laid.emplace_back(static_cast<std::size_t>(settings.slot), std::vector<float>(count)).second;
			for (std::size_t i = 0; i < count; ++i)
				amounts[i] = settings.OnSlopes() ? 1.0f : static_cast<float>(SmoothStep(noise[i] * 2.5 + 0.5));
		}
		else
		{
			for (std::size_t slot = 0; slot < slots_; ++slot)
			{
				const auto channel = static_cast<std::uint16_t>(ChannelMaterial + slot);
				if (has(channel) && read(channel, values))
					laid.emplace_back(slot, std::move(values));
			}
		}
		std::erase_if(laid, [&](const auto& each) { return each.first >= slots_; });
		if (laid.empty())
			return;
		// over what's there by as much as it has at a point
		std::vector<float> left(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			float sum = 0.0f;
			for (const auto& [slot, amounts] : laid)
				sum += amounts[i];
			left[i] = 1.0f - std::min(sum, 1.0f) * covered(i);
		}
		for (auto& amounts : patch.amounts)
		{
			for (std::size_t i = 0; i < amounts.size(); ++i)
				amounts[i] *= left[i];
		}
		for (const auto& [slot, from] : laid)
		{
			if (!slot)
				continue;
			auto& amounts = patch.amounts[slot];
			if (amounts.empty())
				amounts.assign(count, 0.0f);
			for (std::size_t i = 0; i < count; ++i)
				amounts[i] += from[i] * covered(i);
		}
	}

	GroundPatch GroundStack::Patch(const PointRect& rect) const
	{
		GroundPatch patch;
		patch.rect = rect.Grown(reach_).Within(PointsOf(grid_));
		patch.heights.assign(patch.rect.Size(), 0.0f);
		patch.amounts.resize(slots_);
		for (const auto& layer : layers_)
		{
			if (layer.settings.shown)
				Lay(layer, patch);
		}
		if (patch.rect == rect)
			return patch;
		auto cut = [&](std::vector<float>& values) {
			if (values.empty())
				return;
			for (int y = rect.y; y < rect.endY; ++y)
				std::copy_n(values.begin() + static_cast<std::ptrdiff_t>(patch.rect.At(rect.x, y)), rect.Width(), values.begin() + static_cast<std::ptrdiff_t>(rect.At(rect.x, y)));
			values.resize(rect.Size());
		};
		cut(patch.heights);
		cut(patch.holes);
		for (auto& amounts : patch.amounts)
			cut(amounts);
		patch.rect = rect;
		return patch;
	}

	void PutTiles(const HeightGrid& grid, std::vector<HeightTilePtr>& tiles, std::span<const MadeTile> made)
	{
		const auto across = hammermesh::TilesAcross(grid.pointsX, grid.tilePoints);
		auto key = [](std::uint32_t tile, std::uint16_t channel) { return static_cast<std::uint64_t>(channel) << 32 | tile; };
		std::unordered_map<std::uint64_t, std::size_t> places;
		places.reserve(tiles.size() + made.size());
		for (std::size_t i = 0; i < tiles.size(); ++i)
			places.emplace(key(tiles[i]->y * across + tiles[i]->x, tiles[i]->channel), i);
		for (const auto& each : made)
		{
			const auto found = places.find(key(each.tile, each.channel));
			if (found == places.end())
			{
				if (!each.made)
					continue;
				places.emplace(key(each.tile, each.channel), tiles.size());
				tiles.push_back(each.made);
				continue;
			}
			auto& tile = tiles[found->second];
			if (each.made)
			{
				if (!(*tile == *each.made))
					tile = each.made;
				continue;
			}
			// the last one comes in its place, so few of a file's blocks change
			const auto at = found->second;
			places.erase(found);
			if (at + 1 != tiles.size())
			{
				tiles[at] = std::move(tiles.back());
				places[key(tiles[at]->y * across + tiles[at]->x, tiles[at]->channel)] = at;
			}
			tiles.pop_back();
		}
	}

	HeightTilePtr TileOf(const HeightGrid& grid, std::uint32_t tile, std::uint16_t channel, std::span<const float> values)
	{
		if (std::ranges::all_of(values, [](float value) { return value == 0.0f; }))
			return nullptr;
		const auto across = hammermesh::TilesAcross(grid.pointsX, grid.tilePoints);
		return std::make_shared<const HeightTile>(HeightTile::Of(tile % across, tile / across, channel, values));
	}

	void AddResult(const HeightGrid& grid, std::uint32_t tile, GroundPatch&& patch, std::vector<MadeTile>& out)
	{
		out.push_back({tile, ChannelHeight, TileOf(grid, tile, ChannelHeight, patch.heights)});
		// the compiler takes them to 255ths, and rounded ones pack well
		auto rounded = [](std::vector<float>& values) {
			for (auto& value : values)
				value = std::nearbyint(std::clamp(value, 0.0f, 1.0f) * 256.0f) / 256.0f;
		};
		rounded(patch.holes);
		out.push_back({tile, ChannelHoles, TileOf(grid, tile, ChannelHoles, patch.holes)});
		for (std::size_t slot = 1; slot < patch.amounts.size(); ++slot)
		{
			const auto channel = static_cast<std::uint16_t>(ChannelMaterial + slot);
			rounded(patch.amounts[slot]);
			out.push_back({tile, channel, TileOf(grid, tile, channel, patch.amounts[slot])});
		}
	}

	void PutTogether(Heightmap& heightmap, const GroundSize& size, int slots, std::span<const std::uint32_t> tiles)
	{
		// noise for all of a big one is more than's worth keeping
		const GroundStack stack(heightmap, size, slots, tiles.size() <= 64);
		std::vector<std::vector<MadeTile>> made(tiles.size());
		ForEach(tiles.size(), 1, tiles.size() > 1 ? Threads::All : Threads::One, [&](std::size_t i) {
			AddResult(heightmap.grid, tiles[i], stack.Patch(PointsOfTile(heightmap.grid, tiles[i])), made[i]);
		});
		std::vector<MadeTile> all;
		for (auto& some : made)
			std::ranges::move(some, std::back_inserter(all));
		PutTiles(heightmap.grid, heightmap.result, all);
	}

	void PutTogether(Heightmap& heightmap, const GroundSize& size, int slots)
	{
		// slots there aren't any more
		std::erase_if(heightmap.result, [&](const HeightTilePtr& tile) { return tile->channel >= ChannelMaterial + std::max(slots, 1); });
		PutTogether(heightmap, size, slots, TilesOn(heightmap.grid, PointsOf(heightmap.grid)));
	}

	void PutTogether(Object& object)
	{
		const auto* found = std::get_if<HeightmapPtr>(&object.shape);
		if (!found || !HasPoints(*found))
			return;
		auto heightmap = **found;
		PutTogether(heightmap, GroundSizeOf(object, heightmap.grid), static_cast<int>(GroundMaterials(object).size()));
		auto made = std::make_shared<const Heightmap>(std::move(heightmap));
		KnowWhole(made);
		object.shape = std::move(made);
	}

	bool HasPoints(const HeightmapPtr& heightmap)
	{
		return heightmap && heightmap->grid.tilePoints && std::min(heightmap->grid.pointsX, heightmap->grid.pointsY) > 1 && std::max(heightmap->grid.pointsX, heightmap->grid.pointsY) <= 65536;
	}

	namespace
	{
		Kept<Heightmap, bool>& Wholes()
		{
			static Kept<Heightmap, bool> wholes;
			return wholes;
		}
	}

	bool KnownWhole(const HeightmapPtr& heightmap)
	{
		return Wholes().Find(heightmap) != nullptr;
	}

	void KnowWhole(const HeightmapPtr& heightmap)
	{
		Wholes().Put(heightmap, true);
	}

	HeightmapPtr WithAllLayers(const HeightmapPtr& heightmap, const GroundSize& size, int slots)
	{
		if (!HasPoints(heightmap) || KnownWhole(heightmap))
			return heightmap;
		HeightLayer rest{LayerSettings(LayerKind::Other, NextLayerId(*heightmap)), {}};
		SetSetting(rest.settings, "name", "Base");
		if (heightmap->layers.empty())
			rest.tiles = heightmap->result;
		else
		{
			// only heights, the materials come out much the same
			const auto& grid = heightmap->grid;
			const auto tiles = TilesOn(grid, PointsOf(grid));
			const TileIndex result(grid, heightmap->result);
			const GroundStack stack(*heightmap, size, slots, false);
			std::vector<HeightTilePtr> made(tiles.size());
			ForEach(tiles.size(), 1, Threads::All, [&](std::size_t t) {
				const auto rect = PointsOfTile(grid, tiles[t]);
				std::vector<float> heights;
				result.Read(ChannelHeight, rect, heights);
				const auto* tile = result.Find(ChannelHeight, tiles[t]);
				const float near = (tile ? tile->step * 0.51f : 0.0f) + 1.0f / 256.0f;
				const auto gives = stack.Patch(rect).heights;
				bool same = true;
				for (std::size_t i = 0; i < heights.size(); ++i)
				{
					heights[i] -= gives[i];
					same = same && std::abs(heights[i]) <= near;
				}
				if (!same)
					made[t] = TileOf(grid, tiles[t], ChannelHeight, heights);
			});
			std::ranges::copy_if(made, std::back_inserter(rest.tiles), [](const HeightTilePtr& tile) { return tile != nullptr; });
		}
		if (rest.tiles.empty())
		{
			KnowWhole(heightmap);
			return heightmap;
		}
		auto more = *heightmap;
		more.layers.push_back(std::move(rest));
		return std::make_shared<const Heightmap>(std::move(more));
	}

	namespace
	{
		int PointsFor(double size, double spacing)
		{
			return static_cast<int>(std::clamp(std::round(size / spacing), 1.0, MostGroundPoints - 1.0)) + 1;
		}

		void SetSize(Settings& settings, const HeightGrid& grid, double spacing)
		{
			SetSetting(settings, "size", TextOf((grid.pointsX - 1) * spacing) + " " + TextOf((grid.pointsY - 1) * spacing));
			SetSetting(settings, "spacing", TextOf(spacing));
		}
	}

	Object MakeGround(double sizeX, double sizeY, double spacing, std::span<const std::string> materials)
	{
		spacing = std::max(spacing, 1.0e-3);
		Heightmap heightmap;
		heightmap.grid = {static_cast<std::uint32_t>(PointsFor(sizeX, spacing)), static_cast<std::uint32_t>(PointsFor(sizeY, spacing)), 256, 0};
		heightmap.layers.push_back({LayerSettings(LayerKind::Paint, 1), {}});
		Settings settings;
		SetSize(settings, heightmap.grid, spacing);
		SetSetting(settings, "order", "0");
		SetGroundMaterials(settings, materials);
		Object object;
		object.id = Id::New();
		object.name = "Heightmap";
		object.shape = std::make_shared<const Heightmap>(std::move(heightmap));
		object.settings = std::make_shared<const Settings>(std::move(settings));
		return object;
	}

	void ResizeGround(Object& object, double sizeX, double sizeY, double spacing)
	{
		const auto* found = std::get_if<HeightmapPtr>(&object.shape);
		if (!found || !HasPoints(*found))
			return;
		const auto before = GroundSizeOf(object, (*found)->grid);
		const auto all = WithAllLayers(*found, before, static_cast<int>(GroundMaterials(object).size()));
		const auto& was = *all;
		spacing = std::max(spacing, 1.0e-3);
		const bool sameSteps = std::abs(before.stepX - spacing) < spacing * 1.0e-9 && std::abs(before.stepY - spacing) < spacing * 1.0e-9;
		auto points = [&](double size, std::uint32_t had) {
			int count = PointsFor(size, spacing);
			// as many more on both sides
			if (sameSteps && (count - static_cast<int>(had)) % 2 != 0)
				count += count < MostGroundPoints ? 1 : -1;
			return static_cast<std::uint32_t>(count);
		};
		Heightmap heightmap;
		heightmap.grid = {points(sizeX, was.grid.pointsX), points(sizeY, was.grid.pointsY), was.grid.tilePoints ? was.grid.tilePoints : 256, 0};
		if (sameSteps && heightmap.grid.pointsX == was.grid.pointsX && heightmap.grid.pointsY == was.grid.pointsY)
			return;
		auto settings = object.settings ? *object.settings : Settings();
		SetSize(settings, heightmap.grid, spacing);
		object.settings = std::make_shared<const Settings>(std::move(settings));
		const auto after = GroundSizeOf(object, heightmap.grid);

		const auto old = PointsOf(was.grid);
		const auto tiles = TilesOn(heightmap.grid, PointsOf(heightmap.grid));
		// a point's place among the old ones
		auto oldX = [&](int x) { return sameSteps ? x - (static_cast<int>(heightmap.grid.pointsX) - old.endX) / 2 : (x * after.stepX - after.sizeX * 0.5 + before.sizeX * 0.5) / before.stepX; };
		auto oldY = [&](int y) { return sameSteps ? y - (static_cast<int>(heightmap.grid.pointsY) - old.endY) / 2 : (y * after.stepY - after.sizeY * 0.5 + before.sizeY * 0.5) / before.stepY; };
		// past its edge the ground goes on for a bit
		constexpr double Fade = 48.0;
		for (const auto& layer : was.layers)
		{
			auto& made = heightmap.layers.emplace_back(layer.settings, std::vector<HeightTilePtr>());
			const TileIndex index(was.grid, layer.tiles);
			for (const auto channel : index.Channels())
			{
				const bool heights = channel == ChannelHeight;
				std::vector<HeightTilePtr> some(tiles.size());
				ForEach(tiles.size(), 1, Threads::All, [&](std::size_t t) {
					const auto rect = PointsOfTile(heightmap.grid, tiles[t]);
					auto clamped = [](double at, int end) { return std::clamp(at, 0.0, end - 1.0); };
					PointRect from{static_cast<int>(clamped(oldX(rect.x), old.endX)), static_cast<int>(clamped(oldY(rect.y), old.endY)),
						static_cast<int>(clamped(oldX(rect.endX - 1), old.endX)) + 1, static_cast<int>(clamped(oldY(rect.endY - 1), old.endY)) + 1};
					from = from.Grown(3).Within(old);
					std::vector<float> values;
					if (!index.Read(channel, from, values))
						return;
					std::vector<float> out(rect.Size());
					for (int y = rect.y; y < rect.endY; ++y)
					{
						const double v = oldY(y), inV = clamped(v, old.endY);
						for (int x = rect.x; x < rect.endX; ++x)
						{
							const double u = oldX(x), inU = clamped(u, old.endX), past = std::hypot(u - inU, v - inV);
							// a hair past the last point is on it
							if (past > (heights ? Fade : 1.0e-6))
								continue;
							const float value = Between(inU, inV, heights, [&](int px, int py) {
								return values[from.At(std::clamp(px, from.x, from.endX - 1), std::clamp(py, from.y, from.endY - 1))];
							});
							out[rect.At(x, y)] = heights ? value * static_cast<float>(1.0 - SmoothStep(past / Fade)) : value;
						}
					}
					some[t] = TileOf(heightmap.grid, tiles[t], channel, out);
				});
				std::ranges::copy_if(some, std::back_inserter(made.tiles), [](const HeightTilePtr& tile) { return tile != nullptr; });
			}
		}
		object.shape = std::make_shared<const Heightmap>(std::move(heightmap));
		PutTogether(object);
	}

	std::vector<HeightTilePtr> TilesOfPicture(const HeightGrid& grid, const HeightPicture& picture)
	{
		const auto tiles = TilesOn(grid, PointsOf(grid));
		if (picture.width < 1 || picture.height < 1 || picture.values.size() < static_cast<std::size_t>(picture.width) * static_cast<std::size_t>(picture.height))
			return {};
		std::vector<HeightTilePtr> made(tiles.size());
		const double perX = (picture.width - 1.0) / (grid.pointsX - 1.0), perY = (picture.height - 1.0) / (grid.pointsY - 1.0);
		auto pixel = [&](int x, int y) {
			x = std::clamp(x, 0, picture.width - 1);
			y = std::clamp(y, 0, picture.height - 1);
			return static_cast<float>(picture.values[static_cast<std::size_t>(y) * static_cast<std::size_t>(picture.width) + static_cast<std::size_t>(x)]) / 65535.0f;
		};
		// a smaller heightmap takes the middle of all the pixels round a point
		const int roundX = static_cast<int>(std::ceil(perX * 0.5 - 0.5)), roundY = static_cast<int>(std::ceil(perY * 0.5 - 0.5));
		ForEach(tiles.size(), 1, Threads::All, [&](std::size_t t) {
			const auto rect = PointsOfTile(grid, tiles[t]);
			std::vector<float> values(rect.Size());
			for (int y = rect.y; y < rect.endY; ++y)
			{
				const double v = (static_cast<int>(grid.pointsY) - 1 - y) * perY;
				for (int x = rect.x; x < rect.endX; ++x)
				{
					const double u = x * perX;
					float sum = 0.0f;
					for (int j = -roundY; j <= roundY; ++j)
					{
						for (int i = -roundX; i <= roundX; ++i)
							sum += roundX > 0 || roundY > 0 ? Between(u + i, v + j, false, pixel) : Between(u, v, true, pixel);
					}
					values[rect.At(x, y)] = std::clamp(sum / static_cast<float>((2 * roundX + 1) * (2 * roundY + 1)), 0.0f, 1.0f);
				}
			}
			const auto across = hammermesh::TilesAcross(grid.pointsX, grid.tilePoints);
			made[t] = std::make_shared<const HeightTile>(HeightTile::Of(tiles[t] % across, tiles[t] / across, ChannelHeight, values));
		});
		return made;
	}
}

#include "editor_qt/logic/live_heights.h"

#include "editor/bounds.h"
#include "editor/runs.h"
#include "editor/terrain_brush.h"
#include "editor_qt/logic/live_meshes.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numeric>
#include <set>
#include <utility>

namespace gmx::editor
{
	using hammermesh::ChannelHeight;
	using hammermesh::ChannelHoles;
	using hammermesh::ChannelMaterial;
	using math::Vector3d;

	namespace
	{
		/// A cell this many pixels wide is made of four
		constexpr double WidestCell = 6.0;
		/// Pieces made in one go while the views move
		constexpr int MostAtOnce = 48;
		/// Texels a unit, before the shader lays the materials
		constexpr double Texels = 4.0;

		const HeightmapPtr* HeightmapOf(const ObjectPtr& object)
		{
			const auto* found = object ? std::get_if<HeightmapPtr>(&object->shape) : nullptr;
			return found && HasPoints(*found) ? found : nullptr;
		}

		bool SameGrid(const Heightmap& a, const Heightmap& b)
		{
			return a.grid.pointsX == b.grid.pointsX && a.grid.pointsY == b.grid.pointsY && a.grid.tilePoints == b.grid.tilePoints;
		}

		/// Where a tile isn't the same any more, a rounding aside
		PointRect ChangedIn(const PointRect& tile, const HeightTile* before, const HeightTile* after)
		{
			PointRect changed;
			const float near = std::max(before ? before->step : 0.0f, after ? after->step : 0.0f) * 0.75f;
			for (int y = tile.y; y < tile.endY; ++y)
			{
				int first = tile.endX, last = tile.x - 1;
				for (int x = tile.x; x < tile.endX; ++x)
				{
					const auto at = tile.At(x, y);
					if (std::abs((before ? (*before)[at] : 0.0f) - (after ? (*after)[at] : 0.0f)) > near)
					{
						first = std::min(first, x);
						last = x;
					}
				}
				if (first <= last)
					changed.Add({first, y, last + 1, y + 1});
			}
			return changed;
		}

		/// By tile
		std::vector<PointRect> ChangedTiles(const hammermesh::HeightGrid& grid, const TileIndex& before, const TileIndex& after)
		{
			std::set<std::uint16_t> channels;
			for (const auto* index : {&before, &after})
			{
				for (const auto channel : index->Channels())
					channels.insert(channel);
			}
			const auto tiles = TilesOn(grid, PointsOf(grid));
			std::vector<PointRect> changed(tiles.size());
			std::vector<std::uint32_t> other;
			for (const auto tile : tiles)
			{
				if (std::ranges::any_of(channels, [&](std::uint16_t channel) { return before.Find(channel, tile) != after.Find(channel, tile); }))
					other.push_back(tile);
			}
			ForEach(other.size(), 1, other.size() > 2 ? Threads::All : Threads::One, [&](std::size_t i) {
				for (const auto channel : channels)
				{
					const auto *a = before.Find(channel, other[i]), *b = after.Find(channel, other[i]);
					if (a != b)
						changed[other[i]].Add(ChangedIn(PointsOfTile(grid, other[i]), a, b));
				}
			});
			return changed;
		}
	}

	/// How much of each material a chunk has. The compiled map blends the most of them over all of one
	class LiveHeights::Totals
	{
	public:
		std::vector<std::size_t> SlotsOf(const Ground& ground, const Key& key)
		{
			const auto count = ground.materials.size();
			std::vector<std::size_t> slots(count);
			std::iota(slots.begin(), slots.end(), std::size_t(0));
			if (count <= MostChunkMaterials)
				return slots;
			const auto points = PointsOf(ground.heightmap->grid);
			// the chunk a small piece is in, or a bigger one by its own points
			const int stride = 1 << key.level, chunk = std::max(Cells * stride, ground.chunkCells);
			const int cx = key.x * Cells * stride / chunk, cy = key.y * Cells * stride / chunk;
			std::shared_ptr<Of> found;
			{
				const std::scoped_lock lock(mutex_);
				auto& of = made_[{&ground, chunk, cx, cy}];
				if (!of)
					of = std::make_shared<Of>();
				found = of;
			}
			std::call_once(found->once, [&] {
				const auto rect = PointRect{cx * chunk, cy * chunk, (cx + 1) * chunk + 1, (cy + 1) * chunk + 1}.Within(points);
				const int every = std::max(chunk / 128, 1);
				auto& totals = found->totals;
				totals.assign(count, 0.0);
				for (std::size_t slot = 1; slot < count; ++slot)
				{
					const auto channel = static_cast<std::uint16_t>(ChannelMaterial + slot);
					if (!ground.tiles.Has(channel))
						continue;
					const int tilePoints = static_cast<int>(ground.heightmap->grid.tilePoints);
					for (const auto tile : TilesOn(ground.heightmap->grid, rect))
					{
						const auto* from = ground.tiles.Find(channel, tile);
						if (!from)
							continue;
						const auto whole = PointsOfTile(ground.heightmap->grid, tile), part = rect.Within(whole);
						for (int y = (part.y + every - 1) / every * every; y < part.endY; y += every)
						{
							for (int x = (part.x + every - 1) / every * every; x < part.endX; x += every)
								totals[slot] += (*from)[static_cast<std::size_t>(y % tilePoints) * static_cast<std::size_t>(whole.Width()) + static_cast<std::size_t>(x % tilePoints)];
						}
					}
				}
				const double all = std::ceil(rect.Width() / static_cast<double>(every)) * std::ceil(rect.Height() / static_cast<double>(every));
				totals[0] = std::max(all - std::accumulate(totals.begin() + 1, totals.end(), 0.0), 0.0);
				// a sum's rounding
				if (totals[0] < 1.0 / 256.0)
					totals[0] = 0.0;
			});
			std::ranges::stable_sort(slots, std::ranges::greater(), [&](std::size_t slot) { return found->totals[slot]; });
			slots.resize(MostChunkMaterials);
			std::ranges::sort(slots);
			return slots;
		}

	private:
		struct Of
		{
			std::once_flag once;
			std::vector<double> totals;
		};
		std::mutex mutex_;
		std::map<std::tuple<const Ground*, int, int, int>, std::shared_ptr<Of>> made_;
	};

	LiveHeights::~LiveHeights()
	{
		Clear();
	}

	void LiveHeights::Free(const Piece& piece)
	{
		if (piece.mesh)
			target_.FreeMesh(piece.mesh);
		if (piece.wires)
			target_.FreeMarks(piece.wires);
	}

	void LiveHeights::Drop(Ground& ground, bool place)
	{
		for (const auto& [key, piece] : ground.pieces)
			Free(piece);
		ground.pieces.clear();
		if (place && ground.place)
			target_.FreePlace(std::exchange(ground.place, 0));
	}

	void LiveHeights::Clear()
	{
		for (auto& [id, ground] : grounds_)
			Drop(ground, true);
		grounds_.clear();
	}

	void LiveHeights::Touch(Id id)
	{
		const auto& object = editor_.Shown(id);
		if (HeightmapOf(object) && !editor_.IsHidden(*object))
			grounds_[id].stale = true;
		else if (const auto found = grounds_.find(id); found != grounds_.end())
		{
			// gone from the compiled map too
			if (found->second.heightmap)
				target_.HideGround(PlaceOf(found->second), {});
			Drop(found->second, true);
			grounds_.erase(found);
		}
	}

	void LiveHeights::See(const ViewState& view, const Camera& camera)
	{
		eyes_[&view] = {camera, view.height, updates_};
	}

	void LiveHeights::SetLevel(Table objects)
	{
		level_ = std::move(objects);
		for (auto& [id, ground] : grounds_)
		{
			// what's drawn has the ones before in it
			for (const auto& [chunk, by] : std::exchange(ground.moved, {}))
				ground.others.push_back(chunk);
			ground.stale = true;
		}
	}

	PointRect LiveHeights::RectOf(const Ground& ground, const Key& key) const
	{
		const int size = Cells << key.level;
		return PointRect{key.x * size, key.y * size, (key.x + 1) * size + 1, (key.y + 1) * size + 1}.Within(PointsOf(ground.heightmap->grid));
	}

	bool LiveHeights::AllCovered(const Ground& ground, const PointRect& rect) const
	{
		if (ground.levels.empty())
			return false;
		for (int y = rect.y / ground.chunkCells; y * ground.chunkCells < rect.endY - 1; ++y)
		{
			for (int x = rect.x / ground.chunkCells; x * ground.chunkCells < rect.endX - 1; ++x)
			{
				if (!ground.levels[static_cast<std::size_t>(y * ground.chunksX + x)])
					return false;
			}
		}
		return true;
	}

	bool LiveHeights::IsWanted(const Ground& ground, const Key& key) const
	{
		if (!key.level)
			return true;
		const auto rect = RectOf(ground, key);
		if (AllCovered(ground, rect))
			return true;
		const auto grid = ground.heightmap->grid;
		Box own;
		for (const auto tile : TilesOn(grid, rect))
		{
			own.low.z = std::min<double>(own.low.z, ground.ranges[tile].first);
			own.high.z = std::max<double>(own.high.z, ground.ranges[tile].second);
		}
		own.low.x = rect.x * ground.size.stepX - ground.size.sizeX * 0.5;
		own.low.y = rect.y * ground.size.stepY - ground.size.sizeY * 0.5;
		own.high.x = (rect.endX - 1) * ground.size.stepX - ground.size.sizeX * 0.5;
		own.high.y = (rect.endY - 1) * ground.size.stepY - ground.size.sizeY * 0.5;
		Box box;
		for (int i = 0; i < 8; ++i)
			box.Add(math::VectorTransform(own.Corner(i), *ground.matrix));
		const double wide = (1 << key.level) * std::max(ground.size.stepX * Length(ground.matrix->Column(0)), ground.size.stepY * Length(ground.matrix->Column(1)));
		for (const auto& [view, eye] : eyes_)
		{
			double pixel = eye.camera.UnitsPerPixel(eye.height);
			if (!eye.camera.orthographic)
				pixel *= std::sqrt(box.DistanceSqr(eye.camera.Position())) / eye.camera.distance;
			if (wide > pixel * WidestCell)
				return false;
		}
		return true;
	}

	void LiveHeights::Want(const Ground& ground, const Key& key, std::vector<Key>& out) const
	{
		if (IsWanted(ground, key))
		{
			out.push_back(key);
			return;
		}
		for (int i = 0; i < 4; ++i)
		{
			const Key child{key.level - 1, key.x * 2 + (i & 1), key.y * 2 + (i >> 1)};
			if (const auto rect = RectOf(ground, child); rect.Width() > 1 && rect.Height() > 1)
				Want(ground, child, out);
		}
	}

	void LiveHeights::Change(Ground& ground, const Key& key, int& left, std::vector<Key>& gone, std::vector<Key>& come)
	{
		const bool has = ground.pieces.contains(key);
		if (IsWanted(ground, key))
		{
			if (has)
				return;
			if (left <= 0)
				return;
			--left;
			come.push_back(key);
			// all there is inside it
			for (const auto& [other, piece] : ground.pieces)
			{
				const int up = key.level - other.level;
				if (up > 0 && other.x >> up == key.x && other.y >> up == key.y)
					gone.push_back(other);
			}
			return;
		}
		std::vector<Key> inside;
		if (has)
		{
			if (left <= 0)
				return;
			Want(ground, key, inside);
			// a part of the way
			if (static_cast<int>(inside.size()) > left)
			{
				inside.clear();
				for (int i = 0; i < 4; ++i)
				{
					const Key child{key.level - 1, key.x * 2 + (i & 1), key.y * 2 + (i >> 1)};
					if (const auto rect = RectOf(ground, child); rect.Width() > 1 && rect.Height() > 1)
						inside.push_back(child);
				}
			}
			left -= static_cast<int>(inside.size());
			gone.push_back(key);
			come.insert(come.end(), inside.begin(), inside.end());
			return;
		}
		for (int i = 0; i < 4; ++i)
		{
			const Key child{key.level - 1, key.x * 2 + (i & 1), key.y * 2 + (i >> 1)};
			if (const auto rect = RectOf(ground, child); rect.Width() > 1 && rect.Height() > 1)
				Change(ground, child, left, gone, come);
		}
	}

	LiveHeights::Made LiveHeights::Make(const Ground& ground, const Key& key, Totals& totals, const MarkColors* wires) const
	{
		Made made;
		const auto rect = RectOf(ground, key);
		if (AllCovered(ground, rect))
			return made;
		const auto& size = ground.size;
		const auto& grid = ground.heightmap->grid;
		const int stride = 1 << key.level, tilePoints = static_cast<int>(grid.tilePoints);
		const auto across = hammermesh::TilesAcross(grid.pointsX, grid.tilePoints);
		const int lastX = static_cast<int>(grid.pointsX) - 1, lastY = static_cast<int>(grid.pointsY) - 1;
		// points past the last repeat it, as in the compiled map's chunks
		const int columns = (rect.Width() - 1 + stride - 1) / stride + 1, rows = (rect.Height() - 1 + stride - 1) / stride + 1;
		auto pointX = [&](int i) { return std::clamp(rect.x + i * stride, 0, lastX); };
		auto pointY = [&](int j) { return std::clamp(rect.y + j * stride, 0, lastY); };
		// with a row more on each side
		const int wide = columns + 2;
		auto at = [&](int i, int j) { return static_cast<std::size_t>((j + 1) * wide + i + 1); };
		auto read = [&](std::uint16_t channel, std::vector<float>& out) {
			out.assign(static_cast<std::size_t>(wide) * static_cast<std::size_t>(rows + 2), 0.0f);
			if (!ground.tiles.Has(channel))
				return false;
			for (int j = -1; j <= rows; ++j)
			{
				const int y = pointY(j);
				const HeightTile* tile = nullptr;
				int now = -1;
				std::size_t row = 0;
				for (int i = -1; i <= columns; ++i)
				{
					const int x = pointX(i), column = x / tilePoints;
					if (column != now)
					{
						now = column;
						tile = ground.tiles.Find(channel, static_cast<std::uint32_t>(y / tilePoints) * across + static_cast<std::uint32_t>(column));
						row = static_cast<std::size_t>(y % tilePoints) * static_cast<std::size_t>(std::min(tilePoints, lastX + 1 - column * tilePoints));
					}
					if (tile)
						out[at(i, j)] = (*tile)[row + static_cast<std::size_t>(x % tilePoints)];
				}
			}
			return true;
		};
		std::vector<float> heights;
		read(ChannelHeight, heights);
		if (!ground.moved.empty())
		{
			for (int j = -1; j <= rows; ++j)
			{
				for (int i = -1; i <= columns; ++i)
				{
					const int x = pointX(i), y = pointY(j), cells = ground.chunkCells;
					// one between chunks is in both
					for (int k = 0; k < 4; ++k)
					{
						const int chunkX = (x - (k & 1)) / cells, chunkY = (y - (k >> 1)) / cells;
						if (((k & 1) && x % cells) || ((k >> 1) && y % cells) || x < (k & 1) || y < k >> 1 || chunkX >= ground.chunksX || chunkY >= ground.chunksY)
							continue;
						const auto by = ground.moved.find(chunkY * ground.chunksX + chunkX);
						if (by == ground.moved.end())
							continue;
						heights[at(i, j)] += by->second[static_cast<std::size_t>((y - chunkY * cells) * (cells + 1) + x - chunkX * cells)];
						break;
					}
				}
			}
		}
		made.used = totals.SlotsOf(ground, key);
		std::vector<std::vector<float>> amounts(made.used.size());
		std::vector<float> first;
		if (made.used.size() > 1)
		{
			first.assign(heights.size(), 1.0f);
			for (std::size_t slot = 1; slot < ground.materials.size(); ++slot)
			{
				std::vector<float> values;
				if (!read(static_cast<std::uint16_t>(ChannelMaterial + slot), values))
					continue;
				for (std::size_t i = 0; i < values.size(); ++i)
					first[i] = std::max(first[i] - values[i], 0.0f);
				if (const auto found = std::ranges::find(made.used, slot); found != made.used.end())
					amounts[static_cast<std::size_t>(found - made.used.begin())] = std::move(values);
			}
			if (made.used.front() == 0)
				amounts.front() = std::move(first);
		}
		// a coarse cell is a hole where at least half of its fine ones are
		std::vector<std::uint8_t> holes;
		if (ground.tiles.Has(ChannelHoles))
		{
			std::vector<float> values;
			const auto around = PointRect{rect.x, rect.y, rect.endX, rect.endY};
			if (ground.tiles.Read(ChannelHoles, around, values))
			{
				holes.assign(static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows), 0);
				for (int j = 0; j + 1 < rows; ++j)
				{
					for (int i = 0; i + 1 < columns; ++i)
					{
						int count = 0, all = 0;
						for (int y = pointY(j); y < pointY(j + 1); ++y)
						{
							for (int x = pointX(i); x < pointX(i + 1); ++x)
							{
								++all;
								count += values[around.At(x, y)] + values[around.At(x + 1, y)] + values[around.At(x, y + 1)] + values[around.At(x + 1, y + 1)] > 2.0f;
							}
						}
						holes[static_cast<std::size_t>(j * columns + i)] = count * 2 >= std::max(all, 1);
					}
				}
			}
		}

		auto place = [&](int i, int j) { return Vector3d{pointX(i) * size.stepX - size.sizeX * 0.5, pointY(j) * size.stepY - size.sizeY * 0.5, heights[at(i, j)]}; };
		made.corner = {rect.x * size.stepX - size.sizeX * 0.5, rect.y * size.stepY - size.sizeY * 0.5, heights[at(0, 0)]};
		const auto& scale = ground.object->placement.scale;
		const Vector3d less{1.0 / std::max(scale.x * scale.x, 1.0e-12), 1.0 / std::max(scale.y * scale.y, 1.0e-12), 1.0 / std::max(scale.z * scale.z, 1.0e-12)};
		made.part = std::make_unique<SurfacePart>();
		auto& vertices = made.part->vertices;
		auto& indices = made.part->indices;
		vertices.reserve(static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows) + static_cast<std::size_t>(2 * (columns + rows)));
		float low = heights[at(0, 0)], high = low;
		for (int j = 0; j < rows; ++j)
		{
			for (int i = 0; i < columns; ++i)
			{
				auto& vertex = vertices.emplace_back();
				const auto point = place(i, j);
				low = std::min(low, heights[at(i, j)]);
				high = std::max(high, heights[at(i, j)]);
				vertex.place = (point - made.corner).ToFloat();
				const double dx = (heights[at(i + 1, j)] - heights[at(i - 1, j)]) / std::max((pointX(i + 1) - pointX(i - 1)) * size.stepX, 1.0e-9);
				const double dy = (heights[at(i, j + 1)] - heights[at(i, j - 1)]) / std::max((pointY(j + 1) - pointY(j - 1)) * size.stepY, 1.0e-9);
				const Vector3d normal{-dx * less.x, -dy * less.y, less.z};
				vertex.normal = (normal / Length(Vector3d{normal.x * scale.x, normal.y * scale.y, normal.z * scale.z})).ToFloat();
				vertex.texel[0] = static_cast<float>(vertex.place.x * Texels);
				vertex.texel[1] = static_cast<float>(-vertex.place.y * Texels);
				if (made.used.size() < 2)
					continue;
				// each laid over those before it by its weight
				std::array<double, MostChunkMaterials> part{}, weight{};
				double sum = 0.0;
				for (std::size_t k = 0; k < made.used.size(); ++k)
					sum += part[k] = amounts[k].empty() ? 0.0 : amounts[k][at(i, j)];
				if (sum <= 0.0)
					part[0] = sum = 1.0;
				double left = 1.0;
				for (std::size_t k = made.used.size(); k-- > 1;)
				{
					weight[k] = left > 1.0e-6 ? std::clamp(part[k] / sum / left, 0.0, 1.0) : 0.0;
					left *= 1.0 - weight[k];
				}
				auto byte = [](double value) { return static_cast<std::uint32_t>(std::lround(value * 255.0)); };
				vertex.blend = byte(weight[3]) << 24 | byte(weight[1]) << 8 | byte(weight[2]);
			}
		}
		const bool mirrored = scale.x * scale.y * scale.z < 0.0;
		auto triangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) { indices.insert(indices.end(), {a, mirrored ? c : b, mirrored ? b : c}); };
		auto vertex = [&](int i, int j) { return static_cast<std::uint32_t>(j * columns + i); };
		auto gone = [&](int i, int j) {
			return (!holes.empty() && holes[static_cast<std::size_t>(j * columns + i)]) || Covered(ground, std::min(pointX(i) + stride / 2, lastX - 1), std::min(pointY(j) + stride / 2, lastY - 1));
		};
		for (int j = 0; j + 1 < rows; ++j)
		{
			for (int i = 0; i + 1 < columns; ++i)
			{
				if (gone(i, j))
					continue;
				// clockwise from above
				triangle(vertex(i, j), vertex(i + 1, j + 1), vertex(i + 1, j));
				triangle(vertex(i, j), vertex(i, j + 1), vertex(i + 1, j + 1));
			}
		}
		if (indices.empty())
		{
			made.part.reset();
			return made;
		}
		// hang from its edges, and from those next to the compiled map's chunks, over the cracks
		const auto down = static_cast<float>(std::min(std::max(size.stepX, size.stepY) * stride, high - low + 64.0));
		auto skirt = [&](int i, int j, int nextI, int nextJ) {
			const auto a = vertex(i, j), b = vertex(nextI, nextJ), under = static_cast<std::uint32_t>(vertices.size());
			for (const auto from : {a, b})
			{
				auto lowered = vertices[from];
				lowered.place.z -= down;
				vertices.push_back(lowered);
			}
			indices.insert(indices.end(), {a, b, under + 1, a, under + 1, under, a, under + 1, b, a, under, under + 1});
		};
		for (int i = 0; i + 1 < columns; ++i)
		{
			if (!gone(i, 0))
				skirt(i, 0, i + 1, 0);
			if (!gone(i, rows - 2))
				skirt(i, rows - 1, i + 1, rows - 1);
		}
		for (int j = 0; j + 1 < rows; ++j)
		{
			if (!gone(0, j))
				skirt(0, j, 0, j + 1);
			if (!gone(columns - 2, j))
				skirt(columns - 1, j, columns - 1, j + 1);
		}
		if (!ground.levels.empty())
		{
			auto covered = [&](int i, int j) { return Covered(ground, std::min(pointX(i) + stride / 2, lastX - 1), std::min(pointY(j) + stride / 2, lastY - 1)); };
			for (int j = 0; j + 1 < rows; ++j)
			{
				for (int i = 0; i + 1 < columns; ++i)
				{
					if (i + 2 < columns && covered(i, j) != covered(i + 1, j))
						skirt(i + 1, j, i + 1, j + 1);
					if (j + 2 < rows && covered(i, j) != covered(i, j + 1))
						skirt(i, j + 1, i + 1, j + 1);
				}
			}
		}
		if (wires)
		{
			constexpr int Every = 4;
			auto mark = [&](int i, int j) { made.wires.push_back({vertices[vertex(i, j)].place, wires->wire}); };
			for (int j = 0; j < rows; ++j)
			{
				for (int i = 0; i < columns; ++i)
				{
					if (i + 1 < columns && j % Every == 0 && !gone(i, std::min(j, rows - 2)))
						mark(i, j), mark(i + 1, j);
					if (j + 1 < rows && i % Every == 0 && !gone(std::min(i, columns - 2), j))
						mark(i, j), mark(i, j + 1);
				}
			}
		}
		return made;
	}

	GroundPlace LiveHeights::PlaceOf(const Ground& ground)
	{
		const auto start = math::VectorTransform(Vector3d{ground.size.sizeX * -0.5, ground.size.sizeY * -0.5, 0.0}, MatrixOf(ground.object->placement));
		return {start, static_cast<int>(ground.heightmap->grid.pointsX), static_cast<int>(ground.heightmap->grid.pointsY)};
	}

	std::vector<float> LiveHeights::MovedIn(const Ground& ground, const GroundPlace& place, const ObjectPtr& was, int chunk) const
	{
		const int side = ground.chunkCells + 1;
		auto moved = target_.LevelHeights(place, chunk);
		if (moved.size() != static_cast<std::size_t>(side) * static_cast<std::size_t>(side))
			return std::vector<float>(static_cast<std::size_t>(side) * static_cast<std::size_t>(side));
		const auto& heightmap = **HeightmapOf(was);
		const auto points = PointsOf(heightmap.grid);
		const PointRect rect{chunk % ground.chunksX * ground.chunkCells, chunk / ground.chunksX * ground.chunkCells, chunk % ground.chunksX * ground.chunkCells + side, chunk / ground.chunksX * ground.chunkCells + side};
		const auto in = rect.Within(points);
		std::vector<float> before;
		TileIndex(heightmap.grid, heightmap.result).Read(ChannelHeight, in, before);
		const auto scale = static_cast<float>(was->placement.scale.z);
		for (int y = rect.y; y < rect.endY; ++y)
		{
			for (int x = rect.x; x < rect.endX; ++x)
			{
				auto& by = moved[rect.At(x, y)];
				by = by / scale - before[in.At(std::min(x, in.endX - 1), std::min(y, in.endY - 1))];
				// the compiled map's heights are to a 16th
				if (std::abs(by * scale) < 0.07f)
					by = 0.0f;
			}
		}
		return moved;
	}

	PointRect LiveHeights::AskLevel(Ground& ground)
	{
		const auto before = std::move(ground.levels);
		ground.levels.clear();
		const auto& grid = ground.heightmap->grid;
		const auto place = PlaceOf(ground);
		auto has = target_.LevelGround(place);
		const auto& was = level_ ? level_->Find(ground.object->id) : ObjectPtr();
		const auto* heightmap = HeightmapOf(was);
		if (has.size() == static_cast<std::size_t>(ground.chunksX) * static_cast<std::size_t>(ground.chunksY) && heightmap && SameGrid(**heightmap, *ground.heightmap) &&
			was->settings == ground.object->settings && was->placement == ground.object->placement &&
			!(editor_.Carried() && editor_.IsSelected(*ground.object)))
		{
			// but for the ones that changed since
			if (*heightmap != ground.heightmap)
			{
				for (const auto& rect : ChangedTiles(grid, TileIndex(grid, (*heightmap)->result), ground.tiles))
				{
					if (rect.Empty())
						continue;
					for (int y = std::max(rect.y - 1, 0) / ground.chunkCells; y < ground.chunksY && y * ground.chunkCells <= rect.endY; ++y)
					{
						for (int x = std::max(rect.x - 1, 0) / ground.chunkCells; x < ground.chunksX && x * ground.chunkCells <= rect.endX; ++x)
						{
							auto& here = has[static_cast<std::size_t>(y * ground.chunksX + x)];
							if (here && !ground.moved.contains(y * ground.chunksX + x))
								ground.moved.emplace(y * ground.chunksX + x, MovedIn(ground, place, was, y * ground.chunksX + x));
							here = 0;
						}
					}
				}
			}
			target_.HideGround(place, has);
			ground.levels = std::move(has);
		}
		else if (!has.empty())
			target_.HideGround(place, {});
		PointRect changed;
		for (const int chunk : std::exchange(ground.others, {}))
		{
			const int x = chunk % ground.chunksX, y = chunk / ground.chunksX;
			changed.Add({x * ground.chunkCells, y * ground.chunkCells, (x + 1) * ground.chunkCells + 1, (y + 1) * ground.chunkCells + 1});
		}
		for (int y = 0; y < ground.chunksY; ++y)
		{
			for (int x = 0; x < ground.chunksX; ++x)
			{
				const auto at = static_cast<std::size_t>(y * ground.chunksX + x);
				if ((before.empty() ? 0 : before[at]) != (ground.levels.empty() ? 0 : ground.levels[at]))
					changed.Add({x * ground.chunkCells, y * ground.chunkCells, (x + 1) * ground.chunkCells + 1, (y + 1) * ground.chunkCells + 1});
			}
		}
		return changed.Within(PointsOf(grid));
	}

	void LiveHeights::Take(Id id, Ground& ground)
	{
		ground.stale = false;
		const auto& object = editor_.Shown(id);
		const auto& heightmap = *HeightmapOf(object);
		const auto size = GroundSizeOf(*object, heightmap->grid);
		auto materials = GroundMaterials(*object);
		const bool fresh = !ground.heightmap || !SameGrid(*ground.heightmap, *heightmap) || !(ground.size == size) || ground.materials != materials || ground.object->placement.scale != object->placement.scale;
		std::vector<PointRect> changed;
		TileIndex tiles;
		if (fresh || ground.heightmap != heightmap)
			tiles = TileIndex(heightmap->grid, heightmap->result);
		if (fresh)
		{
			Drop(ground, false);
			ground.moved.clear();
			ground.others.clear();
		}
		else if (ground.heightmap != heightmap)
			changed = ChangedTiles(heightmap->grid, ground.tiles, tiles);
		if (fresh || ground.heightmap != heightmap)
		{
			ground.tiles = std::move(tiles);
			const auto all = TilesOn(heightmap->grid, PointsOf(heightmap->grid));
			ground.ranges.resize(all.size());
			ForEach(all.size(), 64, fresh ? Threads::All : Threads::One, [&](std::size_t i) {
				if (!fresh && changed[i].Empty())
					return;
				const auto* tile = ground.tiles.Find(ChannelHeight, all[i]);
				if (!tile)
				{
					ground.ranges[i] = {0.0f, 0.0f};
					return;
				}
				const auto [low, high] = std::ranges::minmax(tile->numbers);
				ground.ranges[i] = {tile->base + static_cast<float>(low) * tile->step, tile->base + static_cast<float>(high) * tile->step};
			});
		}
		ground.object = object;
		ground.heightmap = heightmap;
		ground.size = size;
		ground.materials = std::move(materials);
		ground.chunkCells = GroundChunkCells(size);
		const int cellsX = static_cast<int>(heightmap->grid.pointsX) - 1, cellsY = static_cast<int>(heightmap->grid.pointsY) - 1;
		ground.chunksX = (cellsX - 1) / ground.chunkCells + 1;
		ground.chunksY = (cellsY - 1) / ground.chunkCells + 1;
		ground.top = 0;
		while (Cells << ground.top < std::max(cellsX, cellsY))
			++ground.top;
		ground.matrix = std::make_unique<const math::Matrix3x4d>(MatrixOf(object->placement));
		changed.push_back(AskLevel(ground));
		// an edge's normals are from the points past it too
		for (auto& [key, piece] : ground.pieces)
		{
			const auto rect = RectOf(ground, key).Grown((1 << key.level) + 1);
			piece.stale = piece.stale || std::ranges::any_of(changed, [&](const PointRect& each) { return !each.Empty() && !each.Within(rect).Empty(); });
		}
	}

	void LiveHeights::Update(bool wires, const MarkColors& colors)
	{
		++updates_;
		std::erase_if(eyes_, [&](const auto& each) { return each.second.seen + 256 < updates_; });
		if (wires != wires_)
		{
			// lines are only made once a view shows them
			wires_ = wires_ || wires;
			if (wires)
			{
				for (auto& [id, ground] : grounds_)
					Drop(ground, false);
			}
		}
		const auto by = editor_.Carried();
		Totals totals;
		for (auto& [id, ground] : grounds_)
		{
			if (ground.stale)
				Take(id, ground);
			auto matrix = MatrixOf(ground.object->placement);
			if (by && editor_.IsSelected(*ground.object))
				matrix = math::ConcatTransforms(*by, matrix);
			if (!ground.place)
				ground.place = target_.MakePlace(matrix);
			else
				target_.SetPlace(ground.place, matrix);
			ground.matrix = std::make_unique<const math::Matrix3x4d>(matrix);

			std::vector<Key> gone, come;
			int left = ground.pieces.empty() ? 1 << 20 : MostAtOnce;
			Change(ground, {ground.top, 0, 0}, left, gone, come);
			for (const auto& [key, piece] : ground.pieces)
			{
				if (piece.stale && std::ranges::find(gone, key) == gone.end())
				{
					gone.push_back(key);
					come.push_back(key);
				}
			}
			if (come.empty())
				continue;
			std::vector<Made> made(come.size());
			ForEach(come.size(), 1, come.size() > 1 ? Threads::All : Threads::One, [&](std::size_t i) { made[i] = Make(ground, come[i], totals, wires_ ? &colors : nullptr); });
			std::vector<Piece> old;
			for (const auto& key : gone)
			{
				old.push_back(ground.pieces.at(key));
				ground.pieces.erase(key);
			}
			const Vector3d start{ground.size.sizeX * -0.5, ground.size.sizeY * -0.5, 0.0};
			for (std::size_t i = 0; i < come.size(); ++i)
			{
				auto& piece = ground.pieces[come[i]];
				if (!made[i].part)
					continue;
				std::vector<std::string> names;
				std::vector<int> numbers;
				for (const auto slot : made[i].used)
				{
					names.push_back(ground.materials[slot]);
					numbers.push_back(static_cast<int>(slot));
				}
				piece.mesh = target_.MakeGround(ground.place, made[i].corner, start, names, numbers, *made[i].part);
				if (!made[i].wires.empty())
					piece.wires = target_.MakeMarks(ground.place, made[i].corner, MarkKind::Lines, MarkLayer::Wire, made[i].wires);
			}
			for (const auto& piece : old)
				Free(piece);
		}
	}
}

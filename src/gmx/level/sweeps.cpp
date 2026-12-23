#include "gmx/level/sweeps.h"

#include "gmx/level/level.h"

#include <algorithm>
#include <cmath>

namespace gmx::level
{
	std::size_t BuiltSweeps::Bytes() const
	{
		auto bytes = sizeof(*this) + vertices.capacity() * sizeof(gmxsweep::Vertex);
		for (const auto& part : parts)
			bytes += sizeof(part) + part.indices.capacity() * sizeof(std::uint32_t);
		for (const auto& list : runs)
			bytes += list.capacity() * sizeof(Run);
		return bytes;
	}

	bool Sweeps::Load(gmxsweep::Data data, std::size_t materialCount, std::string& error)
	{
		if (!gmxsweep::Valid(data, materialCount, &error))
			return false;
		data_ = std::move(data);
		materialCount_ = materialCount;
		bounds_.clear();
		index_.clear();
		overhang_ = 0.0;
		extent_ = {{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
		for (std::uint32_t c = 0; c < data_.cells.size(); ++c)
		{
			const auto& cell = data_.cells[c];
			auto corner = CornerOf(c);
			partition::Bounds bounds{corner + math::Vector3d{cell.boundsMin[0], cell.boundsMin[1], cell.boundsMin[2]},
				corner + math::Vector3d{cell.boundsMax[0], cell.boundsMax[1], cell.boundsMax[2]}};
			bounds_.push_back(bounds);
			index_[Key(cell.index[0], cell.index[1])] = c;
			for (std::size_t axis = 0; axis < 2; ++axis)
			{
				overhang_ = std::max({overhang_, corner[axis] - bounds.min[axis], bounds.max[axis] - (corner[axis] + gmxmap::SweepCellSize)});
			}
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				extent_.min[axis] = std::min(extent_.min[axis], bounds.min[axis]);
				extent_.max[axis] = std::max(extent_.max[axis], bounds.max[axis]);
			}
		}
		return true;
	}

	math::Vector3d Sweeps::CornerOf(std::uint32_t cell) const
	{
		const auto& record = data_.cells[cell];
		return {record.index[0] * gmxmap::SweepCellSize, record.index[1] * gmxmap::SweepCellSize, record.base};
	}

	std::shared_ptr<const BuiltSweeps> Sweeps::Built(std::uint32_t cell) const
	{
		{
			std::scoped_lock lock(mutex_);
			auto found = held_.find(cell);
			if (found != held_.end())
			{
				found->second.used = ++clock_;
				return found->second.built;
			}
		}
		// made outside the lock: two threads after the same cell both make it, and one's is kept
		gmxsweep::Cell made;
		gmxsweep::Build(data_, cell, made, materialCount_);
		AddRecipes(cell, recipe::Detail::Near, made);
		auto built = std::make_shared<BuiltSweeps>();
		built->corner = CornerOf(cell);
		built->vertices = std::move(made.vertices);
		built->parts = std::move(made.parts);
		built->runs.resize(built->parts.size());
		for (std::size_t p = 0; p < built->parts.size(); ++p)
		{
			const auto& indices = built->parts[p].indices;
			auto& runs = built->runs[p];
			for (std::size_t first = 0; first < indices.size(); first += static_cast<std::size_t>(BuiltSweeps::TrianglesPerRun) * 3)
			{
				BuiltSweeps::Run run{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
				auto last = std::min(indices.size(), first + static_cast<std::size_t>(BuiltSweeps::TrianglesPerRun) * 3);
				for (auto i = first; i < last; ++i)
				{
					const auto& position = built->vertices[indices[i]].position;
					for (int axis = 0; axis < 3; ++axis)
					{
						run.min[axis] = std::min(run.min[axis], position[axis]);
						run.max[axis] = std::max(run.max[axis], position[axis]);
					}
				}
				runs.push_back(run);
			}
		}
		auto bytes = built->Bytes();

		std::scoped_lock lock(mutex_);
		auto [found, added] = held_.try_emplace(cell);
		if (!added)
		{
			found->second.used = ++clock_;
			return found->second.built;
		}
		found->second = {built, ++clock_};
		heldBytes_ += bytes;
		++made_;
		if (heldBytes_ > Budget)
		{
			// down to three quarters, the least recently used first. Those still in use stay alive with their users
			std::vector<std::pair<std::uint64_t, std::uint32_t>> order;
			for (const auto& [index, held] : held_)
			{
				if (index != cell)
					order.emplace_back(held.used, index);
			}
			std::ranges::sort(order);
			for (const auto& [used, index] : order)
			{
				if (heldBytes_ <= Budget * 3 / 4)
					break;
				auto at = held_.find(index);
				heldBytes_ -= at->second.built->Bytes();
				held_.erase(at);
			}
		}
		return built;
	}

	void Sweeps::AddRecipes(std::uint32_t cell, recipe::Detail detail, gmxsweep::Cell& made) const
	{
		const auto& record = data_.cells[cell];
		recipes.Add(0, record.index[0], record.index[1], record.base, record.sweepCount, detail, made);
	}

	BuiltSweeps Sweeps::Plain(std::uint32_t cell) const
	{
		gmxsweep::Cell made;
		gmxsweep::Build(data_, cell, made, materialCount_);
		AddRecipes(cell, recipe::Detail::Plain, made);
		BuiltSweeps built;
		built.corner = CornerOf(cell);
		built.vertices = std::move(made.vertices);
		built.parts = std::move(made.parts);
		return built;
	}

	BuiltSweeps Sweeps::Far(const std::vector<std::uint32_t>& cells, const gmxsweep::FarDetail& detail, bool withRecipes, const math::Vector3d& corner) const
	{
		gmxsweep::Cell made;
		for (auto cell : cells)
		{
			auto first = made.vertices.size();
			gmxsweep::BuildFar(data_, cell, detail, made);
			if (withRecipes)
				AddRecipes(cell, recipe::Detail::Far, made);
			auto offset = CornerOf(cell) - corner;
			for (auto v = first; v < made.vertices.size(); ++v)
			{
				for (std::size_t axis = 0; axis < 3; ++axis)
					made.vertices[v].position[axis] = static_cast<float>(made.vertices[v].position[axis] + offset[axis]);
			}
		}
		BuiltSweeps built;
		built.corner = corner;
		built.vertices = std::move(made.vertices);
		built.parts = std::move(made.parts);
		return built;
	}

	std::vector<std::pair<std::uint32_t, bool>> Sweeps::MaterialsOf(std::uint32_t cell) const
	{
		std::vector<std::pair<std::uint32_t, bool>> materials;
		auto add = [&](std::uint32_t material, bool collides) {
			for (auto& [have, any] : materials)
			{
				if (have == material)
				{
					any = any || collides;
					return;
				}
			}
			materials.emplace_back(material, collides);
		};
		const auto& record = data_.cells[cell];
		for (auto s = record.sweepFirst; s < record.sweepFirst + record.sweepCount; ++s)
		{
			const auto& sweep = data_.sweeps[s];
			const auto& profile = data_.profiles[sweep.profile];
			for (auto k = profile.sectionFirst; k < profile.sectionFirst + profile.sectionCount; ++k)
			{
				auto material = data_.sections[k].material;
				add(material != gmxmap::NoIndex ? material : sweep.material, (sweep.flags & gmxmap::SweepCollides) != 0);
			}
		}
		for (auto s = record.shapeFirst; s < record.shapeFirst + record.shapeCount; ++s)
			add(data_.shapes[s].material, (data_.shapes[s].flags & gmxmap::SweepCollides) != 0);
		return materials;
	}

	std::uint64_t Sweeps::Made() const
	{
		std::scoped_lock lock(mutex_);
		return made_;
	}

	std::size_t Sweeps::Bytes() const
	{
		auto bytes = data_.profiles.capacity() * sizeof(gmxmap::SweepProfile) + data_.sections.capacity() * sizeof(gmxmap::SweepSection) +
			data_.points.capacity() * sizeof(gmxmap::SweepPoint) + data_.cells.capacity() * sizeof(gmxmap::SweepCell) +
			data_.sweeps.capacity() * sizeof(gmxmap::Sweep) + data_.rows.capacity() * sizeof(gmxmap::SweepRow) +
			data_.shapes.capacity() * sizeof(gmxmap::SweepShape) + data_.shapeData.capacity() + bounds_.capacity() * sizeof(partition::Bounds);
		std::scoped_lock lock(mutex_);
		return bytes + heldBytes_ + recipes.Bytes();
	}

	GroundLightPoint GroundLightIn(const Level& level, std::uint32_t chunkIndex, const math::Vector3d& point)
	{
		const auto& chunk = level.chunks[chunkIndex];
		const auto& heightmap = level.HeightmapOf(chunk);
		double cells = heightmap.record.chunkCells;
		auto local = heightmap.Local(point);
		return {chunkIndex, std::clamp(local.x - chunk.record.x * cells, 0.0, cells), std::clamp(local.y - chunk.record.y * cells, 0.0, cells)};
	}

	GroundLightPoint GroundLightAt(const Level& level, const math::Vector3d& point, std::uint32_t hint)
	{
		// whether a chunk has the point over it, and ground there
		auto over = [&](const Chunk& chunk, bool& ground) {
			if (chunk.record.flags & gmxmap::ChunkEmpty)
				return false;
			const auto& heightmap = level.HeightmapOf(chunk);
			double cells = heightmap.record.chunkCells;
			auto local = heightmap.Local(point);
			double u = local.x - chunk.record.x * cells, v = local.y - chunk.record.y * cells;
			if (u < 0.0 || v < 0.0 || u > cells || v > cells)
				return false;
			auto i = static_cast<std::uint32_t>(std::min(u, cells - 1.0)), j = static_cast<std::uint32_t>(std::min(v, cells - 1.0));
			ground = !level.IsHole(chunk, i, j);
			return true;
		};
		bool ground = false;
		if (hint < level.chunks.size() && over(level.chunks[hint], ground) && ground)
			return GroundLightIn(level, hint, point);
		// the later a heightmap, the higher it is where they overlap
		std::uint32_t best = gmxmap::NoIndex, any = gmxmap::NoIndex;
		for (const auto* chunk : level.ChunksAt(point.x, point.y))
		{
			if (!over(*chunk, ground))
				continue;
			auto index = static_cast<std::uint32_t>(chunk - level.chunks.data());
			any = index;
			if (ground)
				best = index;
		}
		if (best == gmxmap::NoIndex)
			best = any;
		return best == gmxmap::NoIndex ? GroundLightPoint{} : GroundLightIn(level, best, point);
	}
}

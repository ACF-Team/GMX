#include "gmx/level/level.h"

#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <execution>
#include <format>
#include <numbers>
#include <numeric>
#include <utility>

namespace gmx::level
{
	namespace
	{
		/// A map's lumps, each read from its source the first time it's wanted
		class Lumps
		{
		public:
			explicit Lumps(const LumpSource& source) : source_(source) {}

			/// Null when it can't be read, with why in error
			const gmxmap::Bytes* Get(int lump, std::string& error)
			{
				auto at = static_cast<std::size_t>(lump);
				if (!read_[at])
				{
					read_[at] = true;
					if (!source_(lump, data_[at], error))
						return nullptr;
				}
				return &data_[at];
			}

			/// Lets go of a lump once it's read
			void Drop(int lump) { gmxmap::Bytes().swap(data_[static_cast<std::size_t>(lump)]); }

		private:
			const LumpSource& source_;
			std::array<gmxmap::Bytes, gmxmap::LumpCount> data_;
			std::array<bool, gmxmap::LumpCount> read_{};
		};

		template <class T>
		bool Read(Lumps& lumps, int lump, std::vector<T>& out, std::string& error)
		{
			const auto* data = lumps.Get(lump, error);
			if (!data)
				return false;
			if (data->size() % sizeof(T) != 0)
			{
				error = std::format("lump {} is {} bytes, not a whole number of {} byte records", lump, data->size(), sizeof(T));
				return false;
			}
			out = gmxmap::RecordsOf<T>(*data);
			lumps.Drop(lump);
			return true;
		}

		/// Where a vertex's fields past its shape start
		constexpr std::size_t ShapeBytes = offsetof(gmxmap::Vertex, uv);
		static_assert(sizeof(ShapeVertex) == ShapeBytes && offsetof(gmxmap::Vertex, normal) == offsetof(ShapeVertex, normal));

		struct FreeCompressor
		{
			void operator()(ZSTD_CCtx* context) const { ZSTD_freeCCtx(context); }
		};
		struct FreeDecompressor
		{
			void operator()(ZSTD_DCtx* context) const { ZSTD_freeDCtx(context); }
		};

		/// The bytes a mesh packs: its vertices from byte from on, a byte of every vertex at a time, then with indices its
		/// indices' low bytes and their high bytes
		std::size_t PlanesSize(const gmxmap::Mesh& mesh, std::size_t from, bool withIndices)
		{
			return static_cast<std::size_t>(mesh.vertexCount) * (sizeof(gmxmap::Vertex) - from) + (withIndices ? mesh.indexCount * 2ull : 0);
		}

		/// A mesh's planes as one zstd frame, from VERTICES and INDICES as the map stores them. Nullopt if it doesn't pack
		std::optional<std::vector<std::byte>> PackMesh(const gmxmap::Bytes& vertexLump, const gmxmap::Bytes& indexLump, const gmxmap::Mesh& mesh,
			std::size_t from, bool withIndices)
		{
			thread_local std::unique_ptr<ZSTD_CCtx, FreeCompressor> context(ZSTD_createCCtx());
			thread_local std::vector<std::byte> planes, packed;
			planes.resize(PlanesSize(mesh, from, withIndices));
			const auto* vertices = reinterpret_cast<const std::byte*>(vertexLump.data()) + static_cast<std::size_t>(mesh.vertexFirst) * sizeof(gmxmap::Vertex);
			std::size_t count = mesh.vertexCount;
			for (std::size_t b = from; b < sizeof(gmxmap::Vertex); ++b)
			{
				auto* plane = planes.data() + (b - from) * count;
				for (std::size_t v = 0; v < count; ++v)
					plane[v] = vertices[v * sizeof(gmxmap::Vertex) + b];
			}
			if (withIndices)
			{
				auto* low = planes.data() + count * (sizeof(gmxmap::Vertex) - from);
				auto* high = low + mesh.indexCount;
				for (std::uint32_t i = 0; i < mesh.indexCount; ++i)
				{
					std::uint32_t index;
					std::memcpy(&index, indexLump.data() + (static_cast<std::size_t>(mesh.indexFirst) + i) * sizeof(index), sizeof(index));
					low[i] = static_cast<std::byte>(index & 0xFF);
					high[i] = static_cast<std::byte>((index >> 8) & 0xFF);
				}
			}
			packed.resize(ZSTD_compressBound(planes.size()));
			auto size = ZSTD_compressCCtx(context.get(), packed.data(), packed.size(), planes.data(), planes.size(), 1);
			if (ZSTD_isError(size))
				return std::nullopt;
			return std::vector<std::byte>(packed.begin(), packed.begin() + static_cast<std::ptrdiff_t>(size));
		}

		std::atomic<std::shared_ptr<const Level>>& Loaded()
		{
			static std::atomic<std::shared_ptr<const Level>> level;
			return level;
		}

		std::atomic<LightRange (*)()> lightRangeSource = nullptr;

		/// The light's lumps in the range, and whether their counts fit the level's
		std::expected<void, std::string> ReadLight(Lumps& lumps, LightRange range, Level& level)
		{
			auto& light = level.light;
			light.range = range;
			if (range == LightRange::None)
				return {};
			bool hdr = range == LightRange::Hdr;
			std::string error;
			int lightmaps = hdr ? gmxmap::LightmapsHdrLump : gmxmap::LightmapsLump;
			int instances = hdr ? gmxmap::InstanceLightHdrLump : gmxmap::InstanceLightLump;
			int ambient = hdr ? gmxmap::AmbientHdrLump : gmxmap::AmbientLump;
			const auto* data = lumps.Get(lightmaps, error);
			if (!data || !gmxmap::ReadLightmaps(*data, light.lightmaps, &error))
				return std::unexpected(error);
			lumps.Drop(lightmaps);
			data = lumps.Get(instances, error);
			if (!data || !gmxmap::ReadInstanceLight(*data, light.instances, &error))
				return std::unexpected(error);
			lumps.Drop(instances);
			data = lumps.Get(ambient, error);
			if (!data || !gmxmap::ReadAmbient(*data, light.ambient, &error))
				return std::unexpected(error);
			lumps.Drop(ambient);
			if (!Read(lumps, hdr ? gmxmap::WorldLightsHdrLump : gmxmap::WorldLightsLump, light.worldLights, error))
				return std::unexpected(error);
			light.baked = !light.lightmaps.columns.empty() || !light.lightmaps.meshes.empty();
			// lit before it had a LOD tree: the tree goes, as it has no light
			if (light.Baked() && !level.lodMeshes.empty() && light.lightmaps.meshes.size() == level.meshes.size())
			{
				level.lodNodes.clear();
				level.lodMeshes.clear();
			}
			if (light.Baked() && (light.lightmaps.columns.size() != level.columns.size() ||
				light.lightmaps.meshes.size() != level.meshes.size() + level.lodMeshes.size()))
				return std::unexpected("its lightmaps don't match its columns and meshes");
			if (!light.instances.empty() && light.instances.size() != level.instances.size())
				return std::unexpected("its instance light doesn't match its instances");
			for (std::size_t m = 0; m < light.lightmaps.meshes.size(); ++m)
			{
				const auto& lightmap = light.lightmaps.meshes[m];
				const auto& mesh = m < level.meshes.size() ? level.meshes[m] : level.lodMeshes[m - level.meshes.size()];
				if (!lightmap.luxels.empty() && (lightmap.width != mesh.chartWidth || lightmap.height != mesh.chartHeight))
					return std::unexpected("a mesh's lightmap isn't its chart's size");
			}
			return {};
		}
	}

	std::vector<gmxmap::Lightmap> Light::TakeMeshLightmaps() const
	{
		if (!lightmaps.meshes.empty())
			return std::exchange(lightmaps.meshes, {});
		gmxmap::StoredLump again;
		const auto* from = &stored;
		if (stored.data.empty() && stored.entry.length > 0)
		{
			again.lump = stored.lump;
			again.entry = stored.entry;
			if (!reread || !reread(again))
				return {};
			from = &again;
		}
		gmxmap::Bytes lump;
		gmxmap::Lightmaps read;
		std::string error;
		if (!gmxmap::Unpack(*from, lump, &error))
			return {};
		gmxmap::Bytes().swap(again.data);
		if (!gmxmap::ReadLightmaps(lump, read, &error))
			return {};
		return std::move(read.meshes);
	}

	void SetLightRangeSource(LightRange (*source)())
	{
		lightRangeSource = source;
	}

	LightRange CurrentLightRange()
	{
		auto* source = lightRangeSource.load();
		return source ? source() : LightRange::None;
	}

	std::array<bool, gmxmap::LumpCount> UnreadLightLumps(LightRange range)
	{
		std::array<bool, gmxmap::LumpCount> unread{};
		for (int lump = gmxmap::LightmapsLump; lump <= gmxmap::WorldLightsHdrLump; ++lump)
		{
			bool hdrLump = (lump - gmxmap::LightmapsLump) % 2 == 1;
			bool wanted = (range == LightRange::Ldr && !hdrLump) || (range == LightRange::Hdr && hdrLump);
			unread[static_cast<std::size_t>(lump)] = !wanted;
		}
		return unread;
	}

	std::expected<std::shared_ptr<Level>, std::string> Level::Load(std::string name, gmxmap::Map map, LightRange range, VertexUse use)
	{
		auto entities = std::move(map.entities);
		LumpSource source = [&map](int lump, gmxmap::Bytes& out, std::string&) {
			out.swap(map.lumps[static_cast<std::size_t>(lump)].data);
			return true;
		};
		return Load(std::move(name), std::move(entities), source, range, use);
	}

	std::expected<std::shared_ptr<Level>, std::string> Level::Load(std::string name, std::string entities, const LumpSource& source,
		LightRange range, VertexUse use)
	{
		auto level = std::make_shared<Level>();
		level->name = std::move(name);
		level->entities = std::move(entities);
		Lumps map(source);
		std::string error;
		std::vector<gmxmap::World> worlds;
		if (!Read(map, gmxmap::WorldLump, worlds, error))
			return std::unexpected(error);
		if (worlds.size() != 1)
			return std::unexpected(std::format("WORLD holds {} records, not 1", worlds.size()));
		level->world = worlds.front();
		const auto& world = level->world;
		if (!(world.tileSize >= 1.0))
			return std::unexpected(std::format("its tile size is {}", world.tileSize));
		if (world.columnCount && (!(world.heightSpacing > 0.0) || world.samplesPerColumn < 2 ||
			std::abs((world.samplesPerColumn - 1) * world.heightSpacing - world.tileSize) > 1e-6))
			return std::unexpected("its heightfield's spacing doesn't fit its tiles");

		const auto* strings = map.Get(gmxmap::StringsLump, error);
		if (!strings || !gmxmap::ReadStrings(*strings, level->strings, &error))
			return std::unexpected(error);
		map.Drop(gmxmap::StringsLump);
		const auto* hullData = map.Get(gmxmap::HullDataLump, error);
		if (!hullData || !gmxmap::ReadHullData(*hullData, level->hullData, &error))
			return std::unexpected(error);
		map.Drop(gmxmap::HullDataLump);
		if (!Read(map, gmxmap::MaterialsLump, level->materials, error) || !Read(map, gmxmap::TilesLump, level->tiles, error) ||
			!Read(map, gmxmap::MeshesLump, level->meshes, error) || !Read(map, gmxmap::ModelsLump, level->models, error) ||
			!Read(map, gmxmap::ModelMeshesLump, level->modelMeshes, error) || !Read(map, gmxmap::HullsLump, level->hulls, error) ||
			!Read(map, gmxmap::PiecesLump, level->pieces, error) || !Read(map, gmxmap::InstancesLump, level->instances, error) ||
			!Read(map, gmxmap::SeasLump, level->seas, error) || !Read(map, gmxmap::LodNodesLump, level->lodNodes, error) ||
			!Read(map, gmxmap::LodMeshesLump, level->lodMeshes, error))
			return std::unexpected(error);
		if (level->tiles.size() != world.tileCount || level->seas.size() != world.seaCount)
			return std::unexpected("its counts don't match WORLD's");

		// VERTICES and INDICES stay as the map has them until what's kept of them is made
		const auto* vertexData = map.Get(gmxmap::VerticesLump, error);
		const auto* indexData = vertexData ? map.Get(gmxmap::IndicesLump, error) : nullptr;
		if (!indexData)
			return std::unexpected(error);
		const auto& vertexLump = *vertexData;
		const auto& indexLump = *indexData;
		if (vertexLump.size() % sizeof(gmxmap::Vertex) != 0 || indexLump.size() % sizeof(std::uint32_t) != 0)
			return std::unexpected("VERTICES or INDICES isn't a whole number of records");
		auto vertexAt = [&](std::size_t v) {
			gmxmap::Vertex vertex;
			std::memcpy(&vertex, vertexLump.data() + v * sizeof(vertex), sizeof(vertex));
			return vertex;
		};
		auto indexAt = [&](std::size_t i) {
			std::uint32_t index;
			std::memcpy(&index, indexLump.data() + i * sizeof(index), sizeof(index));
			return index;
		};

		// every index in range, so nothing past here checks
		auto within = [](std::uint64_t first, std::uint64_t count, std::size_t size) { return first + count <= size; };
		for (const auto& tile : level->tiles)
		{
			if (!within(tile.meshFirst, tile.meshCount, level->meshes.size()) ||
				!within(tile.instanceFirst, tile.instanceCount, level->instances.size()) ||
				!within(tile.pieceFirst, tile.pieceCount, level->pieces.size()))
				return std::unexpected("a tile's ranges are past their lumps");
		}
		// indices fit 16 bits, as the engine draws them
		auto meshFits = [&](const gmxmap::Mesh& mesh) {
			if (!within(mesh.vertexFirst, mesh.vertexCount, vertexLump.size() / sizeof(gmxmap::Vertex)) ||
				!within(mesh.indexFirst, mesh.indexCount, indexLump.size() / sizeof(std::uint32_t)) || mesh.material >= level->materials.size() ||
				mesh.vertexCount > 65536)
				return false;
			for (std::uint32_t i = 0; i < mesh.indexCount; ++i)
			{
				if (indexAt(mesh.indexFirst + i) >= mesh.vertexCount)
					return false;
			}
			return true;
		};
		for (const auto& mesh : level->meshes)
		{
			if (!meshFits(mesh))
				return std::unexpected("a mesh's ranges are past their lumps");
		}
		for (const auto& mesh : level->modelMeshes)
		{
			if (!meshFits(mesh))
				return std::unexpected("a model mesh's ranges are past their lumps");
		}
		for (const auto& mesh : level->lodMeshes)
		{
			if (!meshFits(mesh))
				return std::unexpected("a LOD mesh's ranges are past their lumps");
		}
		for (const auto& node : level->lodNodes)
		{
			if ((node.childCount && !within(node.firstChild, node.childCount, level->lodNodes.size())) ||
				!within(node.meshFirst, node.meshCount, level->lodMeshes.size()))
				return std::unexpected("a LOD node's ranges are past their lumps");
		}
		for (const auto& tile : level->tiles)
		{
			if (!level->lodNodes.empty() && tile.lodNode != gmxmap::NoIndex && tile.lodNode >= level->lodNodes.size())
				return std::unexpected("a tile's LOD node is past LOD_NODES");
		}
		for (const auto& model : level->models)
		{
			if (model.name >= level->strings.size())
				return std::unexpected("a model's name is past STRINGS");
			if (model.kind == gmxmap::EmbeddedModel && (!within(model.meshFirst, model.meshCount, level->modelMeshes.size()) ||
				!within(model.hullFirst, model.hullCount, level->hulls.size())))
				return std::unexpected("a model's ranges are past their lumps");
		}
		for (const auto& hull : level->hulls)
		{
			if (!within(hull.vertexFirst, hull.vertexCount, level->hullData.vertices.size()) ||
				!within(hull.planeFirst, hull.planeCount, level->hullData.planes.size()))
				return std::unexpected("a hull's ranges are past HULL_DATA");
		}
		for (const auto& piece : level->pieces)
		{
			if (piece.hull >= level->hulls.size() || (piece.faceMesh != gmxmap::NoIndex && piece.faceMesh >= level->meshes.size()))
				return std::unexpected("a piece's indices are past their lumps");
		}
		for (const auto& instance : level->instances)
		{
			if (instance.model >= level->models.size())
				return std::unexpected("an instance's model is past MODELS");
		}
		for (const auto& material : level->materials)
		{
			if (material.name >= level->strings.size() ||
				(material.surfaceProp != gmxmap::NoIndex && material.surfaceProp >= level->strings.size()))
				return std::unexpected("a material's strings are past STRINGS");
		}

		std::size_t shapesEnd = 0, indicesEnd = 0;
		for (const auto* list : {&level->meshes, &level->modelMeshes})
		{
			for (const auto& mesh : *list)
			{
				shapesEnd = std::max<std::size_t>(shapesEnd, std::size_t{mesh.vertexFirst} + mesh.vertexCount);
				indicesEnd = std::max<std::size_t>(indicesEnd, std::size_t{mesh.indexFirst} + mesh.indexCount);
			}
		}
		level->shapeVertices.resize(shapesEnd);
		for (std::size_t v = 0; v < shapesEnd; ++v)
			std::memcpy(&level->shapeVertices[v], vertexLump.data() + v * sizeof(gmxmap::Vertex), sizeof(ShapeVertex));
		level->indices.resize(indicesEnd);
		for (std::size_t i = 0; i < indicesEnd; ++i)
			level->indices[i] = static_cast<std::uint16_t>(indexAt(i));
		level->lodMeshBounds.reserve(level->lodMeshes.size());
		for (const auto& mesh : level->lodMeshes)
		{
			partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
			for (std::uint32_t v = 0; v < mesh.vertexCount; ++v)
			{
				auto vertex = vertexAt(std::size_t{mesh.vertexFirst} + v);
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					bounds.min[axis] = std::min(bounds.min[axis], static_cast<double>(vertex.position[axis]));
					bounds.max[axis] = std::max(bounds.max[axis], static_cast<double>(vertex.position[axis]));
				}
			}
			level->lodMeshBounds.push_back(bounds);
		}
		if (use == VertexUse::Drawn)
		{
			level->packedMeshes_.resize(level->meshes.size() + level->lodMeshes.size());
			std::vector<std::uint32_t> order(level->packedMeshes_.size());
			std::iota(order.begin(), order.end(), 0u);
			std::atomic<bool> packed = true;
			std::for_each(std::execution::par, order.begin(), order.end(), [&](std::uint32_t k) {
				bool lod = k >= level->meshes.size();
				const auto& mesh = lod ? level->lodMeshes[k - level->meshes.size()] : level->meshes[k];
				auto frame = PackMesh(vertexLump, indexLump, mesh, lod ? 0 : ShapeBytes, lod);
				if (frame)
					level->packedMeshes_[k] = std::move(*frame);
				else
					packed = false;
			});
			if (!packed)
				return std::unexpected("its meshes' vertices don't pack");
		}
		map.Drop(gmxmap::VerticesLump);
		map.Drop(gmxmap::IndicesLump);

		level->hullBounds.reserve(level->hulls.size());
		for (const auto& hull : level->hulls)
		{
			partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
			for (std::uint32_t v = 0; v < hull.vertexCount; ++v)
			{
				const auto& p = level->hullData.vertices[hull.vertexFirst + v].position;
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					bounds.min[axis] = std::min(bounds.min[axis], static_cast<double>(p[axis]));
					bounds.max[axis] = std::max(bounds.max[axis], static_cast<double>(p[axis]));
				}
			}
			level->hullBounds.push_back(bounds);
		}

		level->meshBounds.reserve(level->meshes.size());
		for (const auto& mesh : level->meshes)
		{
			partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
			for (std::uint32_t v = 0; v < mesh.vertexCount; ++v)
			{
				const auto shape = level->Shape(mesh.vertexFirst + v);
				const auto& p = shape.position;
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					bounds.min[axis] = std::min(bounds.min[axis], static_cast<double>(p[axis]));
					bounds.max[axis] = std::max(bounds.max[axis], static_cast<double>(p[axis]));
				}
			}
			level->meshBounds.push_back(bounds);
		}
		level->meshRuns.resize(level->meshes.size());
		for (std::size_t m = 0; m < level->meshes.size(); ++m)
		{
			const auto& mesh = level->meshes[m];
			level->meshRuns[m] = static_cast<std::uint32_t>(level->triangleRuns.size());
			if (!(mesh.flags & gmxmap::MeshCollides))
				continue;
			std::uint32_t triangles = mesh.indexCount / 3;
			for (std::uint32_t first = 0; first < triangles; first += Level::TrianglesPerRun)
			{
				Level::TriangleRun run{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
				for (std::uint32_t t = first; t < std::min(triangles, first + Level::TrianglesPerRun); ++t)
				{
					for (std::uint32_t k = 0; k < 3; ++k)
					{
						const auto shape = level->Shape(mesh.vertexFirst + level->indices[mesh.indexFirst + t * 3 + k]);
						for (std::size_t axis = 0; axis < 3; ++axis)
						{
							run.min[axis] = std::min(run.min[axis], shape.position[axis]);
							run.max[axis] = std::max(run.max[axis], shape.position[axis]);
						}
					}
				}
				level->triangleRuns.push_back(run);
			}
		}
		level->triangleRuns.shrink_to_fit();

		for (std::uint32_t i = 0; i < level->tiles.size(); ++i)
		{
			const auto& tile = level->tiles[i];
			level->tileIndex_.emplace(Key{tile.index[0], tile.index[1], tile.index[2]}, i);
		}
		level->IndexTiles();

		if (!Read(map, gmxmap::GroundsLump, level->grounds, error))
			return std::unexpected(error);
		if (level->grounds.empty())
			level->grounds.push_back({world.heightScale, world.heightOffset, 0.0, {}});
		const auto* columnData = map.Get(gmxmap::ColumnsLump, error);
		if (!columnData)
			return std::unexpected(error);
		const auto& columnLump = *columnData;
		if (columnLump.size() < static_cast<std::size_t>(world.columnCount) * sizeof(gmxmap::Column))
			return std::unexpected("COLUMNS is shorter than its records");
		level->columns.resize(world.columnCount);
		for (std::uint32_t i = 0; i < world.columnCount; ++i)
		{
			auto& column = level->columns[i];
			std::memcpy(&column.record, columnLump.data() + static_cast<std::size_t>(i) * sizeof(gmxmap::Column), sizeof(gmxmap::Column));
			if (column.record.material >= level->materials.size())
				return std::unexpected("a column's material is past MATERIALS");
			gmxmap::ColumnSamples samples;
			if (!gmxmap::ReadColumnSamples(columnLump, column.record.dataOffset, world.samplesPerColumn, samples, &error))
				return std::unexpected(error);
			column.heights = std::move(samples.heights);
			column.blend = std::move(samples.blend);
			column.holes = std::move(samples.holes);
			if (column.record.ground >= level->grounds.size())
				return std::unexpected("a column's ground is past GROUNDS");
		}
		map.Drop(gmxmap::ColumnsLump);
		{
			std::vector<std::pair<Key, std::uint32_t>> keyed;
			keyed.reserve(level->columns.size());
			for (std::uint32_t i = 0; i < level->columns.size(); ++i)
				keyed.emplace_back(Key{level->columns[i].record.index[0], level->columns[i].record.index[1], 0}, i);
			std::sort(keyed.begin(), keyed.end(),
				[](const auto& a, const auto& b) { return std::tie(a.first.x, a.first.y, a.second) < std::tie(b.first.x, b.first.y, b.second); });
			level->columnsAt_.reserve(keyed.size());
			for (std::size_t i = 0; i < keyed.size();)
			{
				auto key = keyed[i].first;
				auto first = static_cast<std::uint32_t>(level->columnsAt_.size());
				for (; i < keyed.size() && keyed[i].first == key; ++i)
					level->columnsAt_.push_back(&level->columns[keyed[i].second]);
				level->columnIndex_.emplace(key, std::pair(first, static_cast<std::uint32_t>(level->columnsAt_.size()) - first));
			}
		}

		auto grow = [&](const math::Vector3d& low, const math::Vector3d& high) {
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				level->extent.min[axis] = std::min(level->extent.min[axis], low[axis]);
				level->extent.max[axis] = std::max(level->extent.max[axis], high[axis]);
			}
		};
		for (const auto& tile : level->tiles)
		{
			auto bounds = level->BoundsOf(tile);
			grow(bounds.min, bounds.max);
		}
		for (const auto& column : level->columns)
		{
			math::Vector3d corner{column.record.index[0] * world.tileSize, column.record.index[1] * world.tileSize, 0.0};
			double a = level->HeightOf(column, column.record.heightMin);
			double b = level->HeightOf(column, column.record.heightMax);
			grow({corner.x, corner.y, std::min(a, b)}, {corner.x + world.tileSize, corner.y + world.tileSize, std::max(a, b)});
		}

		if (auto light = ReadLight(map, range, *level); !light)
			return std::unexpected(light.error());
		if (level->lodMeshes.empty())
		{
			level->lodMeshBounds = {};
			if (level->packedMeshes_.size() > level->meshes.size())
			{
				level->packedMeshes_.resize(level->meshes.size());
				level->packedMeshes_.shrink_to_fit();
			}
		}
		// the samples by grid cell, each from its cell's corner. The map's cells and samples go
		auto& ambient = level->light.ambient;
		constexpr std::uint32_t NoSample = 0xFFFFFFFF;
		struct Placed
		{
			Key key;
			std::uint32_t sample;
			std::uint16_t position[3];
		};
		std::vector<Placed> placed(ambient.samples.size(), Placed{Key{}, NoSample, {}});
		std::for_each(std::execution::par, ambient.cells.begin(), ambient.cells.end(), [&](const auto& cell) {
			for (std::uint32_t s = cell.sampleFirst; s < cell.sampleFirst + cell.sampleCount && s < placed.size(); ++s)
			{
				math::Vector3d at;
				for (std::size_t axis = 0; axis < 3; ++axis)
					at[axis] = (cell.index[axis] + ambient.samples[s].position[axis] / 65536.0) * world.tileSize;
				auto& out = placed[s];
				out.key = AmbientKey(at);
				out.sample = s;
				const std::int32_t corner[3] = {out.key.x, out.key.y, out.key.z};
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					double steps = std::round((at[axis] - corner[axis] * AmbientGrid) * (65536.0 / AmbientGrid));
					out.position[axis] = static_cast<std::uint16_t>(std::clamp(steps, 0.0, 65535.0));
				}
			}
		});
		std::erase_if(placed, [](const Placed& p) { return p.sample == NoSample; });
		std::sort(std::execution::par, placed.begin(), placed.end(), [](const Placed& a, const Placed& b) {
			return std::tie(a.key.x, a.key.y, a.key.z, a.sample) < std::tie(b.key.x, b.key.y, b.key.z, b.sample);
		});
		level->ambientSamples_.resize(placed.size());
		for (std::size_t i = 0; i < placed.size(); ++i)
		{
			auto& sample = level->ambientSamples_[i];
			std::memcpy(sample.position, placed[i].position, sizeof(sample.position));
			sample.reserved = 0;
			std::memcpy(sample.cube, ambient.samples[placed[i].sample].cube, sizeof(sample.cube));
			if (i == 0 || placed[i].key != placed[i - 1].key)
				level->ambientCells_.push_back({placed[i].key, static_cast<std::uint32_t>(i)});
		}
		level->ambientCells_.push_back({Key{}, static_cast<std::uint32_t>(placed.size())});
		level->ambientCells_.shrink_to_fit();
		std::vector<Placed>().swap(placed);
		ambient = {};
		auto cellCount = static_cast<std::uint32_t>(level->ambientCells_.size() - 1);
		std::size_t slots = 1;
		while (slots < cellCount + cellCount / 2 + 1)
			slots *= 2;
		level->ambientSlots_.assign(slots, NoAmbientCell);
		for (std::uint32_t c = 0; c < cellCount; ++c)
		{
			for (auto at = KeyHash{}(level->ambientCells_[c].key) & (slots - 1);; at = (at + 1) & (slots - 1))
			{
				if (level->ambientSlots_[at] == NoAmbientCell)
				{
					level->ambientSlots_[at] = c;
					break;
				}
			}
		}
		return level;
	}

	Level::Key Level::AmbientKey(const math::Vector3d& point)
	{
		return {static_cast<std::int32_t>(std::floor(point.x / AmbientGrid)), static_cast<std::int32_t>(std::floor(point.y / AmbientGrid)),
			static_cast<std::int32_t>(std::floor(point.z / AmbientGrid))};
	}

	std::uint32_t Level::FindAmbientCell(const Key& key) const
	{
		auto mask = ambientSlots_.size() - 1;
		for (auto at = KeyHash{}(key) & mask;; at = (at + 1) & mask)
		{
			auto cell = ambientSlots_[at];
			if (cell == NoAmbientCell || ambientCells_[cell].key == key)
				return cell;
		}
	}

	math::Vector3d Level::AmbientPosition(std::uint32_t cell, const AmbientSample& sample) const
	{
		const auto& key = ambientCells_[cell].key;
		constexpr double Step = AmbientGrid / 65536.0;
		return {key.x * AmbientGrid + sample.position[0] * Step, key.y * AmbientGrid + sample.position[1] * Step,
			key.z * AmbientGrid + sample.position[2] * Step};
	}

	std::optional<Level::Cube> Level::AmbientAt(const math::Vector3d& point) const
	{
		if (ambientSamples_.empty())
			return std::nullopt;
		// samples, with their positions
		std::vector<std::pair<std::uint32_t, math::Vector3d>> near;
		auto addCell = [&](std::uint32_t cell) {
			for (auto s = ambientCells_[cell].first; s < ambientCells_[cell + 1].first; ++s)
				near.emplace_back(s, AmbientPosition(cell, ambientSamples_[s]));
		};
		auto key = AmbientKey(point);
		for (int dz = -1; dz <= 1; ++dz)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
				{
					auto cell = FindAmbientCell(Key{key.x + dx, key.y + dy, key.z + dz});
					if (cell != NoAmbientCell)
						addCell(cell);
				}

		// the ground's lattice points around it, when they're further apart than the cells reach
		double step = gmxmap::GroundAmbientStep(world);
		if (step > AmbientGrid)
		{
			double nx = std::floor(point.x / step - 0.5);
			double ny = std::floor(point.y / step - 0.5);
			for (int j = 0; j <= 1; ++j)
				for (int i = 0; i <= 1; ++i)
				{
					double x = (nx + i + 0.5) * step;
					double y = (ny + j + 0.5) * step;
					// the ground under the point, or just over it where the point's on a slope
					auto ground = GroundHeight(x, y, point.z + 64.0);
					if (!ground)
						continue;
					for (double above : gmxmap::GroundAmbientHeights)
					{
						math::Vector3d at{x, y, *ground + above};
						// vrad's ground height can round into the next cell
						auto low = AmbientKey(at - math::Vector3d{0.0, 0.0, 8.0});
						auto high = AmbientKey(at + math::Vector3d{0.0, 0.0, 8.0});
						for (auto cellKey : {low, high})
						{
							auto cell = FindAmbientCell(cellKey);
							if (cell == NoAmbientCell)
								continue;
							for (auto s = ambientCells_[cell].first; s < ambientCells_[cell + 1].first; ++s)
							{
								auto position = AmbientPosition(cell, ambientSamples_[s]);
								auto delta = position - at;
								if (std::abs(delta.x) < 1.0 && std::abs(delta.y) < 1.0 && std::abs(delta.z) < 8.0)
									near.emplace_back(s, position);
							}
							if (high == low)
								break;
						}
					}
				}
		}
		std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
		near.erase(std::unique(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first == b.first; }), near.end());

		Cube cube{};
		double total = 0.0;
		for (const auto& [s, position] : near)
		{
			auto delta = position - point;
			double weight = 1.0 / (math::Dot(delta, delta) + 1.0);
			total += weight;
			for (std::size_t face = 0; face < 6; ++face)
			{
				const auto& c = ambientSamples_[s].cube[face];
				float scale = static_cast<float>(weight) * std::ldexp(1.0f / 255.0f, c.exponent);
				cube[face].x += c.r * scale;
				cube[face].y += c.g * scale;
				cube[face].z += c.b * scale;
			}
		}
		if (total <= 0.0)
			return std::nullopt;
		for (auto& face : cube)
			face = (math::Vector3d(face) * (1.0 / total)).ToFloat();
		return cube;
	}

	math::Vector3d Level::Corner(const gmxmap::Tile& tile) const
	{
		return {tile.index[0] * world.tileSize, tile.index[1] * world.tileSize, tile.index[2] * world.tileSize};
	}

	partition::Bounds Level::BoundsOf(const gmxmap::Tile& tile) const
	{
		auto corner = Corner(tile);
		return {corner + math::Vector3d{tile.boundsMin[0], tile.boundsMin[1], tile.boundsMin[2]},
			corner + math::Vector3d{tile.boundsMax[0], tile.boundsMax[1], tile.boundsMax[2]}};
	}

	void Level::IndexTiles()
	{
		tileBounds_.reserve(tiles.size());
		std::vector<std::pair<std::uint64_t, std::uint32_t>> entries;
		for (std::uint32_t i = 0; i < tiles.size(); ++i)
		{
			auto bounds = BoundsOf(tiles[i]);
			tileBounds_.push_back(bounds);
			for (auto y = TileIndexOf(bounds.min.y); y <= TileIndexOf(bounds.max.y); ++y)
				for (auto x = TileIndexOf(bounds.min.x); x <= TileIndexOf(bounds.max.x); ++x)
					entries.emplace_back(TileCellKey(x, y), i);
		}
		std::sort(entries.begin(), entries.end());
		tileCellTiles_.resize(entries.size());
		for (std::size_t i = 0; i < entries.size(); ++i)
		{
			const auto& [key, tile] = entries[i];
			if (tileCells_.empty() || tileCells_.back().key != key)
				tileCells_.push_back({key, static_cast<std::uint32_t>(i), 0});
			++tileCells_.back().count;
			tileCellTiles_[i] = tile;
		}
	}

	const gmxmap::Tile* Level::TileAt(std::int32_t x, std::int32_t y, std::int32_t z) const
	{
		auto found = tileIndex_.find(Key{x, y, z});
		return found == tileIndex_.end() ? nullptr : &tiles[found->second];
	}

	std::int32_t Level::TileIndexOf(double coordinate) const
	{
		double index = std::floor(coordinate / world.tileSize);
		return static_cast<std::int32_t>(std::clamp(index, -2147483647.0, 2147483647.0));
	}

	std::span<const Column* const> Level::ColumnsAt(std::int32_t x, std::int32_t y) const
	{
		auto found = columnIndex_.find(Key{x, y, 0});
		if (found == columnIndex_.end())
			return {};
		return std::span<const Column* const>(columnsAt_).subspan(found->second.first, found->second.second);
	}

	double Level::SampleHeight(const Column& column, std::uint32_t i, std::uint32_t j) const
	{
		return HeightOf(column, column.heights[static_cast<std::size_t>(j) * world.samplesPerColumn + i]);
	}

	math::Vector3d Level::SamplePoint(const Column& column, std::uint32_t i, std::uint32_t j) const
	{
		return {column.record.index[0] * world.tileSize + i * world.heightSpacing, column.record.index[1] * world.tileSize + j * world.heightSpacing,
			SampleHeight(column, i, j)};
	}

	bool Level::IsHole(const Column& column, std::uint32_t i, std::uint32_t j) const
	{
		auto at = static_cast<std::size_t>(j) * world.samplesPerColumn + i;
		return (column.holes[at / 8] >> (at % 8)) & 1;
	}

	std::optional<double> Level::ColumnHeight(const Column& column, double x, double y) const
	{
		double u = (x - column.record.index[0] * world.tileSize) / world.heightSpacing;
		double v = (y - column.record.index[1] * world.tileSize) / world.heightSpacing;
		auto last = world.samplesPerColumn - 2;
		auto i = static_cast<std::uint32_t>(std::clamp(std::floor(u), 0.0, static_cast<double>(last)));
		auto j = static_cast<std::uint32_t>(std::clamp(std::floor(v), 0.0, static_cast<double>(last)));
		if (IsHole(column, i, j))
			return std::nullopt;
		double fu = std::clamp(u - i, 0.0, 1.0);
		double fv = std::clamp(v - j, 0.0, 1.0);
		double h00 = SampleHeight(column, i, j);
		double h10 = SampleHeight(column, i + 1, j);
		double h11 = SampleHeight(column, i + 1, j + 1);
		double h01 = SampleHeight(column, i, j + 1);
		// east of the diagonal: (0,0) (1,0) (1,1). North of it: (0,0) (1,1) (0,1)
		if (fu >= fv)
			return h00 + (h10 - h00) * fu + (h11 - h10) * fv;
		return h00 + (h11 - h01) * fu + (h01 - h00) * fv;
	}

	std::optional<double> Level::GroundHeight(double x, double y, double below) const
	{
		std::optional<double> best;
		for (const auto* column : ColumnsAt(TileIndexOf(x), TileIndexOf(y)))
		{
			auto height = ColumnHeight(*column, x, y);
			if (height && *height <= below && (!best || *height > *best))
				best = height;
		}
		return best;
	}

	std::optional<double> Level::GroundHeightNear(double x, double y, double z) const
	{
		std::optional<double> best;
		for (const auto* column : ColumnsAt(TileIndexOf(x), TileIndexOf(y)))
		{
			auto height = ColumnHeight(*column, x, y);
			if (height && (!best || std::abs(*height - z) < std::abs(*best - z)))
				best = height;
		}
		return best;
	}

	bool Level::UnderGround(const math::Vector3d& point) const
	{
		for (const auto* column : ColumnsAt(TileIndexOf(point.x), TileIndexOf(point.y)))
		{
			auto height = ColumnHeight(*column, point.x, point.y);
			double depth = grounds[column->record.ground].depth;
			if (height && point.z < *height && (depth <= 0.0 || point.z > *height - depth))
				return true;
		}
		return false;
	}

	const std::string& Level::MaterialName(std::uint32_t material) const
	{
		static const std::string none;
		return material < materials.size() ? strings[materials[material].name] : none;
	}

	Level::SurfaceInfo Level::Surface(std::uint32_t material) const
	{
		if (material >= materials.size())
			return {};
		SurfaceInfo info;
		info.name = strings[materials[material].name].c_str();
		info.props = material < surfaceIndices.size() ? surfaceIndices[material] : 0;
		info.flags = static_cast<std::uint16_t>(materials[material].surfaceFlags);
		return info;
	}

	void Level::ResolveSurfaces(const std::function<int(const char* name)>& indexOf)
	{
		surfaceIndices.assign(materials.size(), 0);
		for (std::size_t i = 0; i < materials.size(); ++i)
		{
			const auto& surface = materials[i].surfaceProp == gmxmap::NoIndex ? std::string("default") : strings[materials[i].surfaceProp];
			surfaceIndices[i] = static_cast<std::int16_t>(std::max(indexOf(surface.c_str()), 0));
		}
	}

	const std::string& Level::String(std::uint32_t index) const
	{
		static const std::string none;
		return index < strings.size() ? strings[index] : none;
	}

	void Level::MeshGeometry(std::uint32_t index, bool lod, std::vector<gmxmap::Vertex>& vertices, std::vector<std::uint16_t>& meshIndices) const
	{
		const auto& mesh = lod ? lodMeshes[index] : meshes[index];
		vertices.clear();
		meshIndices.clear();
		if (!lod)
			meshIndices.assign(indices.begin() + mesh.indexFirst, indices.begin() + mesh.indexFirst + mesh.indexCount);
		auto k = lod ? meshes.size() + index : std::size_t{index};
		if (k >= packedMeshes_.size())
			return;
		thread_local std::unique_ptr<ZSTD_DCtx, FreeDecompressor> context(ZSTD_createDCtx());
		thread_local std::vector<std::byte> planes;
		std::size_t from = lod ? 0 : ShapeBytes;
		planes.resize(PlanesSize(mesh, from, lod));
		const auto& packed = packedMeshes_[k];
		auto size = ZSTD_decompressDCtx(context.get(), planes.data(), planes.size(), packed.data(), packed.size());
		if (ZSTD_isError(size) || size != planes.size())
			return;
		std::size_t count = mesh.vertexCount;
		vertices.resize(count);
		auto* out = reinterpret_cast<std::byte*>(vertices.data());
		for (std::size_t b = from; b < sizeof(gmxmap::Vertex); ++b)
		{
			const auto* plane = planes.data() + (b - from) * count;
			for (std::size_t v = 0; v < count; ++v)
				out[v * sizeof(gmxmap::Vertex) + b] = plane[v];
		}
		if (!lod)
		{
			for (std::size_t v = 0; v < count; ++v)
				std::memcpy(&vertices[v], &shapeVertices[mesh.vertexFirst + v], sizeof(ShapeVertex));
			return;
		}
		const auto* low = planes.data() + count * sizeof(gmxmap::Vertex);
		const auto* high = low + mesh.indexCount;
		meshIndices.resize(mesh.indexCount);
		for (std::uint32_t i = 0; i < mesh.indexCount; ++i)
			meshIndices[i] = static_cast<std::uint16_t>(std::to_integer<unsigned>(low[i]) | (std::to_integer<unsigned>(high[i]) << 8));
	}

	std::vector<std::pair<const char*, std::size_t>> Level::BytesByPart() const
	{
		auto capacity = [](const auto& list) { return list.capacity() * sizeof(list[0]); };
		std::size_t text = entities.capacity();
		for (const auto& string : strings)
			text += string.capacity() + sizeof(std::string);
		std::size_t ground = capacity(columns);
		for (const auto& column : columns)
			ground += capacity(column.heights) + capacity(column.blend) + capacity(column.holes);
		auto luxels = [](const std::vector<gmxmap::Lightmap>& lightmaps) {
			std::size_t bytes = lightmaps.capacity() * sizeof(gmxmap::Lightmap);
			for (const auto& lightmap : lightmaps)
				bytes += lightmap.luxels.capacity() * sizeof(gmxmap::ColorRGBExp32);
			return bytes;
		};
		std::size_t instanceLight = capacity(light.instances);
		for (const auto& colours : light.instances)
			instanceLight += capacity(colours);
		std::size_t lookups = capacity(ambientCells_) + capacity(ambientSlots_) + capacity(surfaceIndices) + capacity(tileBounds_) +
			capacity(tileCells_) + capacity(tileCellTiles_) + capacity(meshRuns) + capacity(triangleRuns);
		lookups += tileIndex_.size() * (sizeof(Key) + sizeof(std::uint32_t) + 2 * sizeof(void*)) + tileIndex_.bucket_count() * sizeof(void*);
		lookups += columnIndex_.size() * (sizeof(Key) + 8 + 2 * sizeof(void*)) + columnIndex_.bucket_count() * sizeof(void*) +
			capacity(columnsAt_);
		std::size_t packed = capacity(packedMeshes_);
		for (const auto& frame : packedMeshes_)
			packed += frame.capacity();
		return {
			{"vertex shapes", capacity(shapeVertices)},
			{"packed meshes", packed},
			{"indices", capacity(indices)},
			{"meshes", capacity(meshes) + capacity(modelMeshes) + capacity(lodMeshes) + capacity(meshBounds) + capacity(lodMeshBounds)},
			{"ground", ground},
			{"instances", capacity(instances)},
			{"hulls", capacity(hulls) + capacity(hullBounds) + capacity(hullData.vertices) + capacity(hullData.planes) + capacity(pieces)},
			{"tiles, models, materials and LOD nodes", capacity(tiles) + capacity(models) + capacity(materials) + capacity(lodNodes)},
			{"text", text},
			{"column lightmaps", luxels(light.lightmaps.columns)},
			{"mesh lightmaps", luxels(light.lightmaps.meshes)},
			{"packed lightmaps", light.stored.data.capacity()},
			{"instance light", instanceLight},
			{"ambient light", capacity(ambientSamples_) + capacity(light.ambient.cells) + capacity(light.ambient.samples) + capacity(light.worldLights)},
			{"lookups", lookups},
		};
	}

	std::size_t Level::Bytes() const
	{
		std::size_t bytes = 0;
		for (const auto& [part, partBytes] : BytesByPart())
			bytes += partBytes;
		return bytes;
	}

	math::Vector3f InstanceAngles(const gmxmap::Instance& instance)
	{
		double x = instance.rotation[0], y = instance.rotation[1], z = instance.rotation[2], w = instance.rotation[3];
		math::Vector3d forward{1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y + w * z), 2.0 * (x * z - w * y)};
		math::Vector3d left{2.0 * (x * y - w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z + w * x)};
		double upZ = 1.0 - 2.0 * (x * x + y * y);
		constexpr double ToDegrees = 180.0 / std::numbers::pi;
		double flat = std::sqrt(forward.x * forward.x + forward.y * forward.y);
		double pitch = std::atan2(-forward.z, flat);
		double yaw = flat > 0.001 ? std::atan2(forward.y, forward.x) : std::atan2(-left.x, left.y);
		double roll = flat > 0.001 ? std::atan2(left.z, upZ) : 0.0;
		return {static_cast<float>(pitch * ToDegrees), static_cast<float>(yaw * ToDegrees), static_cast<float>(roll * ToDegrees)};
	}

	double InstanceRadius(const Level& level, const gmxmap::Instance& instance)
	{
		const auto& model = level.models[instance.model];
		double reach = 0.0;
		for (std::size_t axis = 0; axis < 3; ++axis)
			reach = std::max({reach, std::abs(static_cast<double>(model.boundsMin[axis])), std::abs(static_cast<double>(model.boundsMax[axis]))});
		return reach * std::sqrt(3.0) * instance.scale;
	}

	bool Submerged(const Level& level, const Column& column, double depth)
	{
		const auto& world = level.world;
		double top = level.HeightOf(column, column.record.heightMax);
		double x0 = column.record.index[0] * world.tileSize, y0 = column.record.index[1] * world.tileSize;
		for (const auto& sea : level.seas)
		{
			if (sea.areaMin[0] <= x0 && sea.areaMin[1] <= y0 && sea.areaMax[0] >= x0 + world.tileSize && sea.areaMax[1] >= y0 + world.tileSize &&
				top < sea.surface - depth)
				return true;
		}
		return false;
	}

	std::shared_ptr<const Level> CurrentLevel()
	{
		return Loaded().load();
	}

	void SetCurrentLevel(std::shared_ptr<const Level> level)
	{
		Loaded().store(std::move(level));
	}
}

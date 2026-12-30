#include "gmx/level/level.h"

#include "gmx/world/keyvalue_text.h"

#include <zstd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <execution>
#include <format>
#include <numbers>
#include <numeric>
#include <system_error>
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

			/// Hands a read lump over
			gmxmap::Bytes Take(int lump) { return std::exchange(data_[static_cast<std::size_t>(lump)], {}); }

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
		/// HEIGHTMAPS and HEIGHTMAP_CHUNKS. The chunk lump is kept: the chunks' views point into it
		std::expected<void, std::string> ReadHeightmaps(Lumps& lumps, Level& level)
		{
			std::string error;
			const auto* heightmapData = lumps.Get(gmxmap::HeightmapsLump, error);
			if (!heightmapData)
				return std::unexpected(error);
			const auto& heightmapLump = *heightmapData;
			const auto& world = level.world;
			if (heightmapLump.size() < static_cast<std::size_t>(world.heightmapCount) * sizeof(gmxmap::Heightmap))
				return std::unexpected("HEIGHTMAPS is shorter than its records");
			level.heightmaps.resize(world.heightmapCount);
			for (std::uint32_t h = 0; h < world.heightmapCount; ++h)
			{
				auto& heightmap = level.heightmaps[h];
				std::memcpy(&heightmap.record, heightmapLump.data() + h * sizeof(gmxmap::Heightmap), sizeof(gmxmap::Heightmap));
				const auto& r = heightmap.record;
				if (static_cast<std::size_t>(r.slotOffset) + static_cast<std::size_t>(r.slotCount) * 4 > heightmapLump.size() || r.slotCount == 0)
					return std::unexpected("a heightmap's slots are past HEIGHTMAPS");
				heightmap.slots.resize(r.slotCount);
				std::memcpy(heightmap.slots.data(), heightmapLump.data() + r.slotOffset, r.slotCount * 4);
				for (auto slot : heightmap.slots)
				{
					if (slot >= level.materials.size())
						return std::unexpected("a heightmap's material is past MATERIALS");
				}
				if (!(r.spacing[0] > 0.0) || !(r.spacing[1] > 0.0) || !(r.heightStep > 0.0) || r.chunkCells < 1 ||
					(r.chunkCells & (r.chunkCells - 1)) || r.pointsX < 2 || r.pointsY < 2 ||
					static_cast<std::uint64_t>(r.chunkFirst) + static_cast<std::uint64_t>(r.chunksX) * r.chunksY > world.chunkCount ||
					(r.chunkCells >> r.lodCount) == 0)
					return std::unexpected("a heightmap's grid doesn't add up");
				heightmap.origin = {r.origin[0], r.origin[1], r.origin[2]};
				for (std::size_t a = 0; a < 3; ++a)
					heightmap.axes[a] = {r.axes[a][0], r.axes[a][1], r.axes[a][2]};
				heightmap.upright = heightmap.axes[2].z > 0.999;
			}
			lumps.Drop(gmxmap::HeightmapsLump);

			if (!lumps.Get(gmxmap::HeightmapChunksLump, error))
				return std::unexpected(error);
			level.chunkBytes = lumps.Take(gmxmap::HeightmapChunksLump);
			const auto& chunkLump = level.chunkBytes;
			if (chunkLump.size() < static_cast<std::size_t>(world.chunkCount) * sizeof(gmxmap::HeightmapChunk))
				return std::unexpected("HEIGHTMAP_CHUNKS is shorter than its records");
			level.chunks.resize(world.chunkCount);
			for (std::uint32_t c = 0; c < world.chunkCount; ++c)
			{
				auto& chunk = level.chunks[c];
				std::memcpy(&chunk.record, chunkLump.data() + c * sizeof(gmxmap::HeightmapChunk), sizeof(gmxmap::HeightmapChunk));
				if (chunk.record.heightmap >= level.heightmaps.size())
					return std::unexpected("a chunk's heightmap is past HEIGHTMAPS");
				const auto& heightmap = level.heightmaps[chunk.record.heightmap];
				if (chunk.record.x >= heightmap.record.chunksX || chunk.record.y >= heightmap.record.chunksY ||
					chunk.record.slotCount > heightmap.slots.size())
					return std::unexpected("a chunk isn't in its heightmap");
				if (!gmxmap::ViewChunk(chunkLump, heightmap.record, chunk.record, chunk.view, &error))
					return std::unexpected(error);
				for (int k = 0; k < chunk.view.slotCount; ++k)
				{
					if (chunk.view.slots[k] >= heightmap.slots.size())
						return std::unexpected("a chunk's slot is past its heightmap's");
				}
				// its corners at its lowest and highest
				const double cells = heightmap.record.chunkCells;
				const double i0 = chunk.record.x * cells, j0 = chunk.record.y * cells;
				partition::Bounds bounds{{1e300, 1e300, 1e300}, {-1e300, -1e300, -1e300}};
				for (int corner = 0; corner < 8; ++corner)
				{
					auto at = heightmap.Point(i0 + ((corner & 1) ? cells : 0.0), j0 + ((corner & 2) ? cells : 0.0),
						chunk.record.base + ((corner & 4) ? chunk.record.heightMax : chunk.record.heightMin));
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						bounds.min[axis] = std::min(bounds.min[axis], at[axis]);
						bounds.max[axis] = std::max(bounds.max[axis], at[axis]);
					}
				}
				chunk.bounds = bounds;
			}
			return {};
		}

		std::expected<void, std::string> ReadLight(Lumps& lumps, LightRange range, Level& level)
		{
			auto& light = level.light;
			light.range = range;
			if (range == LightRange::None)
				return {};
			bool hdr = range == LightRange::Hdr;
			std::string error;
			light.live = level.world.lighting == gmxmap::Realtime;
			if (light.live)
			{
				if (!Read(lumps, hdr ? gmxmap::WorldLightsHdrLump : gmxmap::WorldLightsLump, light.worldLights, error))
					return std::unexpected(error);
				return {};
			}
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
			light.baked = !light.lightmaps.chunks.empty() || !light.lightmaps.meshes.empty();
			// lit before it had a LOD tree: the tree goes, as it has no light
			if (light.Baked() && !level.lodMeshes.empty() && light.lightmaps.meshes.size() == level.meshes.size())
			{
				level.lodNodes.clear();
				level.lodMeshes.clear();
			}
			if (light.Baked() && (light.lightmaps.chunks.size() != level.chunks.size() ||
				light.lightmaps.meshes.size() != level.meshes.size() + level.lodMeshes.size()))
				return std::unexpected("its lightmaps don't match its heightmap chunks and meshes");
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

	namespace
	{
		/// A liquid of a recipe's as SEAS has them
		gmxmap::Sea SeaOf(const recipe::LiquidBody& body)
		{
			gmxmap::Sea sea{};
			sea.surface = body.height;
			sea.bottom = body.height - body.depth;
			sea.surfaceMaterial = body.material < 0 ? gmxmap::NoIndex : static_cast<std::uint32_t>(body.material);
			sea.undersideMaterial = body.under < 0 ? gmxmap::NoIndex : static_cast<std::uint32_t>(body.under);
			sea.contents = body.contents;
			return sea;
		}

		/// Liquids stand where their func_water_analog starts, in its colour
		void StartLiquids(const Level& level)
		{
			auto& moves = *level.liquidMoves;
			for (const auto& entity : world::ParseKeyValueBlocks(level.entities))
			{
				const auto model = entity.Get("model").value_or("");
				if (entity.Get("classname") != "func_water_analog" || model.size() < 2 || model[0] != '*')
					continue;
				// which: of a few with spaces between
				const auto number = [&](std::string_view key, int which) {
					const auto text = entity.Get(key).value_or("");
					const char *at = text.data(), *end = at + text.size();
					double value = 0.0;
					for (int i = 0; i <= which; ++i)
					{
						while (at < end && *at == ' ')
							++at;
						const auto read = std::from_chars(at, end, value);
						if (read.ec != std::errc())
							return 0.0;
						at = read.ptr;
					}
					return value;
				};
				std::uint32_t its = 0;
				std::from_chars(model.data() + 1, model.data() + model.size(), its);
				double low = 0.0, high = 0.0;
				if (!moves.RangeOf(its, low, high))
					continue;
				// CFuncMoveLinear's: Close is startposition of the way behind where it starts, Open all of it further
				const double up = -std::sin(number("movedir", 0) * std::numbers::pi / 180.0) * number("movedistance", 0), origin = number("origin", 2);
				const double closed = origin - up * std::clamp(number("startposition", 0), 0.0, 1.0);
				moves.DrawnAt(its, std::min(closed, closed + up) + low);
				moves.Place(its, origin, moves.FlowOf(its));
				if (const std::array color{static_cast<float>(number("rendercolor", 0)), static_cast<float>(number("rendercolor", 1)), static_cast<float>(number("rendercolor", 2))};
					entity.Get("rendercolor") && color != std::array{255.0f, 255.0f, 255.0f})
					moves.SetLook(its, {color, {}});
			}
		}

		/// The liquids of the map's recipes with its seas, and how they run into each other. The ground's there to ask
		void AddLiquids(Level& level, const std::vector<gmxmap::Sea>& seas)
		{
			recipe::Liquids liquids;
			level.sweeps.recipes.Whole(liquids);
			auto& bodies = level.liquidBodies = std::move(liquids.bodies);
			std::vector<std::vector<liquid::Area::Ring>> rings(bodies.size());
			for (const auto& ring : liquids.rings)
			{
				const auto first = liquids.corners.begin() + ring.cornerFirst;
				rings[ring.body].emplace_back(first, first + ring.cornerCount);
			}
			std::vector<std::vector<liquid::Area::Ring>> outlines;
			for (std::uint32_t s = 0; s < seas.size(); ++s)
			{
				const auto& sea = seas[s];
				auto& area = level.liquids.emplace_back(sea);
				// a recipe has it too when something of its own runs into it
				const auto own = std::ranges::find(bodies, s + 1, &recipe::LiquidBody::sea);
				area.body = static_cast<std::uint32_t>(own - bodies.begin());
				outlines.push_back({{{sea.areaMin[0], sea.areaMin[1]}, {sea.areaMax[0], sea.areaMin[1]}, {sea.areaMax[0], sea.areaMax[1]}, {sea.areaMin[0], sea.areaMax[1]}}});
				if (own == bodies.end())
				{
					const auto material = [](std::uint32_t index) { return index == gmxmap::NoIndex ? -1 : static_cast<std::int32_t>(index); };
					bodies.push_back({material(sea.surfaceMaterial), material(sea.undersideMaterial), sea.contents, s + 1, sea.surface, sea.surface - sea.bottom, 0.0, 0.0, 0.0, 1024.0, 0});
				}
			}
			for (std::uint32_t b = 0; b < rings.size(); ++b)
			{
				if (rings[b].empty() || bodies[b].sea)
					continue;
				level.liquids.emplace_back(SeaOf(bodies[b]), rings[b]).body = b;
				outlines.push_back(std::move(rings[b]));
			}
			std::vector<liquid::Outlined> areas;
			for (std::size_t a = 0; a < outlines.size(); ++a)
				areas.push_back({&level.liquids[a], std::move(outlines[a])});

			level.liquidCells.Make(level.liquids);
			level.liquidMoves = std::make_unique<liquid::Moves>(bodies);
			StartLiquids(level);

			auto squares = level.sweeps.recipes.Surfaces();
			std::vector<liquid::Part> parts;
			for (auto& square : squares)
				parts.push_back(std::move(square.surface));
			const auto ground = [&](double x, double y, double z, double& height) {
				const auto found = level.GroundHeightNear(x, y, z);
				height = found.value_or(0.0);
				return found.has_value();
			};
			liquid::Join(parts, areas, bodies, ground, level.liquidOrder);
			const auto surfaceOf = [](liquid::Part& part) {
				auto surface = std::make_shared<liquid::Surface>(part.corner, std::move(part.near));
				surface->far = std::move(part.far);
				return surface;
			};
			for (std::size_t p = 0; p < parts.size(); ++p)
				level.rivers.Add(squares[p].x, squares[p].y, surfaceOf(parts[p]));
			for (auto& part : liquid::Between(areas, bodies, {level.extent.min.x, level.extent.min.y}, {level.extent.max.x, level.extent.max.y}))
				level.liquidSeams.push_back(surfaceOf(part));
		}
	}

	std::expected<std::shared_ptr<Level>, std::string> Level::Load(std::string name, std::string entities, const LumpSource& source,
		LightRange range, VertexUse use, const StretchSource& stretches)
	{
		auto level = std::make_shared<Level>();
		std::vector<gmxmap::Sea> seas;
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
			!Read(map, gmxmap::SeasLump, seas, error) || !Read(map, gmxmap::LodNodesLump, level->lodNodes, error) ||
			!Read(map, gmxmap::LodMeshesLump, level->lodMeshes, error))
			return std::unexpected(error);
		if (level->tiles.size() != world.tileCount || seas.size() != world.seaCount)
			return std::unexpected("its counts don't match WORLD's");
		gmxsweep::Data sweeps;
		if (!Read(map, gmxmap::SweepProfilesLump, sweeps.profiles, error) || !Read(map, gmxmap::SweepSectionsLump, sweeps.sections, error) ||
			!Read(map, gmxmap::SweepPointsLump, sweeps.points, error) || !Read(map, gmxmap::SweepCellsLump, sweeps.cells, error) ||
			!Read(map, gmxmap::SweepsLump, sweeps.sweeps, error) || !Read(map, gmxmap::SweepRowsLump, sweeps.rows, error))
			return std::unexpected(error);
		Recipes::Lumps recipes;
		if (!Read(map, gmxmap::RecipesLump, recipes.recipes, error) || !Read(map, gmxmap::RecipeTextLump, recipes.text, error) ||
			!Read(map, gmxmap::RecipeListsLump, recipes.lists, error) || !Read(map, gmxmap::RecipeCellsLump, recipes.cells, error))
			return std::unexpected(error);
		// read a square's part at a time, or held
		recipes.read = stretches ? stretches(gmxmap::RecipeDataLump) : StretchReader();
		if (!recipes.read && map.Get(gmxmap::RecipeDataLump, error))
		{
			recipes.read = [data = std::make_shared<const gmxmap::Bytes>(map.Take(gmxmap::RecipeDataLump))](std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out) {
				if (offset > data->size() || length > data->size() - offset)
					return false;
				out.assign(data->begin() + static_cast<std::ptrdiff_t>(offset), data->begin() + static_cast<std::ptrdiff_t>(offset + length));
				return true;
			};
		}
		if (!recipes.read)
			return std::unexpected(error);
		if (!Read(map, gmxmap::FoliageModelsLump, level->foliageModels, error) || !Read(map, gmxmap::FoliageCellsLump, level->foliageCells, error) ||
			!Read(map, gmxmap::FoliageLump, level->foliage, error))
			return std::unexpected(error);
		for (const auto& model : level->foliageModels)
		{
			if (model.model >= level->models.size())
				return std::unexpected("a foliage model is past MODELS");
		}
		for (std::size_t c = 0; c < level->foliageCells.size(); ++c)
		{
			const auto& cell = level->foliageCells[c];
			if (static_cast<std::uint64_t>(cell.first) + cell.count > level->foliage.size() || !std::isfinite(cell.low) || !std::isfinite(cell.step))
				return std::unexpected("a square of foliage is past FOLIAGE");
			if (c > 0 && std::pair(level->foliageCells[c - 1].index[1], level->foliageCells[c - 1].index[0]) >= std::pair(cell.index[1], cell.index[0]))
				return std::unexpected("FOLIAGE_CELLS isn't in order");
		}
		for (const auto& plant : level->foliage)
		{
			if (plant.model >= level->foliageModels.size())
				return std::unexpected("a plant's model is past FOLIAGE_MODELS");
		}
		if (!Read(map, gmxmap::LightsLump, level->lights, error) || !Read(map, gmxmap::LightPlacesLump, level->lightPlaces, error))
			return std::unexpected(error);
		for (const auto& light : level->lights)
		{
			// everything before the style is a float
			std::array<float, offsetof(gmxmap::Light, style) / sizeof(float)> numbers;
			std::memcpy(numbers.data(), &light, sizeof(numbers));
			if (!std::ranges::all_of(numbers, [](float number) { return std::isfinite(number); }) || std::ranges::any_of(light.color, [](float part) { return part < 0.0f; }))
				return std::unexpected("a light has a number that isn't finite, or less than no colour");
			if (light.style >= gmxmap::LightStyles || (light.name != gmxmap::NoIndex && light.name >= level->strings.size()))
				return std::unexpected("a light's style or name isn't one");
		}
		for (const auto& place : level->lightPlaces)
		{
			if (place.light >= level->lights.size() || (place.on == gmxmap::LightOnFoliage && place.index >= level->foliageModels.size()) ||
				!std::ranges::all_of(place.origin, [](double at) { return std::isfinite(at); }))
				return std::unexpected("a light's place isn't one");
		}
		if (!level->sweeps.recipes.Load(std::move(recipes), level->strings, level->materials, error) ||
			!level->sweeps.Load(std::move(sweeps), level->materials.size(), error))
			return std::unexpected(error);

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
		level->meshBvhRoots.assign(level->meshes.size(), gmxmap::NoIndex);
		level->meshSliverBvhRoots.assign(level->meshes.size(), gmxmap::NoIndex);
		struct TriBox
		{
			float min[3];
			float max[3];
			float center[3];
			bool sliver = false;
		};
		std::vector<TriBox> triBoxes;
		std::size_t totalBvhTriangles = 0;
		for (const auto& mesh : level->meshes)
		{
			if (mesh.indexCount >= 3 && ((mesh.flags & gmxmap::MeshCollides) || !(mesh.flags & gmxmap::MeshTranslucent)))
				totalBvhTriangles += mesh.indexCount / 3;
		}
		level->meshBvhTriangles.reserve(totalBvhTriangles);
		level->meshBvhNodes.reserve(totalBvhTriangles / (Level::MeshBvhLeafTriangles / 2) + level->meshes.size());

		auto buildMeshBvh = [&](auto&& self, std::uint32_t begin, std::uint32_t end) -> std::uint32_t {
			auto nodeIndex = static_cast<std::uint32_t>(level->meshBvhNodes.size());
			level->meshBvhNodes.emplace_back();
			float bmin[3] = {1e30f, 1e30f, 1e30f};
			float bmax[3] = {-1e30f, -1e30f, -1e30f};
			float cmin[3] = {1e30f, 1e30f, 1e30f};
			float cmax[3] = {-1e30f, -1e30f, -1e30f};
			for (std::uint32_t i = begin; i < end; ++i)
			{
				const auto& tb = triBoxes[level->meshBvhTriangles[i]];
				for (std::size_t axis = 0; axis < 3; ++axis)
				{
					bmin[axis] = std::min(bmin[axis], tb.min[axis]);
					bmax[axis] = std::max(bmax[axis], tb.max[axis]);
					cmin[axis] = std::min(cmin[axis], tb.center[axis]);
					cmax[axis] = std::max(cmax[axis], tb.center[axis]);
				}
			}
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				level->meshBvhNodes[nodeIndex].min[axis] = bmin[axis];
				level->meshBvhNodes[nodeIndex].max[axis] = bmax[axis];
			}
			std::uint32_t count = end - begin;
			if (count <= Level::MeshBvhLeafTriangles)
			{
				level->meshBvhNodes[nodeIndex].first = begin;
				level->meshBvhNodes[nodeIndex].count = count;
				return nodeIndex;
			}
			std::size_t axis = 0;
			float span = cmax[0] - cmin[0];
			if (cmax[1] - cmin[1] > span)
			{
				axis = 1;
				span = cmax[1] - cmin[1];
			}
			if (cmax[2] - cmin[2] > span)
			{
				axis = 2;
				span = cmax[2] - cmin[2];
			}
			std::uint32_t mid = begin + count / 2;
			if (span > 1e-6f)
			{
				float split = 0.5f * (cmin[axis] + cmax[axis]);
				auto it = std::partition(level->meshBvhTriangles.begin() + begin, level->meshBvhTriangles.begin() + end,
					[&](std::uint32_t t) { return triBoxes[t].center[axis] < split; });
				auto splitIdx = static_cast<std::uint32_t>(it - level->meshBvhTriangles.begin());
				if (splitIdx > begin && splitIdx < end)
				{
					mid = splitIdx;
				}
				else
				{
					std::nth_element(level->meshBvhTriangles.begin() + begin, level->meshBvhTriangles.begin() + mid,
						level->meshBvhTriangles.begin() + end,
						[&](std::uint32_t a, std::uint32_t b) { return triBoxes[a].center[axis] < triBoxes[b].center[axis]; });
				}
			}
			self(self, begin, mid);
			std::uint32_t right = self(self, mid, end);
			level->meshBvhNodes[nodeIndex].first = right;
			level->meshBvhNodes[nodeIndex].count = 0;
			return nodeIndex;
		};

		for (std::size_t m = 0; m < level->meshes.size(); ++m)
		{
			const auto& mesh = level->meshes[m];
			if (mesh.indexCount < 3 || (!(mesh.flags & gmxmap::MeshCollides) && (mesh.flags & gmxmap::MeshTranslucent)))
				continue;
			std::uint32_t triangles = mesh.indexCount / 3;
			triBoxes.resize(triangles);
			auto triBegin = static_cast<std::uint32_t>(level->meshBvhTriangles.size());
			level->meshBvhTriangles.resize(triBegin + triangles);
			for (std::uint32_t t = 0; t < triangles; ++t)
			{
				TriBox tb{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}, {}, false};
				math::Vector3d p[3];
				for (std::uint32_t k = 0; k < 3; ++k)
				{
					const auto shape = level->Shape(mesh.vertexFirst + level->indices[mesh.indexFirst + t * 3 + k]);
					p[k] = {shape.position[0], shape.position[1], shape.position[2]};
					for (std::size_t axis = 0; axis < 3; ++axis)
					{
						tb.min[axis] = std::min(tb.min[axis], shape.position[axis]);
						tb.max[axis] = std::max(tb.max[axis], shape.position[axis]);
					}
				}
				const auto e0 = p[1] - p[0], e1 = p[2] - p[1], e2 = p[0] - p[2];
				const auto n = math::Cross(e0, p[2] - p[0]);
				const double n2 = math::Dot(n, n);
				const double l0 = math::Dot(e0, e0), l1 = math::Dot(e1, e1), l2 = math::Dot(e2, e2);
				// a sliver has an angle under about a degree. A trace hits the others less than 4 units out of their boxes
				tb.sliver = !(n2 > 0.0 && n2 >= 3e-4 * l0 * l1 && n2 >= 3e-4 * l1 * l2 && n2 >= 3e-4 * l2 * l0);
				for (std::size_t axis = 0; axis < 3; ++axis)
					tb.center[axis] = 0.5f * (tb.min[axis] + tb.max[axis]);
				triBoxes[t] = tb;
				level->meshBvhTriangles[triBegin + t] = t;
			}
			// slivers have their own tree
			auto triEnd = triBegin + triangles;
			auto sliverIt = std::partition(level->meshBvhTriangles.begin() + triBegin, level->meshBvhTriangles.begin() + triEnd,
				[&](std::uint32_t t) { return !triBoxes[t].sliver; });
			auto sliverBegin = static_cast<std::uint32_t>(sliverIt - level->meshBvhTriangles.begin());
			if (sliverBegin > triBegin)
				level->meshBvhRoots[m] = buildMeshBvh(buildMeshBvh, triBegin, sliverBegin);
			if (sliverBegin < triEnd)
				level->meshSliverBvhRoots[m] = buildMeshBvh(buildMeshBvh, sliverBegin, triEnd);
		}
		level->meshBvhNodes.shrink_to_fit();
		level->meshBvhTriangles.shrink_to_fit();
		level->tileHasSlivers.assign(level->tiles.size(), 0);
		for (std::size_t t = 0; t < level->tiles.size(); ++t)
		{
			const auto& tile = level->tiles[t];
			for (std::uint32_t m = 0; m < tile.meshCount; ++m)
			{
				auto meshIndex = tile.meshFirst + m;
				if ((level->meshes[meshIndex].flags & gmxmap::MeshCollides) && level->meshSliverBvhRoots[meshIndex] != gmxmap::NoIndex)
				{
					level->tileHasSlivers[t] = 1;
					break;
				}
			}
		}

		for (std::uint32_t i = 0; i < level->tiles.size(); ++i)
		{
			const auto& tile = level->tiles[i];
			level->tileIndex_.emplace(Key{tile.index[0], tile.index[1], tile.index[2]}, i);
		}
		level->IndexTiles();

		if (auto read = ReadHeightmaps(map, *level); !read)
			return std::unexpected(read.error());
		level->IndexChunks();

		auto grow = [&](const math::Vector3d& low, const math::Vector3d& high) {
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				level->extent.min[axis] = std::min(level->extent.min[axis], low[axis]);
				level->extent.max[axis] = std::max(level->extent.max[axis], high[axis]);
			}
		};
		if (!level->sweeps.Empty())
			grow(level->sweeps.Extent().min, level->sweeps.Extent().max);
		for (const auto& tile : level->tiles)
		{
			auto bounds = level->BoundsOf(tile);
			grow(bounds.min, bounds.max);
		}
		for (const auto& chunk : level->chunks)
		{
			if (!(chunk.record.flags & gmxmap::ChunkEmpty))
				grow(chunk.bounds.min, chunk.bounds.max);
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
		AddLiquids(*level, seas);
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

		// the ground lattice's points over the chunks under it
		for (const auto* chunk : ChunksAt(point.x, point.y))
		{
			const auto& heightmap = HeightmapOf(*chunk);
			const double cells = heightmap.record.chunkCells;
			for (int j = 0; j < gmxmap::GroundAmbientSide; ++j)
				for (int i = 0; i < gmxmap::GroundAmbientSide; ++i)
				{
					double u = (i + 0.5) * cells / gmxmap::GroundAmbientSide, v = (j + 0.5) * cells / gmxmap::GroundAmbientSide;
					auto ground = CellHeight(*chunk, u, v);
					if (!ground)
						continue;
					for (double above : gmxmap::GroundAmbientHeights)
					{
						auto at = heightmap.Point(chunk->record.x * cells + u, chunk->record.y * cells + v, *ground + above);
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

	void Level::IndexChunks()
	{
		// a chunk in 16 cells or so at most
		const double most = std::max(static_cast<double>(chunks.size()) * 16.0, 1048576.0);
		for (;; chunkGrid_ *= 2.0)
		{
			double cells = 0.0;
			for (const auto& chunk : chunks)
			{
				if (!(chunk.record.flags & gmxmap::ChunkEmpty))
					cells += (std::floor(chunk.bounds.max.x / chunkGrid_) - std::floor(chunk.bounds.min.x / chunkGrid_) + 1.0) *
						(std::floor(chunk.bounds.max.y / chunkGrid_) - std::floor(chunk.bounds.min.y / chunkGrid_) + 1.0);
			}
			if (!(cells > most))
				break;
		}
		std::vector<std::pair<Key, std::uint32_t>> keyed;
		for (std::uint32_t c = 0; c < chunks.size(); ++c)
		{
			const auto& chunk = chunks[c];
			if (chunk.record.flags & gmxmap::ChunkEmpty)
				continue;
			auto x0 = static_cast<std::int32_t>(std::floor(chunk.bounds.min.x / chunkGrid_)), x1 = static_cast<std::int32_t>(std::floor(chunk.bounds.max.x / chunkGrid_));
			auto y0 = static_cast<std::int32_t>(std::floor(chunk.bounds.min.y / chunkGrid_)), y1 = static_cast<std::int32_t>(std::floor(chunk.bounds.max.y / chunkGrid_));
			for (auto y = y0; y <= y1; ++y)
				for (auto x = x0; x <= x1; ++x)
					keyed.emplace_back(Key{x, y, 0}, c);
		}
		std::sort(keyed.begin(), keyed.end(),
			[](const auto& a, const auto& b) { return std::tie(a.first.x, a.first.y, a.second) < std::tie(b.first.x, b.first.y, b.second); });
		chunksAt_.reserve(keyed.size());
		for (std::size_t i = 0; i < keyed.size();)
		{
			auto key = keyed[i].first;
			auto first = static_cast<std::uint32_t>(chunksAt_.size());
			for (; i < keyed.size() && keyed[i].first == key; ++i)
				chunksAt_.push_back(&chunks[keyed[i].second]);
			chunkIndex_.emplace(key, std::pair(first, static_cast<std::uint32_t>(chunksAt_.size()) - first));
		}
	}

	std::span<const Chunk* const> Level::ChunksAt(double x, double y) const
	{
		auto found = chunkIndex_.find(Key{static_cast<std::int32_t>(std::floor(x / chunkGrid_)), static_cast<std::int32_t>(std::floor(y / chunkGrid_)), 0});
		if (found == chunkIndex_.end())
			return {};
		return std::span<const Chunk* const>(chunksAt_).subspan(found->second.first, found->second.second);
	}

	math::Vector3d Level::PointWorld(const Chunk& chunk, std::uint32_t i, std::uint32_t j) const
	{
		const auto& heightmap = HeightmapOf(chunk);
		const double cells = heightmap.record.chunkCells;
		return heightmap.Point(chunk.record.x * cells + i, chunk.record.y * cells + j, PointHeight(chunk, i, j));
	}

	std::optional<double> Level::CellHeight(const Chunk& chunk, double u, double v) const
	{
		const double cells = HeightmapOf(chunk).record.chunkCells;
		if (u < 0.0 || v < 0.0 || u > cells || v > cells)
			return std::nullopt;
		auto last = cells - 1.0;
		auto i = static_cast<std::uint32_t>(std::clamp(std::floor(u), 0.0, last));
		auto j = static_cast<std::uint32_t>(std::clamp(std::floor(v), 0.0, last));
		if (IsHole(chunk, i, j))
			return std::nullopt;
		double fu = std::clamp(u - i, 0.0, 1.0);
		double fv = std::clamp(v - j, 0.0, 1.0);
		double h00 = PointHeight(chunk, i, j);
		double h10 = PointHeight(chunk, i + 1, j);
		double h11 = PointHeight(chunk, i + 1, j + 1);
		double h01 = PointHeight(chunk, i, j + 1);
		// on the x side of the diagonal: (0,0) (1,0) (1,1). On the y side: (0,0) (1,1) (0,1)
		if (fu >= fv)
			return h00 + (h10 - h00) * fu + (h11 - h10) * fv;
		return h00 + (h11 - h01) * fu + (h01 - h00) * fv;
	}

	std::optional<double> Level::ChunkHeight(const Chunk& chunk, double x, double y) const
	{
		const auto& heightmap = HeightmapOf(chunk);
		if (!heightmap.upright)
			return std::nullopt;
		const double cells = heightmap.record.chunkCells;
		// a heightmap leaning a little: its x and y move with the height, so find where the line meets it again
		double z = heightmap.origin.z + chunk.record.base;
		double height = 0.0;
		for (int pass = 0; pass < 2; ++pass)
		{
			auto local = heightmap.Local({x, y, z});
			double u = local.x - chunk.record.x * cells;
			double v = local.y - chunk.record.y * cells;
			auto h = CellHeight(chunk, u, v);
			if (!h)
				return std::nullopt;
			height = heightmap.Point(local.x, local.y, *h).z;
			z = height;
		}
		return height;
	}

	std::optional<double> Level::GroundHeight(double x, double y, double below) const
	{
		std::optional<double> best;
		for (const auto* chunk : ChunksAt(x, y))
		{
			auto height = ChunkHeight(*chunk, x, y);
			if (height && *height <= below && (!best || *height > *best))
				best = height;
		}
		return best;
	}

	bool Level::Move(liquid::Place& place) const
	{
		if (!liquidMoves)
			return true;
		if (liquidMoves->Empty(place.body))
			return false;
		const double own = liquidMoves->Rise(place.body), rise = RiseOf(place.body, place.other, place.share);
		place.surface += rise;
		place.depth += rise;
		if (place.other != recipe::NoLiquid)
		{
			const double by = liquidMoves->Rise(place.other) - own;
			place.slope[0] += place.shareSlope[0] * by;
			place.slope[1] += place.shareSlope[1] * by;
		}
		const double flow = liquidMoves->Flow(place.body);
		place.flow[0] *= flow;
		place.flow[1] *= flow;
		return place.depth > 0.0;
	}

	namespace
	{
		/// Of two over each other the higher one goes down to its bed, under that it's the other
		bool Holds(const liquid::Place& other, const liquid::Place& place, double z)
		{
			const bool higher = other.surface > place.surface;
			const auto& top = higher ? other : place;
			return higher == (z >= top.surface - top.depth);
		}
	}

	bool Level::RiverAt(double x, double y, double z, liquid::Place& place) const
	{
		constexpr double Far = std::numeric_limits<double>::infinity();
		bool found = false;
		rivers.Near({{x, y, -Far}, {x, y, Far}}, [&](const liquid::Surface& surface) {
			surface.Each(x, y, [&](liquid::Place& other) {
				if (!Move(other) || (found && !Holds(other, place, z)))
					return;
				place = other;
				found = true;
			});
		});
		return found;
	}

	bool Level::LiquidAt(double x, double y, double z, liquid::Place& place) const
	{
		// what runs into another is that one's already where it's drawn over it
		constexpr double Together = 48.0;
		bool found = false;
		int order = 0;
		const auto take = [&](const liquid::Place& other, int its) {
			if (found)
			{
				const double over = other.surface - place.surface;
				// where they aren't as they're drawn one can go under the other
				const double level = RiseOf(other.body) == RiseOf(place.body) ? Together : 0.25;
				const bool better = std::abs(over) > Together ? Holds(other, place, z) : std::abs(over) > level ? over > 0.0 : its > order;
				if (!better)
					return;
			}
			place = other;
			order = its;
			found = true;
		};
		constexpr double Far = std::numeric_limits<double>::infinity();
		if (!rivers.Empty())
		{
			rivers.Near({{x, y, -Far}, {x, y, Far}}, [&](const liquid::Surface& surface) {
				surface.Each(x, y, [&](liquid::Place& other) {
					if (Move(other))
						take(other, liquidOrder[other.body] + 1);
				});
			});
		}
		liquidCells.Near(x, y, x, y, [&](std::uint32_t index) {
			const auto& area = liquids[index];
			if (const double surface = area.surface + RiseOf(area.body); surface > area.bottom && !Gone(area.body) && area.Inside(x, y))
				take({surface, surface - area.bottom, {}, {}, area.body}, 0);
		});
		return found;
	}

	std::optional<double> Level::GroundHeightNear(double x, double y, double z) const
	{
		std::optional<double> best;
		for (const auto* chunk : ChunksAt(x, y))
		{
			auto height = ChunkHeight(*chunk, x, y);
			if (height && (!best || std::abs(*height - z) < std::abs(*best - z)))
				best = height;
		}
		return best;
	}

	bool Level::UnderGround(const math::Vector3d& point) const
	{
		for (const auto* chunk : ChunksAt(point.x, point.y))
		{
			auto height = ChunkHeight(*chunk, point.x, point.y);
			double depth = HeightmapOf(*chunk).record.depth;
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
		std::size_t ground = capacity(chunks) + chunkBytes.capacity() + capacity(heightmaps);
		for (const auto& chunk : chunks)
			ground += capacity(chunk.view.levels);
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
			capacity(tileCells_) + capacity(tileCellTiles_) + capacity(meshBvhRoots) + capacity(meshSliverBvhRoots) + capacity(tileHasSlivers) +
			capacity(meshBvhNodes) + capacity(meshBvhTriangles);
		lookups += tileIndex_.size() * (sizeof(Key) + sizeof(std::uint32_t) + 2 * sizeof(void*)) + tileIndex_.bucket_count() * sizeof(void*);
		lookups += chunkIndex_.size() * (sizeof(Key) + 8 + 2 * sizeof(void*)) + chunkIndex_.bucket_count() * sizeof(void*) +
			capacity(chunksAt_);
		std::size_t packed = capacity(packedMeshes_);
		for (const auto& frame : packedMeshes_)
			packed += frame.capacity();
		return {
			{"vertex shapes", capacity(shapeVertices)},
			{"packed meshes", packed},
			{"indices", capacity(indices)},
			{"meshes", capacity(meshes) + capacity(modelMeshes) + capacity(lodMeshes) + capacity(meshBounds) + capacity(lodMeshBounds)},
			{"ground", ground},
			{"sweeps", sweeps.Bytes()},
			{"instances", capacity(instances)},
			{"foliage", capacity(foliage) + capacity(foliageCells)},
			{"hulls", capacity(hulls) + capacity(hullBounds) + capacity(hullData.vertices) + capacity(hullData.planes) + capacity(pieces)},
			{"tiles, models, materials and LOD nodes", capacity(tiles) + capacity(models) + capacity(materials) + capacity(lodNodes)},
			{"text", text},
			{"heightmap lightmaps", luxels(light.lightmaps.chunks)},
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

	bool Submerged(const Level& level, const Chunk& chunk, double depth)
	{
		const auto& b = chunk.bounds;
		bool under = false;
		level.liquidCells.Near(b.min.x, b.min.y, b.max.x, b.max.y, [&](std::uint32_t index) {
			const auto& area = level.liquids[index];
			// not one that can be let down
			under = under || (!(area.body < level.liquidBodies.size() && level.liquidBodies[area.body].low > 0.0) && b.max.z < area.surface - depth && area.Over(b.min.x, b.min.y, b.max.x, b.max.y) == liquid::Area::Cover::All);
		});
		return under;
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

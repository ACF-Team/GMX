#include "hammer/world_preview.h"

#include "hammer/terrain_grid.h"
#include "gmx/world/generator_registry.h"
#include "gmx/world/grid_ground.h"
#include "gmx/world/mesh_trace.h"
#include "gmx/world/triangle_mesh.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <thread>
#include <vector>

namespace gmx::hammer
{
	namespace
	{
		using math::Vector3d;
		using world::Occupancy;

		constexpr int MaxDetail = 4;
		/// In tiles from the camera: full detail inside the first, each further detail level out to the next
		constexpr double DetailRings[MaxDetail] = {2.0, 4.0, 8.0, 16.0};
		constexpr double ViewTiles = 24.0;
		constexpr double PropDistance = 8192.0;
		constexpr std::size_t MaxProps = 400;
		constexpr std::size_t MaxChunks = 6000;
		/// Results turned into GPU meshes a frame
		constexpr int ResultsPerFrame = 24;

		constexpr HammerColor UnknownMaterialColour{140, 140, 140, 255};
		/// A four-way blend's textures tint the ground, the preview can't draw the blend itself
		constexpr std::array<std::array<int, 3>, 4> BlendTints{{{255, 255, 255}, {255, 190, 120}, {130, 190, 255}, {170, 255, 140}}};
		constexpr HammerColor BoundsColour{80, 160, 255, 255};
		constexpr HammerColor TileColour{50, 90, 140, 255};

		bool IsWorldClass(std::string_view name)
		{
			return name == "gmx_map" || name == "gmx_layer" || name.starts_with("gmx_layer_");
		}

		struct EntityKeys
		{
			int id = 0;
			std::string className;
			std::vector<std::pair<std::string, std::string>> keys;

			const std::string* Get(std::string_view key) const
			{
				for (const auto& [k, v] : keys)
				{
					if (k == key)
						return &v;
				}
				return nullptr;
			}
		};

		EntityKeys KeysOf(IHammerEntity* entity)
		{
			EntityKeys out;
			out.id = entity->GetID();
			out.className = entity->GetClassName();
			int count = entity->GetKeyCount();
			for (int i = 0; i < count; ++i)
				out.keys.emplace_back(entity->GetKey(i), entity->GetValue(i));
			return out;
		}

		std::optional<double> NumberOf(const EntityKeys& entity, std::string_view key)
		{
			const std::string* text = entity.Get(key);
			if (!text || text->empty())
				return std::nullopt;
			char* end = nullptr;
			double value = std::strtod(text->c_str(), &end);
			if (end == text->c_str())
				return std::nullopt;
			return value;
		}

		bool IsPowerOfTwo(double value)
		{
			if (value < 1.0 || value != std::floor(value))
				return false;
			auto bits = static_cast<unsigned long long>(value);
			return (bits & (bits - 1)) == 0;
		}

		std::int64_t TileIndex(double at, double tileSize)
		{
			return static_cast<std::int64_t>(std::floor(at / tileSize));
		}

		/// gmx_map's ground, as gmxbsp compiles it into the heightfield
		struct Ground
		{
			bool on = false;
			std::string material;
			double spacing = 512.0;
			double texelSize = 1.0;
			double height = 0.0;
			double extent = 32768.0;
			/// Heightmap ground's
			std::shared_ptr<const TerrainGrid> grid;
			/// The tiles it has, and its lowest and highest point
			double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
			double low = 0.0, high = 0.0;

			double HeightAt(double x, double y) const
			{
				return grid ? grid->HeightAt(x, y) : height;
			}

			std::array<std::uint8_t, 4> BlendAt(double x, double y) const
			{
				return grid->BlendAt(x, y);
			}
		};

		/// gmx_map's ground as the layer called "ground", as gmxbsp hands it to the generators
		class GroundLayer final : public world::Generator
		{
		public:
			explicit GroundLayer(const Ground& ground) : ground_(ground)
			{
				u_ = {{1.0, 0.0, 0.0}, 0.0, ground.texelSize};
				v_ = {{0.0, -1.0, 0.0}, 0.0, ground.texelSize};
				heightAt_ = [this](double x, double y) { return ground_.HeightAt(x, y); };
				if (ground.grid && ground.grid->HasBlend())
					blendAt_ = [this](double x, double y) { return ground_.BlendAt(x, y); };
			}

			Occupancy OccupancyIn(const partition::Bounds& region) const override
			{
				if (!ground_.on || region.max.x <= ground_.minX || region.min.x >= ground_.maxX || region.max.y <= ground_.minY ||
					region.min.y >= ground_.maxY || region.max.z < ground_.low || region.min.z > ground_.high)
					return Occupancy::Empty;
				return Occupancy::Maybe;
			}

			std::optional<double> GroundAt(double x, double y) const override
			{
				if (!ground_.on || x < ground_.minX || x > ground_.maxX || y < ground_.minY || y > ground_.maxY)
					return std::nullopt;
				return world::GridSurfaceAt(x, y, ground_.spacing, 0, heightAt_);
			}

			void Generate(const world::ChunkRequest& request, std::span<const world::Stamp> stamps, const world::LayerReads&,
				world::ChunkContent& content) const override
			{
				world::GridGround(request, stamps, ground_.spacing, ground_.material, u_, v_, heightAt_, content, {}, 0.0, blendAt_);
			}

		private:
			const Ground& ground_;
			world::TextureAxis u_;
			world::TextureAxis v_;
			std::function<double(double, double)> heightAt_;
			std::function<std::array<std::uint8_t, 4>(double, double)> blendAt_;
		};

		struct Layer
		{
			std::string name;
			std::vector<std::size_t> reads;
			std::unique_ptr<world::Generator> generator;
		};

		/// What the map's gmx_map and gmx_layers make, built once for every change to them
		struct World
		{
			double tileSize = 8192.0;
			Ground ground;
			/// The ground first, then the gmx_layers
			std::vector<Layer> layers;
			bool sea = false;
			std::string seaMaterial;
			double seaHeight = 0.0;
			/// The tiles there's anything in
			std::int64_t lowX = 0, highX = -1, lowY = 0, highY = -1, lowZ = 0, highZ = -1;
		};

		using FileReader = std::function<std::optional<std::vector<std::uint8_t>>(std::string_view name)>;

		std::optional<std::vector<std::uint8_t>> ReadFile(const std::filesystem::path& path)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return std::nullopt;
			return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		}

		/// Errors read as Hammer's own messages: a full sentence. groundGrid is the heightmap ground's samples instead of its
		/// files', when the Terrain tool has them
		std::shared_ptr<World> BuildWorld(const std::vector<EntityKeys>& entities, const FileReader& readFile,
			std::shared_ptr<const TerrainGrid> groundGrid, std::string& error)
		{
			auto made = std::make_shared<World>();
			const EntityKeys* settings = nullptr;
			std::vector<const EntityKeys*> layers;
			for (const auto& entity : entities)
			{
				if (entity.className == "gmx_map" && !settings)
					settings = &entity;
				else if (entity.className != "gmx_map")
					layers.push_back(&entity);
			}
			if (!settings)
				return nullptr;

			if (auto tileSize = NumberOf(*settings, "tilesize"))
			{
				if (!IsPowerOfTwo(*tileSize) || *tileSize < 1024.0)
				{
					error = std::format("gmx_map's Tile Size {} isn't a power of two of 1024 or more.", *tileSize);
					return nullptr;
				}
				made->tileSize = *tileSize;
			}

			auto& ground = made->ground;
			const std::string* kind = settings->Get("ground");
			if (kind && !kind->empty())
			{
				ground.on = true;
				const std::string* material = settings->Get("ground_material");
				if (!material || material->empty())
				{
					error = "gmx_map's ground needs a Ground Material.";
					return nullptr;
				}
				ground.material = *material;
				ground.spacing = NumberOf(*settings, "ground_spacing").value_or(ground.spacing);
				if (!IsPowerOfTwo(ground.spacing) || ground.spacing > made->tileSize)
				{
					error = std::format("gmx_map's Ground Spacing {} isn't a power of two up to the tile size.", ground.spacing);
					return nullptr;
				}
				ground.texelSize = std::max(NumberOf(*settings, "ground_texelsize").value_or(1.0), 1.0 / 64.0);
				double minX = -ground.extent, minY = -ground.extent, maxX = ground.extent, maxY = ground.extent;
				if (*kind == "flat")
				{
					ground.height = NumberOf(*settings, "ground_height").value_or(0.0);
					ground.extent = NumberOf(*settings, "ground_extent").value_or(ground.extent);
					minX = minY = -ground.extent;
					maxX = maxY = ground.extent;
					ground.low = ground.high = ground.height;
				}
				else if (*kind == "heightmap")
				{
					if (!groundGrid)
					{
						const std::string* file = settings->Get("ground_file");
						auto bytes = file && !file->empty() ? readFile(*file) : std::nullopt;
						if (!bytes)
						{
							error = std::format("gmx_map's Heightmap File \"{}\" can't be read.", file ? *file : "");
							return nullptr;
						}
						auto grid = TerrainGrid::FromHeightFile(*bytes);
						if (!grid)
						{
							error = std::format("gmx_map's Heightmap File \"{}\": {}.", *file, grid.error());
							return nullptr;
						}
						if (const std::string* blendFile = settings->Get("ground_blendfile"); blendFile && !blendFile->empty())
						{
							auto blendBytes = readFile(*blendFile);
							auto blend = blendBytes ? grid->LoadBlendFile(*blendBytes) : std::unexpected(std::string("it can't be read"));
							if (!blend)
							{
								error = std::format("gmx_map's Blend Map File \"{}\": {}.", *blendFile, blend.error());
								return nullptr;
							}
						}
						groundGrid = std::make_shared<const TerrainGrid>(std::move(*grid));
					}
					ground.grid = groundGrid;
					const auto& h = *ground.grid;
					minX = h.OriginX();
					minY = h.OriginY();
					maxX = h.OriginX() + (h.Columns() - 1) * h.Spacing();
					maxY = h.OriginY() + (h.Rows() - 1) * h.Spacing();
					ground.low = h.LowestStep() * h.Scale();
					ground.high = h.HighestStep() * h.Scale();
				}
				else
				{
					error = std::format("gmx_map's Ground is \"{}\", not flat or heightmap.", *kind);
					return nullptr;
				}
				// whole tiles, as gmxbsp makes its columns
				double tile = made->tileSize;
				ground.minX = TileIndex(minX, tile) * tile;
				ground.minY = TileIndex(minY, tile) * tile;
				ground.maxX = (TileIndex(maxX - 1e-6, tile) + 1) * tile;
				ground.maxY = (TileIndex(maxY - 1e-6, tile) + 1) * tile;
			}

			if (const std::string* sea = settings->Get("sea_material"); sea && !sea->empty())
			{
				made->sea = true;
				made->seaMaterial = *sea;
				made->seaHeight = NumberOf(*settings, "sea_height").value_or(0.0);
			}

			if (!ground.on)
			{
				if (!layers.empty())
					error = "gmx_layer needs gmx_map's ground.";
				return made;
			}

			made->layers.push_back({"ground", {}, std::make_unique<GroundLayer>(made->ground)});
			world::GeneratorContext context;
			context.mapFile = readFile;
			for (const EntityKeys* entity : layers)
			{
				world::KeyValues block;
				if (entity->className.starts_with("gmx_layer_"))
					block.pairs.emplace_back("generator", entity->className.substr(10));
				for (const auto& pair : entity->keys)
				{
					if (pair.first != "origin")
						block.pairs.push_back(pair);
				}
				Layer layer;
				layer.name = block.Get("name") ? std::string(*block.Get("name")) : std::format("layer{}", made->layers.size());
				auto where = std::format("{} \"{}\"", entity->className, layer.name);
				if (std::ranges::any_of(made->layers, [&](const Layer& other) { return other.name == layer.name; }))
				{
					error = std::format("{}: its name is taken.", where);
					return nullptr;
				}
				for (auto part : std::string_view(block.Get("reads").value_or("")) | std::views::split(' '))
				{
					std::string_view read(part.begin(), part.end());
					if (read.empty())
						continue;
					auto earlier = std::ranges::find(made->layers, read, &Layer::name);
					if (earlier == made->layers.end())
					{
						error = std::format("{} reads \"{}\", which isn't the ground or an earlier layer.", where, read);
						return nullptr;
					}
					layer.reads.push_back(static_cast<std::size_t>(earlier - made->layers.begin()));
				}
				auto withReads = context;
				for (auto read : layer.reads)
					withReads.reads.push_back(made->layers[read].generator.get());
				auto generator = world::BuiltInGenerators().Make(block.Get("generator").value_or(""), block, withReads);
				if (!generator)
				{
					error = std::format("{}: {}.", where, generator.error());
					return nullptr;
				}
				layer.generator = std::move(*generator);
				made->layers.push_back(std::move(layer));
			}

			// the ground's tiles, a tile further each way, from under its lowest point to a tile over its highest
			double tile = made->tileSize;
			made->lowX = TileIndex(ground.minX, tile) - 1;
			made->highX = TileIndex(ground.maxX - 1e-6, tile) + 1;
			made->lowY = TileIndex(ground.minY, tile) - 1;
			made->highY = TileIndex(ground.maxY - 1e-6, tile) + 1;
			made->lowZ = TileIndex(std::min(ground.low, made->sea ? made->seaHeight : ground.low), tile) - 1;
			made->highZ = TileIndex(std::max(ground.high, made->sea ? made->seaHeight : ground.high), tile) + 1;
			return made;
		}

		struct ChunkId
		{
			std::int64_t x = 0, y = 0, z = 0;
			int detail = 0;

			auto operator<=>(const ChunkId&) const = default;
		};

		/// Triangles of one material, ready to go to the GPU but for their texture coordinates
		struct Part
		{
			std::string material;
			std::vector<Vector3d> positions;
			std::vector<math::Vector3f> normals;
			std::vector<std::array<double, 2>> texels;
			std::vector<std::array<std::uint8_t, 4>> blends;
			std::vector<std::uint32_t> indices;
		};

		struct ChunkResult
		{
			IHammerDocument* doc = nullptr;
			std::uint64_t generation = 0;
			std::uint64_t serial = 0;
			ChunkId id;
			std::vector<Part> parts;
			std::vector<world::Prop> props;
			std::shared_ptr<world::MeshTraceTree> trace;
			partition::Bounds bounds;
		};

		void AddMesh(const world::TriangleMesh& mesh, std::vector<Part>& parts)
		{
			if (mesh.Empty())
				return;
			auto normals = world::VertexNormals(mesh);
			std::vector<int> partOf(mesh.materials.size(), -1);
			std::vector<std::uint32_t> remap(mesh.vertices.size(), UINT32_MAX);
			std::vector<int> remapPart(mesh.vertices.size(), -1);
			for (const auto& triangle : mesh.triangles)
			{
				if (triangle.material >= mesh.materials.size())
					continue;
				int& index = partOf[triangle.material];
				if (index < 0)
				{
					index = static_cast<int>(parts.size());
					parts.push_back({mesh.materials[triangle.material]});
				}
				Part& part = parts[static_cast<std::size_t>(index)];
				for (auto vertex : triangle.vertices)
				{
					if (remapPart[vertex] != index)
					{
						remapPart[vertex] = index;
						remap[vertex] = static_cast<std::uint32_t>(part.positions.size());
						const auto& source = mesh.vertices[vertex];
						part.positions.push_back(source.position);
						const auto& n = vertex < normals.size() ? normals[vertex] : Vector3d{0.0, 0.0, 1.0};
						part.normals.push_back({static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)});
						part.texels.push_back({source.texture[0], source.texture[1]});
						part.blends.push_back(source.blend);
					}
					part.indices.push_back(remap[vertex]);
				}
			}
		}

		/// One tile of the world at a detail, the way gmxbsp's layer runner makes it, plus the ground and sea it compiles on
		/// their own
		ChunkResult MakeChunk(const World& world, ChunkId id)
		{
			ChunkResult out;
			out.id = id;
			world::ChunkRequest request;
			request.key = {id.x, id.y, id.z};
			request.detail = id.detail;
			double tile = world.tileSize;
			Vector3d corner{id.x * tile, id.y * tile, id.z * tile};
			request.bounds = {corner, corner + Vector3d{tile, tile, tile}};
			out.bounds = request.bounds;

			std::vector<world::Stamp> stamps;
			for (std::size_t i = 0; i < world.layers.size(); ++i)
			{
				auto first = stamps.size();
				world.layers[i].generator->StampsIn(request, stamps);
				for (auto& stamp : stamps | std::views::drop(first))
					stamp.layer = i;
			}
			std::vector<world::ChunkContent> contents(world.layers.size());
			std::vector<world::Stamp> others;
			auto combined = std::make_shared<world::TriangleMesh>();
			for (std::size_t i = 0; i < world.layers.size(); ++i)
			{
				const auto& layer = world.layers[i];
				if (layer.generator->OccupancyIn(request.bounds) == Occupancy::Empty)
					continue;
				others.clear();
				for (const auto& stamp : stamps)
				{
					if (stamp.layer != i)
						others.push_back(stamp);
				}
				world::LayerReads reads;
				for (auto read : layer.reads)
					reads.Add(world.layers[read].name, &contents[read]);
				layer.generator->Generate(request, others, reads, contents[i]);
				// gmxbsp keeps a layer's meshes and props: what a layer makes as brushes isn't compiled
				const auto& mesh = contents[i].mesh;
				AddMesh(id.detail > 0 ? world::WithSkirts(mesh, world.ground.spacing * (1 << id.detail), tile) : mesh, out.parts);
				world::Append(*combined, mesh);
				if (i > 0)
					out.props.insert(out.props.end(), contents[i].props.begin(), contents[i].props.end());
			}

			if (world.sea && world.seaHeight >= request.bounds.min.z && world.seaHeight < request.bounds.max.z)
			{
				world::TriangleMesh sea;
				auto material = sea.Material(world.seaMaterial);
				for (auto [x, y] : {std::pair{0, 0}, std::pair{1, 0}, std::pair{1, 1}, std::pair{0, 1}})
				{
					world::MeshVertex vertex;
					vertex.position = {corner.x + x * tile, corner.y + y * tile, world.seaHeight};
					vertex.texture[0] = vertex.position.x / 0.25;
					vertex.texture[1] = -vertex.position.y / 0.25;
					sea.vertices.push_back(vertex);
				}
				sea.triangles.push_back({{0, 2, 1}, material});
				sea.triangles.push_back({{0, 3, 2}, material});
				AddMesh(sea, out.parts);
				world::Append(*combined, sea);
			}

			if (!combined->Empty())
				out.trace = std::make_shared<world::MeshTraceTree>(combined);
			return out;
		}
	}

	/// Chunks made on other threads, a few at a time, nearest first
	class WorldPreview::Workers
	{
	public:
		struct Job
		{
			IHammerDocument* doc;
			std::uint64_t generation;
			std::uint64_t serial;
			std::shared_ptr<const World> world;
			ChunkId id;
			double distance;
		};

		Workers()
		{
			unsigned count = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u);
			for (unsigned i = 0; i < count; ++i)
				threads_.emplace_back([this](std::stop_token stop) { Run(stop); });
		}

		~Workers()
		{
			for (auto& thread : threads_)
				thread.request_stop();
			wake_.notify_all();
			threads_.clear();
		}

		void Add(Job job)
		{
			{
				std::scoped_lock lock(mutex_);
				jobs_.push_back(std::move(job));
			}
			wake_.notify_one();
		}

		/// Jobs for a document's older worlds are dropped
		void Forget(IHammerDocument* doc, std::uint64_t generation)
		{
			std::scoped_lock lock(mutex_);
			std::erase_if(jobs_, [&](const Job& job) { return job.doc == doc && job.generation < generation; });
			std::erase_if(results_, [&](const ChunkResult& result) { return result.doc == doc && result.generation < generation; });
		}

		void ForgetDocument(IHammerDocument* doc)
		{
			std::scoped_lock lock(mutex_);
			std::erase_if(jobs_, [&](const Job& job) { return job.doc == doc; });
			std::erase_if(results_, [&](const ChunkResult& result) { return result.doc == doc; });
		}

		std::vector<ChunkResult> TakeResults(int most)
		{
			std::scoped_lock lock(mutex_);
			std::vector<ChunkResult> out;
			while (!results_.empty() && static_cast<int>(out.size()) < most)
			{
				out.push_back(std::move(results_.front()));
				results_.pop_front();
			}
			return out;
		}

	private:
		void Run(std::stop_token stop)
		{
			while (!stop.stop_requested())
			{
				Job job;
				{
					std::unique_lock lock(mutex_);
					wake_.wait(lock, stop, [&] { return !jobs_.empty(); });
					if (stop.stop_requested())
						return;
					auto nearest = std::ranges::min_element(jobs_, {}, &Job::distance);
					job = std::move(*nearest);
					jobs_.erase(nearest);
					++running_;
				}
				ChunkResult result = MakeChunk(*job.world, job.id);
				result.doc = job.doc;
				result.generation = job.generation;
				result.serial = job.serial;
				std::scoped_lock lock(mutex_);
				--running_;
				results_.push_back(std::move(result));
			}
		}

		std::mutex mutex_;
		std::condition_variable_any wake_;
		std::vector<Job> jobs_;
		std::deque<ChunkResult> results_;
		int running_ = 0;
		std::vector<std::jthread> threads_;
	};

	struct WorldPreview::Document
	{
		struct Chunk
		{
			enum class State
			{
				Queued,
				Ready,
				Empty,
			};

			State state = State::Queued;
			/// Of the job that makes it: results of older jobs are dropped
			std::uint64_t serial = 0;
			std::vector<IHammerMeshBuffer*> buffers;
			std::vector<world::Prop> props;
			std::shared_ptr<world::MeshTraceTree> trace;
			partition::Bounds bounds;
			std::uint64_t used = 0;
		};

		IHammerDocument* doc = nullptr;
		bool dirty = true;
		std::string signature;
		std::shared_ptr<const World> world;
		std::uint64_t generation = 0;
		std::uint64_t serial = 0;
		std::map<ChunkId, Chunk> chunks;
		std::uint64_t frame = 0;
		std::string reported;
		/// Files the world reads, by path, until Reload
		std::map<std::filesystem::path, std::shared_ptr<const std::vector<std::uint8_t>>> files;

		/// The Terrain tool's ground
		std::shared_ptr<const TerrainGrid> groundGrid;
		/// Where the ground or a file changed since the world was made: only the tiles there are made again
		bool regionChanged = false;
		double changedMinX = 0.0, changedMinY = 0.0, changedMaxX = 0.0, changedMaxY = 0.0;

		void ReleaseChunks()
		{
			for (auto& [id, chunk] : chunks)
			{
				for (auto* buffer : chunk.buffers)
					buffer->Release();
			}
			chunks.clear();
		}
	};

	WorldPreview::WorldPreview() = default;

	WorldPreview::~WorldPreview() = default;

	void WorldPreview::Init(IHammerHost* host)
	{
		host_ = host;
		workers_ = std::make_unique<Workers>();
	}

	void WorldPreview::Shutdown()
	{
		workers_.reset();
		for (auto& [doc, document] : documents_)
			document->ReleaseChunks();
		documents_.clear();
	}

	WorldPreview::Document& WorldPreview::DocumentOf(IHammerDocument* doc)
	{
		auto& document = documents_[doc];
		if (!document)
		{
			document = std::make_unique<Document>();
			document->doc = doc;
		}
		return *document;
	}

	void WorldPreview::OnDocumentOpened(IHammerDocument* doc)
	{
		DocumentOf(doc).dirty = true;
	}

	void WorldPreview::OnDocumentClosed(IHammerDocument* doc)
	{
		auto it = documents_.find(doc);
		if (it == documents_.end())
			return;
		if (workers_)
			workers_->ForgetDocument(doc);
		it->second->ReleaseChunks();
		documents_.erase(it);
	}

	void WorldPreview::OnDocumentSaved(IHammerDocument* doc)
	{
		// relative file names now resolve beside the VMF
		Reload(doc);
	}

	void WorldPreview::Reload(IHammerDocument* doc)
	{
		auto& document = DocumentOf(doc);
		document.signature.clear();
		document.files.clear();
		document.dirty = true;
		host_->RedrawAllViews();
	}

	void WorldPreview::SetGround(IHammerDocument* doc, std::shared_ptr<const TerrainGrid> grid, double minX, double minY, double maxX,
		double maxY)
	{
		auto& document = DocumentOf(doc);
		const bool partly = document.groundGrid && grid;
		document.groundGrid = std::move(grid);
		Changed(document, partly ? minX : 0.0, minY, partly ? maxX : -1.0, maxY);
	}

	void WorldPreview::SetFile(IHammerDocument* doc, const std::filesystem::path& path, std::vector<std::uint8_t> bytes, double minX,
		double minY, double maxX, double maxY)
	{
		auto& document = DocumentOf(doc);
		document.files[path] = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
		Changed(document, minX, minY, maxX, maxY);
	}

	void WorldPreview::Changed(Document& document, double minX, double minY, double maxX, double maxY)
	{
		if (document.world && minX <= maxX && minY <= maxY)
		{
			if (!document.regionChanged)
			{
				document.changedMinX = minX;
				document.changedMinY = minY;
				document.changedMaxX = maxX;
				document.changedMaxY = maxY;
			}
			document.changedMinX = std::min(document.changedMinX, minX);
			document.changedMinY = std::min(document.changedMinY, minY);
			document.changedMaxX = std::max(document.changedMaxX, maxX);
			document.changedMaxY = std::max(document.changedMaxY, maxY);
			document.regionChanged = true;
		}
		else
		{
			// all of it
			document.signature.clear();
		}
		document.dirty = true;
		host_->RedrawAllViews();
	}

	void WorldPreview::OnEntityAdded(IHammerEntity* entity)
	{
		if (IsWorldClass(entity->GetClassName()))
			DocumentOf(entity->GetDocument()).dirty = true;
	}

	void WorldPreview::OnEntityRemoved(IHammerEntity* entity)
	{
		if (IsWorldClass(entity->GetClassName()))
			DocumentOf(entity->GetDocument()).dirty = true;
	}

	void WorldPreview::OnEntityChanged(IHammerEntity* entity)
	{
		// a class changed away from a world class still has to count, so any entity change is checked against the signature
		if (IHammerDocument* doc = entity->GetDocument())
			DocumentOf(doc).dirty = true;
	}

	void WorldPreview::SetVisible(bool visible)
	{
		visible_ = visible;
		host_->RedrawAllViews();
	}

	void WorldPreview::OnFrame()
	{
		if (!workers_)
			return;

		bool changed = false;
		for (auto& result : workers_->TakeResults(ResultsPerFrame))
		{
			auto it = documents_.find(result.doc);
			if (it == documents_.end() || it->second->generation != result.generation)
				continue;
			auto& document = *it->second;
			auto chunk = document.chunks.find(result.id);
			if (chunk == document.chunks.end() || chunk->second.serial != result.serial)
				continue;
			auto& entry = chunk->second;
			for (auto* buffer : entry.buffers)
				buffer->Release();
			entry.buffers.clear();

			for (const auto& part : result.parts)
			{
				auto& size = materialSizes_[part.material];
				if (size.first == 0)
				{
					int width = 0, height = 0;
					size = host_->GetMaterialSize(part.material.c_str(), width, height) ? std::pair{width, height} : std::pair{-1, -1};
				}
				const bool known = size.first > 0;
				const double width = known ? size.first : 512.0, height = known ? size.second : 512.0;
				// less a whole number of textures: small enough for floats
				double baseU = INFINITY, baseV = INFINITY;
				for (const auto& texel : part.texels)
				{
					baseU = std::min(baseU, texel[0]);
					baseV = std::min(baseV, texel[1]);
				}
				baseU = std::floor(baseU / width) * width;
				baseV = std::floor(baseV / height) * height;

				std::vector<HammerMeshVertex> vertices(part.positions.size());
				for (std::size_t i = 0; i < vertices.size(); ++i)
				{
					auto& v = vertices[i];
					v.position = {part.positions[i].x, part.positions[i].y, part.positions[i].z};
					v.normal = {part.normals[i].x, part.normals[i].y, part.normals[i].z};
					v.u = static_cast<float>((part.texels[i][0] - baseU) / width);
					v.v = static_cast<float>((part.texels[i][1] - baseV) / height);
					if (!known)
						v.color = UnknownMaterialColour;
					else
					{
						int tint[3] = {0, 0, 0};
						const auto& blend = part.blends[i];
						int total = std::max(1, blend[0] + blend[1] + blend[2] + blend[3]);
						for (int k = 0; k < 4; ++k)
						{
							for (int c = 0; c < 3; ++c)
								tint[c] += BlendTints[k][c] * blend[k];
						}
						v.color = {std::uint8_t(tint[0] / total), std::uint8_t(tint[1] / total), std::uint8_t(tint[2] / total), 255};
					}
				}
				HammerMesh mesh{};
				mesh.pVertices = vertices.data();
				mesh.nVertices = static_cast<int>(vertices.size());
				mesh.pIndices = part.indices.data();
				mesh.nIndices = static_cast<int>(part.indices.size());
				mesh.primitive = HAMMER_PRIMITIVE_TRIANGLES;
				mesh.pszMaterial = known ? part.material.c_str() : nullptr;
				if (IHammerMeshBuffer* buffer = host_->CreateMeshBuffer(mesh))
					entry.buffers.push_back(buffer);
			}
			entry.props = std::move(result.props);
			entry.trace = std::move(result.trace);
			entry.bounds = result.bounds;
			entry.state = entry.buffers.empty() && entry.props.empty() && !entry.trace ? Document::Chunk::State::Empty
																						  : Document::Chunk::State::Ready;
			changed = true;
		}
		if (changed)
			host_->RedrawAllViews();
	}
}

namespace gmx::hammer
{
	void WorldPreview::Refresh(Document& document)
	{
		if (!document.dirty)
			return;
		document.dirty = false;
		IHammerDocument* doc = document.doc;

		std::vector<EntityKeys> entities;
		int count = doc->GetEntityCount();
		for (int i = 0; i < count; ++i)
		{
			IHammerEntity* entity = doc->GetEntity(i);
			if (IsWorldClass(entity->GetClassName()))
				entities.push_back(KeysOf(entity));
		}
		// gmxbsp runs layers in the VMF's order, which is the order they were made in
		std::ranges::sort(entities, {}, &EntityKeys::id);

		std::filesystem::path folder;
		if (const char* file = doc->GetFileName(); file && *file)
			folder = std::filesystem::path(file).parent_path();
		std::string signature = folder.string();
		for (const auto& entity : entities)
		{
			signature += '\n';
			signature += entity.className;
			for (const auto& [key, value] : entity.keys)
			{
				if (key == "origin")
					continue;
				signature += '\x1f';
				signature += key;
				signature += '=';
				signature += value;
			}
		}
		const bool same = signature == document.signature;
		if (same && !document.regionChanged)
			return;
		document.signature = std::move(signature);

		FileReader reader = [folder, &document](std::string_view name) -> std::optional<std::vector<std::uint8_t>> {
			std::filesystem::path path(name);
			if (path.is_relative())
			{
				if (folder.empty())
					return std::nullopt;
				path = folder / path;
			}
			auto& cached = document.files[path];
			if (!cached)
			{
				auto bytes = ReadFile(path);
				if (!bytes)
				{
					document.files.erase(path);
					return std::nullopt;
				}
				cached = std::make_shared<const std::vector<std::uint8_t>>(std::move(*bytes));
			}
			return *cached;
		};
		std::string error;
		auto world = BuildWorld(entities, reader, document.groundGrid, error);
		if (!error.empty() && error != document.reported)
			host_->Msg(HAMMER_MSG_WARNING, ("GMX world preview: " + error).c_str());
		document.reported = error;

		// only the ground or a file changed: the tiles near the change are made again, the rest stay
		if (same && document.regionChanged && world && document.world)
		{
			document.regionChanged = false;
			document.world = std::move(world);
			const double margin = document.world->tileSize;
			for (auto it = document.chunks.begin(); it != document.chunks.end();)
			{
				const auto& bounds = it->second.bounds;
				if (bounds.max.x < document.changedMinX - margin || bounds.min.x > document.changedMaxX + margin ||
					bounds.max.y < document.changedMinY - margin || bounds.min.y > document.changedMaxY + margin)
				{
					++it;
					continue;
				}
				// drawn as it was until the new one's made
				if (it->second.state == Document::Chunk::State::Empty)
				{
					it = document.chunks.erase(it);
					continue;
				}
				it->second.serial = ++document.serial;
				workers_->Add({doc, document.generation, it->second.serial, document.world, it->first, 0.0});
				++it;
			}
			return;
		}

		document.regionChanged = false;
		++document.generation;
		workers_->Forget(doc, document.generation);
		document.ReleaseChunks();
		document.world = std::move(world);
	}

	void WorldPreview::Render3D(IHammerRender* render)
	{
		if (!visible_ || !workers_)
			return;
		IHammerView* view = render->GetHammerView();
		IHammerDocument* doc = view->GetDocument();
		auto& document = DocumentOf(doc);
		Refresh(document);
		if (!document.world || document.world->layers.empty())
			return;
		const World& world = *document.world;
		const std::uint64_t frame = ++document.frame;

		HammerVector eye{};
		view->GetCameraPosition(eye);
		const double tile = world.tileSize;
		const std::int64_t eyeX = TileIndex(eye.x, tile), eyeY = TileIndex(eye.y, tile);
		const auto range = static_cast<std::int64_t>(ViewTiles);

		std::vector<Document::Chunk*> drawn;
		for (std::int64_t ty = std::max(eyeY - range, world.lowY); ty <= std::min(eyeY + range, world.highY); ++ty)
		{
			for (std::int64_t tx = std::max(eyeX - range, world.lowX); tx <= std::min(eyeX + range, world.highX); ++tx)
			{
				const double across = std::hypot((tx + 0.5) * tile - eye.x, (ty + 0.5) * tile - eye.y) / tile;
				if (across > ViewTiles)
					continue;
				int detail = MaxDetail;
				for (int d = 0; d < MaxDetail; ++d)
				{
					if (across < DetailRings[d])
					{
						detail = d;
						break;
					}
				}
				for (std::int64_t tz = world.lowZ; tz <= world.highZ; ++tz)
				{
					ChunkId id{tx, ty, tz, detail};
					auto [it, made] = document.chunks.try_emplace(id);
					auto& chunk = it->second;
					chunk.used = frame;
					if (made)
					{
						Vector3d corner{tx * tile, ty * tile, tz * tile};
						chunk.bounds = {corner, corner + Vector3d{tile, tile, tile}};
						bool any = world.sea && world.seaHeight >= chunk.bounds.min.z && world.seaHeight < chunk.bounds.max.z;
						for (std::size_t i = 0; i < world.layers.size() && !any; ++i)
							any = world.layers[i].generator->OccupancyIn(chunk.bounds) != Occupancy::Empty;
						if (!any)
							chunk.state = Document::Chunk::State::Empty;
						else
						{
							double distance = across * tile + std::abs((tz + 0.5) * tile - eye.z);
							chunk.serial = ++document.serial;
							workers_->Add({doc, document.generation, chunk.serial, document.world, id, distance});
						}
					}
					if (chunk.state == Document::Chunk::State::Ready)
					{
						drawn.push_back(&chunk);
						continue;
					}
					if (chunk.state == Document::Chunk::State::Empty)
						continue;
					// another detail of the same tile meanwhile
					for (int d = 0; d <= MaxDetail; ++d)
					{
						auto other = document.chunks.find({tx, ty, tz, d});
						if (d != detail && other != document.chunks.end() && other->second.state == Document::Chunk::State::Ready)
						{
							other->second.used = frame;
							drawn.push_back(&other->second);
							break;
						}
					}
				}
			}
		}

		// meshes of materials the game doesn't have draw in their vertex colour
		render->SetHammerRenderMode(HAMMER_RENDER_FLAT);
		for (auto* chunk : drawn)
		{
			for (auto* buffer : chunk->buffers)
				render->DrawHammerMeshBuffer(buffer);
		}

		std::vector<std::pair<double, const world::Prop*>> props;
		for (auto* chunk : drawn)
		{
			for (const auto& prop : chunk->props)
			{
				double distance = std::hypot(prop.origin.x - eye.x, prop.origin.y - eye.y, prop.origin.z - eye.z);
				if (distance < PropDistance)
					props.emplace_back(distance, &prop);
			}
		}
		if (props.size() > MaxProps)
		{
			std::ranges::nth_element(props, props.begin() + MaxProps, {}, &std::pair<double, const world::Prop*>::first);
			props.resize(MaxProps);
		}
		for (const auto& [distance, prop] : props)
		{
			HammerVector origin{prop->origin.x, prop->origin.y, prop->origin.z};
			HammerVector angles{prop->angles.x, prop->angles.y, prop->angles.z};
			render->DrawHammerModel(prop->model.c_str(), origin, angles);
		}

		if (document.chunks.size() > MaxChunks)
		{
			std::vector<std::pair<std::uint64_t, ChunkId>> old;
			for (const auto& [id, chunk] : document.chunks)
			{
				if (chunk.state != Document::Chunk::State::Queued && chunk.used + 2 < frame)
					old.emplace_back(chunk.used, id);
			}
			std::ranges::sort(old);
			std::size_t remove = std::min(old.size(), document.chunks.size() - MaxChunks * 4 / 5);
			for (std::size_t i = 0; i < remove; ++i)
			{
				auto it = document.chunks.find(old[i].second);
				for (auto* buffer : it->second.buffers)
					buffer->Release();
				document.chunks.erase(it);
			}
		}
	}

	void WorldPreview::Render2D(IHammerRender* render)
	{
		if (!visible_)
			return;
		IHammerView* view = render->GetHammerView();
		auto& document = DocumentOf(view->GetDocument());
		Refresh(document);
		if (!document.world || !document.world->ground.on)
			return;
		const World& world = *document.world;
		const Ground& ground = world.ground;

		render->SetHammerRenderMode(HAMMER_RENDER_WIREFRAME);
		render->SetHammerDrawColor(BoundsColour);
		render->DrawHammerBox({ground.minX, ground.minY, ground.low}, {ground.maxX, ground.maxY, ground.high}, false);

		// the tile grid where its lines are far enough apart to read
		int horizontal = 0, vertical = 1, depth = 2;
		view->GetAxes(horizontal, vertical, depth);
		if (horizontal > 1 || vertical > 1 || view->GetZoom() * world.tileSize < 24.0)
			return;
		int width = 0, height = 0;
		view->GetViewportSize(width, height);
		HammerVector a{}, b{};
		view->ClientToWorld(a, {0.0, 0.0});
		view->ClientToWorld(b, {static_cast<double>(width), static_cast<double>(height)});
		auto axis = [](const HammerVector& v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
		double lowH = std::max(std::min(axis(a, horizontal), axis(b, horizontal)), ground.minX);
		double highH = std::min(std::max(axis(a, horizontal), axis(b, horizontal)), ground.maxX);
		double lowV = std::max(std::min(axis(a, vertical), axis(b, vertical)), ground.minY);
		double highV = std::min(std::max(axis(a, vertical), axis(b, vertical)), ground.maxY);
		if (lowH >= highH || lowV >= highV)
			return;
		render->SetHammerDrawColor(TileColour);
		auto point = [&](double h, double v) {
			HammerVector p{};
			(horizontal == 0 ? p.x : p.y) = h;
			(vertical == 0 ? p.x : p.y) = v;
			return p;
		};
		const double tile = world.tileSize;
		for (double h = std::ceil(lowH / tile) * tile; h <= highH; h += tile)
			render->DrawHammerLine(point(h, lowV), point(h, highV));
		for (double v = std::ceil(lowV / tile) * tile; v <= highV; v += tile)
			render->DrawHammerLine(point(lowH, v), point(highH, v));
	}

	bool WorldPreview::PickRay(IHammerDocument* doc, const HammerVector& start, const HammerVector& end, double& fraction,
		HammerVector& normal)
	{
		if (!visible_)
			return false;
		auto it = documents_.find(doc);
		if (it == documents_.end() || !it->second->world)
			return false;
		auto& document = *it->second;
		const Vector3d from{start.x, start.y, start.z};
		const Vector3d delta = Vector3d{end.x, end.y, end.z} - from;
		bool hit = false;
		for (const auto& [id, chunk] : document.chunks)
		{
			// what was drawn last
			if (chunk.state != Document::Chunk::State::Ready || !chunk.trace || chunk.used + 8 < document.frame)
				continue;
			// the segment against the tile's box first
			double low = 0.0, high = 1.0;
			const double begin[3] = {from.x, from.y, from.z}, step[3] = {delta.x, delta.y, delta.z};
			const double mins[3] = {chunk.bounds.min.x, chunk.bounds.min.y, chunk.bounds.min.z};
			const double maxs[3] = {chunk.bounds.max.x, chunk.bounds.max.y, chunk.bounds.max.z};
			bool through = true;
			for (int k = 0; k < 3 && through; ++k)
			{
				if (std::abs(step[k]) < 1e-12)
				{
					through = begin[k] >= mins[k] - 1.0 && begin[k] <= maxs[k] + 1.0;
					continue;
				}
				double t0 = (mins[k] - 1.0 - begin[k]) / step[k], t1 = (maxs[k] + 1.0 - begin[k]) / step[k];
				if (t0 > t1)
					std::swap(t0, t1);
				low = std::max(low, t0);
				high = std::min(high, t1);
				through = low <= high;
			}
			if (!through || (hit && low >= fraction))
				continue;
			auto found = chunk.trace->Sweep(from, delta, {});
			if (found && (!hit || found->fraction < fraction))
			{
				fraction = found->fraction;
				normal = {found->normal.x, found->normal.y, found->normal.z};
				hit = true;
			}
		}
		return hit;
	}

	std::string WorldPreview::Describe(IHammerDocument* doc)
	{
		auto& document = DocumentOf(doc);
		Refresh(document);
		if (!document.reported.empty())
			return document.reported;
		if (!document.world)
			return "The map has no gmx_map.";
		const World& world = *document.world;
		const Ground& ground = world.ground;
		std::string text;
		if (!ground.on)
			text = "No ground.";
		else if (ground.grid)
			text = std::format("Heightmap ground, {} x {}, {:g} apart.", ground.grid->Columns(), ground.grid->Rows(), ground.grid->Spacing());
		else
			text = std::format("Flat ground at {:g}, {:g} each way.", ground.height, ground.extent);
		text += std::format("\nTiles of {:g}", world.tileSize);
		if (world.sea)
			text += std::format(", sea at {:g}", world.seaHeight);
		return text + ".";
	}

	bool WorldPreview::GroundAt(IHammerDocument* doc, double x, double y, double& height)
	{
		auto it = documents_.find(doc);
		if (it == documents_.end() || !it->second->world || it->second->world->layers.empty())
			return false;
		auto ground = it->second->world->layers.front().generator->GroundAt(x, y);
		if (!ground)
			return false;
		height = *ground;
		return true;
	}
}

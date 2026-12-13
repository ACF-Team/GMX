#include "gmxc_layers.h"

#include "gmx/world/generator_registry.h"
#include "gmx/world/grid_ground.h"
#include "gmx/world/mesh_simplify.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <thread>
#include <tuple>

namespace gmxc
{
	namespace
	{
		using namespace gmx;
		using world::Occupancy;

		/// A ground gmxbsp stores as a heightfield, as a layer the generators read
		class CompiledGround final : public world::Generator
		{
		public:
			explicit CompiledGround(const GroundSource& source) : source_(source)
			{
				if (source_.blendAt)
				{
					blendAt_ = [this](double x, double y) {
						std::array<std::uint8_t, 4> shares{};
						source_.blendAt(x, y, shares.data());
						return shares;
					};
				}
			}

			Occupancy OccupancyIn(const partition::Bounds& region) const override
			{
				if (!source_.on || region.max.x <= source_.minX || region.min.x >= source_.maxX || region.max.y <= source_.minY ||
					region.min.y >= source_.maxY || region.max.z < source_.low || region.min.z > source_.high)
					return Occupancy::Empty;
				return Occupancy::Maybe;
			}

			std::optional<double> GroundAt(double x, double y) const override
			{
				if (!source_.on || x < source_.minX || x > source_.maxX || y < source_.minY || y > source_.maxY ||
					(source_.inside && !source_.inside(x, y)))
					return std::nullopt;
				return world::GridSurfaceAt(x, y, source_.spacing, 0, source_.heightAt);
			}

			void Generate(const world::ChunkRequest& request, std::span<const world::Stamp> stamps, const world::LayerReads&,
				world::ChunkContent& content) const override
			{
				world::GridGround(request, stamps, source_.spacing, source_.material, {}, {}, source_.heightAt, content, {}, 0.0, blendAt_);
				if (!source_.inside)
					return;
				// a gmx_ground's cells outside it, a coarser detail's being bigger
				double size = source_.spacing * static_cast<double>(1 << request.detail);
				const auto& vertices = content.mesh.vertices;
				std::erase_if(content.mesh.triangles, [&](const world::MeshTriangle& triangle) {
					auto middle = (vertices[triangle.vertices[0]].position + vertices[triangle.vertices[1]].position +
						vertices[triangle.vertices[2]].position) * (1.0 / 3.0);
					return !source_.inside((std::floor(middle.x / size) + 0.5) * size, (std::floor(middle.y / size) + 0.5) * size);
				});
			}

		private:
			const GroundSource& source_;
			std::function<std::array<std::uint8_t, 4>(double, double)> blendAt_;
		};

		struct Layer
		{
			std::string name;
			std::vector<std::size_t> reads;
			std::unique_ptr<world::Generator> generator;
		};

		std::vector<std::string> NamesIn(std::string_view text)
		{
			std::vector<std::string> names;
			for (auto part : text | std::views::split(' '))
			{
				std::string_view name(part.begin(), part.end());
				if (!name.empty())
					names.emplace_back(name);
			}
			return names;
		}

		LayerOutput OutputOf(std::size_t layer, const world::ChunkContent& content)
		{
			LayerOutput out;
			out.layer = layer;
			for (const auto& vertex : content.mesh.vertices)
				out.vertices.push_back({{vertex.position.x, vertex.position.y, vertex.position.z}, {vertex.texture[0], vertex.texture[1]}});
			for (const auto& triangle : content.mesh.triangles)
				out.triangles.push_back({{triangle.vertices[0], triangle.vertices[1], triangle.vertices[2]}, triangle.material});
			out.materials = content.mesh.materials;
			for (const auto& prop : content.props)
			{
				out.props.push_back({prop.model, {prop.origin.x, prop.origin.y, prop.origin.z}, {prop.angles.x, prop.angles.y, prop.angles.z},
					prop.scale, prop.skin, prop.fadeMin, prop.fadeMax});
			}
			return out;
		}
	}

	std::string RunLayers(const std::vector<LayerSettings>& settings, const std::vector<GroundSource>& grounds, double tileSize, std::uint64_t seed,
		const std::function<bool(const std::string& name, std::vector<std::uint8_t>& out)>& readFile,
		const std::function<void(const LayerOutput&)>& made)
	{
		if (settings.empty())
			return {};
		world::GeneratorContext context;
		context.mapFile = [&](std::string_view name) -> std::optional<std::vector<std::uint8_t>> {
			std::vector<std::uint8_t> bytes;
			if (!readFile(std::string(name), bytes))
				return std::nullopt;
			return bytes;
		};

		// the grounds first, each called "ground" by the layers on it, then the gmx_layers in order
		if (grounds.empty())
			return "gmx_layer needs a ground: gmx_map's or a gmx_ground";
		std::vector<Layer> layers;
		for (const auto& ground : grounds)
			layers.push_back({"ground", {}, std::make_unique<CompiledGround>(ground)});
		const auto groundCount = layers.size();
		auto layersAfterGrounds = [&]() { return std::span(layers).subspan(groundCount); };
		for (const auto& each : settings)
		{
			world::KeyValues block{each.keys};
			Layer layer;
			layer.name = block.Get("name") ? std::string(*block.Get("name")) : std::format("layer{}", layers.size() - groundCount + 1);
			auto where = std::format("gmx_layer \"{}\"", layer.name);
			if (layer.name == "ground" || std::ranges::any_of(layersAfterGrounds(), [&](const Layer& other) { return other.name == layer.name; }))
				return std::format("{}: the name is taken", where);
			if (each.ground >= groundCount)
				return std::format("{}: its ground isn't there", where);
			for (const auto& read : NamesIn(block.Get("reads").value_or("")))
			{
				if (read == "ground")
				{
					layer.reads.push_back(each.ground);
					continue;
				}
				auto others = layersAfterGrounds();
				auto earlier = std::ranges::find(others, read, &Layer::name);
				if (earlier == others.end())
					return std::format("{}: reads \"{}\", which isn't the ground or an earlier layer", where, read);
				layer.reads.push_back(groundCount + static_cast<std::size_t>(earlier - others.begin()));
			}
			auto withReads = context;
			for (auto read : layer.reads)
				withReads.reads.push_back(layers[read].generator.get());
			auto generator = world::BuiltInGenerators().Make(block.Get("generator").value_or(""), block, withReads);
			if (!generator)
				return std::format("{}: {}", where, generator.error());
			layer.generator = std::move(*generator);
			layers.push_back(std::move(layer));
		}

		// each ground's tiles, a tile further each way, and from under its lowest point to a tile over its highest
		auto index = [&](double at) { return static_cast<std::int64_t>(std::floor(at / tileSize)); };
		std::vector<world::ChunkKey> keys;
		for (const auto& ground : grounds)
		{
			std::int64_t lowX = index(ground.minX) - 1, highX = index(ground.maxX) + 1;
			std::int64_t lowY = index(ground.minY) - 1, highY = index(ground.maxY) + 1;
			std::int64_t lowZ = index(ground.low) - 1, highZ = index(ground.high) + 1;
			for (auto z = lowZ; z <= highZ; ++z)
				for (auto y = lowY; y <= highY; ++y)
					for (auto x = lowX; x <= highX; ++x)
						keys.push_back({x, y, z});
		}
		std::ranges::sort(keys, [](const world::ChunkKey& a, const world::ChunkKey& b) { return std::tie(a.z, a.y, a.x) < std::tie(b.z, b.y, b.x); });
		keys.erase(std::unique(keys.begin(), keys.end(),
					   [](const world::ChunkKey& a, const world::ChunkKey& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }),
			keys.end());

		std::mutex mutex;
		std::atomic<std::size_t> next = 0;
		auto work = [&]() {
			std::vector<world::Stamp> stamps;
			std::vector<world::Stamp> others;
			std::vector<world::ChunkContent> contents(layers.size());
			for (auto k = next++; k < keys.size(); k = next++)
			{
				world::ChunkRequest request;
				request.key = keys[k];
				request.seed = seed;
				math::Vector3d corner{static_cast<double>(request.key.x) * tileSize, static_cast<double>(request.key.y) * tileSize,
					static_cast<double>(request.key.z) * tileSize};
				request.bounds = {corner, corner + math::Vector3d{tileSize, tileSize, tileSize}};
				// nothing to do where only the ground is
				bool any = false;
				for (std::size_t i = groundCount; i < layers.size() && !any; ++i)
					any = layers[i].generator->OccupancyIn(request.bounds) != Occupancy::Empty;
				if (!any)
					continue;

				stamps.clear();
				for (std::size_t i = 0; i < layers.size(); ++i)
				{
					auto first = stamps.size();
					layers[i].generator->StampsIn(request, stamps);
					for (auto& stamp : stamps | std::views::drop(first))
						stamp.layer = i;
				}
				for (auto& content : contents)
					content = {};
				for (std::size_t i = 0; i < layers.size(); ++i)
				{
					const auto& layer = layers[i];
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
						reads.Add(layers[read].name, &contents[read]);
					layer.generator->Generate(request, others, reads, contents[i]);
				}
				std::scoped_lock lock(mutex);
				for (std::size_t i = groundCount; i < layers.size(); ++i)
				{
					if (!contents[i].mesh.Empty() || !contents[i].props.empty())
						made(OutputOf(i - groundCount, contents[i]));
				}
			}
		};
		unsigned count = std::max(1u, std::thread::hardware_concurrency());
		std::vector<std::thread> threads;
		for (unsigned t = 0; t < count; ++t)
			threads.emplace_back(work);
		for (auto& thread : threads)
			thread.join();
		return {};
	}

	double SimplifyMesh(const std::vector<LayerVertex>& vertices, const std::vector<LayerTriangle>& triangles, double error, double grid,
		std::vector<LayerTriangle>& kept)
	{
		gmx::world::TriangleMesh mesh;
		std::uint32_t materials = 0;
		for (const auto& vertex : vertices)
		{
			gmx::world::MeshVertex out;
			out.position = gmx::math::Vector3d(vertex.position[0], vertex.position[1], vertex.position[2]);
			out.texture[0] = vertex.texel[0];
			out.texture[1] = vertex.texel[1];
			mesh.vertices.push_back(out);
		}
		for (const auto& triangle : triangles)
		{
			mesh.triangles.push_back({{triangle.vertices[0], triangle.vertices[1], triangle.vertices[2]}, triangle.material});
			materials = std::max(materials, triangle.material + 1);
		}
		mesh.materials.resize(materials);
		auto simplified = gmx::world::Simplify(mesh, error, grid);
		kept.clear();
		for (const auto& triangle : simplified.mesh.triangles)
		{
			LayerTriangle out{};
			for (int k = 0; k < 3; ++k)
				out.vertices[k] = simplified.sources[triangle.vertices[k]];
			out.material = triangle.material;
			kept.push_back(out);
		}
		return simplified.error;
	}
}

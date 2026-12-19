#pragma once

#include "gmx/level/level.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <vector>

// A small map for the level tests

namespace gmx::level::test
{
	/// A cube from (0, 0, 0) to (64, 64, 64) in tile (0, 0, 0), a flat heightmap at height -100 over the tiles from -1 to 0
	/// on x and y, and a sea up to -50. With ramp, a colliding mesh too: a square from x and y 1000 to 1200, rising from 0 at
	/// y 1000 to 100 at y 1200. With stacked, a second heightmap over tile (0, 0): flat at 2000, solid 300 down, its cells
	/// from x 4096 on holes. With cut, the ground's cell from x 1024 to 1536 and y 0 to 512 is cut: only its half nearest
	/// (1024, 0) is left, raised to -90
	inline gmxmap::Map MakeMap(bool ramp = false, bool stacked = false, bool cut = false)
	{
		gmxmap::Map map;
		gmxmap::StringTable strings;
		gmxmap::Material material{};
		material.name = strings.Add("concrete/concretefloor001a");
		material.surfaceProp = strings.Add("concrete");
		map.lumps[gmxmap::MaterialsLump].data = gmxmap::BytesOf(std::vector<gmxmap::Material>{material});

		gmxmap::HullData data;
		for (int corner = 0; corner < 8; ++corner)
			data.vertices.push_back({{corner & 1 ? 64.0f : 0.0f, corner & 2 ? 64.0f : 0.0f, corner & 4 ? 64.0f : 0.0f}});
		data.planes = {{{1, 0, 0}, 64, 0}, {{-1, 0, 0}, 0, 0}, {{0, 1, 0}, 64, 0}, {{0, -1, 0}, 0, 0}, {{0, 0, 1}, 64, 0},
			{{0, 0, -1}, 0, 0}};
		map.lumps[gmxmap::HullDataLump].data = gmxmap::WriteHullData(data);
		gmxmap::Hull hull{0, 8, 0, 6, gmxmap::ContentsSolid, 0};
		map.lumps[gmxmap::HullsLump].data = gmxmap::BytesOf(std::vector<gmxmap::Hull>{hull});
		map.lumps[gmxmap::PiecesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Piece>{{0, gmxmap::NoIndex}});

		gmxmap::Tile tile{};
		tile.pieceCount = 1;
		tile.lodNode = gmxmap::NoIndex;
		for (int axis = 0; axis < 3; ++axis)
			tile.boundsMax[axis] = 64.0f;
		if (ramp)
		{
			auto up = gmxmap::PackNormal(0.0f, -0.4472136f, 0.8944272f);
			std::vector<gmxmap::Vertex> vertices{{{1000, 1000, 0}, up}, {{1200, 1000, 0}, up}, {{1200, 1200, 100}, up}, {{1000, 1200, 100}, up}};
			// clockwise from above
			std::vector<std::uint32_t> indices{0, 3, 2, 0, 2, 1};
			gmxmap::Mesh mesh{};
			mesh.vertexCount = 4;
			mesh.indexCount = 6;
			mesh.flags = gmxmap::MeshCollides;
			map.lumps[gmxmap::VerticesLump].data = gmxmap::BytesOf(vertices);
			map.lumps[gmxmap::IndicesLump].data = gmxmap::BytesOf(indices);
			map.lumps[gmxmap::MeshesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Mesh>{mesh});
			tile.meshCount = 1;
			tile.boundsMax[0] = tile.boundsMax[1] = 1200.0f;
			tile.boundsMax[2] = 100.0f;
		}
		map.lumps[gmxmap::TilesLump].data = gmxmap::BytesOf(std::vector<gmxmap::Tile>{tile});

		gmxmap::World world{};
		world.tileSize = 8192.0;
		world.tileCount = 1;
		world.heightmapCount = stacked ? 2 : 1;
		world.chunkCount = stacked ? 5 : 4;
		world.seaCount = 1;
		map.lumps[gmxmap::WorldLump].data = gmxmap::BytesOf(std::vector<gmxmap::World>{world});

		// a heightmap a tile a chunk, a point every 512 units
		auto heightmapAt = [](double x, double y, std::uint32_t chunks, std::uint32_t chunkFirst) {
			gmxmap::Heightmap h{};
			h.origin[0] = x;
			h.origin[1] = y;
			h.axes[0][0] = h.axes[1][1] = h.axes[2][2] = 1.0;
			h.spacing[0] = h.spacing[1] = 512.0;
			h.heightStep = 1.0;
			h.texelSize = 0.25;
			h.pointsX = h.pointsY = chunks * 16 + 1;
			h.chunkCells = 16;
			h.chunksX = h.chunksY = chunks;
			h.chunkFirst = chunkFirst;
			h.slotCount = 1;
			return h;
		};
		std::vector<gmxmap::Heightmap> heightmaps{heightmapAt(-8192.0, -8192.0, 2, 0)};
		if (stacked)
		{
			heightmaps.push_back(heightmapAt(0.0, 0.0, 1, 4));
			heightmaps.back().depth = 300.0;
		}
		std::vector<gmxmap::HeightmapChunk> chunks;
		std::vector<gmxmap::Bytes> chunkData;
		gmxmap::ChunkLevel flat;
		flat.side = 17;
		flat.steps.assign(17 * 17, 0);
		for (std::uint16_t y = 0; y < 2; ++y)
		{
			for (std::uint16_t x = 0; x < 2; ++x)
			{
				gmxmap::HeightmapChunk chunk{};
				chunk.base = -100.0;
				chunk.x = x;
				chunk.y = y;
				chunk.slotCount = 1;
				gmxmap::ChunkCuts cuts;
				if (cut && x == 1 && y == 1)
				{
					chunk.flags |= gmxmap::ChunkCut;
					chunk.cutCells = 1;
					chunk.heightMax = 10.0f;
					cuts.cells.push_back({2, 0, 1});
					// clockwise from above
					cuts.points = {{2, 0, 10}, {2, 1, 10}, {3, 0, 10}};
				}
				chunks.push_back(chunk);
				chunkData.push_back(gmxmap::EncodeChunk({0}, 0, {flat}, cuts));
			}
		}
		if (stacked)
		{
			gmxmap::HeightmapChunk chunk{};
			chunk.base = 2000.0;
			chunk.heightmap = 1;
			chunk.slotCount = 1;
			chunk.flags = gmxmap::ChunkHoles;
			chunks.push_back(chunk);
			auto holed = flat;
			holed.holes.assign(16 * 16, 0);
			for (std::size_t j = 0; j < 16; ++j)
				for (std::size_t i = 8; i < 16; ++i)
					holed.holes[j * 16 + i] = 1;
			chunkData.push_back(gmxmap::EncodeChunk({0}, 0, {holed}));
		}
		auto heightmapLump = gmxmap::BytesOf(heightmaps);
		for (auto& h : heightmaps)
		{
			h.slotOffset = static_cast<std::uint32_t>(heightmapLump.size());
			heightmapLump.insert(heightmapLump.end(), 4, 0);
		}
		std::memcpy(heightmapLump.data(), heightmaps.data(), heightmaps.size() * sizeof(gmxmap::Heightmap));
		map.lumps[gmxmap::HeightmapsLump].data = heightmapLump;
		std::size_t at = chunks.size() * sizeof(gmxmap::HeightmapChunk);
		for (std::size_t c = 0; c < chunks.size(); ++c)
		{
			chunks[c].dataOffset = at;
			chunks[c].dataLength = chunkData[c].size();
			at += chunkData[c].size();
		}
		auto chunkLump = gmxmap::BytesOf(chunks);
		for (const auto& bytes : chunkData)
			chunkLump.insert(chunkLump.end(), bytes.begin(), bytes.end());
		map.lumps[gmxmap::HeightmapChunksLump].data = chunkLump;

		gmxmap::Sea sea{};
		sea.surface = -50.0;
		sea.bottom = -1000.0;
		sea.areaMin[0] = sea.areaMin[1] = -1e6;
		sea.areaMax[0] = sea.areaMax[1] = 1e6;
		sea.surfaceMaterial = 0;
		sea.undersideMaterial = gmxmap::NoIndex;
		sea.contents = gmxmap::ContentsWater;
		map.lumps[gmxmap::SeasLump].data = gmxmap::BytesOf(std::vector<gmxmap::Sea>{sea});
		map.lumps[gmxmap::StringsLump].data = strings.Write();
		return map;
	}

	/// MakeMap's map, loaded
	inline std::shared_ptr<gmx::level::Level> MakeLevel(bool ramp = false, gmx::level::VertexUse use = gmx::level::VertexUse::Drawn,
		bool stacked = false, bool cut = false)
	{
		auto level = gmx::level::Level::Load("test", MakeMap(ramp, stacked, cut), gmx::level::LightRange::None, use);
		EXPECT_TRUE(level.has_value()) << (level ? "" : level.error());
		return level ? *level : nullptr;
	}
}

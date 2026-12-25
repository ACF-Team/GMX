#pragma once

// The editor's maps (.gmxmap) as gmxbsp takes them: read by the editor's own library (src/editor), its objects turned
// into brushes, entities, meshes, curves and heightmaps. Everything is in order of its place in the map, never of its
// objects' ids.
// This header is C++17, as gmxbsp is built. What's behind it is C++23, built on its own (gmxc_map.cpp)

#include "hammer/hammermesh.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gmxc
{
	using MapKeys = std::vector<std::pair<std::string, std::string>>;
	using MapPoint = std::array<double, 3>;

	/// A brush's side as a VMF has them
	struct MapSide
	{
		/// Three points of its plane, clockwise seen from the front
		MapPoint plane[3] = {};
		std::string material;
		/// uaxis and vaxis: x, y, z and shift
		double axes[2][4] = {};
		float scale[2] = {};
		int lightmapScale = hammermesh::DefaultLightmapScale;
		std::uint32_t smoothing = 0;
		/// For what names it (overlays), 0 for one nothing does
		int id = 0;
		/// Its other keys. All of them for one without a face, whose plane is there too
		MapKeys keys;
		bool onlyKeys = false;
	};

	struct MapBrush
	{
		std::vector<MapSide> sides;
		/// Not when its faces are in a mesh
		bool drawn = true;
		bool detail = false;
	};

	/// A displacement's points row by row, as the SDK's CCoreDispInfo has them
	struct MapDisplacement
	{
		std::string material;
		int power = 0;
		int lightmapScale = hammermesh::DefaultLightmapScale;
		/// Its texture's, for its luxels
		double axes[2][3] = {};
		std::vector<MapPoint> points;
		std::vector<std::array<double, 2>> texels;
		std::vector<float> alphas;
	};

	/// A mesh around its own origin. Its brush mappings are too
	struct MapMesh
	{
		hammermesh::Mesh mesh;
		/// To the world, in rows
		double matrix[3][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } };
	};

	/// What a mesh in the world becomes
	struct MapSolid
	{
		std::vector<MapBrush> brushes;
		std::vector<MapDisplacement> displacements;
		std::vector<MapMesh> meshes;
	};

	struct MapEntity
	{
		std::string classname;
		/// With its classname, origin and angles
		MapKeys keys;
		MapKeys outputs;
		std::vector<MapBrush> brushes;
	};

	struct MapHeightmap
	{
		MapKeys keys;
		std::vector<MapKeys> layers;
		/// Only its baked tiles
		hammermesh::Heightmap heights;
	};

	/// What goes into the map's pakfile
	struct MapFiles
	{
		/// By name in the game
		std::vector<std::pair<std::string, std::vector<std::uint8_t>>> files;
		/// What was marked and isn't in them, a line each
		std::vector<std::string> warnings;
	};

	class MapSource
	{
	public:
		/// Null with why when it can't be read
		static std::unique_ptr<MapSource> Open( const std::string &path, std::string &error, bool bMeshes = true );
		virtual ~MapSource() = default;

		virtual const MapKeys &World() const = 0;
		/// The files marked to be packed and what they need. game is Garry's Mod's folder
		virtual MapFiles ReadPacked( const std::string &game ) const = 0;

		// Each is let go as it's taken, once
		virtual std::size_t EntityCount() const = 0;
		/// Nothing once it's taken
		virtual const std::string &EntityClass( std::size_t i ) const = 0;
		virtual MapEntity TakeEntity( std::size_t i ) = 0;
		virtual std::size_t SolidCount() const = 0;
		virtual MapSolid TakeSolid( std::size_t i ) = 0;
		/// Buildings, plants and copies of models, in the world
		virtual std::vector<hammermesh::Mesh> TakePlaced() = 0;
		/// Their ids are their places in the list, from 1
		virtual std::vector<hammermesh::Curve> TakeCurves() = 0;
		virtual std::vector<MapHeightmap> TakeHeightmaps() = 0;

		/// What doesn't compile as it is in the map, a line each. Once everything's taken
		virtual std::vector<std::string> Warnings() const = 0;
	};
}

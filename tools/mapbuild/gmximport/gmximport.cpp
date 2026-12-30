// gmximport <project>: OpenStreetMap roads, signs, street lamps and buildings, mapped trees and what the ground is in towns into a map: a curve object a road, swept along a shared
// profile, curves for the paint across them, gmx_sign entities, and mesh objects whose faces are buildings' outlines, in the map's region files. An import
// replaces what the one before made.
// The project file:
//	"import" { "map" "x.gmxmap"  "roadrules" "roads.txt"  "signrules" "signs.txt"  "buildingrules" "buildings.txt"  "places" "places.txt"
//		"osm" { "file" "a.osm" } ...  "buildings" { "file" "b.osm" } ...
//		"treerules" "trees.txt"  "canopy" { "file" "c.tif" } ...
//		"lamprules" "lamps.txt"  "lamps" { "file" "d.osm" } ...  "groundrules" "ground.txt" }
// The building rules' file has a gmx_building_style for each of its "style" chunks too, which goes into the map,
// and the tree and lamp rules' a gmx_foliage for each of their "foliage" chunks. The lamp rules' "light" chunks are the lights its
// "lights" name.
// "map" is the editor's (.gmxmap) or a .vmf. What was changed or deleted by hand in the editor's since the last import stays so.
// gmximport -take <map.gmxmap> <x.vmf>: the map's ground and settings, for other programs that make things
// gmximport -put <x.vmf> <map.gmxmap> [-all]: what they made, back in the map. -all: the last time made everything in it
// gmximport -record <map.gmxmap> [-all]: takes what's in it for made, so what's changed by hand from then on stays
// A map without an atmosphere gets Earth's, stars, and no air outside of it

#include "editormap.h"
#include "rules.h"
#include "values.h"

#include "gmx/world/atmosphere.h"
#include "hammer/curvegeometry.h"
#include "miniz.h"
#include "recipe/sandbox.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	[[noreturn]] void Fail( const std::string &what )
	{
		printf( "gmximport: %s\n", what.c_str() );
		fflush( stdout );
		exit( 1 );
	}

	struct Road
	{
		// the ways it's joined from, and the first one's tags
		std::vector<int64_t> ways;
		std::vector<std::pair<std::string, std::string>> tags;
		std::vector<int64_t> nodes;
		// what its rule gives it
		roadrules::Road rule;
		bool bBridge = false;
		// the middle of its profile's height, which its points are lifted by
		double flMiddle = 0;
		std::vector<DVector> points;
	};

#include "shape.inl"
#include "merges.inl"

	bool ReadWhole( const std::string &path, std::vector<uint8_t> &bytes )
	{
		FILE *fp = fopen( path.c_str(), "rb" );
		if ( !fp )
			return false;
		_fseeki64( fp, 0, SEEK_END );
		bytes.resize( (size_t)_ftelli64( fp ) );
		_fseeki64( fp, 0, SEEK_SET );
		const bool bRead = fread( bytes.data(), 1, bytes.size(), fp ) == bytes.size();
		fclose( fp );
		return bRead;
	}

	void WriteWhole( const std::string &path, const void *pData, size_t nSize )
	{
		// beside it first, so a map is never left half written
		const std::string part = path + ".part";
		FILE *fp = fopen( part.c_str(), "wb" );
		const bool bWritten = fp && fwrite( pData, 1, nSize, fp ) == nSize;
		if ( fp )
			fclose( fp );
		std::error_code ec;
		if ( bWritten )
			std::filesystem::rename( part, path, ec );
		if ( !bWritten || ec )
			Fail( "can't write " + path );
	}

	// A VMF chunk: its keys and the chunks in it, in order
	struct Chunk
	{
		std::string name;
		struct Item
		{
			std::string key, value;
			std::unique_ptr<Chunk> pChunk;
		};
		std::vector<Item> items;

		const std::string &Value( const char *pszKey ) const
		{
			static const std::string s_Empty;
			for ( const Item &item : items )
			{
				if ( !item.pChunk && !_stricmp( item.key.c_str(), pszKey ) )
					return item.value;
			}
			return s_Empty;
		}
		const Chunk *Child( const char *pszName ) const
		{
			for ( const Item &item : items )
			{
				if ( item.pChunk && !_stricmp( item.pChunk->name.c_str(), pszName ) )
					return item.pChunk.get();
			}
			return nullptr;
		}
	};

	Chunk ParseChunks( const std::vector<uint8_t> &bytes, const std::string &path )
	{
		Chunk root;
		std::vector<Chunk *> in = { &root };
		std::string name;
		const char *p = (const char *)bytes.data(), *pEnd = p + bytes.size();
		// a quoted string, or a word
		auto token = [&]( std::string &out ) {
			while ( p < pEnd && ( *p == ' ' || *p == '\t' ) )
				p++;
			if ( p >= pEnd || *p == '\r' || *p == '\n' )
				return false;
			const bool bQuoted = *p == '"';
			const char *pStart = bQuoted ? ++p : p;
			while ( p < pEnd && *p != '\n' && ( bQuoted ? *p != '"' : *p != ' ' && *p != '\t' && *p != '\r' && *p != '{' && *p != '}' ) )
				p++;
			out.assign( pStart, p );
			if ( bQuoted && p < pEnd && *p == '"' )
				p++;
			return true;
		};
		while ( p < pEnd )
		{
			if ( *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' )
			{
				p++;
				continue;
			}
			if ( *p == '{' )
			{
				p++;
				in.back()->items.push_back( { "", "", std::make_unique<Chunk>() } );
				Chunk *pChunk = in.back()->items.back().pChunk.get();
				pChunk->name = name;
				in.push_back( pChunk );
				continue;
			}
			if ( *p == '}' )
			{
				p++;
				if ( in.size() < 2 )
					Fail( path + " has a } too many" );
				in.pop_back();
				continue;
			}
			std::string key, value;
			token( key );
			if ( token( value ) )
				in.back()->items.push_back( { std::move( key ), std::move( value ), nullptr } );
			else
				name = std::move( key );
		}
		if ( in.size() != 1 )
			Fail( path + " ends inside " + in.back()->name );
		return root;
	}

	void NoSuchKey( const char *pszFile, const Chunk::Item &item )
	{
		printf( "gmximport: the %s have nothing called \"%s\"\n", pszFile, item.key.c_str() );
	}

	Chunk ReadChunks( const std::string &path )
	{
		std::vector<uint8_t> bytes;
		if ( !ReadWhole( path, bytes ) )
			Fail( "can't read " + path );
		return ParseChunks( bytes, path );
	}

	// A VMF as text
	struct Text
	{
		std::string out;
		std::string indent;
		void Key( const char *pszKey, const std::string &value )
		{
			out += indent;
			out += '"', out += pszKey, out += "\" \"", out += value, out += "\"\r\n";
		}
		void Begin( const std::string &name )
		{
			out += indent, out += name, out += "\r\n", out += indent, out += "{\r\n";
			indent += '\t';
		}
		void End()
		{
			indent.pop_back();
			out += indent, out += "}\r\n";
		}
		void Put( const Chunk &chunk )
		{
			Begin( chunk.name );
			Items( chunk );
			End();
		}
		void Items( const Chunk &chunk )
		{
			for ( const Chunk::Item &item : chunk.items )
			{
				if ( item.pChunk )
					Put( *item.pChunk );
				else
					Key( item.key.c_str(), item.value );
			}
		}
	};

	std::string Number( double v )
	{
		char sz[48];
		snprintf( sz, sizeof( sz ), "%.17g", v );
		return sz;
	}

#include "air.inl"

	// Without what a VMF's strings can't hold
	std::string Clean( std::string text )
	{
		for ( char &c : text )
		{
			if ( c == '"' )
				c = '\'';
			else if ( c == '\n' || c == '\r' || c == '\t' )
				c = ' ';
		}
		return text.substr( 0, 900 );
	}

	bool HasTag( const Chunk &chunk, const char *pszStart )
	{
		const Chunk *pEditor = chunk.Child( "editor" );
		if ( !pEditor )
			return false;
		for ( const Chunk::Item &item : pEditor->items )
		{
			if ( item.key == "tag" && !strncmp( item.value.c_str(), pszStart, strlen( pszStart ) ) )
				return true;
		}
		return false;
	}

	// Whether an import made it: a road, a generated profile or a sign
	bool IsImported( const Chunk &chunk )
	{
		if ( chunk.name == "curve" )
			return HasTag( chunk, "generated=" ) || ( chunk.Child( "editor" ) && !chunk.Child( "editor" )->Value( "osmways" ).empty() );
		if ( chunk.name == "mesh" )
			return HasTag( chunk, "generated=" );
		if ( chunk.name == "entity" )
			return ( chunk.Value( "classname" ) == "gmx_sign" && HasTag( chunk, "sign=" ) ) || HasTag( chunk, "generated=" );
		return chunk.name == "osmimported";
	}

	// Takes out what imports made. Highest: the highest id anything has
	void TakeOut( Chunk &chunk, int &nHighest, std::unordered_set<int> &kept )
	{
		std::erase_if( chunk.items, []( const Chunk::Item &item ) { return item.pChunk && IsImported( *item.pChunk ); } );
		for ( Chunk::Item &item : chunk.items )
		{
			if ( !item.pChunk )
			{
				if ( item.key == "id" )
					nHighest = std::max( nHighest, atoi( item.value.c_str() ) ), kept.insert( atoi( item.value.c_str() ) );
				continue;
			}
			TakeOut( *item.pChunk, nHighest, kept );
		}
	}

	// A heightmap's ground, as it is without roads
	struct Ground
	{
		int nOrder = 0;
		double x0 = 0, y0 = 0, z0 = 0, stepX = 1, stepY = 1;
		uint32_t nPointsX = 0, nPointsY = 0;
		std::vector<float> heights;

		bool Height( double x, double y, double &z ) const
		{
			const double u = ( x - x0 ) / stepX, v = ( y - y0 ) / stepY;
			if ( u < 0.0 || v < 0.0 || u >= nPointsX - 1.0 || v >= nPointsY - 1.0 )
				return false;
			const size_t i = (size_t)u, j = (size_t)v, at = j * nPointsX + i;
			const double a = u - i, b = v - j;
			const double h00 = heights[at], h10 = heights[at + 1], h01 = heights[at + nPointsX], h11 = heights[at + nPointsX + 1];
			z = z0 + ( a >= b ? h00 + ( h10 - h00 ) * a + ( h11 - h10 ) * b : h00 + ( h01 - h00 ) * b + ( h11 - h01 ) * a );
			return true;
		}
	};

	// The heightmaps with the ground levelled under roads put back as it was, and as grids to look heights up in
	std::vector<Ground> TakeGround( Chunk &world, std::vector<hammermesh::Heightmap> &heightmaps, bool &bChanged )
	{
		std::vector<Ground> grounds;
		for ( Chunk::Item &item : world.items )
		{
			if ( !item.pChunk || item.pChunk->name != "heightmap" )
				continue;
			Chunk &chunk = *item.pChunk;
			const int nID = atoi( chunk.Value( "id" ).c_str() );
			const auto found = std::find_if( heightmaps.begin(), heightmaps.end(), [&]( const hammermesh::Heightmap &h ) { return h.id == nID; } );
			if ( found == heightmaps.end() )
				continue;
			hammermesh::Heightmap &map = *found;
			std::unordered_set<int> levels;
			std::erase_if( chunk.items, [&]( const Chunk::Item &layer ) {
				if ( !layer.pChunk || layer.pChunk->name != "layer" || layer.pChunk->Value( "kind" ) != "leveltocurves" )
					return false;
				levels.insert( atoi( layer.pChunk->Value( "id" ).c_str() ) );
				return true;
			} );
			if ( !levels.empty() )
			{
				std::erase_if( map.layers, [&]( const hammermesh::HeightLayer &layer ) { return levels.count( layer.id ) != 0; } );
				std::vector<hammermesh::HeightLayer *> tall;
				for ( hammermesh::HeightLayer &layer : map.layers )
				{
					if ( std::any_of( layer.tiles.begin(), layer.tiles.end(), []( const hammermesh::HeightTile &tile ) { return tile.channel == hammermesh::ChannelHeight; } ) )
						tall.push_back( &layer );
				}
				if ( tall.size() != 1 )
					Fail( "heightmap " + std::to_string( nID ) + " has " + std::to_string( tall.size() ) + " layers of heights under its roads: only one can be put back" );
				auto isHeight = []( const hammermesh::HeightTile &tile ) { return tile.channel == hammermesh::ChannelHeight; };
				std::erase_if( map.baked, isHeight );
				for ( hammermesh::HeightTile &tile : tall[0]->tiles )
				{
					if ( isHeight( tile ) )
						map.baked.push_back( std::move( tile ) );
				}
				tall[0]->tiles.clear();
				tall[0]->sameAsBaked = true;
				map.cuts.clear();
				map.cutLayers.clear();
				bChanged = true;
			}
			double origin[3] = {}, angles[3] = {}, size[2] = {};
			sscanf( chunk.Value( "origin" ).c_str(), "%lf %lf %lf", &origin[0], &origin[1], &origin[2] );
			sscanf( chunk.Value( "angles" ).c_str(), "%lf %lf %lf", &angles[0], &angles[1], &angles[2] );
			sscanf( chunk.Value( "size" ).c_str(), "%lf %lf", &size[0], &size[1] );
			if ( angles[0] || angles[1] || angles[2] || map.grid.pointsX < 2 || map.grid.pointsY < 2 )
			{
				printf( "gmximport: heightmap %d is turned: roads aren't laid on it\n", nID );
				continue;
			}
			Ground ground;
			ground.nOrder = atoi( chunk.Value( "order" ).c_str() );
			ground.nPointsX = map.grid.pointsX, ground.nPointsY = map.grid.pointsY;
			ground.stepX = size[0] / ( ground.nPointsX - 1 ), ground.stepY = size[1] / ( ground.nPointsY - 1 );
			ground.x0 = origin[0] - size[0] * 0.5, ground.y0 = origin[1] - size[1] * 0.5, ground.z0 = origin[2];
			ground.heights.assign( (size_t)ground.nPointsX * ground.nPointsY, 0.0f );
			for ( const hammermesh::HeightTile &tile : map.baked )
			{
				uint32_t w, h;
				hammermesh::TileSize( map.grid, tile.x, tile.y, w, h );
				if ( tile.channel != hammermesh::ChannelHeight || tile.values.size() < (size_t)w * h )
					continue;
				for ( uint32_t y = 0; y < h; y++ )
					memcpy( &ground.heights[( (size_t)tile.y * map.grid.tilePoints + y ) * ground.nPointsX + (size_t)tile.x * map.grid.tilePoints], &tile.values[(size_t)y * w], w * sizeof( float ) );
			}
			grounds.push_back( std::move( ground ) );
		}
		// the one on top first
		std::stable_sort( grounds.begin(), grounds.end(), []( const Ground &a, const Ground &b ) { return a.nOrder > b.nOrder; } );
		return grounds;
	}

	int VisGroup( Chunk &map, const char *pszName, const char *pszColor )
	{
		Chunk *pGroups = nullptr;
		int nHighest = 0;
		for ( Chunk::Item &item : map.items )
		{
			if ( item.pChunk && item.pChunk->name == "visgroups" )
				pGroups = item.pChunk.get();
		}
		if ( !pGroups )
		{
			Chunk::Item item;
			item.pChunk = std::make_unique<Chunk>();
			item.pChunk->name = "visgroups";
			pGroups = item.pChunk.get();
			map.items.insert( map.items.begin() + std::min<size_t>( 1, map.items.size() ), std::move( item ) );
		}
		std::function<int( const Chunk & )> look = [&]( const Chunk &groups ) {
			int nFound = 0;
			for ( const Chunk::Item &item : groups.items )
			{
				if ( !item.pChunk )
					continue;
				const int nID = atoi( item.pChunk->Value( "visgroupid" ).c_str() );
				nHighest = std::max( nHighest, nID );
				if ( item.pChunk->Value( "name" ) == pszName )
					nFound = nID;
				if ( const int nInside = look( *item.pChunk ) )
					nFound = nInside;
			}
			return nFound;
		};
		if ( const int nID = look( *pGroups ) )
			return nID;
		Chunk::Item item;
		item.pChunk = std::make_unique<Chunk>();
		item.pChunk->name = "visgroup";
		item.pChunk->items.push_back( { "name", pszName, nullptr } );
		item.pChunk->items.push_back( { "visgroupid", std::to_string( nHighest + 1 ), nullptr } );
		item.pChunk->items.push_back( { "color", pszColor, nullptr } );
		pGroups->items.push_back( std::move( item ) );
		return nHighest + 1;
	}

	using Settings = std::vector<std::pair<std::string, std::string>>;

	// A curve's chunk
	void PutCurve( Text &text, const hammermesh::Curve &curve, int nVisGroup, const std::vector<std::pair<std::string, std::string>> &tags, const std::string &ways )
	{
		text.Begin( "curve" );
		text.Key( "id", std::to_string( curve.id ) );
		text.Key( "collision", curve.collision == hammermesh::CollisionNone ? "none" : "full" );
		for ( const auto &[key, value] : curve.settings )
			text.Key( key.c_str(), value );
		text.Begin( "editor" );
		text.Key( "color", "220 220 220" );
		text.Key( "visgroupid", std::to_string( nVisGroup ) );
		text.Key( "visgroupshown", "1" );
		text.Key( "visgroupautoshown", "1" );
		for ( const auto &[key, value] : tags )
		{
			if ( !value.empty() )
				text.Key( "tag", Clean( key + "=" + value ) );
		}
		if ( !ways.empty() )
			text.Key( "osmways", ways );
		text.End();
		text.End();
	}

#include "buildings.inl"
#include "trees.inl"
#include "lamps.inl"
#include "ground.inl"
#include "pillars.inl"
}

int main( int argc, char **argv )
{
	if ( ( argc == 4 || ( argc == 5 && !strcmp( argv[4], "-all" ) ) ) && ( !strcmp( argv[1], "-take" ) || !strcmp( argv[1], "-put" ) ) )
	{
		const std::string error = argv[1][1] == 't' ? editormap::Take( argv[2], argv[3] ) : editormap::Put( argv[2], argv[3], argc == 5 );
		if ( !error.empty() )
			Fail( error );
		return 0;
	}
	if ( ( argc == 3 || ( argc == 4 && !strcmp( argv[3], "-all" ) ) ) && !strcmp( argv[1], "-record" ) )
	{
		if ( const std::string error = editormap::Record( argv[2], argc == 4 ); !error.empty() )
			Fail( error );
		return 0;
	}
	if ( argc != 2 )
	{
		printf( "usage: gmximport <project file>\n       gmximport -take <map.gmxmap> <x.vmf>\n       gmximport -put <x.vmf> <map.gmxmap> [-all]\n       gmximport -record <map.gmxmap> [-all]\n" );
		return 1;
	}
	const auto start = std::chrono::steady_clock::now();
	auto last = start;
	auto done = [&]( const char *pszWhat ) {
		const auto now = std::chrono::steady_clock::now();
		printf( "%7.2f s  %s (%.2f s)\n", std::chrono::duration<double>( now - start ).count(), pszWhat, std::chrono::duration<double>( now - last ).count() );
		fflush( stdout );
		last = now;
	};

	// the project
	const std::filesystem::path folder = std::filesystem::absolute( argv[1] ).parent_path();
	const Chunk file = ReadChunks( argv[1] );
	const Chunk *pProject = file.Child( "import" );
	if ( !pProject )
		Fail( std::string( argv[1] ) + " has no import chunk" );
	auto resolve = [&]( const std::string &path ) { return ( folder / path ).string(); };
	std::string mapPath = resolve( pProject->Value( "map" ) );
	// the editor's own is worked on as a VMF beside it
	std::string editorMap;
	std::filesystem::path work;
	if ( editormap::Is( mapPath ) )
	{
		editorMap = mapPath;
		const std::filesystem::path path( editorMap );
		work = path.parent_path() / ( path.stem().string() + "_import" );
		mapPath = ( work / ( path.stem().string() + ".vmf" ) ).string();
		if ( std::filesystem::exists( work ) && !std::filesystem::exists( mapPath ) )
			Fail( work.string() + " is there already, and isn't an import's" );
		std::filesystem::remove_all( work );
		if ( const std::string error = editormap::Take( editorMap, mapPath ); !error.empty() )
			Fail( error );
		done( "taken from the map" );
	}
	const std::string base = ( std::filesystem::path( mapPath ).parent_path() / std::filesystem::path( mapPath ).stem() ).string();
	const std::string mapName = pProject->Value( "materials" ).empty() ? std::filesystem::path( mapPath ).stem().string() : pProject->Value( "materials" );
	std::vector<std::string> files, buildingFiles, canopyFiles, lampFiles;
	for ( const Chunk::Item &item : pProject->items )
	{
		if ( item.pChunk && item.pChunk->name == "osm" )
			files.push_back( resolve( item.pChunk->Value( "file" ) ) );
		if ( item.pChunk && item.pChunk->name == "buildings" )
			buildingFiles.push_back( resolve( item.pChunk->Value( "file" ) ) );
		if ( item.pChunk && item.pChunk->name == "canopy" )
			canopyFiles.push_back( resolve( item.pChunk->Value( "file" ) ) );
		if ( item.pChunk && item.pChunk->name == "lamps" )
			lampFiles.push_back( resolve( item.pChunk->Value( "file" ) ) );
	}
	roadrules::Rules roadRules;
	std::vector<signrules::Rule> signRules;
	if ( !pProject->Value( "roadrules" ).empty() )
	{
		const Chunk rules = ReadChunks( resolve( pProject->Value( "roadrules" ) ) );
		if ( const Chunk *pRules = rules.Child( "roadrules" ) )
		{
			roadrules::Sizes usual;
			for ( const Chunk::Item &item : pRules->items )
			{
				const char *pszKey = item.key.c_str(), *pszValue = item.value.c_str();
				if ( !( roadRules.empty() && ShapeValue( pszKey, pszValue ) ) && !roadrules::LoadKey( roadRules, usual, pszKey, pszValue ) )
					NoSuchKey( "road rules", item );
			}
			std::set<std::string> unknown;
			for ( const roadrules::Rule &rule : roadRules )
			{
				for ( const auto &[key, value] : rule.sizes.recipeValues )
				{
					if ( !gmx::recipe::HasSetting( key ) && unknown.insert( key ).second )
						printf( "gmximport: no recipe has a setting called \"%s\"\n", key.c_str() );
				}
			}
		}
	}
	if ( !pProject->Value( "signrules" ).empty() )
	{
		const Chunk rules = ReadChunks( resolve( pProject->Value( "signrules" ) ) );
		if ( const Chunk *pRules = rules.Child( "signrules" ) )
		{
			for ( const Chunk::Item &item : pRules->items )
			{
				if ( !signrules::LoadKey( signRules, item.key.c_str(), item.value.c_str() ) )
					NoSuchKey( "sign rules", item );
			}
		}
	}
	std::vector<BuildingRule> buildingRules;
	std::vector<std::string> buildingStyles;
	Chunk buildingsFile;
	if ( !pProject->Value( "buildingrules" ).empty() )
	{
		buildingsFile = ReadChunks( resolve( pProject->Value( "buildingrules" ) ) );
		if ( const Chunk *pRules = buildingsFile.Child( "buildingrules" ) )
			buildingRules = LoadBuildingRules( *pRules );
		for ( const BuildingRule &rule : buildingRules )
		{
			for ( const std::string &style : rule.styles )
			{
				if ( std::find( buildingStyles.begin(), buildingStyles.end(), style ) == buildingStyles.end() )
					buildingStyles.push_back( style );
			}
		}
	}
	std::vector<TreeRule> treeRules;
	std::vector<std::string> treeKinds;
	Chunk treesFile;
	if ( !pProject->Value( "treerules" ).empty() )
	{
		treesFile = ReadChunks( resolve( pProject->Value( "treerules" ) ) );
		if ( const Chunk *pRules = treesFile.Child( "treerules" ) )
			treeRules = LoadTreeRules( *pRules );
		for ( const TreeRule &rule : treeRules )
		{
			for ( const std::string &kind : rule.kinds )
			{
				if ( std::find( treeKinds.begin(), treeKinds.end(), kind ) == treeKinds.end() )
					treeKinds.push_back( kind );
			}
		}
	}
	std::vector<GroundRule> groundRules;
	if ( !pProject->Value( "groundrules" ).empty() )
	{
		const Chunk rules = ReadChunks( resolve( pProject->Value( "groundrules" ) ) );
		if ( const Chunk *pRules = rules.Child( "groundrules" ) )
			groundRules = LoadGroundRules( *pRules );
	}
	std::vector<LampRule> lampRules;
	std::vector<std::string> lampKinds;
	Chunk lampsFile;
	if ( !pProject->Value( "lamprules" ).empty() )
	{
		lampsFile = ReadChunks( resolve( pProject->Value( "lamprules" ) ) );
		if ( const Chunk *pRules = lampsFile.Child( "lamprules" ) )
			lampRules = LoadLampRules( *pRules );
		for ( const LampRule &rule : lampRules )
		{
			for ( const std::string &kind : rule.kinds )
			{
				if ( std::find( lampKinds.begin(), lampKinds.end(), kind ) == lampKinds.end() )
					lampKinds.push_back( kind );
			}
		}
	}
	if ( !canopyFiles.empty() && treeRules.empty() )
		Fail( "the project has canopy maps but no tree rules" );
	if ( !buildingFiles.empty() && buildingRules.empty() )
		Fail( "the project has buildings but no building rules" );
	if ( files.empty() || roadRules.empty() )
		Fail( "the project has no osm files or no road rules" );

	// the map, without what an import made before
	Chunk map = ReadChunks( mapPath );
	const Chunk *pPlace = map.Child( "georeference" );
	if ( !pPlace )
		Fail( mapPath + " has no georeference: where on Earth it is" );
	georef::Place place;
	place.flLatitude = atof( pPlace->Value( "latitude" ).c_str() );
	place.flLongitude = atof( pPlace->Value( "longitude" ).c_str() );
	place.flScale = atof( pPlace->Value( "scale" ).c_str() );
	int nID = 0;
	std::unordered_set<int> kept;
	TakeOut( map, nID, kept );
	const int nRoads = VisGroup( map, "Roads", "104 105 190" ), nBridges = VisGroup( map, "Bridges", "125 98 139" ), nProfiles = VisGroup( map, "Road Profiles", "215 148 197" ),
			  nBuildings = buildingFiles.empty() ? 0 : VisGroup( map, "Buildings", "190 160 110" ),
			  nTrees = canopyFiles.empty() ? 0 : VisGroup( map, "Trees", "96 150 80" ),
			  nLamps = lampRules.empty() ? 0 : VisGroup( map, "Street Lamps", "220 200 120" );
	Chunk *pWorld = nullptr;
	for ( Chunk::Item &item : map.items )
	{
		if ( item.pChunk && item.pChunk->name == "world" )
			pWorld = item.pChunk.get();
	}
	if ( !pWorld )
		Fail( mapPath + " has no world" );
	std::vector<hammermesh::Mesh> meshes;
	std::vector<hammermesh::Curve> curves;
	std::vector<hammermesh::Heightmap> heightmaps;
	{
		std::vector<uint8_t> bytes;
		std::string error;
		if ( ReadWhole( base + ".meshes", bytes ) && !hammermesh::Read( bytes.data(), bytes.size(), meshes, curves, heightmaps, &error ) )
			Fail( base + ".meshes: " + error );
	}
	std::erase_if( curves, [&]( const hammermesh::Curve &curve ) { return !kept.count( curve.id ); } );
	done( "map read" );
	bool bGround = false;
	const std::vector<Ground> grounds = TakeGround( *pWorld, heightmaps, bGround );
	done( bGround ? "ground put back under the roads from before" : "ground read" );

	// the files' nodes and ways
	osm::Data data;
	{
		std::vector<osm::Data> parts( files.size() );
		std::vector<std::string> errors( files.size() );
		std::atomic<size_t> nNext{ 0 };
		std::vector<std::thread> threads;
		for ( unsigned t = 0; t < std::max( 1u, std::thread::hardware_concurrency() ); t++ )
		{
			threads.emplace_back( [&] {
				for ( size_t i; ( i = nNext++ ) < files.size(); )
					osm::Read( files[i].c_str(), parts[i], errors[i] );
			} );
		}
		for ( std::thread &thread : threads )
			thread.join();
		for ( const std::string &error : errors )
		{
			if ( !error.empty() )
				Fail( error );
		}
		for ( osm::Data &part : parts )
		{
			data.nodes.insert( data.nodes.end(), part.nodes.begin(), part.nodes.end() );
			std::move( part.nodeTags.begin(), part.nodeTags.end(), std::back_inserter( data.nodeTags ) );
			std::move( part.ways.begin(), part.ways.end(), std::back_inserter( data.ways ) );
			part = osm::Data();
		}
		std::sort( data.nodes.begin(), data.nodes.end(), []( const osm::Node &a, const osm::Node &b ) { return a.id < b.id; } );
		data.nodes.erase( std::unique( data.nodes.begin(), data.nodes.end(), []( const osm::Node &a, const osm::Node &b ) { return a.id == b.id; } ), data.nodes.end() );
		std::stable_sort( data.nodeTags.begin(), data.nodeTags.end(), []( const auto &a, const auto &b ) { return a.first < b.first; } );
		// a node in several files has all their tags, the first file's where they differ
		size_t nKept = 0;
		for ( size_t i = 0; i < data.nodeTags.size(); i++ )
		{
			if ( !nKept || data.nodeTags[nKept - 1].first != data.nodeTags[i].first )
			{
				if ( nKept != i )
					data.nodeTags[nKept] = std::move( data.nodeTags[i] );
				nKept++;
				continue;
			}
			osm::Tags &tags = data.nodeTags[nKept - 1].second;
			for ( auto &tag : data.nodeTags[i].second )
			{
				if ( std::none_of( tags.begin(), tags.end(), [&]( const auto &has ) { return has.first == tag.first; } ) )
					tags.push_back( std::move( tag ) );
			}
		}
		data.nodeTags.resize( nKept );
		std::stable_sort( data.ways.begin(), data.ways.end(), []( const osm::Way &a, const osm::Way &b ) { return a.id < b.id; } );
		data.ways.erase( std::unique( data.ways.begin(), data.ways.end(), []( const osm::Way &a, const osm::Way &b ) { return a.id == b.id; } ), data.ways.end() );
	}
	printf( "           %zu ways, %zu nodes in %zu files\n", data.ways.size(), data.nodes.size(), files.size() );
	done( "OpenStreetMap read" );

	// roads, laid on the ground
	auto lanesOf = []( const std::string &name ) {
		return roadrules::LaneMaterials{ { name + "_lane_dash", name + "_lane_dash_m" }, { name + "_lane_yellow", name + "_lane_yellow_m" }, { name + "_edge", name + "_edge_m" }, name + "_lane_turn" };
	};
	const roadrules::LaneMaterials lanes = lanesOf( mapName + "/road" );
	std::vector<Road> roads = JoinRoads( data, roadRules, DividedWays( data, place ), place );
	done( "ways joined" );
	std::map<std::string, std::pair<hammermesh::CurveData, double>> profiles;
	for ( Road &road : roads )
	{
		auto [it, bNew] = profiles.insert( { roadrules::ProfileKey( road.rule ), {} } );
		if ( bNew )
		{
			const std::string &own = road.rule.lanes;
			it->second.first = roadrules::ProfileShape( road.rule, place, own.empty() ? lanes : lanesOf( own ) );
			it->second.second = roadrules::MiddleOf( it->second.first );
		}
		road.flMiddle = it->second.second;
	}
	const double flStep = georef::Units( place, DrapeMetres );
	const SmoothWays smooth( roads, data, place );
	ParallelFor( roads.size(), [&]( size_t i ) {
		Road &road = roads[i];
		std::vector<DVector> at;
		std::vector<int64_t> ids;
		for ( int64_t id : road.nodes )
		{
			const osm::Node *pNode = data.FindNode( id );
			if ( !pNode )
				continue;
			double x, y;
			georef::ToMap( place, pNode->flLatitude, pNode->flLongitude, x, y );
			if ( at.empty() || ( DVector( x, y, 0 ) - at.back() ).Length() > 0.5 )
			{
				at.push_back( DVector( x, y, 0 ) );
				ids.push_back( id );
			}
		}
		if ( at.size() < 2 )
			return;
		auto wayOf = [&]( size_t k ) { return ( at[k + 1] - at[k] ) * ( 1.0 / ( at[k + 1] - at[k] ).Length() ); };
		auto through = [&]( size_t k ) {
			return smooth.Through( ids[k], k ? wayOf( k - 1 ) : DVector( 0, 0, 0 ), k + 1 < at.size() ? wayOf( k ) : DVector( 0, 0, 0 ) );
		};
		// its points, and more between them where they're far apart
		for ( size_t k = 0; k < at.size(); k++ )
		{
			road.points.push_back( at[k] );
			if ( k + 1 == at.size() )
				break;
			const double flSpan = ( at[k + 1] - at[k] ).Length();
			int nExtra = (int)std::floor( flSpan / flStep );
			if ( road.rule.bSmooth )
			{
				const DVector way = wayOf( k );
				DVector from = through( k ), to = through( k + 1 );
				if ( from.Length() < 0.5 )
					from = way;
				if ( to.Length() < 0.5 )
					to = way;
				const double flTurn = ( acos( std::clamp( from.Dot( way ), -1.0, 1.0 ) ) + acos( std::clamp( to.Dot( way ), -1.0, 1.0 ) ) ) * 180.0 / georef::Pi;
				nExtra = std::max( nExtra, std::min( (int)std::ceil( flTurn / SmoothDegrees ), (int)( flSpan / georef::Units( place, SmoothMetres ) ) ) - 1 );
				for ( int e = 1; e <= nExtra; e++ )
				{
					const double t = (double)e / ( nExtra + 1 ), t2 = t * t, t3 = t2 * t;
					road.points.push_back( at[k] * ( 2 * t3 - 3 * t2 + 1 ) + from * ( flSpan * ( t3 - 2 * t2 + t ) ) + at[k + 1] * ( 3 * t2 - 2 * t3 ) + to * ( flSpan * ( t3 - t2 ) ) );
				}
				continue;
			}
			for ( int e = 1; e <= nExtra; e++ )
				road.points.push_back( at[k] + ( at[k + 1] - at[k] ) * ( (double)e / ( nExtra + 1 ) ) );
		}
		for ( DVector &p : road.points )
		{
			double z = 0.0;
			for ( const Ground &ground : grounds )
			{
				if ( ground.Height( p.x, p.y, z ) )
					break;
			}
			p.z = z + RoadLift + road.flMiddle;
		}
	} );
	std::erase_if( roads, []( const Road &road ) { return road.points.size() < 2; } );
	done( "roads laid on the ground" );
	LevelBeside( roads, place, false );
	SmoothRoads( roads, place );
	// smoothing each on its own parts them a little again
	LevelBeside( roads, place, true );
	done( "roads smoothed" );
	LiftBridges( roads, place );
	TuckUnder( roads, place );
	done( "bridges lifted" );
	const size_t nLinedUp = MergeLines( roads, place ).Line();
	printf( "           %zu splits and lane changes\n", nLinedUp );
	done( "lanes lined up" );

	// their profiles, in the map's own files
	std::map<std::string, int> profileIDs;
	Text profileText;
	profileText.indent = "\t";
	for ( auto &[key, profile] : profiles )
	{
		hammermesh::Curve curve;
		curve.id = ++nID;
		curve.data = std::move( profile.first );
		curvegeometry::Settings settings;
		curvegeometry::WriteKeys( settings, curve.settings );
		curve.hasSettings = true;
		curve.visgroups = { nProfiles };
		profileIDs[key] = curve.id;
		PutCurve( profileText, curve, nProfiles, { { "generated", key } }, "" );
		curves.push_back( std::move( curve ) );
	}
	// a line as wide as each marking is deep
	std::vector<int> markingIDs( signRules.size(), 0 );
	for ( size_t r = 0; r < signRules.size(); r++ )
	{
		if ( signRules[r].material.empty() )
			continue;
		hammermesh::Curve curve;
		curve.id = markingIDs[r] = ++nID;
		curve.data.materials = { "" };
		for ( double side : { -0.5, 0.5 } )
		{
			hammermesh::CurvePoint point = {};
			point.position[0] = georef::Units( place, signRules[r].flDepth ) * side;
			point.position[2] = -2048.0;
			point.radius = 1.0f;
			curve.data.points.push_back( point );
		}
		curve.data.splines = { { 0, 2, hammermesh::PolySpline, 0, 0, 12 } };
		curvegeometry::Settings settings;
		curvegeometry::WriteKeys( settings, curve.settings );
		curve.hasSettings = true;
		curve.visgroups = { nProfiles };
		PutCurve( profileText, curve, nProfiles, { { "generated", "marking " + signRules[r].name } }, "" );
		curves.push_back( std::move( curve ) );
	}

	// a bridge's pillars, and what they hold it up with: boxes
	struct PillarProfiles
	{
		int nPillar = 0, nCap = 0;
	};
	std::map<std::pair<double, double>, PillarProfiles> pillarProfiles;
	for ( const Road &road : roads )
	{
		if ( road.bBridge && road.rule.flPillars > 0.0 )
			pillarProfiles[{ road.rule.pSizes->flPillar, road.rule.pSizes->flPillarCap }];
	}
	for ( auto &[sizes, made] : pillarProfiles )
	{
		// a beam's a little wider than what's under it
		const double flPillar = georef::Units( place, sizes.first ), flCap = georef::Units( place, sizes.first + 0.1 ), flCapHeight = georef::Units( place, sizes.second );
		for ( const auto &[pID, flWide, flTall, pszName] : { std::make_tuple( &made.nPillar, flPillar, flPillar, "pillar" ), std::make_tuple( &made.nCap, flCap, flCapHeight, "pillar cap" ) } )
		{
			hammermesh::Curve curve;
			curve.id = *pID = ++nID;
			curve.data.materials = { "" };
			for ( const auto &[x, y] : { std::make_pair( -0.5, -0.5 ), std::make_pair( -0.5, 0.5 ), std::make_pair( 0.5, 0.5 ), std::make_pair( 0.5, -0.5 ) } )
			{
				hammermesh::CurvePoint point = {};
				point.position[0] = x * flWide, point.position[1] = y * flTall, point.position[2] = -2048.0;
				point.radius = 1.0f;
				curve.data.points.push_back( point );
			}
			curve.data.splines = { { 0, 4, hammermesh::PolySpline, hammermesh::SplineCyclic, 0, 12 } };
			curvegeometry::Settings settings;
			curvegeometry::WriteKeys( settings, curve.settings );
			curve.hasSettings = true;
			curve.visgroups = { nProfiles };
			PutCurve( profileText, curve, nProfiles, { { "generated", pszName } }, "" );
			curves.push_back( std::move( curve ) );
		}
	}
	// each region's roads and signs
	const double RegionSize = 524288.0;
	std::map<std::pair<int, int>, std::vector<hammermesh::Mesh>> buildingMeshes;
	Places places;
	if ( !pProject->Value( "places" ).empty() )
	{
		const Chunk placesFile = ReadChunks( resolve( pProject->Value( "places" ) ) );
		if ( const Chunk *pPlaces = placesFile.Child( "places" ) )
			LoadPlaces( *pPlaces, place, places );
	}
	if ( !buildingFiles.empty() )
	{
		std::vector<std::map<std::pair<int, int>, RegionBuildings>> parts( buildingFiles.size() );
		std::vector<std::string> errors( buildingFiles.size() );
		ParallelEach( buildingFiles.size(), [&]( size_t i ) {
			ReadBuildings( buildingFiles[i], buildingRules, buildingStyles, places, place, grounds, RegionSize, parts[i], errors[i] );
		} );
		std::map<std::pair<int, int>, RegionBuildings> byRegion;
		size_t nCount = 0;
		for ( size_t i = 0; i < parts.size(); i++ )
		{
			if ( !errors[i].empty() )
				Fail( errors[i] );
			for ( auto &[key, part] : parts[i] )
			{
				RegionBuildings &into = byRegion[key];
				nCount += part.faces.size();
				std::move( part.outlines.begin(), part.outlines.end(), std::back_inserter( into.outlines ) );
				into.faces.insert( into.faces.end(), part.faces.begin(), part.faces.end() );
			}
			parts[i].clear();
		}
		std::vector<std::pair<const std::pair<int, int>, RegionBuildings> *> each;
		for ( auto &entry : byRegion )
		{
			buildingMeshes[entry.first];
			each.push_back( &entry );
		}
		ParallelEach( each.size(), [&]( size_t i ) {
			buildingMeshes.at( each[i]->first ) = BuildingMeshes( each[i]->second, buildingStyles );
			each[i]->second = RegionBuildings();
		} );
		printf( "           %zu buildings in %zu files\n", nCount, buildingFiles.size() );
		done( "buildings read" );
	}
	if ( !groundRules.empty() )
	{
		std::vector<std::pair<double, double>> houses;
		for ( const auto &[key, made] : buildingMeshes )
		{
			for ( const hammermesh::Mesh &mesh : made )
			{
				for ( size_t f = 0; f < mesh.data.FaceCount(); f++ )
				{
					const auto &p = mesh.data.positions[mesh.data.cornerVerts[mesh.data.faceFirst[f]]];
					houses.push_back( { p.x, p.y } );
				}
			}
		}
		const std::vector<size_t> counts = MixGround( *pWorld, heightmaps, groundRules, places, houses, georef::Units( place, 45.0 ) );
		for ( size_t r = 0; r < groundRules.size(); r++ )
			printf( "           %8zu %s\n", counts[r], groundRules[r].name.c_str() );
		done( "ground mixed" );
	}
	TreeTops treeTops;
	if ( !canopyFiles.empty() )
	{
		// under this the maps are more noise than bushes
		const int nLeast = 3;
		for ( const std::string &path : canopyFiles )
		{
			std::string error;
			FindTrees( path, place, nLeast, RegionSize, treeTops, error );
			if ( !error.empty() )
				Fail( error );
		}
		// past the ground there's nothing to stand on
		double x0 = DBL_MAX, y0 = DBL_MAX, x1 = -DBL_MAX, y1 = -DBL_MAX;
		if ( !grounds.empty() )
			x0 = grounds[0].x0, y0 = grounds[0].y0, x1 = x0 + grounds[0].stepX * grounds[0].nPointsX, y1 = y0 + grounds[0].stepY * grounds[0].nPointsY;
		size_t nTops = 0;
		std::erase_if( treeTops, [&]( const auto &entry ) {
			const double x = entry.first.second * RegionSize, y = entry.first.first * RegionSize;
			return x + RegionSize < x0 || y + RegionSize < y0 || x > x1 || y > y1;
		} );
		for ( const auto &[key, tops] : treeTops )
			nTops += tops.size();
		printf( "           %zu treetops in %zu files\n", nTops, canopyFiles.size() );
		done( "trees found" );
	}
	std::vector<std::atomic<size_t>> treeCounts( treeRules.size() ), lampCounts( lampRules.size() );
	// OpenStreetMap's lamps, by region, and in the ones they're just outside of
	std::map<std::pair<int, int>, std::vector<std::pair<double, double>>> mappedLamps;
	for ( const std::string &path : lampFiles )
	{
		osm::Data lamps;
		std::string error;
		if ( !osm::Read( path.c_str(), lamps, error ) )
			Fail( error );
		std::sort( lamps.nodes.begin(), lamps.nodes.end(), []( const osm::Node &a, const osm::Node &b ) { return a.id < b.id; } );
		const double flPast = georef::Units( place, 60.0 );
		for ( const auto &[id, tags] : lamps.nodeTags )
		{
			const osm::Node *pNode = roadrules::TagOf( tags, "highway" ) == "street_lamp" ? lamps.FindNode( id ) : nullptr;
			if ( !pNode )
				continue;
			double x, y;
			georef::ToMap( place, pNode->flLatitude, pNode->flLongitude, x, y );
			std::set<std::pair<int, int>> in;
			for ( double dy : { -flPast, flPast } )
			{
				for ( double dx : { -flPast, flPast } )
					in.insert( { (int)floor( ( y + dy ) / RegionSize ), (int)floor( ( x + dx ) / RegionSize ) } );
			}
			for ( const auto &key : in )
				mappedLamps[key].push_back( { x, y } );
		}
	}
	struct Region
	{
		std::vector<uint32_t> roads;
		int nFirstID = 0, nFirstMeshID = 0;
		int nSigns = 0;
	};
	std::map<std::pair<int, int>, Region> regions;
	std::vector<std::array<double, 4>> boxes( roads.size() );
	for ( uint32_t r = 0; r < roads.size(); r++ )
	{
		std::array<double, 4> &box = boxes[r];
		box = { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
		for ( const DVector &p : roads[r].points )
			box = { std::min( box[0], p.x ), std::min( box[1], p.y ), std::max( box[2], p.x ), std::max( box[3], p.y ) };
		regions[{ (int)floor( ( box[1] + box[3] ) * 0.5 / RegionSize ), (int)floor( ( box[0] + box[2] ) * 0.5 / RegionSize ) }].roads.push_back( r );
	}
	for ( const auto &[key, made] : buildingMeshes )
		regions[key];
	for ( const auto &[key, tops] : treeTops )
		regions[key];
	const std::string regionFolder = base + "_regions";
	std::error_code ec;
	std::filesystem::create_directories( regionFolder, ec );
	// what people made stays in the regions there are
	std::map<std::pair<int, int>, std::vector<std::string>> had;
	for ( const auto &entry : std::filesystem::directory_iterator( regionFolder, ec ) )
	{
		int x, y;
		if ( sscanf( entry.path().filename().string().c_str(), "r_%d_%d.", &x, &y ) == 2 )
		{
			had[{ y, x }].push_back( entry.path().string() );
			regions[{ y, x }];
		}
	}
	// ids: each region's roads, then room for its signs
	int nRoadID = nID + 1;
	nID += (int)roads.size();
	std::vector<std::pair<std::pair<int, int>, Region *>> list;
	for ( auto &[key, region] : regions )
	{
		region.nFirstID = nRoadID;
		nRoadID += (int)region.roads.size();
		list.push_back( { key, &region } );
	}
	for ( auto &[key, region] : regions )
	{
		const auto found = buildingMeshes.find( key );
		region.nFirstMeshID = nID + 1;
		nID += found == buildingMeshes.end() ? 0 : (int)found->second.size();
		// a square of trees each
		if ( treeTops.count( key ) )
			nID += (int)( ( RegionSize / 65536.0 + 1 ) * ( RegionSize / 65536.0 + 1 ) );
		if ( !lampRules.empty() )
			nID += (int)( ( RegionSize / 65536.0 + 1 ) * ( RegionSize / 65536.0 + 1 ) );
	}
	std::atomic<int> nSignID{ nID + 1 };
	const std::string roadMaterial = mapName + "/road";
	auto putPoints = []( hammermesh::CurveData &data, const Road &road ) {
		for ( const DVector &p : road.points )
		{
			hammermesh::CurvePoint point = {};
			const double at[3] = { p.x, p.y, p.z };
			for ( int axis = 0; axis < 3; axis++ )
				point.position[axis] = point.handles[0][axis] = point.handles[1][axis] = at[axis];
			point.radius = 1.0f;
			data.points.push_back( point );
		}
		data.splines = { { 0, (uint32_t)data.points.size(), hammermesh::PolySpline, 0, 0, 12 } };
	};
	std::map<int, const hammermesh::CurveData *> profileOf;
	for ( const hammermesh::Curve &curve : curves )
		profileOf[curve.id] = &curve.data;
	// a profile is swept by its middle, and one with a single sidewalk has its road off to a side of that
	std::map<int, float> profileOffsets;
	for ( const auto &[key, nProfile] : profileIDs )
	{
		curvegeometry::Settings settings;
		settings.nBevelMode = curvegeometry::BevelObject;
		double x0, x1, flHeight;
		if ( curvegeometry::DeckExtent( settings, profileOf.at( nProfile ), x0, x1, flHeight ) )
			profileOffsets[nProfile] = (float)( ( x0 + x1 ) * -0.5 );
	}
	auto roadSettings = [&]( const Road &road ) {
		curvegeometry::Settings settings;
		settings.nTwistMode = curvegeometry::TwistZUp;
		settings.nBevelMode = curvegeometry::BevelObject;
		settings.nBevelObject = profileIDs.at( roadrules::ProfileKey( road.rule ) );
		const auto offset = profileOffsets.find( settings.nBevelObject );
		if ( offset != profileOffsets.end() && fabs( offset->second ) > 0.01f )
			settings.flOffset = offset->second;
		settings.bFillCaps = true;
		settings.bJunctions = true;
		for ( const auto &[key, value] : road.rule.pSizes->recipeValues )
			settings.recipeValues.push_back( { key, roadrules::RecipeValue( value, place ) } );
		return settings;
	};
	const bool bPaint = std::any_of( signRules.begin(), signRules.end(), []( const signrules::Rule &rule ) { return !rule.material.empty(); } );
	std::atomic<size_t> nNext{ 0 }, nSigns{ 0 }, nMarkings{ 0 }, nPoints{ 0 }, nPillars{ 0 };
	std::vector<std::thread> threads;
	for ( unsigned t = 0; t < std::max( 1u, std::thread::hardware_concurrency() ); t++ )
	{
		threads.emplace_back( [&] {
			for ( size_t n; ( n = nNext++ ) < list.size(); )
			{
				const auto [key, pRegion] = list[n];
				const std::string path = regionFolder + "/r_" + std::to_string( key.second ) + "_" + std::to_string( key.first );
				Text text;
				text.Begin( "region" );
				std::vector<hammermesh::Mesh> regionMeshes;
				std::vector<hammermesh::Curve> regionCurves;
				if ( had.count( key ) )
				{
					std::vector<uint8_t> bytes;
					if ( ReadWhole( path + ".vmf", bytes ) )
					{
						Chunk before = ParseChunks( bytes, path + ".vmf" );
						int nIgnored = 0;
						std::unordered_set<int> stays;
						TakeOut( before, nIgnored, stays );
						if ( const Chunk *pBefore = before.Child( "region" ) )
							text.Items( *pBefore );
						std::string error;
						if ( !stays.empty() && ReadWhole( path + ".meshes", bytes ) && !hammermesh::Read( bytes.data(), bytes.size(), regionMeshes, regionCurves, &error ) )
							Fail( path + ".meshes: " + error );
						std::erase_if( regionMeshes, [&]( const hammermesh::Mesh &mesh ) { return !stays.count( mesh.id ); } );
						std::erase_if( regionCurves, [&]( const hammermesh::Curve &curve ) { return !stays.count( curve.id ); } );
					}
				}
				const bool bHand = !regionMeshes.empty() || !regionCurves.empty() || text.out.size() > 16;
				for ( size_t k = 0; k < pRegion->roads.size(); k++ )
				{
					const Road &road = roads[pRegion->roads[k]];
					hammermesh::Curve curve;
					curve.id = pRegion->nFirstID + (int)k;
					curve.lighting = (uint32_t)road.rule.nLighting;
					const std::string &material = road.rule.material.empty() ? roadMaterial : road.rule.material;
					curve.data.materials = { material };
					putPoints( curve.data, road );
					nPoints += road.points.size();
					curvegeometry::Settings settings = roadSettings( road );
					// nothing's filled in under a bridge
					settings.nShapeGround = road.bBridge ? curvegeometry::ShapeGroundLower : curvegeometry::ShapeGroundLowerAndRaise;
					settings.nLightmapScale = 128;
					settings.nLighting = road.rule.nLighting;
					// the road material's asphalt is finer than most
					settings.flScale[0] = settings.flScale[1] = road.rule.flTextureScale > 0.0 ? (float)road.rule.flTextureScale : material == roadMaterial ? 0.5f : 0.25f;
					curvegeometry::WriteKeys( settings, curve.settings );
					curve.hasSettings = true;
					const int nGroup = road.bBridge ? nBridges : nRoads;
					curve.visgroups = { nGroup };
					std::string ways;
					for ( int64_t way : road.ways )
						ways += ( ways.empty() ? "" : " " ) + std::to_string( way );
					PutCurve( text, curve, nGroup, road.tags, ways );
					regionCurves.push_back( std::move( curve ) );
				}

				if ( !pillarProfiles.empty() )
				{
					auto box = [&]( const std::string &material, const DVector &a, const DVector &b, int nProfile, int nTwist ) {
						hammermesh::Curve curve;
						curve.id = nSignID++;
						curve.data.materials = { material };
						for ( const DVector &p : { a, b } )
						{
							hammermesh::CurvePoint point = {};
							const double at[3] = { p.x, p.y, p.z };
							for ( int axis = 0; axis < 3; axis++ )
								point.position[axis] = point.handles[0][axis] = point.handles[1][axis] = at[axis];
							point.radius = 1.0f;
							curve.data.points.push_back( point );
						}
						curve.data.splines = { { 0, 2, hammermesh::PolySpline, 0, 0, 12 } };
						curvegeometry::Settings settings;
						settings.nTwistMode = nTwist;
						settings.nBevelMode = curvegeometry::BevelObject;
						settings.nBevelObject = nProfile;
						settings.bFillCaps = true;
						settings.nLightmapScale = 128;
						settings.flScale[0] = settings.flScale[1] = 0.25f;
						curvegeometry::WriteKeys( settings, curve.settings );
						curve.hasSettings = true;
						curve.visgroups = { nBridges };
						PutCurve( text, curve, nBridges, { { "generated", "pillar" } }, "" );
						regionCurves.push_back( std::move( curve ) );
						nPillars++;
					};
					PutPillars( roads, boxes, pRegion->roads, grounds, place, [&]( const Road &road, const DVector &a, const DVector &b, bool bCap ) {
						const roadrules::Sizes &sizes = *road.rule.pSizes;
						const PillarProfiles &profiles = pillarProfiles.at( { sizes.flPillar, sizes.flPillarCap } );
						box( sizes.bridgeMaterial, a, b, bCap ? profiles.nCap : profiles.nPillar, bCap ? curvegeometry::TwistZUp : curvegeometry::TwistMinimum );
					} );
				}

				const auto standing = treeTops.find( key );
				std::vector<hammermesh::Mesh> treeMeshes, lampMeshes;
				if ( standing != treeTops.end() || !lampRules.empty() )
				{
					const double flLeft = key.second * RegionSize, flBottom = key.first * RegionSize;
					// a road or a building this near makes it a town
					const double flTown = georef::Units( place, 30.0 );
					Beside beside;
					for ( uint32_t r = 0; r < roads.size(); r++ )
					{
						const std::array<double, 4> &box = boxes[r];
						if ( box[2] < flLeft - flTown || box[0] > flLeft + RegionSize + flTown || box[3] < flBottom - flTown || box[1] > flBottom + RegionSize + flTown || roads[r].bBridge )
							continue;
						const double flHalf = georef::Units( place, roads[r].rule.flWidth * 0.5 );
						beside.AddRoad( roads[r].points, flHalf, flTown, (uint32_t)( (uint64_t)roads[r].ways[0] * 0x9E3779B97F4A7C15ull >> 40 ), r );
					}
					const auto houses = buildingMeshes.find( key );
					if ( houses != buildingMeshes.end() )
					{
						for ( const hammermesh::Mesh &mesh : houses->second )
						{
							for ( size_t f = 0; f < mesh.data.FaceCount(); f++ )
							{
								std::vector<std::pair<double, double>> outline;
								for ( uint32_t c = 0; c < mesh.data.faceSize[f]; c++ )
								{
									const auto &p = mesh.data.positions[mesh.data.cornerVerts[mesh.data.faceFirst[f] + c]];
									outline.push_back( { p.x, p.y } );
								}
								beside.AddHouse( std::move( outline ), flTown );
							}
						}
					}
					if ( standing != treeTops.end() )
					{
						treeMeshes = TreeMeshes( standing->second, flLeft, flBottom, treeRules, treeKinds, places, beside, grounds, place, treeCounts );
						std::vector<TreeTop>().swap( standing->second );
					}
					if ( !lampRules.empty() )
					{
						const auto lamps = mappedLamps.find( key );
						lampMeshes = LampMeshes( roads, pRegion->roads, lamps == mappedLamps.end() ? std::vector<std::pair<double, double>>() : lamps->second, flLeft, flBottom, RegionSize,
							lampRules, lampKinds, places, beside, grounds, place, lampCounts );
					}
				}

				int nMeshID = pRegion->nFirstMeshID;
				auto putMesh = [&]( hammermesh::Mesh &mesh, const char *pszColor, int nGroup, const char *pszTag ) {
					mesh.id = nMeshID++;
					text.Begin( "mesh" );
					text.Key( "id", std::to_string( mesh.id ) );
					text.Begin( "editor" );
					text.Key( "color", pszColor );
					text.Key( "visgroupid", std::to_string( nGroup ) );
					text.Key( "visgroupshown", "1" );
					text.Key( "visgroupautoshown", "1" );
					text.Key( "tag", pszTag );
					text.End();
					text.End();
					regionMeshes.push_back( std::move( mesh ) );
				};
				const auto built = buildingMeshes.find( key );
				if ( built != buildingMeshes.end() )
				{
					for ( hammermesh::Mesh &mesh : built->second )
						putMesh( mesh, "190 160 110", nBuildings, "generated=buildings" );
				}
				for ( hammermesh::Mesh &mesh : treeMeshes )
					putMesh( mesh, "96 150 80", nTrees, "generated=trees" );
				for ( hammermesh::Mesh &mesh : lampMeshes )
					putMesh( mesh, "220 200 120", nLamps, "generated=lamps" );

				// its signs, from the roads in it and near it
				const double x0 = key.second * RegionSize, y0 = key.first * RegionSize, flNear = 8192.0;
				std::vector<signrules::Road> lines;
				std::set<int64_t> nodeIDs;
				std::vector<uint32_t> near;
				for ( uint32_t r = 0; r < roads.size() && !signRules.empty(); r++ )
				{
					const std::array<double, 4> &box = boxes[r];
					if ( box[2] < x0 - flNear || box[0] > x0 + RegionSize + flNear || box[3] < y0 - flNear || box[1] > y0 + RegionSize + flNear )
						continue;
					lines.push_back( { roads[r].ways[0], roads[r].points, &roads[r].tags, roads[r].rule, roads[r].flMiddle, {} } );
					nodeIDs.insert( roads[r].nodes.begin(), roads[r].nodes.end() );
					near.push_back( r );
				}
				// where its junctions are, for the paint before them
				if ( bPaint )
				{
					std::vector<hammermesh::CurveData> shapes( near.size() );
					std::vector<curvegeometry::Settings> settings( near.size() );
					std::vector<curvegeometry::JoinCurve> joining;
					for ( size_t i = 0; i < near.size(); i++ )
					{
						const Road &road = roads[near[i]];
						shapes[i].materials = { road.rule.material.empty() ? roadMaterial : road.rule.material };
						putPoints( shapes[i], road );
						settings[i] = roadSettings( road );
						joining.push_back( { &shapes[i], &settings[i], profileOf.at( settings[i].nBevelObject ) } );
					}
					std::vector<curvegeometry::CurveJoins> joins;
					try
					{
						joins = gmx::recipe::JunctionsOnThisThread( joining );
					}
					catch ( const std::exception &e )
					{
						Fail( e.what() );
					}
					for ( size_t i = 0; i < near.size(); i++ )
					{
						if ( !joins[i].cuts.empty() )
							lines[i].cuts = std::move( joins[i].cuts[0] );
					}
				}
				std::vector<signrules::Node> nodes;
				for ( int64_t id : nodeIDs )
				{
					const osm::Tags *pTags = data.FindNodeTags( id );
					const osm::Node *pNode = pTags ? data.FindNode( id ) : nullptr;
					if ( !pNode )
						continue;
					signrules::Node node;
					node.id = id;
					node.tags = *pTags;
					georef::ToMap( place, pNode->flLatitude, pNode->flLongitude, node.x, node.y );
					nodes.push_back( std::move( node ) );
				}
				const signrules::Result made = signrules::Make( signRules, lines, nodes, place );
				for ( const signrules::Marking &marking : made.markings )
				{
					const DVector middle = ( marking.from + marking.to ) * 0.5;
					if ( middle.x < x0 || middle.x >= x0 + RegionSize || middle.y < y0 || middle.y >= y0 + RegionSize )
						continue;
					const signrules::Rule &rule = signRules[marking.nRule];
					hammermesh::Curve curve;
					curve.id = nSignID++;
					curve.collision = hammermesh::CollisionNone;
					curve.data.materials = { rule.material };
					for ( const DVector &p : { marking.from, marking.to } )
					{
						hammermesh::CurvePoint point = {};
						const double at[3] = { p.x, p.y, p.z };
						for ( int axis = 0; axis < 3; axis++ )
							point.position[axis] = point.handles[0][axis] = point.handles[1][axis] = at[axis];
						point.tilt = (float)marking.flTilt;
						point.radius = 1.0f;
						curve.data.points.push_back( point );
					}
					curve.data.splines = { { 0, 2, hammermesh::PolySpline, 0, 0, 12 } };
					curvegeometry::Settings settings;
					settings.nTwistMode = curvegeometry::TwistZUp;
					settings.nBevelMode = curvegeometry::BevelObject;
					settings.nBevelObject = markingIDs[marking.nRule];
					settings.nLightmapScale = 128;
					settings.flScale[0] = (float)rule.flScale[0], settings.flScale[1] = (float)rule.flScale[1];
					curvegeometry::WriteKeys( settings, curve.settings );
					curve.hasSettings = true;
					curve.visgroups = { nRoads };
					PutCurve( text, curve, nRoads, { { "generated", "marking " + rule.name } }, "" );
					regionCurves.push_back( std::move( curve ) );
					nMarkings++;
				}
				for ( const signrules::Sign &sign : made.signs )
				{
					if ( sign.origin.x < x0 || sign.origin.x >= x0 + RegionSize || sign.origin.y < y0 || sign.origin.y >= y0 + RegionSize )
						continue;
					double flYaw = fmod( sign.flYaw, 360.0 );
					if ( flYaw < 0 )
						flYaw += 360.0;
					char szAngles[48];
					snprintf( szAngles, sizeof( szAngles ), "0 %.1f 0", flYaw );
					text.Begin( "entity" );
					text.Key( "id", std::to_string( nSignID++ ) );
					text.Key( "classname", "gmx_sign" );
					text.Key( "angles", szAngles );
					for ( const auto &[name, value] : sign.values )
						text.Key( name.c_str(), Clean( value ) );
					// off a sidewalk it stands on the ground, as far as that's near the road
					double z = sign.origin.z;
					for ( const Ground &ground : grounds )
					{
						double flGround;
						if ( sign.bSidewalk || !ground.Height( sign.origin.x, sign.origin.y, flGround ) )
							continue;
						z = std::clamp( flGround, z - georef::Units( place, 1.5 ), z + georef::Units( place, 0.3 ) );
						break;
					}
					text.Key( "origin", Number( sign.origin.x ) + " " + Number( sign.origin.y ) + " " + Number( z ) );
					text.Begin( "editor" );
					text.Key( "color", "80 160 255" );
					text.Key( "visgroupshown", "1" );
					text.Key( "visgroupautoshown", "1" );
					text.Key( "tag", Clean( "sign=" + sign.rule ) );
					text.End();
					text.End();
					pRegion->nSigns++;
					nSigns++;
				}
				text.End();
				std::error_code ignored;
				// an editor's picture of the region as it was
				std::filesystem::remove( path + ".preview", ignored );
				if ( !bHand && pRegion->roads.empty() && !pRegion->nSigns && regionMeshes.empty() )
				{
					std::filesystem::remove( path + ".vmf", ignored );
					std::filesystem::remove( path + ".meshes", ignored );
					continue;
				}
				WriteWhole( path + ".vmf", text.out.data(), text.out.size() );
				const std::vector<uint8_t> bytes = hammermesh::Write( regionMeshes, regionCurves );
				WriteWhole( path + ".meshes", bytes.data(), bytes.size() );
			}
		} );
	}
	for ( std::thread &thread : threads )
		thread.join();
	printf( "           %zu roads of %zu points, %zu signs, %zu markings, %zu pillars, %zu profiles in %zu regions\n", roads.size(), nPoints.load(), nSigns.load(), nMarkings.load(), nPillars.load(), profiles.size(), regions.size() );
	size_t nPlanted = 0;
	for ( size_t r = 0; r < treeRules.size(); r++ )
	{
		nPlanted += treeCounts[r];
		printf( "           %9zu %s\n", treeCounts[r].load(), treeRules[r].name.c_str() );
	}
	if ( nPlanted )
		printf( "           %zu trees\n", nPlanted );
	for ( size_t r = 0; r < lampRules.size(); r++ )
		printf( "           %9zu %s\n", lampCounts[r].load(), lampRules[r].name.c_str() );
	done( "regions written" );

	// the map's own files last
	{
		// what's outside of the atmosphere
		if ( pWorld->Value( "airdensity" ).empty() )
			pWorld->items.insert( pWorld->items.begin(), { "airdensity", "0", nullptr } );
		Text text;
		for ( const Chunk::Item &item : map.items )
		{
			if ( !item.pChunk )
				continue;
			if ( item.pChunk.get() != pWorld )
			{
				text.Put( *item.pChunk );
				continue;
			}
			text.Begin( "world" );
			text.Items( *pWorld );
			text.out += profileText.out;
			text.End();
		}
		auto putEntities = [&]( const Chunk &from, const char *pszChunk, const char *pszClass, const char *pszColor, const char *pszTag ) {
			for ( const Chunk::Item &item : from.items )
			{
				if ( !item.pChunk || item.pChunk->name != pszChunk )
					continue;
				text.Begin( "entity" );
				text.Key( "id", std::to_string( ++nID + nSigns.load() ) );
				text.Key( "classname", pszClass );
				for ( const Chunk::Item &key : item.pChunk->items )
					text.Key( key.key == "name" ? "targetname" : key.key.c_str(), key.value );
				text.Key( "origin", "0 0 0" );
				text.Begin( "editor" );
				text.Key( "color", pszColor );
				text.Key( "visgroupshown", "1" );
				text.Key( "visgroupautoshown", "1" );
				text.Key( "tag", pszTag );
				text.End();
				text.End();
			}
		};
		putEntities( buildingsFile, "style", "gmx_building_style", "190 160 110", "generated=buildingstyle" );
		putEntities( treesFile, "foliage", "gmx_foliage", "96 150 80", "generated=foliage" );
		putEntities( lampsFile, "foliage", "gmx_foliage", "220 200 120", "generated=foliage" );
		putEntities( lampsFile, "light", "light", "220 200 120", "generated=foliage" );
		double x = 0.0, y = 0.0;
		if ( !grounds.empty() )
			x = grounds[0].x0 + grounds[0].stepX * ( grounds[0].nPointsX - 1.0 ) * 0.5, y = grounds[0].y0 + grounds[0].stepY * ( grounds[0].nPointsY - 1.0 ) * 0.5;
		PutAir( map, text, place, x, y, [&] { return ++nID + (int)nSigns.load(); } );
		const std::vector<uint8_t> bytes = hammermesh::Write( meshes, curves, heightmaps );
		WriteWhole( base + ".meshes", bytes.data(), bytes.size() );
		WriteWhole( mapPath, text.out.data(), text.out.size() );
	}
	done( "map written" );
	if ( !editorMap.empty() )
	{
		if ( const std::string error = editormap::Put( mapPath, editorMap, false ); !error.empty() )
			Fail( error );
		std::filesystem::remove_all( work );
		done( "put in the map" );
	}
	return 0;
}

#include "vbsp.h"
#include "map_shared.h"
#include "gmxc_source.h"
#include "gmxc_curves.h"
#include "gmxc_heightmaps.h"

#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

ChunkFileResult_t LoadEntityKeyCallback( const char *szKey, const char *szValue, LoadEntity_t *pLoadEntity );
ChunkFileResult_t LoadConnectionsKeyCallback( const char *szKey, const char *szValue, LoadEntity_t *pLoadEntity );
ChunkFileResult_t LoadSideKeyCallback( const char *szKey, const char *szValue, LoadSide_t *pSideInfo );

static std::unique_ptr<gmxc::MapSource> s_pMap;

gmxc::MapSource *GmxcOpenedMap()
{
	return s_pMap.get();
}

static void SetMaterial( const std::string &name, LoadSide_t &info )
{
	if ( name.size() >= TEXTURE_NAME_LENGTH )
		Error( "gmxbsp: a material's name is too long: %s\n", name.c_str() );
	LoadSideKeyCallback( "material", name.c_str(), &info );
}

static void LoadSolid( const gmxc::MapBrush &brush, LoadEntity_t &entity, LoadSide_t &info )
{
	mapbrush_t *b = g_LoadingMap->BeginSolid( &entity, info );
	b->id = 0;
	for ( const gmxc::MapSide &side : brush.sides )
	{
		info.td = brush_texture_t();
		info.td.shift[0] = info.td.shift[1] = 0.0;
		g_LoadingMap->BeginSide( &info );
		info.pSide->id = side.id;
		info.pSide->smoothingGroups = side.smoothing;
		if ( !side.onlyKeys )
		{
			for ( int p = 0; p < 3; p++ )
				info.planepts[p] = DVector( side.plane[p][0], side.plane[p][1], side.plane[p][2] );
			SetMaterial( side.material, info );
			for ( int k = 0; k < 2; k++ )
			{
				( k ? info.td.VAxis : info.td.UAxis ) = DVector( side.axes[k][0], side.axes[k][1], side.axes[k][2] );
				info.td.shift[k] = side.axes[k][3];
				info.td.textureWorldUnitsPerTexel[k] = side.scale[k];
			}
			LoadSideKeyCallback( "lightmapscale", std::to_string( side.lightmapScale ).c_str(), &info );
		}
		for ( const auto &[key, value] : side.keys )
		{
			if ( !stricmp( key.c_str(), "material" ) )
				SetMaterial( value, info );
			else
				LoadSideKeyCallback( key.c_str(), value.c_str(), &info );
		}
		g_LoadingMap->FinishSide( &info );
	}
	g_LoadingMap->FinishSolid( b, &entity );
}

/// The game and gmxbsp have what these make in the map's own lumps, however many there are
static bool OwnEntity( const std::string &className )
{
	return className == "gmx_sign" || className == "prop_static";
}

void GmxcOpenMap( const char *pszFileName )
{
	std::string error;
	s_pMap = gmxc::MapSource::Open( pszFileName, error, !g_bGMXNoMeshes );
	if ( !s_pMap )
		Error( "gmxbsp: %s\n", error.c_str() );
	gmxc::MapSource &map = *s_pMap;
	// sides with their texture axes
	g_nMapFileVersion = 400;
	BeginMap();
	Msg( "Loading %s\n", pszFileName );

	LoadEntity_t load;
	auto loadKey = [&]( const std::string &key, const std::string &value, bool bOutput ) {
		// what UnparseEntities has room for
		if ( key.size() >= 1024 || value.size() >= 1024 )
			Error( "gmxbsp: a %s's %.64s is over 1023 characters\n", ValueForKey( load.pEntity, "classname" ), key.c_str() );
		( bOutput ? LoadConnectionsKeyCallback : LoadEntityKeyCallback )( key.c_str(), value.c_str(), &load );
	};
	entity_t *world = g_LoadingMap->BeginEntity( load );
	LoadEntityKeyCallback( "classname", "worldspawn", &load );
	for ( const auto &[key, value] : map.World() )
	{
		if ( stricmp( key.c_str(), "classname" ) )
			loadKey( key, value, false );
	}
	g_LoadingMap->FinishEntity( world );

	for ( std::size_t i = 0; i < map.EntityCount(); i++ )
	{
		if ( OwnEntity( map.EntityClass( i ) ) )
			continue;
		const gmxc::MapEntity entity = map.TakeEntity( i );
		entity_t *made = g_LoadingMap->BeginEntity( load );
		// how its solids are taken goes by its class
		for ( const auto &[key, value] : entity.keys )
			loadKey( key, value, false );
		for ( const gmxc::MapBrush &brush : entity.brushes )
		{
			LoadSide_t info;
			LoadSolid( brush, load, info );
		}
		for ( const auto &[key, value] : entity.outputs )
			loadKey( key, value, true );
		g_LoadingMap->FinishEntity( made );
	}
	FinishMap( pszFileName, true, NULL );

	std::vector<gmxc::MapHeightmap> heightmaps = map.TakeHeightmaps();
	for ( gmxc::MapHeightmap &heightmap : heightmaps )
	{
		GmxcAddHeightmap( heightmap.keys, heightmap.layers );
		GmxcOwnObjects().heightmaps.push_back( std::move( heightmap.heights ) );
	}
}

void GmxcTakeOwnEntities( const std::function<void( entity_t &entity )> &take )
{
	for ( std::size_t i = 0; s_pMap && i < s_pMap->EntityCount(); i++ )
	{
		if ( !OwnEntity( s_pMap->EntityClass( i ) ) )
			continue;
		entity_t entity = {};
		for ( const auto &[key, value] : s_pMap->TakeEntity( i ).keys )
			SetKeyValue( &entity, key.c_str(), value.c_str() );
		take( entity );
		for ( epair_t *pair = entity.epairs; pair; )
		{
			epair_t *next = pair->next;
			free( pair->key );
			free( pair->value );
			free( pair );
			pair = next;
		}
	}
}

void GmxcLoadBrush( const gmxc::MapBrush &brush, const std::function<void( mapbrush_t &brush )> &take )
{
	CMapFile &map = *g_MainMap;
	const int planes = map.nummapplanes, brushes = map.nummapbrushes, sides = map.nummapbrushsides;
	entity_t world = {};
	LoadEntity_t load;
	load.pEntity = &world;
	load.nBaseFlags = 0;
	load.nBaseContents = brush.detail ? CONTENTS_DETAIL : 0;
	world.firstbrush = brushes;
	const int loaded = map.num_entities;
	// as when the world's are loaded
	map.num_entities = 1;
	LoadSide_t info;
	info.bNoTexinfo = true;
	LoadSolid( brush, load, info );
	map.num_entities = loaded;
	if ( world.numbrushes )
		take( map.mapbrushes[brushes] );
	map.Forget( planes, brushes, sides );
}

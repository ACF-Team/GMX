#include "vbsp.h"
#include "gmxc_curves.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>

const GmxcObjects &GmxcMapObjects( const char *pszSource )
{
	static GmxcObjects objects;
	static bool read = false;
	if ( read )
		return objects;
	read = true;
	// the file beside the map, and those of a world partition's regions in <map>_regions
	std::vector<std::string> names = { std::string( pszSource ) + ".meshes" };
	std::error_code ec;
	for ( const auto &entry : std::filesystem::directory_iterator( std::string( pszSource ) + "_regions", ec ) )
	{
		if ( entry.path().extension() == ".meshes" )
			names.push_back( entry.path().string() );
	}
	std::sort( names.begin() + 1, names.end() );
	for ( const std::string &name : names )
	{
		std::vector<std::uint8_t> bytes;
		FILE *file = fopen( name.c_str(), "rb" );
		if ( !file )
			continue;
		fseek( file, 0, SEEK_END );
		const long long size = _ftelli64( file );
		fseek( file, 0, SEEK_SET );
		bytes.resize( size > 0 ? (size_t)size : 0 );
		const bool whole = fread( bytes.data(), 1, bytes.size(), file ) == bytes.size();
		fclose( file );
		std::vector<hammermesh::Mesh> meshes;
		std::vector<hammermesh::Curve> curves;
		std::string error;
		if ( !whole || !hammermesh::Read( bytes.data(), bytes.size(), meshes, curves, &error ) )
			Error( "gmxbsp: %s: %s\n", name.c_str(), whole ? error.c_str() : "can't be read" );
		objects.meshes.insert( objects.meshes.end(), std::make_move_iterator( meshes.begin() ), std::make_move_iterator( meshes.end() ) );
		objects.curves.insert( objects.curves.end(), std::make_move_iterator( curves.begin() ), std::make_move_iterator( curves.end() ) );
	}
	if ( names.size() > 1 )
		Msg( "gmxbsp: %d region files read\n", (int)names.size() - 1 );

	objects.file = curvegeometry::ResolveFile( objects.curves );
	int made = 0;
	for ( size_t c = 0; c < objects.curves.size(); c++ )
	{
		hammermesh::Curve &curve = objects.curves[c];
		if ( !objects.file[c].bResolved )
			continue;
		// only to see it comes out as Hammer's did: what's made from it is made from its settings again
		const hammermesh::MeshData mesh = curvegeometry::Build( objects.file[c].resolved, objects.file[c].settings );
		std::string why;
		if ( curve.hasBuilt && !curvegeometry::MatchesBuilt( mesh, curve.built, &why ) )
			Error( "gmxbsp: curve %d comes out with %s. Save the map again with this version's Hammer\n", curve.id, why.c_str() );
		curve.baked = {};
		made++;
	}
	if ( made )
		Msg( "gmxbsp: %d curves' geometry made from their settings\n", made );
	return objects;
}

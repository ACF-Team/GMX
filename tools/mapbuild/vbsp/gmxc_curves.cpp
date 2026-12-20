#include "vbsp.h"
#include "gmxc_curves.h"

#include <cstdio>
#include <string>

const GmxcObjects &GmxcMapObjects( const char *pszSource )
{
	static GmxcObjects objects;
	static bool read = false;
	if ( read )
		return objects;
	read = true;
	const std::string name = std::string( pszSource ) + ".meshes";
	std::vector<std::uint8_t> bytes;
	FILE *file = fopen( name.c_str(), "rb" );
	if ( !file )
		return objects;
	fseek( file, 0, SEEK_END );
	const long long size = _ftelli64( file );
	fseek( file, 0, SEEK_SET );
	bytes.resize( size > 0 ? (size_t)size : 0 );
	const bool whole = fread( bytes.data(), 1, bytes.size(), file ) == bytes.size();
	fclose( file );
	std::string error;
	if ( !whole || !hammermesh::Read( bytes.data(), bytes.size(), objects.meshes, objects.curves, &error ) )
		Error( "gmxbsp: %s: %s\n", name.c_str(), whole ? error.c_str() : "can't be read" );
	bytes = {};

	objects.file = curvegeometry::ResolveFile( objects.curves );
	int made = 0;
	for ( size_t c = 0; c < objects.curves.size(); c++ )
	{
		hammermesh::Curve &curve = objects.curves[c];
		if ( !objects.file[c].bResolved )
			continue;
		curve.baked = curvegeometry::Build( objects.file[c].resolved, objects.file[c].settings );
		std::string why;
		if ( curve.hasBuilt && !curvegeometry::MatchesBuilt( curve.baked, curve.built, &why ) )
			Error( "gmxbsp: curve %d comes out with %s. Save the map again with this version's Hammer\n", curve.id, why.c_str() );
		made++;
	}
	if ( made )
		Msg( "gmxbsp: %d curves' geometry made from their settings\n", made );
	return objects;
}

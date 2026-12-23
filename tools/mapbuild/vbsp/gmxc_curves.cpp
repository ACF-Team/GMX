#include "vbsp.h"
#include "gmxc_curves.h"
#include "recipe/sandbox.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <set>
#include <string>

static GmxcObjects &Objects()
{
	static GmxcObjects s_Objects;
	return s_Objects;
}

std::vector<hammermesh::Heightmap> GmxcTakeHeightmaps( const char *pszSource )
{
	GmxcMapObjects( pszSource );
	return std::move( Objects().heightmaps );
}

static bool s_bRead = false;

GmxcObjects &GmxcOwnObjects()
{
	s_bRead = true;
	return Objects();
}

GmxcObjects &GmxcMapObjects( const char *pszSource )
{
	GmxcObjects &objects = Objects();
	if ( s_bRead )
		return objects;
	s_bRead = true;
	// the file beside the map, and those of a world partition's regions in <map>_regions
	std::vector<std::string> names = { std::string( pszSource ) + ".meshes" };
	std::error_code ec;
	for ( const auto &entry : std::filesystem::directory_iterator( std::string( pszSource ) + "_regions", ec ) )
	{
		if ( entry.path().extension() == ".meshes" )
			names.push_back( entry.path().string() );
	}
	std::sort( names.begin() + 1, names.end() );
	struct Part
	{
		std::vector<hammermesh::Mesh> meshes;
		std::vector<hammermesh::Curve> curves;
		std::vector<hammermesh::Heightmap> heightmaps;
		std::string error;
	};
	std::vector<Part> parts( names.size() );
	auto readPart = [&]( size_t n ) {
		const std::string &name = names[n];
		std::vector<hammermesh::Mesh> &meshes = parts[n].meshes;
		std::vector<hammermesh::Curve> &curves = parts[n].curves;
		std::vector<std::uint8_t> bytes;
		FILE *file = fopen( name.c_str(), "rb" );
		if ( !file )
			return;
		fseek( file, 0, SEEK_END );
		const long long size = _ftelli64( file );
		fseek( file, 0, SEEK_SET );
		bytes.resize( size > 0 ? (size_t)size : 0 );
		const bool whole = fread( bytes.data(), 1, bytes.size(), file ) == bytes.size();
		fclose( file );
		std::string error;
		if ( !whole || !hammermesh::Read( bytes.data(), bytes.size(), meshes, curves, parts[n].heightmaps, &error ) )
			parts[n].error = whole ? error : "can't be read";
	};
	curvegeometry::detail::ForEach( names.size(), 1, readPart );
	for ( size_t n = 0; n < parts.size(); n++ )
	{
		if ( !parts[n].error.empty() )
			Error( "gmxbsp: %s: %s\n", names[n].c_str(), parts[n].error.c_str() );
		for ( hammermesh::Mesh &mesh : parts[n].meshes )
			objects.meshes.emplace_back().mesh = std::move( mesh );
		objects.curves.insert( objects.curves.end(), std::make_move_iterator( parts[n].curves.begin() ), std::make_move_iterator( parts[n].curves.end() ) );
		std::move( parts[n].heightmaps.begin(), parts[n].heightmaps.end(), std::back_inserter( objects.heightmaps ) );
		parts[n] = Part();
	}
	if ( names.size() > 1 )
		Msg( "gmxbsp: %d region files read\n", (int)names.size() - 1 );
	return objects;
}

void GmxcResolveCurves( GmxcObjects &objects )
{
	try
	{
		objects.file = curvegeometry::ResolveFile( objects.curves, gmx::recipe::Junctions, false );
		std::set<std::string> unknown;
		for ( const curvegeometry::FileCurve &curve : objects.file )
		{
			for ( const auto &[key, value] : curve.settings.recipeValues )
			{
				if ( !gmx::recipe::HasSetting( key ) && unknown.insert( key ).second )
					Warning( "gmxbsp: no recipe has a setting called %s\n", key.c_str() );
			}
		}
	}
	catch ( const std::exception &e )
	{
		Error( "gmxbsp: %s\n", e.what() );
	}
	int made = 0;
	for ( size_t c = 0; c < objects.curves.size(); c++ )
	{
		hammermesh::Curve &curve = objects.curves[c];
		if ( !objects.file[c].bResolved )
			continue;
		// built only to see it comes out as an editor's did: what's made from it is made from its settings again
		if ( curve.hasBuilt )
		{
			const hammermesh::MeshData mesh = curvegeometry::Build( objects.file[c].resolved, objects.file[c].settings );
			std::string why;
			if ( !curvegeometry::MatchesBuilt( mesh, curve.built, &why ) )
				Error( "gmxbsp: curve %d comes out with %s, not as its editor made it\n", curve.id, why.c_str() );
		}
		curve.baked = {};
		made++;
	}
	if ( made )
		Msg( "gmxbsp: %d curves' geometry made from their settings\n", made );
	// what it was resolved from: other curves' data stays, as bevels and tapers point to it
	for ( hammermesh::Curve &curve : objects.curves )
		std::vector<std::pair<std::string, std::string>>().swap( curve.settings );
}

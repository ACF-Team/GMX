// gmxcordonvmf: cuts a box out of a Hammer map into a map of its own, to compile and look at a part of a big map
// quickly. The meshes and curves beside the map (.meshes) go in as they compile (modifiers applied, curves' geometry
// made), only their faces with their middles in the box. The world's brushes and the entities are kept, the spawn put
// over the box
#include "dvector.h"
#include "hammer/curvegeometry.h"
#include "hammer/hammermesh.h"
#include "recipe/sandbox.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
	using namespace hammermesh;

	struct Box
	{
		double mins[3], maxs[3];

		bool Has( const Double3 &p ) const
		{
			return p.x >= mins[0] && p.x <= maxs[0] && p.y >= mins[1] && p.y <= maxs[1] && p.z >= mins[2] && p.z <= maxs[2];
		}
	};

	bool ReadFile( const std::string &path, std::vector<std::uint8_t> &bytes )
	{
		std::ifstream file( path, std::ios::binary );
		if ( !file )
			return false;
		bytes.assign( std::istreambuf_iterator<char>( file ), std::istreambuf_iterator<char>() );
		return true;
	}

	// The faces with their middles in the box, and the vertices they use
	MeshData Cut( const MeshData &data, const Box &box )
	{
		MeshData out;
		out.materials = data.materials;
		out.defaultMapping = data.defaultMapping;
		std::unordered_map<std::uint32_t, std::uint32_t> vertices;
		for ( std::uint32_t f = 0; f < data.FaceCount(); f++ )
		{
			const std::uint32_t first = data.FaceStart( f ), count = data.FaceSize( f );
			Double3 middle{ 0, 0, 0 };
			for ( std::uint32_t c = first; c < first + count; c++ )
			{
				const Double3 &p = data.positions[data.cornerVerts[c]];
				middle.x += p.x / count, middle.y += p.y / count, middle.z += p.z / count;
			}
			if ( !box.Has( middle ) )
				continue;
			const std::uint32_t to = out.FaceCount();
			out.faceFirst.push_back( out.CornerCount() );
			out.faceSize.push_back( count );
			for ( std::uint32_t c = first; c < first + count; c++ )
			{
				const std::uint32_t v = data.cornerVerts[c];
				auto found = vertices.find( v );
				if ( found == vertices.end() )
				{
					found = vertices.emplace( v, out.VertexCount() ).first;
					out.positions.push_back( data.positions[v] );
					out.SetColour( found->second, data.Colour( v ) );
					out.SetBlend( found->second, data.Blend( v ) );
				}
				out.cornerVerts.push_back( found->second );
				out.cornerEdges.push_back( 0 );
				out.SetUv( out.CornerCount() - 1, data.Uv( c ) );
			}
			out.SetMaterial( to, data.Material( f ) );
			out.SetMapping( to, data.Mapping( f ) );
			out.SetLightmapScale( to, data.LightmapScale( f ) );
			out.SetSmoothing( to, data.Smoothing( f ) );
		}
		RebuildEdges( out );
		return out;
	}

	// The map's text without the world's meshes and curves, their geometry being in the .meshes file, and with the spawn
	// put at a point
	std::string Trimmed( const std::string &text, const std::string &spawn )
	{
		std::string out;
		out.reserve( 1 << 20 );
		int depth = 0, skipping = -1;
		bool inWorld = false, inSpawn = false;
		size_t at = 0;
		while ( at < text.size() )
		{
			size_t end = text.find( '\n', at );
			if ( end == std::string::npos )
				end = text.size();
			std::string line = text.substr( at, end - at + 1 );
			at = end + 1;
			std::string word = line;
			word.erase( 0, word.find_first_not_of( " \t" ) );
			word.erase( word.find_last_not_of( " \t\r\n" ) + 1 );
			if ( depth == 0 && word != "{" && word != "}" )
				inWorld = word == "world";
			if ( word == "{" )
			{
				depth++;
				if ( skipping < 0 )
					out += line;
				continue;
			}
			if ( word == "}" )
			{
				depth--;
				if ( skipping < 0 )
					out += line;
				if ( depth == skipping )
					skipping = -1;
				if ( depth == 0 )
					inSpawn = false;
				continue;
			}
			if ( skipping >= 0 )
				continue;
			if ( inWorld && depth == 1 && ( word == "mesh" || word == "curve" ) )
			{
				skipping = depth;
				continue;
			}
			if ( depth == 1 && word == "\"classname\" \"info_player_start\"" )
				inSpawn = true;
			if ( inSpawn && depth == 1 && word.rfind( "\"origin\"", 0 ) == 0 )
			{
				out += line.substr( 0, line.find( '"' ) ) + "\"origin\" \"" + spawn + "\"\n";
				continue;
			}
			out += line;
		}
		return out;
	}
}

int main( int argc, char **argv )
{
	if ( argc != 9 )
	{
		fprintf( stderr, "usage: gmxcordonvmf <in.vmf> <out.vmf> <min x> <min y> <min z> <max x> <max y> <max z>\n" );
		return 1;
	}
	const std::string in = argv[1], out = argv[2];
	Box box;
	for ( int i = 0; i < 3; i++ )
	{
		box.mins[i] = atof( argv[3 + i] );
		box.maxs[i] = atof( argv[6 + i] );
	}

	auto base = []( const std::string &path ) {
		const size_t dot = path.find_last_of( '.' );
		return dot == std::string::npos ? path : path.substr( 0, dot );
	};
	std::vector<std::uint8_t> bytes;
	std::vector<Mesh> meshes, cut;
	std::vector<Curve> curves;
	std::string error;
	if ( !ReadFile( base( in ) + ".meshes", bytes ) || !Read( bytes.data(), bytes.size(), meshes, curves, &error ) )
	{
		fprintf( stderr, "gmxcordonvmf: can't read %s.meshes %s\n", base( in ).c_str(), error.c_str() );
		return 1;
	}
	bytes = {};
	bool built = false;
	try
	{
		built = curvegeometry::BuildFile( curves, gmx::recipe::Junctions, &error );
	}
	catch ( const std::exception &e )
	{
		error = e.what();
	}
	if ( !built )
	{
		fprintf( stderr, "gmxcordonvmf: %s.meshes: %s\n", base( in ).c_str(), error.c_str() );
		return 1;
	}
	double top = box.mins[2];
	size_t faces = 0;
	for ( const Mesh &mesh : Compiled( meshes, curves ) )
	{
		Mesh piece;
		piece.id = mesh.id;
		piece.collision = mesh.collision;
		piece.data = Cut( mesh.data, box );
		if ( piece.data.Empty() )
			continue;
		if ( !mesh.collisionMesh.Empty() )
			piece.collisionMesh = Cut( mesh.collisionMesh, box );
		for ( std::uint32_t v = 0; v < piece.data.VertexCount(); v++ )
			top = std::max( top, piece.data.positions[v].z );
		faces += piece.data.FaceCount();
		cut.push_back( std::move( piece ) );
	}
	const std::vector<std::uint8_t> written = Write( cut );
	std::ofstream meshFile( base( out ) + ".meshes", std::ios::binary );
	meshFile.write( (const char *)written.data(), (std::streamsize)written.size() );

	std::vector<std::uint8_t> text;
	if ( !ReadFile( in, text ) )
	{
		fprintf( stderr, "gmxcordonvmf: can't read %s\n", in.c_str() );
		return 1;
	}
	char spawn[128];
	snprintf( spawn, sizeof( spawn ), "%.0f %.0f %.0f", ( box.mins[0] + box.maxs[0] ) * 0.5, ( box.mins[1] + box.maxs[1] ) * 0.5, top + 64.0 );
	std::ofstream vmf( out, std::ios::binary );
	vmf << Trimmed( std::string( text.begin(), text.end() ), spawn );
	printf( "gmxcordonvmf: %zu of %zu meshes, %zu faces, spawn at %s\n", cut.size(), meshes.size() + curves.size(), faces, spawn );
	return 0;
}

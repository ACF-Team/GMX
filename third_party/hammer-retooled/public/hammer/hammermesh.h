#pragma once

// Hammer's mesh objects as the .meshes file beside a VMF holds them. The VMF has each mesh's object (its "mesh" chunk,
// with its id), this file has the geometry, by the same id.
// Little endian. A file is a FileHeader, then chunks: a 4 character tag, a u32 length, that many bytes. Readers skip
// tags they don't know, so new data goes in new tags.
// Header only and C++17, for the compilers as well as Hammer

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace hammermesh
{
	constexpr std::uint32_t Tag( char a, char b, char c, char d )
	{
		return std::uint32_t( std::uint8_t( a ) ) | ( std::uint32_t( std::uint8_t( b ) ) << 8 ) | ( std::uint32_t( std::uint8_t( c ) ) << 16 ) |
			( std::uint32_t( std::uint8_t( d ) ) << 24 );
	}

	/// "HMSH"
	constexpr std::uint32_t FileMagic = Tag( 'H', 'M', 'S', 'H' );
	constexpr std::uint32_t FileVersion = 1;

	// The file's chunks: a MESH each. A MESH holds a MeshHeader, then its own chunks: MATS, VERT, FACE, CORN, and a
	// COLL with the same four for its collision mesh
	constexpr std::uint32_t MeshTag = Tag( 'M', 'E', 'S', 'H' );
	/// Its materials' names, each a u32 length then the characters
	constexpr std::uint32_t MaterialsTag = Tag( 'M', 'A', 'T', 'S' );
	constexpr std::uint32_t VerticesTag = Tag( 'V', 'E', 'R', 'T' );
	constexpr std::uint32_t FacesTag = Tag( 'F', 'A', 'C', 'E' );
	constexpr std::uint32_t CornersTag = Tag( 'C', 'O', 'R', 'N' );
	constexpr std::uint32_t CollisionTag = Tag( 'C', 'O', 'L', 'L' );

	struct FileHeader
	{
		std::uint32_t magic;
		std::uint32_t version;
	};
	static_assert( sizeof( FileHeader ) == 8 );

	enum Collision : std::uint32_t
	{
		/// Collides as its own triangles
		CollisionFull = 0,
		/// Collides as its collision mesh
		CollisionSimplified = 1,
		CollisionNone = 2,
	};

	struct MeshHeader
	{
		/// The VMF object's id
		std::int32_t id;
		/// Collision
		std::uint32_t collision;
	};
	static_assert( sizeof( MeshHeader ) == 8 );

	struct Vertex
	{
		/// In the world
		double position[3];
		/// RGBA: the Colour attribute and, in a, the Alpha one
		std::uint8_t colour[4];
		/// The weights of a four-way blend material's second, third and fourth textures
		std::uint8_t blend[3];
		std::uint8_t reserved;
	};
	static_assert( sizeof( Vertex ) == 32 );

	enum Mapping : std::uint32_t
	{
		/// As a brush face: its texels are a point's dot with each axis, divided by the scale, plus the shift
		BrushMapping = 0,
		/// Its corners' uv, in texels
		UvMapping = 1,
	};

	/// A polygon, convex or not, its corners wound clockwise seen from its front as brush faces are
	struct Face
	{
		std::uint32_t cornerFirst;
		std::uint32_t cornerCount;
		/// In the materials
		std::uint32_t material;
		/// Mapping
		std::uint32_t mapping;
		/// x, y, z and shift, as a brush face's uaxis and vaxis
		float uAxis[4];
		float vAxis[4];
		/// World units per texel along each axis
		float scale[2];
		/// Degrees, as the Face Edit Sheet shows it
		float rotation;
		/// World units between luxels
		std::int32_t lightmapScale;
		/// Smoothing groups, a bit each, as brush faces have them
		std::uint32_t smoothing;
		std::uint32_t reserved;
	};
	static_assert( sizeof( Face ) == 72 );

	struct Corner
	{
		/// In the vertices
		std::uint32_t vertex;
		/// UvMapping's, in texels
		float uv[2];
	};
	static_assert( sizeof( Corner ) == 12 );

	struct MeshData
	{
		std::vector<std::string> materials;
		std::vector<Vertex> vertices;
		std::vector<Face> faces;
		std::vector<Corner> corners;

		bool Empty() const { return faces.empty(); }
	};

	struct Mesh
	{
		std::int32_t id = 0;
		std::uint32_t collision = CollisionFull;
		MeshData data;
		/// Empty without one
		MeshData collisionMesh;
	};

	namespace detail
	{
		inline void Put( std::vector<std::uint8_t> &out, const void *data, std::size_t size )
		{
			if ( size )
				out.insert( out.end(), static_cast<const std::uint8_t *>( data ), static_cast<const std::uint8_t *>( data ) + size );
		}

		template <class T>
		void PutValue( std::vector<std::uint8_t> &out, const T &value )
		{
			Put( out, &value, sizeof( T ) );
		}

		/// Starts a chunk, returning where its length goes
		inline std::size_t BeginChunk( std::vector<std::uint8_t> &out, std::uint32_t tag )
		{
			PutValue( out, tag );
			PutValue( out, std::uint32_t( 0 ) );
			return out.size();
		}

		inline void EndChunk( std::vector<std::uint8_t> &out, std::size_t start )
		{
			auto length = std::uint32_t( out.size() - start );
			std::memcpy( out.data() + start - 4, &length, 4 );
		}

		template <class T>
		void PutRecords( std::vector<std::uint8_t> &out, std::uint32_t tag, const std::vector<T> &records )
		{
			auto start = BeginChunk( out, tag );
			Put( out, records.data(), records.size() * sizeof( T ) );
			EndChunk( out, start );
		}

		inline void PutData( std::vector<std::uint8_t> &out, const MeshData &data )
		{
			auto start = BeginChunk( out, MaterialsTag );
			for ( const auto &name : data.materials )
			{
				PutValue( out, std::uint32_t( name.size() ) );
				Put( out, name.data(), name.size() );
			}
			EndChunk( out, start );
			PutRecords( out, VerticesTag, data.vertices );
			PutRecords( out, FacesTag, data.faces );
			PutRecords( out, CornersTag, data.corners );
		}

		struct Reader
		{
			const std::uint8_t *at;
			const std::uint8_t *end;

			bool Has( std::size_t size ) const { return std::size_t( end - at ) >= size; }

			template <class T>
			bool Get( T &value )
			{
				if ( !Has( sizeof( T ) ) )
					return false;
				std::memcpy( &value, at, sizeof( T ) );
				at += sizeof( T );
				return true;
			}

			/// The next chunk's tag and contents
			bool Chunk( std::uint32_t &tag, Reader &contents )
			{
				std::uint32_t length = 0;
				if ( !Get( tag ) || !Get( length ) || !Has( length ) )
					return false;
				contents = { at, at + length };
				at += length;
				return true;
			}
		};

		template <class T>
		bool GetRecords( Reader contents, std::vector<T> &records )
		{
			std::size_t size = std::size_t( contents.end - contents.at );
			if ( size % sizeof( T ) )
				return false;
			records.resize( size / sizeof( T ) );
			if ( size )
				std::memcpy( records.data(), contents.at, size );
			return true;
		}

		/// Indices in range, so users needn't check
		inline bool Valid( const MeshData &data )
		{
			for ( const auto &face : data.faces )
			{
				if ( face.cornerCount < 3 || std::uint64_t( face.cornerFirst ) + face.cornerCount > data.corners.size() ||
					( !data.materials.empty() && face.material >= data.materials.size() ) || ( data.materials.empty() && face.material ) )
					return false;
			}
			for ( const auto &corner : data.corners )
			{
				if ( corner.vertex >= data.vertices.size() )
					return false;
			}
			return true;
		}

		inline bool GetData( Reader reader, MeshData &data )
		{
			std::uint32_t tag = 0;
			Reader contents{};
			while ( reader.at < reader.end )
			{
				if ( !reader.Chunk( tag, contents ) )
					return false;
				if ( tag == MaterialsTag )
				{
					while ( contents.at < contents.end )
					{
						std::uint32_t length = 0;
						if ( !contents.Get( length ) || !contents.Has( length ) )
							return false;
						data.materials.emplace_back( reinterpret_cast<const char *>( contents.at ), length );
						contents.at += length;
					}
				}
				else if ( ( tag == VerticesTag && !GetRecords( contents, data.vertices ) ) || ( tag == FacesTag && !GetRecords( contents, data.faces ) ) ||
					( tag == CornersTag && !GetRecords( contents, data.corners ) ) )
				{
					return false;
				}
			}
			return Valid( data );
		}
	}

	inline std::vector<std::uint8_t> Write( const std::vector<Mesh> &meshes )
	{
		std::vector<std::uint8_t> out;
		detail::PutValue( out, FileHeader{ FileMagic, FileVersion } );
		for ( const auto &mesh : meshes )
		{
			auto start = detail::BeginChunk( out, MeshTag );
			detail::PutValue( out, MeshHeader{ mesh.id, mesh.collision } );
			detail::PutData( out, mesh.data );
			if ( !mesh.collisionMesh.Empty() )
			{
				auto collision = detail::BeginChunk( out, CollisionTag );
				detail::PutData( out, mesh.collisionMesh );
				detail::EndChunk( out, collision );
			}
			detail::EndChunk( out, start );
		}
		return out;
	}

	/// False and why when it's malformed
	inline bool Read( const std::uint8_t *data, std::size_t size, std::vector<Mesh> &meshes, std::string *error = nullptr )
	{
		auto fail = [&]( const char *why ) {
			if ( error )
				*error = why;
			return false;
		};
		detail::Reader reader{ data, data + size };
		FileHeader header{};
		if ( !reader.Get( header ) || header.magic != FileMagic )
			return fail( "it isn't a meshes file" );
		if ( header.version != FileVersion )
			return fail( "its version isn't one this reads" );
		std::uint32_t tag = 0;
		detail::Reader contents{};
		while ( reader.at < reader.end )
		{
			if ( !reader.Chunk( tag, contents ) )
				return fail( "a chunk runs past the end" );
			if ( tag != MeshTag )
				continue;
			Mesh mesh;
			MeshHeader meshHeader{};
			if ( !contents.Get( meshHeader ) )
				return fail( "a mesh is cut short" );
			mesh.id = meshHeader.id;
			mesh.collision = meshHeader.collision;
			// GetData skips COLL, which holds the collision mesh's own chunks
			if ( !detail::GetData( contents, mesh.data ) )
				return fail( "a mesh is malformed" );
			std::uint32_t innerTag = 0;
			detail::Reader inner{};
			while ( contents.at < contents.end && contents.Chunk( innerTag, inner ) )
			{
				if ( innerTag == CollisionTag && !detail::GetData( inner, mesh.collisionMesh ) )
					return fail( "a collision mesh is malformed" );
			}
			meshes.push_back( std::move( mesh ) );
		}
		return true;
	}

	/// A face's triangles as indices into the corners, clockwise seen from the front. Faces that aren't convex are cut
	/// by ear clipping in the plane they face most, so every reader cuts them the same way
	inline void Triangulate( const MeshData &data, std::uint32_t nFace, std::vector<std::uint32_t> &corners )
	{
		corners.clear();
		const Face &face = data.faces[nFace];
		const std::uint32_t nCount = face.cornerCount;
		auto position = [&]( std::uint32_t k ) { return data.vertices[data.corners[face.cornerFirst + k].vertex].position; };
		if ( nCount < 3 )
			return;
		if ( nCount == 3 )
		{
			for ( std::uint32_t k = 0; k < 3; k++ )
				corners.push_back( face.cornerFirst + k );
			return;
		}
		double normal[3] = { 0.0, 0.0, 0.0 };
		for ( std::uint32_t k = 0; k < nCount; k++ )
		{
			const double *a = position( k ), *b = position( ( k + 1 ) % nCount );
			normal[0] += ( a[1] - b[1] ) * ( a[2] + b[2] );
			normal[1] += ( a[2] - b[2] ) * ( a[0] + b[0] );
			normal[2] += ( a[0] - b[0] ) * ( a[1] + b[1] );
		}
		auto absolute = []( double v ) { return v < 0.0 ? -v : v; };
		int nAxis = absolute( normal[0] ) > absolute( normal[1] ) ? ( absolute( normal[0] ) > absolute( normal[2] ) ? 0 : 2 )
																	: ( absolute( normal[1] ) > absolute( normal[2] ) ? 1 : 2 );
		const int nU = ( nAxis + 1 ) % 3, nV = ( nAxis + 2 ) % 3;
		const double flSign = normal[nAxis] >= 0.0 ? 1.0 : -1.0;
		auto cross = [&]( std::uint32_t a, std::uint32_t b, std::uint32_t c ) {
			const double *pa = position( a ), *pb = position( b ), *pc = position( c );
			return ( ( pb[nU] - pa[nU] ) * ( pc[nV] - pa[nV] ) - ( pb[nV] - pa[nV] ) * ( pc[nU] - pa[nU] ) ) * flSign;
		};
		std::vector<std::uint32_t> left;
		for ( std::uint32_t k = 0; k < nCount; k++ )
			left.push_back( k );
		std::uint32_t nGuard = 0;
		while ( left.size() > 3 && nGuard++ < nCount * nCount )
		{
			bool bClipped = false;
			for ( std::size_t i = 0; i < left.size() && !bClipped; i++ )
			{
				std::uint32_t a = left[( i + left.size() - 1 ) % left.size()], b = left[i], c = left[( i + 1 ) % left.size()];
				if ( cross( a, b, c ) <= 0.0 )
					continue;
				bool bEar = true;
				for ( std::size_t j = 0; j < left.size() && bEar; j++ )
				{
					std::uint32_t p = left[j];
					if ( p != a && p != b && p != c && cross( a, b, p ) >= 0.0 && cross( b, c, p ) >= 0.0 && cross( c, a, p ) >= 0.0 )
						bEar = false;
				}
				if ( !bEar )
					continue;
				corners.push_back( face.cornerFirst + a );
				corners.push_back( face.cornerFirst + b );
				corners.push_back( face.cornerFirst + c );
				left.erase( left.begin() + (std::ptrdiff_t)i );
				bClipped = true;
			}
			// degenerate: a fan over what's left
			if ( !bClipped )
				break;
		}
		for ( std::size_t i = 1; i + 1 < left.size(); i++ )
		{
			corners.push_back( face.cornerFirst + left[0] );
			corners.push_back( face.cornerFirst + left[i] );
			corners.push_back( face.cornerFirst + left[i + 1] );
		}
	}

	/// A brush-mapped face's texture coordinates at a point, in texels
	inline void BrushTexel( const Face &face, const double position[3], double &u, double &v )
	{
		u = ( position[0] * face.uAxis[0] + position[1] * face.uAxis[1] + position[2] * face.uAxis[2] ) / ( face.scale[0] ? face.scale[0] : 1.0f ) +
			face.uAxis[3];
		v = ( position[0] * face.vAxis[0] + position[1] * face.vAxis[1] + position[2] * face.vAxis[2] ) / ( face.scale[1] ? face.scale[1] : 1.0f ) +
			face.vAxis[3];
	}
}

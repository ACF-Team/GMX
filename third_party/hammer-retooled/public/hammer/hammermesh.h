#pragma once

// Hammer's mesh, curve and heightmap objects as the .meshes file beside a VMF holds them. The VMF has each object (its
// "mesh", "curve" or "heightmap" chunk, with its id) and its settings, this file has the geometry, by the same id.
// Little endian. A file is a FileHeader, then chunks: a 4 character tag, a u32 length, that many bytes. Readers skip
// tags they don't know, so new data goes in new tags.
// Meshes are laid out as Blender's: separate arrays for positions, edges, faces and corners, and each attribute its own
// array, there only when it's used. Copies share the arrays' pages until one of them writes.
// Header only and C++17, for the compilers as well as Hammer. Needs zstd

#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <string>
#include <thread>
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

	// The file's chunks: a MESH each. A MESH holds a MeshHeader, then its own chunks: MATS, SIZE, DMAP and an ATTR each
	// array, a COLL with the same for its collision mesh, and an INST when it places a model
	constexpr std::uint32_t MeshTag = Tag( 'M', 'E', 'S', 'H' );
	/// Its materials' names, each a u32 length then the characters
	constexpr std::uint32_t MaterialsTag = Tag( 'M', 'A', 'T', 'S' );
	/// How many vertices, edges, faces and corners, a u32 each
	constexpr std::uint32_t SizesTag = Tag( 'S', 'I', 'Z', 'E' );
	/// The FaceMapping of faces without their own
	constexpr std::uint32_t DefaultMappingTag = Tag( 'D', 'M', 'A', 'P' );
	/// One array: an AttributeHeader, its name, then its values packed with zstd
	constexpr std::uint32_t AttributeTag = Tag( 'A', 'T', 'T', 'R' );
	constexpr std::uint32_t CollisionTag = Tag( 'C', 'O', 'L', 'L' );
	/// An InstancingHeader, the model's name, then a MeshInstance each place: MeshInstancing
	constexpr std::uint32_t InstancingTag = Tag( 'I', 'N', 'S', 'T' );
	/// A BuildingsHeader, its styles' names, each a u32 length then the characters, then a BuildingFace each face, packed
	/// with zstd: MeshBuildings
	constexpr std::uint32_t BuildingsTag = Tag( 'B', 'L', 'D', 'G' );
	/// A FoliageHeader, its kinds' names as BuildingsTag's, then its FoliagePoints packed with zstd: MeshFoliage
	constexpr std::uint32_t FoliageTag = Tag( 'F', 'O', 'L', 'I' );
	/// What a mesh or curve compiles to, its modifiers applied and a curve's geometry made: a mesh's chunks of its own. A
	/// mesh without one compiles as it is
	constexpr std::uint32_t BakedTag = Tag( 'B', 'A', 'K', 'D' );

	// Older files' meshes: records of vertices, faces and corners (MeshRecords), read and converted
	constexpr std::uint32_t VerticesTag = Tag( 'V', 'E', 'R', 'T' );
	constexpr std::uint32_t FacesTag = Tag( 'F', 'A', 'C', 'E' );
	constexpr std::uint32_t CornersTag = Tag( 'C', 'O', 'R', 'N' );
	/// Vertex groups: a u32 count, then each one's name (a u32 length then the characters) and a float weight a vertex
	constexpr std::uint32_t VertexGroupsTag = Tag( 'V', 'G', 'R', 'P' );

	// A CURV each curve object: a CurveHeader, then its own chunks: MATS, SPLN, CPNT, SETT, BILT, BAKD, LITE and VISG. One
	// the compilers make the geometry of themselves, from its settings (hammer/curvegeometry.h), has no BAKD
	constexpr std::uint32_t CurveTag = Tag( 'C', 'U', 'R', 'V' );
	constexpr std::uint32_t SplinesTag = Tag( 'S', 'P', 'L', 'N' );
	constexpr std::uint32_t PointsTag = Tag( 'C', 'P', 'N', 'T' );
	/// A u32 CurveLighting. Without one, CurveLightingAuto
	constexpr std::uint32_t LightingTag = Tag( 'L', 'I', 'T', 'E' );
	/// Its settings as the VMF has them: each key then its value, a u32 length then the characters each
	constexpr std::uint32_t SettingsTag = Tag( 'S', 'E', 'T', 'T' );
	/// A CurveBuilt
	constexpr std::uint32_t BuiltTag = Tag( 'B', 'I', 'L', 'T' );
	/// The ids of the visgroups it's in, an i32 each
	constexpr std::uint32_t VisGroupsTag = Tag( 'V', 'I', 'S', 'G' );

	// A HGHT each heightmap object: a HeightmapHeader, then its own chunks: GRID, a LAYR each layer that holds heights,
	// BAKD, all its layers put together, for the compilers, and CUTS or a CUTL each layer that cuts. LAYR and BAKD hold
	// TILEs
	constexpr std::uint32_t HeightmapTag = Tag( 'H', 'G', 'H', 'T' );
	/// A HeightGrid
	constexpr std::uint32_t GridTag = Tag( 'G', 'R', 'I', 'D' );
	/// The layer's id, a u32, then its TILEs, or SAME
	constexpr std::uint32_t LayerTag = Tag( 'L', 'A', 'Y', 'R' );
	/// A TileHeader, then the tile's values as its format says, packed with zstd
	constexpr std::uint32_t TileTag = Tag( 'T', 'I', 'L', 'E' );
	/// Empty: the layer's heights are BAKD's, stored once
	constexpr std::uint32_t SameAsBakedTag = Tag( 'S', 'A', 'M', 'E' );
	/// A u32 triangle count, then three Double3 each: Heightmap::cuts
	constexpr std::uint32_t CutsTag = Tag( 'C', 'U', 'T', 'S' );
	/// A CutLayerHeader, then its visgroups' ids, an i32 each: a HeightCutLayer
	constexpr std::uint32_t CutLayerTag = Tag( 'C', 'U', 'T', 'L' );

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

	enum Mapping : std::uint32_t
	{
		/// As a brush face: its texels are a point's dot with each axis, divided by the scale, plus the shift
		BrushMapping = 0,
		/// Its corners' uv, in texels
		UvMapping = 1,
	};

	namespace detail
	{
		/// A page of an Array: one allocation holding how many arrays share it, its size, its room and its elements
		template <class T>
		class Page
		{
			static_assert( std::is_trivially_copyable<T>::value, "pages copy their elements as bytes" );

		public:
			Page() = default;
			Page( const Page &other ) : m_p( other.m_p ) { AddRef(); }
			Page( Page &&other ) noexcept : m_p( other.m_p ) { other.m_p = nullptr; }
			Page &operator=( const Page &other )
			{
				Page copy( other );
				std::swap( m_p, copy.m_p );
				return *this;
			}
			Page &operator=( Page &&other ) noexcept
			{
				std::swap( m_p, other.m_p );
				return *this;
			}
			~Page() { Release(); }

			static Page Make( std::size_t nCapacity )
			{
				Page page;
				page.m_p = static_cast<Header *>( std::malloc( Offset + ( std::max )( nCapacity, std::size_t( 1 ) ) * sizeof( T ) ) );
				if ( !page.m_p )
					throw std::bad_alloc();
				new ( page.m_p ) Header{ { 1 }, 0, static_cast<std::uint32_t>( ( std::max )( nCapacity, std::size_t( 1 ) ) ) };
				return page;
			}
			/// Its elements copied into one of its own
			Page Copy( std::size_t nCapacity ) const
			{
				Page page = Make( ( std::max )( nCapacity, size() ) );
				page.m_p->nSize = m_p->nSize;
				if ( size() )
					std::memcpy( page.data(), data(), size() * sizeof( T ) );
				return page;
			}

			std::size_t size() const { return m_p ? m_p->nSize : 0; }
			std::size_t capacity() const { return m_p ? m_p->nCapacity : 0; }
			bool Shared() const { return m_p && m_p->nRefs.load( std::memory_order_acquire ) > 1; }
			const T *data() const { return reinterpret_cast<const T *>( reinterpret_cast<const char *>( m_p ) + Offset ); }
			T *data() { return reinterpret_cast<T *>( reinterpret_cast<char *>( m_p ) + Offset ); }
			bool operator==( const Page &other ) const { return m_p == other.m_p; }
			bool operator!=( const Page &other ) const { return m_p != other.m_p; }

			/// Only on a page no other array shares
			void Resize( std::size_t nSize, const T &fill, std::size_t nMax )
			{
				if ( nSize > capacity() )
				{
					const std::size_t nCapacity = ( std::min )( ( std::max )( nSize, capacity() * 2 ), nMax );
					Header *p = static_cast<Header *>( std::realloc( m_p, Offset + nCapacity * sizeof( T ) ) );
					if ( !p )
						throw std::bad_alloc();
					m_p = p;
					m_p->nCapacity = static_cast<std::uint32_t>( nCapacity );
				}
				for ( std::size_t i = m_p->nSize; i < nSize; i++ )
					data()[i] = fill;
				m_p->nSize = static_cast<std::uint32_t>( nSize );
			}

		private:
			struct Header
			{
				std::atomic<std::uint32_t> nRefs;
				std::uint32_t nSize, nCapacity;
			};
			// the elements start here, aligned for any of them
			static constexpr std::size_t Offset = 16;

			void AddRef()
			{
				if ( m_p )
					m_p->nRefs.fetch_add( 1, std::memory_order_relaxed );
			}
			void Release()
			{
				if ( m_p && m_p->nRefs.fetch_sub( 1, std::memory_order_acq_rel ) == 1 )
				{
					m_p->~Header();
					std::free( m_p );
				}
				m_p = nullptr;
			}

			Header *m_p = nullptr;
		};
	}

	/// An array split into pages. Copies share pages until one of them writes to one, so a copy costs what's changed
	/// in it after
	template <class T>
	class Array
	{
	public:
		static constexpr std::size_t PageBits = 14;
		static constexpr std::size_t PageSize = std::size_t( 1 ) << PageBits;

		Array() = default;
		Array( const Array &other ) : m_First( other.m_First )
		{
			if ( other.m_pRest )
				m_pRest = std::make_unique<std::vector<detail::Page<T>>>( *other.m_pRest );
		}
		Array( Array &&other ) noexcept = default;
		Array &operator=( const Array &other )
		{
			if ( this != &other )
			{
				m_First = other.m_First;
				m_pRest = other.m_pRest ? std::make_unique<std::vector<detail::Page<T>>>( *other.m_pRest ) : nullptr;
			}
			return *this;
		}
		Array &operator=( Array &&other ) noexcept = default;

		// every page but the last is full
		std::size_t size() const { return m_pRest ? m_pRest->size() * PageSize + m_pRest->back().size() : m_First.size(); }
		bool empty() const { return m_First.size() == 0; }
		const T &operator[]( std::size_t i ) const { return PageAt( i >> PageBits ).data()[i & ( PageSize - 1 )]; }
		/// To change one: its page made this array's own first
		T &Write( std::size_t i ) { return Own( i >> PageBits ).data()[i & ( PageSize - 1 )]; }
		void Set( std::size_t i, const T &value ) { Write( i ) = value; }

		void push_back( const T &value )
		{
			const std::size_t nSize = size();
			if ( ( nSize & ( PageSize - 1 ) ) == 0 )
				AddPage( nSize, 4 );
			detail::Page<T> &page = Own( nSize >> PageBits );
			page.Resize( page.size() + 1, value, PageSize );
		}
		void resize( std::size_t nSize, const T &fill = T() )
		{
			std::size_t nHave = size();
			if ( nSize <= nHave )
			{
				const std::size_t nPages = ( nSize + PageSize - 1 ) >> PageBits;
				if ( nPages <= 1 )
					m_pRest.reset();
				else
					m_pRest->resize( nPages - 1 );
				if ( nPages == 0 )
					m_First = detail::Page<T>();
				else if ( nSize & ( PageSize - 1 ) )
					Own( nPages - 1 ).Resize( nSize & ( PageSize - 1 ), fill, PageSize );
				return;
			}
			while ( nHave < nSize )
			{
				const std::size_t nInPage = nHave & ( PageSize - 1 );
				const std::size_t nAdd = ( std::min )( PageSize - nInPage, nSize - nHave );
				if ( nInPage == 0 )
					AddPage( nHave, nAdd );
				Own( nHave >> PageBits ).Resize( nInPage + nAdd, fill, PageSize );
				nHave += nAdd;
			}
		}
		void clear()
		{
			m_First = detail::Page<T>();
			m_pRest.reset();
		}
		void assign( const T *values, std::size_t nCount )
		{
			clear();
			for ( std::size_t i = 0; i < nCount; i += PageSize )
			{
				const std::size_t n = ( std::min )( nCount - i, PageSize );
				AddPage( i, n );
				detail::Page<T> &page = PageAt( i >> PageBits );
				page.Resize( n, T(), PageSize );
				std::memcpy( page.data(), values + i, n * sizeof( T ) );
			}
		}
		void assign( const std::vector<T> &values ) { assign( values.data(), values.size() ); }
		std::vector<T> ToVector() const
		{
			std::vector<T> out;
			out.reserve( size() );
			for ( std::size_t p = 0; p < PageCount(); p++ )
				out.insert( out.end(), PageAt( p ).data(), PageAt( p ).data() + PageAt( p ).size() );
			return out;
		}

		std::size_t PageCount() const { return m_pRest ? m_pRest->size() + 1 : m_First.size() ? 1 : 0; }
		/// A page's values and how many
		const T *Page( std::size_t nPage, std::size_t &nCount ) const
		{
			nCount = PageAt( nPage ).size();
			return PageAt( nPage ).data();
		}
		/// Whether both hold the same memory for a page
		bool SharesPage( const Array &other, std::size_t nPage ) const
		{
			return nPage < PageCount() && nPage < other.PageCount() && PageAt( nPage ) == other.PageAt( nPage );
		}
		bool operator==( const Array &other ) const
		{
			if ( size() != other.size() )
				return false;
			for ( std::size_t p = 0; p < PageCount(); p++ )
			{
				if ( PageAt( p ) != other.PageAt( p ) && std::memcmp( PageAt( p ).data(), other.PageAt( p ).data(), PageAt( p ).size() * sizeof( T ) ) )
					return false;
			}
			return true;
		}
		bool operator!=( const Array &other ) const { return !( *this == other ); }

	private:
		const detail::Page<T> &PageAt( std::size_t nPage ) const { return nPage ? ( *m_pRest )[nPage - 1] : m_First; }
		detail::Page<T> &PageAt( std::size_t nPage ) { return nPage ? ( *m_pRest )[nPage - 1] : m_First; }

		// a new last page with room for some, after nSize elements
		void AddPage( std::size_t nSize, std::size_t nRoom )
		{
			detail::Page<T> page = detail::Page<T>::Make( ( std::min )( nRoom, PageSize ) );
			if ( nSize == 0 )
				m_First = std::move( page );
			else
			{
				if ( !m_pRest )
					m_pRest = std::make_unique<std::vector<detail::Page<T>>>();
				m_pRest->push_back( std::move( page ) );
			}
		}

		detail::Page<T> &Own( std::size_t nPage )
		{
			detail::Page<T> &page = PageAt( nPage );
			if ( page.Shared() )
				page = page.Copy( page.size() );
			return page;
		}

		// the first page, and any after it
		detail::Page<T> m_First;
		std::unique_ptr<std::vector<detail::Page<T>>> m_pRest;
	};

	struct Double3
	{
		double x, y, z;
	};
	struct Float2
	{
		float u, v;
	};
	struct Byte4
	{
		std::uint8_t v[4];
	};
	/// An edge's two vertices, the lower first
	struct EdgeVerts
	{
		std::uint32_t a, b;
	};

	/// How a face's texture is placed
	struct FaceMapping
	{
		/// Mapping
		std::uint32_t mapping;
		/// x, y, z and shift, as a brush face's uaxis and vaxis
		float uAxis[4];
		float vAxis[4];
		/// World units per texel along each axis
		float scale[2];
		/// Degrees, as the Face Edit Sheet shows it
		float rotation;
	};
	static_assert( sizeof( FaceMapping ) == 48 );

	inline bool operator==( const FaceMapping &a, const FaceMapping &b ) { return std::memcmp( &a, &b, sizeof( a ) ) == 0; }

	constexpr Byte4 DefaultColour = { { 255, 255, 255, 255 } };
	constexpr std::int32_t DefaultLightmapScale = 16;

	/// Blender's vertex groups: a name and a weight from 0 to 1 for each vertex. No weights is 0 for all of them
	struct VertexGroup
	{
		std::string name;
		Array<float> weights;
	};

	/// A mesh: polygons of any shape over shared vertices, as Blender's Mesh. Each face's corners are wound clockwise
	/// seen from its front, as brush faces are. Attribute arrays are empty when they aren't used, and their getters
	/// give the default then
	struct MeshData
	{
		std::vector<std::string> materials;

		/// In the world
		Array<Double3> positions;
		Array<EdgeVerts> edges;
		/// Each face's first corner and how many it has. While an edit runs, corners no face uses can sit between faces
		Array<std::uint32_t> faceFirst;
		Array<std::uint32_t> faceSize;
		/// Each corner's vertex
		Array<std::uint32_t> cornerVerts;
		/// The edge from each corner's vertex to the next corner's
		Array<std::uint32_t> cornerEdges;

		/// RGBA: the Colour attribute and, in a, the Alpha one. White
		Array<Byte4> colours;
		/// The weights of a four-way blend material's second, third and fourth textures. 0
		Array<Byte4> blends;
		/// Hidden in Edit Mode
		Array<std::uint8_t> hiddenVertices;
		/// In the materials. 0
		Array<std::uint32_t> faceMaterials;
		/// defaultMapping
		Array<FaceMapping> faceMappings;
		/// World units between luxels. DefaultLightmapScale
		Array<std::int32_t> lightmapScales;
		/// Smoothing groups, a bit each, as brush faces have them. 0
		Array<std::uint32_t> smoothingGroups;
		Array<std::uint8_t> hiddenFaces;
		/// UvMapping's, in texels. 0
		Array<Float2> uvs;
		std::vector<VertexGroup> groups;
		FaceMapping defaultMapping{ UvMapping, { 1, 0, 0, 0 }, { 0, -1, 0, 0 }, { 1, 1 }, 0 };
		/// An editor's lookups made from the faces, shared by copies. Whatever changes the faces drops it
		mutable std::shared_ptr<const void> lookups;
		/// An editor's tree of the faces, shared by copies and checked against the data before it's used
		mutable std::shared_ptr<const void> tree;

		std::uint32_t VertexCount() const { return std::uint32_t( positions.size() ); }
		std::uint32_t EdgeCount() const { return std::uint32_t( edges.size() ); }
		std::uint32_t FaceCount() const { return std::uint32_t( faceFirst.size() ); }
		std::uint32_t CornerCount() const { return std::uint32_t( cornerVerts.size() ); }
		bool Empty() const { return FaceCount() == 0; }

		std::uint32_t FaceStart( std::uint32_t f ) const { return faceFirst[f]; }
		std::uint32_t FaceSize( std::uint32_t f ) const { return faceSize[f]; }

		Byte4 Colour( std::uint32_t v ) const { return colours.empty() ? DefaultColour : colours[v]; }
		Byte4 Blend( std::uint32_t v ) const { return blends.empty() ? Byte4{} : blends[v]; }
		bool VertexHidden( std::uint32_t v ) const { return !hiddenVertices.empty() && hiddenVertices[v]; }
		std::uint32_t Material( std::uint32_t f ) const { return faceMaterials.empty() ? 0 : faceMaterials[f]; }
		const FaceMapping &Mapping( std::uint32_t f ) const { return faceMappings.empty() ? defaultMapping : faceMappings[f]; }
		std::int32_t LightmapScale( std::uint32_t f ) const { return lightmapScales.empty() ? DefaultLightmapScale : lightmapScales[f]; }
		std::uint32_t Smoothing( std::uint32_t f ) const { return smoothingGroups.empty() ? 0 : smoothingGroups[f]; }
		bool FaceHidden( std::uint32_t f ) const { return !hiddenFaces.empty() && hiddenFaces[f]; }
		Float2 Uv( std::uint32_t c ) const { return uvs.empty() ? Float2{} : uvs[c]; }
		float Weight( const VertexGroup &group, std::uint32_t v ) const { return group.weights.empty() ? 0.0f : group.weights[v]; }

		// Setting one makes its array when it's needed
		void SetColour( std::uint32_t v, const Byte4 &value ) { Put( colours, VertexCount(), v, value, DefaultColour ); }
		void SetBlend( std::uint32_t v, const Byte4 &value ) { Put( blends, VertexCount(), v, value, Byte4{} ); }
		void SetVertexHidden( std::uint32_t v, bool bHidden ) { Put( hiddenVertices, VertexCount(), v, std::uint8_t( bHidden ), std::uint8_t( 0 ) ); }
		void SetMaterial( std::uint32_t f, std::uint32_t value ) { Put( faceMaterials, FaceCount(), f, value, 0u ); }
		void SetMapping( std::uint32_t f, const FaceMapping &value ) { Put( faceMappings, FaceCount(), f, value, defaultMapping ); }
		void SetLightmapScale( std::uint32_t f, std::int32_t value ) { Put( lightmapScales, FaceCount(), f, value, DefaultLightmapScale ); }
		void SetSmoothing( std::uint32_t f, std::uint32_t value ) { Put( smoothingGroups, FaceCount(), f, value, 0u ); }
		void SetFaceHidden( std::uint32_t f, bool bHidden ) { Put( hiddenFaces, FaceCount(), f, std::uint8_t( bHidden ), std::uint8_t( 0 ) ); }
		void SetUv( std::uint32_t c, const Float2 &value ) { Put( uvs, CornerCount(), c, value, Float2{} ); }
		void SetWeight( VertexGroup &group, std::uint32_t v, float flWeight ) { Put( group.weights, VertexCount(), v, flWeight, 0.0f ); }

		template <class T>
		static void Put( Array<T> &array, std::size_t nCount, std::size_t i, const T &value, const T &fallback )
		{
			if ( array.empty() && std::memcmp( &value, &fallback, sizeof( T ) ) == 0 )
				return;
			// also when elements were added since it was made
			if ( array.size() < nCount )
				array.resize( nCount, fallback );
			array.Set( i, value );
		}

		/// What it holds, in bytes, pages shared with copies included
		std::size_t Bytes() const
		{
			std::size_t n = positions.size() * sizeof( Double3 ) + edges.size() * sizeof( EdgeVerts ) +
				( faceFirst.size() + faceSize.size() + cornerVerts.size() + cornerEdges.size() ) * 4 + colours.size() * 4 + blends.size() * 4 +
				hiddenVertices.size() + faceMaterials.size() * 4 + faceMappings.size() * sizeof( FaceMapping ) + lightmapScales.size() * 4 +
				smoothingGroups.size() * 4 + hiddenFaces.size() + uvs.size() * sizeof( Float2 );
			for ( const auto &group : groups )
				n += group.weights.size() * 4;
			return n;
		}
		/// The group with a name, -1 for none
		int FindGroup( const std::string &name ) const
		{
			for ( std::size_t i = 0; i < groups.size(); i++ )
			{
				if ( groups[i].name == name )
					return int( i );
			}
			return -1;
		}
	};

	/// Whether each face's corners follow the last face's, with none between
	inline bool CornersInOrder( const MeshData &data )
	{
		std::uint32_t nAt = 0;
		for ( std::uint32_t f = 0; f < data.FaceCount(); f++ )
		{
			if ( data.faceFirst[f] != nAt )
				return false;
			nAt += data.faceSize[f];
		}
		return nAt == data.CornerCount();
	}

	/// The corners laid out again in face order, those no face uses dropped
	inline void CompactCorners( MeshData &data )
	{
		Array<std::uint32_t> verts, edges, first;
		Array<Float2> uvs;
		const bool bEdges = data.cornerEdges.size() == data.cornerVerts.size(), bUvs = !data.uvs.empty();
		for ( std::uint32_t f = 0; f < data.FaceCount(); f++ )
		{
			first.push_back( std::uint32_t( verts.size() ) );
			for ( std::uint32_t c = data.faceFirst[f]; c < data.faceFirst[f] + data.faceSize[f]; c++ )
			{
				verts.push_back( data.cornerVerts[c] );
				if ( bEdges )
					edges.push_back( data.cornerEdges[c] );
				if ( bUvs )
					uvs.push_back( data.uvs[c] );
			}
		}
		data.cornerVerts = std::move( verts );
		data.cornerEdges = std::move( edges );
		data.uvs = std::move( uvs );
		data.faceFirst = std::move( first );
	}

	/// The edges made again from the faces' corners, and each corner's edge. Edges come out ordered by their vertices
	inline void RebuildEdges( MeshData &data )
	{
		const std::uint32_t nVertices = data.VertexCount(), nFaces = data.FaceCount();
		// each corner's edge bucketed by its lower vertex
		std::vector<std::uint32_t> start( std::size_t( nVertices ) + 1, 0 );
		auto next = [&]( std::uint32_t f, std::uint32_t c ) { return c + 1 < data.faceFirst[f] + data.faceSize[f] ? c + 1 : data.faceFirst[f]; };
		for ( std::uint32_t f = 0; f < nFaces; f++ )
		{
			for ( std::uint32_t c = data.faceFirst[f]; c < data.faceFirst[f] + data.faceSize[f]; c++ )
				start[(std::min)( data.cornerVerts[c], data.cornerVerts[next( f, c )] ) + 1]++;
		}
		for ( std::uint32_t v = 0; v < nVertices; v++ )
			start[v + 1] += start[v];
		struct Entry
		{
			std::uint32_t other, corner;
		};
		std::vector<Entry> entries( start[nVertices] );
		std::vector<std::uint32_t> fill( start.begin(), start.end() - 1 );
		for ( std::uint32_t f = 0; f < nFaces; f++ )
		{
			for ( std::uint32_t c = data.faceFirst[f]; c < data.faceFirst[f] + data.faceSize[f]; c++ )
			{
				const std::uint32_t a = data.cornerVerts[c], b = data.cornerVerts[next( f, c )];
				entries[fill[(std::min)( a, b )]++] = { (std::max)( a, b ), c };
			}
		}
		data.edges.clear();
		data.cornerEdges.clear();
		data.cornerEdges.resize( data.CornerCount(), 0 );
		for ( std::uint32_t v = 0; v < nVertices; v++ )
		{
			auto first = entries.begin() + start[v], last = entries.begin() + start[v + 1];
			std::sort( first, last, []( const Entry &x, const Entry &y ) { return x.other < y.other || ( x.other == y.other && x.corner < y.corner ); } );
			for ( auto it = first; it != last; ++it )
			{
				if ( it == first || it->other != ( it - 1 )->other )
					data.edges.push_back( { v, it->other } );
				data.cornerEdges.Set( it->corner, data.EdgeCount() - 1 );
			}
		}
	}

	/// A polygon's triangles, as indices into its corners, clockwise seen from the front. Polygons that aren't convex are
	/// cut by ear clipping in the plane they face most, so every reader cuts them the same way. position( k ) gives corner
	/// k's position as 3 doubles
	template <class Position>
	void TriangulatePolygon( std::uint32_t nCount, Position position, std::vector<std::uint32_t> &corners )
	{
		corners.clear();
		if ( nCount < 3 )
			return;
		if ( nCount == 3 )
		{
			corners.insert( corners.end(), { 0, 1, 2 } );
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
		// the corners not cut off yet, on the stack for most polygons
		std::uint32_t nearby[32];
		std::vector<std::uint32_t> big;
		std::uint32_t *left = nearby;
		if ( nCount > 32 )
		{
			big.resize( nCount );
			left = big.data();
		}
		std::size_t nLeft = nCount;
		for ( std::uint32_t k = 0; k < nCount; k++ )
			left[k] = k;
		std::uint32_t nGuard = 0;
		while ( nLeft > 3 && nGuard++ < nCount * nCount )
		{
			bool bClipped = false;
			for ( std::size_t i = 0; i < nLeft && !bClipped; i++ )
			{
				std::uint32_t a = left[( i + nLeft - 1 ) % nLeft], b = left[i], c = left[( i + 1 ) % nLeft];
				if ( cross( a, b, c ) <= 0.0 )
					continue;
				bool bEar = true;
				for ( std::size_t j = 0; j < nLeft && bEar; j++ )
				{
					std::uint32_t p = left[j];
					if ( p != a && p != b && p != c && cross( a, b, p ) >= 0.0 && cross( b, c, p ) >= 0.0 && cross( c, a, p ) >= 0.0 )
						bEar = false;
				}
				if ( !bEar )
					continue;
				corners.insert( corners.end(), { a, b, c } );
				for ( std::size_t j = i; j + 1 < nLeft; j++ )
					left[j] = left[j + 1];
				nLeft--;
				bClipped = true;
			}
			// degenerate: a fan over what's left
			if ( !bClipped )
				break;
		}
		for ( std::size_t i = 1; i + 1 < nLeft; i++ )
			corners.insert( corners.end(), { left[0], left[i], left[i + 1] } );
	}

	/// A face's triangles as indices into the corners
	inline void Triangulate( const MeshData &data, std::uint32_t nFace, std::vector<std::uint32_t> &corners )
	{
		const std::uint32_t nFirst = data.FaceStart( nFace );
		TriangulatePolygon(
			data.FaceSize( nFace ), [&]( std::uint32_t k ) { return &data.positions[data.cornerVerts[nFirst + k]].x; }, corners );
		for ( auto &c : corners )
			c += nFirst;
	}

	/// A brush-mapped face's texture coordinates at a point, in texels
	inline void BrushTexel( const FaceMapping &face, const double position[3], double &u, double &v )
	{
		u = ( position[0] * face.uAxis[0] + position[1] * face.uAxis[1] + position[2] * face.uAxis[2] ) / ( face.scale[0] ? face.scale[0] : 1.0f ) +
			face.uAxis[3];
		v = ( position[0] * face.vAxis[0] + position[1] * face.vAxis[1] + position[2] * face.vAxis[2] ) / ( face.scale[1] ? face.scale[1] : 1.0f ) +
			face.vAxis[3];
	}

	// Records: a mesh as older files hold it, a record a vertex, face and corner

	enum VertexFlags : std::uint8_t
	{
		/// Hidden in Edit Mode
		VertexHidden = 1,
	};

	enum FaceFlags : std::uint32_t
	{
		/// Hidden in Edit Mode
		FaceHidden = 1,
	};

	struct Vertex
	{
		/// In the world
		double position[3];
		/// RGBA: the Colour attribute and, in a, the Alpha one
		std::uint8_t colour[4];
		/// The weights of a four-way blend material's second, third and fourth textures
		std::uint8_t blend[3];
		/// VertexFlags
		std::uint8_t flags;
	};
	static_assert( sizeof( Vertex ) == 32 );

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
		/// FaceFlags
		std::uint32_t flags;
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

	struct VertexGroupRecord
	{
		std::string name;
		/// A weight a vertex
		std::vector<float> weights;
	};

	struct MeshRecords
	{
		std::vector<std::string> materials;
		std::vector<Vertex> vertices;
		std::vector<Face> faces;
		std::vector<Corner> corners;
		std::vector<VertexGroupRecord> groups;

		bool Empty() const { return faces.empty(); }

		/// A vertex added with its groups' weights: none, a vertex's, or between two of them
		std::uint32_t AddVertex( const Vertex &vertex, std::int64_t from = -1, std::int64_t to = -1, float t = 0.0f )
		{
			vertices.push_back( vertex );
			for ( auto &group : groups )
			{
				float weight = from >= 0 ? group.weights[std::size_t( from )] : 0.0f;
				if ( from >= 0 && to >= 0 )
					weight += ( group.weights[std::size_t( to )] - weight ) * t;
				group.weights.push_back( weight );
			}
			return std::uint32_t( vertices.size() - 1 );
		}
		/// The group with a name, -1 for none
		int FindGroup( const std::string &name ) const
		{
			for ( std::size_t i = 0; i < groups.size(); i++ )
			{
				if ( groups[i].name == name )
					return int( i );
			}
			return -1;
		}
	};

	inline FaceMapping MappingOf( const Face &face )
	{
		FaceMapping mapping{};
		mapping.mapping = face.mapping;
		std::memcpy( mapping.uAxis, face.uAxis, sizeof( mapping.uAxis ) );
		std::memcpy( mapping.vAxis, face.vAxis, sizeof( mapping.vAxis ) );
		std::memcpy( mapping.scale, face.scale, sizeof( mapping.scale ) );
		mapping.rotation = face.rotation;
		return mapping;
	}

	/// A brush-mapped face's texture coordinates at a point, in texels
	inline void BrushTexel( const Face &face, const double position[3], double &u, double &v ) { BrushTexel( MappingOf( face ), position, u, v ); }

	/// A face's triangles as indices into the corners
	inline void Triangulate( const MeshRecords &data, std::uint32_t nFace, std::vector<std::uint32_t> &corners )
	{
		const Face &face = data.faces[nFace];
		TriangulatePolygon(
			face.cornerCount, [&]( std::uint32_t k ) { return data.vertices[data.corners[face.cornerFirst + k].vertex].position; }, corners );
		for ( auto &c : corners )
			c += face.cornerFirst;
	}

	namespace detail
	{
		/// An array that's all one value dropped, as its getter gives that value
		template <class T, class Equal>
		void DropUniform( Array<T> &array, const T &value, Equal equal )
		{
			for ( std::size_t i = 0; i < array.size(); i++ )
			{
				if ( !equal( array[i], value ) )
					return;
			}
			array.clear();
		}
	}

	inline MeshData FromRecords( const MeshRecords &records )
	{
		MeshData data;
		data.materials = records.materials;
		const std::size_t nVertices = records.vertices.size(), nFaces = records.faces.size();
		bool bColours = false, bBlends = false, bHidden = false;
		for ( const auto &vertex : records.vertices )
		{
			data.positions.push_back( { vertex.position[0], vertex.position[1], vertex.position[2] } );
			bColours |= std::memcmp( vertex.colour, DefaultColour.v, 4 ) != 0;
			bBlends |= vertex.blend[0] || vertex.blend[1] || vertex.blend[2];
			bHidden |= ( vertex.flags & VertexHidden ) != 0;
		}
		for ( std::size_t v = 0; v < nVertices && ( bColours || bBlends || bHidden ); v++ )
		{
			const Vertex &vertex = records.vertices[v];
			if ( bColours )
				data.colours.push_back( { { vertex.colour[0], vertex.colour[1], vertex.colour[2], vertex.colour[3] } } );
			if ( bBlends )
				data.blends.push_back( { { vertex.blend[0], vertex.blend[1], vertex.blend[2], 0 } } );
			if ( bHidden )
				data.hiddenVertices.push_back( ( vertex.flags & VertexHidden ) ? 1 : 0 );
		}
		bool bUvs = false;
		for ( std::size_t f = 0; f < nFaces; f++ )
		{
			const Face &face = records.faces[f];
			data.faceFirst.push_back( std::uint32_t( data.cornerVerts.size() ) );
			data.faceSize.push_back( face.cornerCount );
			for ( std::uint32_t k = 0; k < face.cornerCount; k++ )
			{
				const Corner &corner = records.corners[face.cornerFirst + k];
				data.cornerVerts.push_back( corner.vertex );
				data.uvs.push_back( { corner.uv[0], corner.uv[1] } );
				bUvs |= corner.uv[0] != 0.0f || corner.uv[1] != 0.0f;
			}
			data.faceMaterials.push_back( face.material );
			data.faceMappings.push_back( MappingOf( face ) );
			data.lightmapScales.push_back( face.lightmapScale );
			data.smoothingGroups.push_back( face.smoothing );
			data.hiddenFaces.push_back( ( face.flags & FaceHidden ) ? 1 : 0 );
		}
		if ( !bUvs )
			data.uvs.clear();
		auto same = []( auto a, auto b ) { return a == b; };
		detail::DropUniform( data.faceMaterials, 0u, same );
		if ( nFaces )
		{
			data.defaultMapping = data.faceMappings[0];
			detail::DropUniform( data.faceMappings, data.defaultMapping, same );
		}
		detail::DropUniform( data.lightmapScales, DefaultLightmapScale, same );
		detail::DropUniform( data.smoothingGroups, 0u, same );
		detail::DropUniform( data.hiddenFaces, std::uint8_t( 0 ), same );
		for ( const auto &record : records.groups )
		{
			VertexGroup group;
			group.name = record.name;
			group.weights.assign( record.weights );
			detail::DropUniform( group.weights, 0.0f, same );
			data.groups.push_back( std::move( group ) );
		}
		RebuildEdges( data );
		return data;
	}

	inline MeshRecords ToRecords( const MeshData &data )
	{
		MeshRecords records;
		records.materials = data.materials;
		records.vertices.resize( data.VertexCount() );
		for ( std::uint32_t v = 0; v < data.VertexCount(); v++ )
		{
			Vertex &vertex = records.vertices[v];
			const Double3 &p = data.positions[v];
			vertex.position[0] = p.x, vertex.position[1] = p.y, vertex.position[2] = p.z;
			const Byte4 colour = data.Colour( v ), blend = data.Blend( v );
			std::memcpy( vertex.colour, colour.v, 4 );
			std::memcpy( vertex.blend, blend.v, 3 );
			vertex.flags = data.VertexHidden( v ) ? VertexHidden : 0;
		}
		records.faces.resize( data.FaceCount() );
		records.corners.resize( data.CornerCount() );
		for ( std::uint32_t f = 0; f < data.FaceCount(); f++ )
		{
			Face &face = records.faces[f];
			face.cornerFirst = data.FaceStart( f );
			face.cornerCount = data.FaceSize( f );
			face.material = data.Material( f );
			const FaceMapping &mapping = data.Mapping( f );
			face.mapping = mapping.mapping;
			std::memcpy( face.uAxis, mapping.uAxis, sizeof( face.uAxis ) );
			std::memcpy( face.vAxis, mapping.vAxis, sizeof( face.vAxis ) );
			std::memcpy( face.scale, mapping.scale, sizeof( face.scale ) );
			face.rotation = mapping.rotation;
			face.lightmapScale = data.LightmapScale( f );
			face.smoothing = data.Smoothing( f );
			face.flags = data.FaceHidden( f ) ? FaceHidden : 0;
		}
		for ( std::uint32_t c = 0; c < data.CornerCount(); c++ )
		{
			const Float2 uv = data.Uv( c );
			records.corners[c] = { data.cornerVerts[c], { uv.u, uv.v } };
		}
		for ( const auto &group : data.groups )
		{
			VertexGroupRecord record;
			record.name = group.name;
			record.weights = group.weights.empty() ? std::vector<float>( data.VertexCount(), 0.0f ) : group.weights.ToVector();
			records.groups.push_back( std::move( record ) );
		}
		return records;
	}

	struct CurveHeader
	{
		/// The VMF object's id
		std::int32_t id;
		/// Collision, of what it compiles to
		std::uint32_t collision;
	};
	static_assert( sizeof( CurveHeader ) == 8 );

	enum SplineType : std::uint32_t
	{
		/// Straight lines between its points
		PolySpline = 0,
		BezierSpline = 1,
	};

	enum SplineFlags : std::uint32_t
	{
		/// The last point joins back to the first
		SplineCyclic = 1,
		/// Its geometry is shaded smooth
		SplineSmooth = 2,
	};

	/// Blender's handle types, by Blender's numbers
	enum HandleType : std::uint8_t
	{
		HandleFree = 0,
		/// Placed from the neighbouring points, smooth
		HandleAuto = 1,
		/// Pointing at the neighbouring point, a sharp corner
		HandleVector = 2,
		/// In line with the other handle
		HandleAlign = 3,
	};

	enum PointFlags : std::uint8_t
	{
		/// Hidden in Edit Mode
		PointHidden = 1,
	};

	/// One run of points in a curve
	struct Spline
	{
		std::uint32_t pointFirst;
		std::uint32_t pointCount;
		/// SplineType
		std::uint32_t type;
		/// SplineFlags
		std::uint32_t flags;
		/// In the curve's materials
		std::uint32_t material;
		/// Segments each span between two points is drawn and built with
		std::uint32_t resolution;
	};
	static_assert( sizeof( Spline ) == 24 );

	struct CurvePoint
	{
		/// In the world
		double position[3];
		/// Bezier handles, before and after the point. A poly spline's are unused
		double handles[2][3];
		/// Degrees, turning the geometry around the curve
		float tilt;
		/// Scales the bevel at this point
		float radius;
		/// HandleType, before and after
		std::uint8_t handleTypes[2];
		/// PointFlags
		std::uint8_t flags;
		std::uint8_t reserved[5];
	};
	static_assert( sizeof( CurvePoint ) == 88 );

	struct CurveData
	{
		std::vector<std::string> materials;
		std::vector<Spline> splines;
		std::vector<CurvePoint> points;

		bool Empty() const { return splines.empty(); }
	};

	/// Where a mesh places its model: angles in degrees (pitch, yaw, roll), as an entity's
	struct MeshInstance
	{
		double origin[3];
		float angles[3];
		float scale;
	};
	static_assert( sizeof( MeshInstance ) == 40 );

	struct InstancingHeader
	{
		std::int32_t skin;
		/// InstancingFlags
		std::uint32_t flags;
		float fadeMin, fadeMax;
		std::uint32_t modelLength;
		std::uint32_t count;
	};
	static_assert( sizeof( InstancingHeader ) == 24 );

	enum InstancingFlags : std::uint32_t
	{
		InstancingSolid = 1,
		InstancingShadows = 2,
	};

	/// A mesh that places a model on its vertices or faces: the compilers place the model and leave the mesh out
	struct MeshInstancing
	{
		/// A studio model, from the game's folder
		std::string model;
		std::int32_t skin = 0;
		bool solid = true;
		bool shadows = true;
		/// Where it starts to fade out and where it's gone, in units. A negative start for no fading
		float fadeMin = -1.0f, fadeMax = 0.0f;
		std::vector<MeshInstance> instances;
	};

	enum BuildingRoof : std::uint8_t
	{
		/// As its style has it
		RoofFromStyle = 0,
		RoofFlat = 1,
		RoofGabled = 2,
		RoofHipped = 3,
	};

	struct BuildingFace
	{
		/// From the highest ground at its walls to the top of its roof
		float height;
		/// In MeshBuildings::styles
		std::uint16_t style;
		/// BuildingRoof
		std::uint8_t roof;
		std::uint8_t reserved;
		/// Picks its colour and where its windows start
		std::uint32_t seed;
	};
	static_assert( sizeof( BuildingFace ) == 12 );

	struct BuildingsHeader
	{
		std::uint32_t styles;
		std::uint32_t faces;
	};
	static_assert( sizeof( BuildingsHeader ) == 8 );

	/// A mesh whose faces are buildings' outlines on the ground: the compilers leave the mesh out and the game makes each
	/// one's walls and roof
	struct MeshBuildings
	{
		/// gmx_building_style entities' names
		std::vector<std::string> styles;
		/// One a face
		std::vector<BuildingFace> faces;
	};

	/// A plant standing on its point
	struct FoliagePoint
	{
		/// From MeshFoliage::origin
		float position[3];
		/// In units: its model's made this high
		float height;
		/// In MeshFoliage::kinds
		std::uint16_t kind;
		/// Its yaw, in 65536ths of a turn
		std::uint16_t turn;
	};
	static_assert( sizeof( FoliagePoint ) == 20 );

	struct FoliageHeader
	{
		double origin[3];
		std::uint32_t kinds;
		std::uint32_t points;
	};
	static_assert( sizeof( FoliageHeader ) == 32 );

	/// A mesh of points that stand for plants, in place of the mesh
	struct MeshFoliage
	{
		double origin[3] = {};
		/// gmx_foliage entities' names
		std::vector<std::string> kinds;
		std::vector<FoliagePoint> points;
	};

	struct Mesh
	{
		std::int32_t id = 0;
		std::uint32_t collision = CollisionFull;
		MeshData data;
		/// Empty without one
		MeshData collisionMesh;
		/// What it compiles to, when its modifiers change it
		MeshData baked;
		bool hasBaked = false;
		MeshInstancing instancing;
		bool hasInstancing = false;
		MeshBuildings buildings;
		bool hasBuildings = false;
		MeshFoliage foliage;
		bool hasFoliage = false;

		/// What the compilers build
		const MeshData &Compiled() const { return hasBaked ? baked : data; }
	};

	/// Which light a curve's pieces take: their own lightmaps, or the ground's under them. gmxbsp counts each in its log
	/// and bakes them all
	enum CurveLighting : std::uint32_t
	{
		/// Each piece as suits it: the ground's where it lies on the ground, its own anywhere else
		CurveLightingAuto = 0,
		/// Its own lightmaps, everywhere
		CurveLightingBaked = 1,
		/// The ground's under it, everywhere
		CurveLightingFromGround = 2,
	};

	/// The geometry Hammer made of a curve's settings, for a compiler to check its own against
	struct CurveBuilt
	{
		std::uint32_t vertexCount;
		std::uint32_t faceCount;
		double mins[3];
		double maxs[3];
	};
	static_assert( sizeof( CurveBuilt ) == 56 );

	struct Curve
	{
		std::int32_t id = 0;
		std::uint32_t collision = CollisionFull;
		std::uint32_t lighting = CurveLightingAuto;
		CurveData data;
		/// Its settings' keys and values. Empty in older files
		std::vector<std::pair<std::string, std::string>> settings;
		bool hasSettings = false;
		CurveBuilt built{};
		bool hasBuilt = false;
		/// The visgroups it's in, by id
		std::vector<std::int32_t> visgroups;
		/// The geometry it makes, its modifiers applied. Empty when it makes none. Without hasBaked, it's to be made
		/// from the settings
		MeshData baked;
		bool hasBaked = false;
	};

	struct HeightmapHeader
	{
		std::int32_t id;
		std::uint32_t flags;
	};
	static_assert( sizeof( HeightmapHeader ) == 8 );

	/// A heightmap's points, in square tiles of tilePoints a side; the last row and column of tiles are cut short
	struct HeightGrid
	{
		std::uint32_t pointsX, pointsY;
		std::uint32_t tilePoints;
		std::uint32_t reserved;
	};
	static_assert( sizeof( HeightGrid ) == 16 );

	enum TileChannel : std::uint16_t
	{
		ChannelHeight = 0,
		/// How much of a layer shows at each point, 0 to 1
		ChannelWeight = 1,
		/// How much of a hole, 0 to 1
		ChannelHoles = 2,
		/// How much of material slot N, ChannelMaterial + N, 0 to 1. The baked heights have none for the first slot, which
		/// has what the others leave
		ChannelMaterial = 0x100,
	};

	enum TileFormat : std::uint16_t
	{
		/// A u16 a point, the value base + u16 * step. Its two bytes are planes, as attributes' are
		FormatQuantized16 = 0,
	};

	struct TileHeader
	{
		std::uint32_t x, y;
		std::uint16_t channel;
		std::uint16_t format;
		float base, step;
		std::uint32_t reserved;
	};
	static_assert( sizeof( TileHeader ) == 24 );

	/// Its points' values row by row, as many as TileSize gives
	struct HeightTile
	{
		std::uint32_t x = 0, y = 0;
		std::uint16_t channel = ChannelHeight;
		std::vector<float> values;
	};

	/// Only the tiles it changes
	struct HeightLayer
	{
		std::int32_t id = 0;
		std::vector<HeightTile> tiles;
		/// Its heights are the baked ones, which the file holds once. Its tiles are then empty
		bool sameAsBaked = false;
	};

	struct CutLayerHeader
	{
		std::int32_t curve;
		std::uint32_t toTop;
		double sink;
	};
	static_assert( sizeof( CutLayerHeader ) == 16 );

	/// A Level to Curves layer with Cut: the ground is cut away under the curve it names and the curves in its visgroups
	struct HeightCutLayer
	{
		/// A curve's id, 0 for none
		std::int32_t curve = 0;
		/// The visgroups whose curves it takes, with the visgroups inside them
		std::vector<std::int32_t> visgroups;
		/// The ground goes to the top of the curves' cross-sections, else to their bottom
		bool toTop = false;
		/// How far under that
		double sink = 0.0;
	};

	struct Heightmap
	{
		std::int32_t id = 0;
		HeightGrid grid{ 0, 0, 256, 0 };
		std::vector<HeightLayer> layers;
		/// All its layers put together. A tile that isn't here is flat at 0
		std::vector<HeightTile> baked;
		/// Where its ground is cut away under curves (Level to Curves with Cut): triangles, three points each, in its own
		/// frame (from its middle along its x, y and up), at the heights the ground meets them. Empty with cutLayers
		std::vector<Double3> cuts;
		/// The layers that cut, for the compilers to make the cuts from the curves (curvegeometry::GroundCuts)
		std::vector<HeightCutLayer> cutLayers;
	};

	inline std::uint32_t TilesAcross( std::uint32_t nPoints, std::uint32_t nTilePoints )
	{
		return nTilePoints ? ( nPoints + nTilePoints - 1 ) / nTilePoints : 0;
	}

	/// How many points a tile has across and down; 0 for a tile outside the grid
	inline void TileSize( const HeightGrid &grid, std::uint32_t x, std::uint32_t y, std::uint32_t &nWidth, std::uint32_t &nHeight )
	{
		nWidth = nHeight = 0;
		if ( !grid.tilePoints || x >= TilesAcross( grid.pointsX, grid.tilePoints ) || y >= TilesAcross( grid.pointsY, grid.tilePoints ) )
			return;
		nWidth = std::min( grid.tilePoints, grid.pointsX - x * grid.tilePoints );
		nHeight = std::min( grid.tilePoints, grid.pointsY - y * grid.tilePoints );
	}

	// The arrays as the file names them, Blender's names where Blender has the array
	enum Domain : std::uint8_t
	{
		DomainVertex = 0,
		DomainEdge = 1,
		DomainFace = 2,
		DomainCorner = 3,
	};

	enum AttributeKind : std::uint8_t
	{
		/// One of MeshData's arrays, by name
		KindArray = 0,
		/// A vertex group, named as it is
		KindVertexGroup = 1,
	};

	struct AttributeHeader
	{
		/// Domain
		std::uint8_t domain;
		/// AttributeKind
		std::uint8_t kind;
		/// The values are split into byte planes of this many bytes' values before packing. 1 for none
		std::uint8_t planeSize;
		std::uint8_t reserved;
		std::uint32_t count;
		std::uint32_t elementSize;
		std::uint32_t nameLength;
	};
	static_assert( sizeof( AttributeHeader ) == 16 );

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

		inline void PutMaterials( std::vector<std::uint8_t> &out, const std::vector<std::string> &materials )
		{
			auto start = BeginChunk( out, MaterialsTag );
			for ( const auto &name : materials )
			{
				PutValue( out, std::uint32_t( name.size() ) );
				Put( out, name.data(), name.size() );
			}
			EndChunk( out, start );
		}

		/// Byte planes: every value's first byte, then every second byte... Numbers next to each other differ mostly in
		/// their low bytes, so planes pack much better
		inline void SplitPlanes( const std::uint8_t *in, std::uint8_t *out, std::size_t nBytes, std::size_t nPlane )
		{
			const std::size_t nValues = nBytes / nPlane;
			for ( std::size_t i = 0; i < nValues; i++ )
			{
				for ( std::size_t b = 0; b < nPlane; b++ )
					out[b * nValues + i] = in[i * nPlane + b];
			}
		}

		inline void JoinPlanes( const std::uint8_t *in, std::uint8_t *out, std::size_t nBytes, std::size_t nPlane )
		{
			const std::size_t nValues = nBytes / nPlane;
			for ( std::size_t i = 0; i < nValues; i++ )
			{
				for ( std::size_t b = 0; b < nPlane; b++ )
					out[i * nPlane + b] = in[b * nValues + i];
			}
		}

		template <class T>
		void PutArray( std::vector<std::uint8_t> &out, const char *pszName, Domain domain, AttributeKind kind, std::size_t nPlane, const Array<T> &array )
		{
			if ( array.empty() )
				return;
			const std::size_t nBytes = array.size() * sizeof( T );
			std::vector<std::uint8_t> raw( nBytes );
			std::size_t nAt = 0;
			for ( std::size_t p = 0; p < array.PageCount(); p++ )
			{
				std::size_t nCount = 0;
				const T *values = array.Page( p, nCount );
				std::memcpy( raw.data() + nAt, values, nCount * sizeof( T ) );
				nAt += nCount * sizeof( T );
			}
			if ( nPlane > 1 )
			{
				std::vector<std::uint8_t> planes( nBytes );
				SplitPlanes( raw.data(), planes.data(), nBytes, nPlane );
				raw.swap( planes );
			}
			auto start = BeginChunk( out, AttributeTag );
			const std::uint32_t nNameLength = std::uint32_t( std::strlen( pszName ) );
			PutValue( out, AttributeHeader{ domain, kind, std::uint8_t( nPlane ), 0, std::uint32_t( array.size() ), std::uint32_t( sizeof( T ) ), nNameLength } );
			Put( out, pszName, nNameLength );
			const std::size_t nAt2 = out.size();
			out.resize( nAt2 + ZSTD_compressBound( nBytes ) );
			// fast for big arrays, smaller for the rest
			std::size_t nPacked = ZSTD_compress( out.data() + nAt2, out.size() - nAt2, raw.data(), nBytes, nBytes > ( 16u << 20 ) ? 1 : 3 );
			out.resize( nAt2 + ( ZSTD_isError( nPacked ) ? 0 : nPacked ) );
			EndChunk( out, start );
		}

		inline void PutData( std::vector<std::uint8_t> &out, const MeshData &original )
		{
			const MeshData *pData = &original;
			MeshData compacted;
			if ( !CornersInOrder( original ) )
			{
				compacted = original;
				CompactCorners( compacted );
				pData = &compacted;
			}
			const MeshData &data = *pData;
			Array<std::uint32_t> offsets;
			for ( std::uint32_t f = 0; f < data.FaceCount(); f++ )
				offsets.push_back( data.faceFirst[f] );
			if ( data.FaceCount() )
				offsets.push_back( data.CornerCount() );
			PutMaterials( out, data.materials );
			auto sizes = BeginChunk( out, SizesTag );
			PutValue( out, data.VertexCount() );
			PutValue( out, data.EdgeCount() );
			PutValue( out, data.FaceCount() );
			PutValue( out, data.CornerCount() );
			EndChunk( out, sizes );
			auto mapping = BeginChunk( out, DefaultMappingTag );
			PutValue( out, data.defaultMapping );
			EndChunk( out, mapping );
			PutArray( out, "position", DomainVertex, KindArray, 8, data.positions );
			PutArray( out, ".edge_verts", DomainEdge, KindArray, 4, data.edges );
			PutArray( out, ".face_offsets", DomainFace, KindArray, 4, offsets );
			PutArray( out, ".corner_vert", DomainCorner, KindArray, 4, data.cornerVerts );
			PutArray( out, ".corner_edge", DomainCorner, KindArray, 4, data.cornerEdges );
			PutArray( out, "Color", DomainVertex, KindArray, 1, data.colours );
			PutArray( out, "blend", DomainVertex, KindArray, 1, data.blends );
			PutArray( out, ".hide_vert", DomainVertex, KindArray, 1, data.hiddenVertices );
			PutArray( out, "material_index", DomainFace, KindArray, 4, data.faceMaterials );
			PutArray( out, "mapping", DomainFace, KindArray, 4, data.faceMappings );
			PutArray( out, "lightmap_scale", DomainFace, KindArray, 4, data.lightmapScales );
			PutArray( out, "smoothing", DomainFace, KindArray, 4, data.smoothingGroups );
			PutArray( out, ".hide_poly", DomainFace, KindArray, 1, data.hiddenFaces );
			PutArray( out, "UVMap", DomainCorner, KindArray, 4, data.uvs );
			for ( const auto &group : data.groups )
			{
				if ( group.weights.empty() )
				{
					// no weights: an empty group, still named
					auto start = BeginChunk( out, AttributeTag );
					PutValue( out, AttributeHeader{ DomainVertex, KindVertexGroup, 1, 0, 0, 4, std::uint32_t( group.name.size() ) } );
					Put( out, group.name.data(), group.name.size() );
					EndChunk( out, start );
					continue;
				}
				PutArray( out, group.name.c_str(), DomainVertex, KindVertexGroup, 4, group.weights );
			}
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
		inline bool Valid( const MeshRecords &data )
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
			for ( const auto &group : data.groups )
			{
				if ( group.weights.size() != data.vertices.size() )
					return false;
			}
			return true;
		}

		/// Sizes agree and indices are in range, so users needn't check
		inline bool Valid( const MeshData &data )
		{
			const std::uint32_t nVertices = data.VertexCount(), nFaces = data.FaceCount(), nCorners = data.CornerCount();
			if ( data.cornerEdges.size() != nCorners || ( nFaces == 0 && nCorners != 0 ) )
				return false;
			auto sized = []( const auto &array, std::size_t n ) { return array.empty() || array.size() == n; };
			if ( !sized( data.colours, nVertices ) || !sized( data.blends, nVertices ) || !sized( data.hiddenVertices, nVertices ) ||
				!sized( data.faceMaterials, nFaces ) || !sized( data.faceMappings, nFaces ) || !sized( data.lightmapScales, nFaces ) ||
				!sized( data.smoothingGroups, nFaces ) || !sized( data.hiddenFaces, nFaces ) || !sized( data.uvs, nCorners ) )
				return false;
			for ( const auto &group : data.groups )
			{
				if ( !sized( group.weights, nVertices ) )
					return false;
			}
			if ( data.faceSize.size() != nFaces )
				return false;
			for ( std::uint32_t f = 0; f < nFaces; f++ )
			{
				if ( data.faceSize[f] < 3 || std::uint64_t( data.faceFirst[f] ) + data.faceSize[f] > nCorners )
					return false;
				const std::uint32_t nMaterial = data.Material( f );
				if ( ( !data.materials.empty() && nMaterial >= data.materials.size() ) || ( data.materials.empty() && nMaterial ) )
					return false;
			}
			for ( std::uint32_t c = 0; c < nCorners; c++ )
			{
				if ( data.cornerVerts[c] >= nVertices || data.cornerEdges[c] >= data.EdgeCount() )
					return false;
			}
			for ( std::uint32_t e = 0; e < data.EdgeCount(); e++ )
			{
				if ( data.edges[e].a >= nVertices || data.edges[e].b >= nVertices )
					return false;
			}
			return true;
		}

		inline bool GetMaterials( Reader contents, std::vector<std::string> &materials )
		{
			while ( contents.at < contents.end )
			{
				std::uint32_t length = 0;
				if ( !contents.Get( length ) || !contents.Has( length ) )
					return false;
				materials.emplace_back( reinterpret_cast<const char *>( contents.at ), length );
				contents.at += length;
			}
			return true;
		}

		template <class T>
		bool GetArray( const AttributeHeader &header, Reader contents, Array<T> &array )
		{
			if ( header.elementSize != sizeof( T ) || ( header.planeSize > 1 && sizeof( T ) % header.planeSize ) )
				return false;
			const std::size_t nBytes = std::size_t( header.count ) * sizeof( T );
			std::vector<std::uint8_t> raw( nBytes );
			if ( nBytes )
			{
				const unsigned long long nUnpacked = ZSTD_getFrameContentSize( contents.at, std::size_t( contents.end - contents.at ) );
				if ( nUnpacked != nBytes )
					return false;
				std::size_t nGot = ZSTD_decompress( raw.data(), nBytes, contents.at, std::size_t( contents.end - contents.at ) );
				if ( ZSTD_isError( nGot ) || nGot != nBytes )
					return false;
			}
			if ( header.planeSize > 1 )
			{
				std::vector<std::uint8_t> joined( nBytes );
				JoinPlanes( raw.data(), joined.data(), nBytes, header.planeSize );
				raw.swap( joined );
			}
			array.assign( reinterpret_cast<const T *>( raw.data() ), header.count );
			return true;
		}

		inline bool GetAttribute( Reader contents, MeshData &data, Array<std::uint32_t> &offsets )
		{
			AttributeHeader header{};
			if ( !contents.Get( header ) || !contents.Has( header.nameLength ) )
				return false;
			std::string name( reinterpret_cast<const char *>( contents.at ), header.nameLength );
			contents.at += header.nameLength;
			if ( header.kind == KindVertexGroup )
			{
				VertexGroup group;
				group.name = name;
				if ( header.count && !GetArray( header, contents, group.weights ) )
					return false;
				data.groups.push_back( std::move( group ) );
				return true;
			}
			if ( header.kind != KindArray )
				return true;
			if ( name == "position" )
				return GetArray( header, contents, data.positions );
			if ( name == ".edge_verts" )
				return GetArray( header, contents, data.edges );
			if ( name == ".face_offsets" )
				return GetArray( header, contents, offsets );
			if ( name == ".corner_vert" )
				return GetArray( header, contents, data.cornerVerts );
			if ( name == ".corner_edge" )
				return GetArray( header, contents, data.cornerEdges );
			if ( name == "Color" )
				return GetArray( header, contents, data.colours );
			if ( name == "blend" )
				return GetArray( header, contents, data.blends );
			if ( name == ".hide_vert" )
				return GetArray( header, contents, data.hiddenVertices );
			if ( name == "material_index" )
				return GetArray( header, contents, data.faceMaterials );
			if ( name == "mapping" )
				return GetArray( header, contents, data.faceMappings );
			if ( name == "lightmap_scale" )
				return GetArray( header, contents, data.lightmapScales );
			if ( name == "smoothing" )
				return GetArray( header, contents, data.smoothingGroups );
			if ( name == ".hide_poly" )
				return GetArray( header, contents, data.hiddenFaces );
			if ( name == "UVMap" )
				return GetArray( header, contents, data.uvs );
			return true;
		}

		/// An older file's VGRP, after its VERT, which says how many weights a group has
		inline bool GetGroupRecords( Reader contents, MeshRecords &records )
		{
			std::uint32_t count = 0;
			if ( !contents.Get( count ) )
				return false;
			for ( std::uint32_t i = 0; i < count; i++ )
			{
				VertexGroupRecord group;
				std::uint32_t length = 0;
				if ( !contents.Get( length ) || !contents.Has( length ) )
					return false;
				group.name.assign( reinterpret_cast<const char *>( contents.at ), length );
				contents.at += length;
				const std::size_t bytes = records.vertices.size() * sizeof( float );
				if ( !contents.Has( bytes ) )
					return false;
				group.weights.resize( records.vertices.size() );
				if ( bytes )
					std::memcpy( group.weights.data(), contents.at, bytes );
				contents.at += bytes;
				records.groups.push_back( std::move( group ) );
			}
			return true;
		}

		inline bool GetData( Reader reader, MeshData &data )
		{
			std::uint32_t tag = 0;
			Reader contents{};
			std::uint32_t sizes[4] = {};
			bool bSizes = false;
			Array<std::uint32_t> offsets;
			// an older file's records
			MeshRecords records;
			bool bRecords = false;
			while ( reader.at < reader.end )
			{
				if ( !reader.Chunk( tag, contents ) )
					return false;
				if ( tag == MaterialsTag )
				{
					if ( !GetMaterials( contents, data.materials ) )
						return false;
				}
				else if ( tag == SizesTag )
				{
					if ( !contents.Get( sizes ) )
						return false;
					bSizes = true;
				}
				else if ( tag == DefaultMappingTag )
				{
					if ( !contents.Get( data.defaultMapping ) )
						return false;
				}
				else if ( tag == AttributeTag )
				{
					if ( !GetAttribute( contents, data, offsets ) )
						return false;
				}
				else if ( tag == VerticesTag || tag == FacesTag || tag == CornersTag || tag == VertexGroupsTag )
				{
					bRecords = true;
					if ( ( tag == VerticesTag && !GetRecords( contents, records.vertices ) ) || ( tag == FacesTag && !GetRecords( contents, records.faces ) ) ||
						( tag == CornersTag && !GetRecords( contents, records.corners ) ) || ( tag == VertexGroupsTag && !GetGroupRecords( contents, records ) ) )
						return false;
				}
			}
			if ( bRecords )
			{
				records.materials = data.materials;
				if ( !Valid( records ) )
					return false;
				data = FromRecords( records );
				return true;
			}
			if ( !offsets.empty() )
			{
				for ( std::size_t f = 0; f + 1 < offsets.size(); f++ )
				{
					if ( offsets[f + 1] < offsets[f] )
						return false;
					data.faceFirst.push_back( offsets[f] );
					data.faceSize.push_back( offsets[f + 1] - offsets[f] );
				}
				if ( offsets[0] != 0 || offsets[offsets.size() - 1] != data.CornerCount() )
					return false;
			}
			if ( bSizes && ( data.VertexCount() != sizes[0] || data.EdgeCount() != sizes[1] || data.FaceCount() != sizes[2] ||
							   data.CornerCount() != sizes[3] ) )
				return false;
			return Valid( data );
		}

		inline bool ValidCurve( const CurveData &data )
		{
			for ( const auto &spline : data.splines )
			{
				if ( !spline.pointCount || std::uint64_t( spline.pointFirst ) + spline.pointCount > data.points.size() ||
					( !data.materials.empty() && spline.material >= data.materials.size() ) || ( data.materials.empty() && spline.material ) )
					return false;
			}
			return true;
		}

		inline void PutTile( std::vector<std::uint8_t> &out, const HeightGrid &grid, const HeightTile &tile )
		{
			std::uint32_t nWidth = 0, nHeight = 0;
			TileSize( grid, tile.x, tile.y, nWidth, nHeight );
			const std::size_t nCount = std::size_t( nWidth ) * nHeight;
			if ( !nCount || tile.values.size() != nCount )
				return;
			float flLow = 0.0f, flHigh = 0.0f;
			bool bAny = false;
			for ( float v : tile.values )
			{
				if ( !std::isfinite( v ) )
					continue;
				flLow = bAny ? std::min( flLow, v ) : v;
				flHigh = bAny ? std::max( flHigh, v ) : v;
				bAny = true;
			}
			// the step a power of two and the base a multiple of it, few enough of them that a float holds each value
			// whole: what a tile reads back as is written again as the same bytes
			float flStep = 0.0f;
			if ( flHigh > flLow )
			{
				const double flMost = std::max( std::fabs( (double)flLow ), std::fabs( (double)flHigh ) );
				int nPower = std::max( (int)std::ceil( std::log2( ( (double)flHigh - flLow ) / 65535.0 ) ), (int)std::ceil( std::log2( flMost ) ) - 23 );
				double flBase = 0.0;
				for ( ;; nPower++ )
				{
					const double flSize = std::ldexp( 1.0, nPower );
					flBase = std::floor( flLow / flSize ) * flSize;
					if ( ( flHigh - flBase ) / flSize <= 65535.0 )
						break;
				}
				flStep = (float)std::ldexp( 1.0, nPower );
				flLow = (float)flBase;
			}
			std::vector<std::uint16_t> quantized( nCount );
			for ( std::size_t i = 0; i < nCount; i++ )
			{
				const float v = std::isfinite( tile.values[i] ) ? tile.values[i] : flLow;
				const long n = flStep > 0.0f ? std::lround( ( v - flLow ) / flStep ) : 0;
				quantized[i] = std::uint16_t( std::clamp( n, 0L, 65535L ) );
			}
			const std::size_t nBytes = nCount * 2;
			std::vector<std::uint8_t> planes( nBytes );
			SplitPlanes( reinterpret_cast<const std::uint8_t *>( quantized.data() ), planes.data(), nBytes, 2 );
			auto start = BeginChunk( out, TileTag );
			PutValue( out, TileHeader{ tile.x, tile.y, tile.channel, FormatQuantized16, flLow, flStep, 0 } );
			const std::size_t nAt = out.size();
			out.resize( nAt + ZSTD_compressBound( nBytes ) );
			const std::size_t nPacked = ZSTD_compress( out.data() + nAt, out.size() - nAt, planes.data(), nBytes, 3 );
			out.resize( nAt + ( ZSTD_isError( nPacked ) ? 0 : nPacked ) );
			EndChunk( out, start );
		}

		inline bool GetTile( Reader contents, const HeightGrid &grid, HeightTile &tile )
		{
			TileHeader header{};
			if ( !contents.Get( header ) || header.format != FormatQuantized16 )
				return false;
			std::uint32_t nWidth = 0, nHeight = 0;
			TileSize( grid, header.x, header.y, nWidth, nHeight );
			const std::size_t nCount = std::size_t( nWidth ) * nHeight;
			if ( !nCount )
				return false;
			const std::size_t nBytes = nCount * 2;
			thread_local std::vector<std::uint8_t> planes, raw;
			planes.resize( nBytes );
			raw.resize( nBytes );
			const std::size_t nUnpacked = ZSTD_decompress( planes.data(), nBytes, contents.at, std::size_t( contents.end - contents.at ) );
			if ( ZSTD_isError( nUnpacked ) || nUnpacked != nBytes )
				return false;
			JoinPlanes( planes.data(), raw.data(), nBytes, 2 );
			tile.x = header.x;
			tile.y = header.y;
			tile.channel = header.channel;
			tile.values.resize( nCount );
			for ( std::size_t i = 0; i < nCount; i++ )
			{
				std::uint16_t n = 0;
				std::memcpy( &n, raw.data() + i * 2, 2 );
				tile.values[i] = header.base + float( n ) * header.step;
			}
			return true;
		}

		inline bool GetTiles( Reader contents, const HeightGrid &grid, std::vector<HeightTile> &tiles, bool *pSameAsBaked = nullptr )
		{
			std::uint32_t tag = 0;
			Reader tile{};
			std::vector<Reader> packed;
			while ( contents.at < contents.end )
			{
				if ( !contents.Chunk( tag, tile ) )
					return false;
				if ( tag == SameAsBakedTag && pSameAsBaked )
					*pSameAsBaked = true;
				if ( tag == TileTag )
					packed.push_back( tile );
			}
			const std::size_t first = tiles.size();
			tiles.resize( first + packed.size() );
			std::atomic<std::size_t> next{ 0 };
			std::atomic<bool> bGood{ true };
			auto unpack = [&]() {
				for ( std::size_t i = next++; i < packed.size(); i = next++ )
				{
					if ( !GetTile( packed[i], grid, tiles[first + i] ) )
						bGood = false;
				}
			};
			std::vector<std::thread> threads;
			const std::size_t nThreads = std::min<std::size_t>( std::max( 1u, std::thread::hardware_concurrency() ), packed.size() / 4 + 1 );
			for ( std::size_t t = 1; t < nThreads; t++ )
				threads.emplace_back( unpack );
			unpack();
			for ( std::thread &thread : threads )
				thread.join();
			return bGood;
		}

		inline bool GetHeightmap( Reader reader, Heightmap &heightmap )
		{
			std::uint32_t tag = 0;
			Reader contents{};
			bool bGrid = false;
			while ( reader.at < reader.end )
			{
				if ( !reader.Chunk( tag, contents ) )
					return false;
				if ( tag == GridTag )
				{
					if ( !contents.Get( heightmap.grid ) || !heightmap.grid.tilePoints )
						return false;
					bGrid = true;
				}
				else if ( tag == LayerTag )
				{
					HeightLayer layer;
					if ( !bGrid || !contents.Get( layer.id ) || !GetTiles( contents, heightmap.grid, layer.tiles, &layer.sameAsBaked ) )
						return false;
					heightmap.layers.push_back( std::move( layer ) );
				}
				else if ( tag == BakedTag && ( !bGrid || !GetTiles( contents, heightmap.grid, heightmap.baked ) ) )
					return false;
				else if ( tag == CutsTag )
				{
					std::uint32_t nTriangles = 0;
					if ( !contents.Get( nTriangles ) || (std::uint64_t)nTriangles * 3 * sizeof( Double3 ) > (std::uint64_t)( contents.end - contents.at ) )
						return false;
					heightmap.cuts.resize( (std::size_t)nTriangles * 3 );
					for ( auto &point : heightmap.cuts )
					{
						if ( !contents.Get( point ) )
							return false;
					}
				}
				else if ( tag == CutLayerTag )
				{
					CutLayerHeader header{};
					if ( !contents.Get( header ) )
						return false;
					HeightCutLayer layer;
					layer.curve = header.curve;
					layer.toTop = header.toTop != 0;
					layer.sink = header.sink;
					layer.visgroups.resize( std::size_t( contents.end - contents.at ) / sizeof( std::int32_t ) );
					for ( std::int32_t &id : layer.visgroups )
					{
						if ( !contents.Get( id ) )
							return false;
					}
					heightmap.cutLayers.push_back( std::move( layer ) );
				}
			}
			return bGrid;
		}

		inline bool GetCurve( Reader reader, Curve &curve )
		{
			std::uint32_t tag = 0;
			Reader contents{};
			while ( reader.at < reader.end )
			{
				if ( !reader.Chunk( tag, contents ) )
					return false;
				if ( ( tag == MaterialsTag && !GetMaterials( contents, curve.data.materials ) ) ||
					( tag == SplinesTag && !GetRecords( contents, curve.data.splines ) ) ||
					( tag == PointsTag && !GetRecords( contents, curve.data.points ) ) || ( tag == BakedTag && !GetData( contents, curve.baked ) ) ||
					( tag == LightingTag && ( !contents.Get( curve.lighting ) || curve.lighting > CurveLightingFromGround ) ) ||
					( tag == BuiltTag && !contents.Get( curve.built ) ) )
					return false;
				if ( tag == SettingsTag )
				{
					std::vector<std::string> strings;
					if ( !GetMaterials( contents, strings ) || strings.size() % 2 )
						return false;
					for ( std::size_t i = 0; i < strings.size(); i += 2 )
						curve.settings.emplace_back( std::move( strings[i] ), std::move( strings[i + 1] ) );
					curve.hasSettings = true;
				}
				if ( tag == VisGroupsTag )
				{
					curve.visgroups.resize( std::size_t( contents.end - contents.at ) / sizeof( std::int32_t ) );
					for ( std::int32_t &id : curve.visgroups )
					{
						if ( !contents.Get( id ) )
							return false;
					}
				}
				curve.hasBaked |= tag == BakedTag;
				curve.hasBuilt |= tag == BuiltTag;
			}
			return ValidCurve( curve.data );
		}
	}

	inline std::vector<std::uint8_t> Write( const std::vector<Mesh> &meshes, const std::vector<Curve> &curves, const std::vector<Heightmap> &heightmaps )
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
			if ( mesh.hasBaked )
			{
				auto baked = detail::BeginChunk( out, BakedTag );
				detail::PutData( out, mesh.baked );
				detail::EndChunk( out, baked );
			}
			if ( mesh.hasInstancing )
			{
				const MeshInstancing &instancing = mesh.instancing;
				auto placed = detail::BeginChunk( out, InstancingTag );
				detail::PutValue( out, InstancingHeader{ instancing.skin, ( instancing.solid ? InstancingSolid : 0u ) | ( instancing.shadows ? InstancingShadows : 0u ),
					instancing.fadeMin, instancing.fadeMax, std::uint32_t( instancing.model.size() ), std::uint32_t( instancing.instances.size() ) } );
				detail::Put( out, instancing.model.data(), instancing.model.size() );
				detail::Put( out, instancing.instances.data(), instancing.instances.size() * sizeof( MeshInstance ) );
				detail::EndChunk( out, placed );
			}
			if ( mesh.hasBuildings )
			{
				const MeshBuildings &buildings = mesh.buildings;
				auto start = detail::BeginChunk( out, BuildingsTag );
				detail::PutValue( out, BuildingsHeader{ std::uint32_t( buildings.styles.size() ), std::uint32_t( buildings.faces.size() ) } );
				for ( const std::string &style : buildings.styles )
				{
					detail::PutValue( out, std::uint32_t( style.size() ) );
					detail::Put( out, style.data(), style.size() );
				}
				const std::size_t nSize = buildings.faces.size() * sizeof( BuildingFace );
				std::vector<std::uint8_t> packed( ZSTD_compressBound( nSize ) );
				packed.resize( ZSTD_compress( packed.data(), packed.size(), buildings.faces.data(), nSize, 3 ) );
				detail::Put( out, packed.data(), packed.size() );
				detail::EndChunk( out, start );
			}
			if ( mesh.hasFoliage )
			{
				const MeshFoliage &foliage = mesh.foliage;
				auto start = detail::BeginChunk( out, FoliageTag );
				detail::PutValue( out, FoliageHeader{ { foliage.origin[0], foliage.origin[1], foliage.origin[2] }, std::uint32_t( foliage.kinds.size() ), std::uint32_t( foliage.points.size() ) } );
				for ( const std::string &kind : foliage.kinds )
				{
					detail::PutValue( out, std::uint32_t( kind.size() ) );
					detail::Put( out, kind.data(), kind.size() );
				}
				const std::size_t nSize = foliage.points.size() * sizeof( FoliagePoint );
				std::vector<std::uint8_t> packed( ZSTD_compressBound( nSize ) );
				packed.resize( ZSTD_compress( packed.data(), packed.size(), foliage.points.data(), nSize, 3 ) );
				detail::Put( out, packed.data(), packed.size() );
				detail::EndChunk( out, start );
			}
			detail::EndChunk( out, start );
		}
		for ( const auto &curve : curves )
		{
			auto start = detail::BeginChunk( out, CurveTag );
			detail::PutValue( out, CurveHeader{ curve.id, curve.collision } );
			detail::PutMaterials( out, curve.data.materials );
			detail::PutRecords( out, SplinesTag, curve.data.splines );
			detail::PutRecords( out, PointsTag, curve.data.points );
			if ( curve.hasSettings )
			{
				auto settings = detail::BeginChunk( out, SettingsTag );
				for ( const auto &[key, value] : curve.settings )
				{
					for ( const std::string *text : { &key, &value } )
					{
						detail::PutValue( out, std::uint32_t( text->size() ) );
						detail::Put( out, text->data(), text->size() );
					}
				}
				detail::EndChunk( out, settings );
			}
			if ( curve.hasBuilt )
			{
				auto built = detail::BeginChunk( out, BuiltTag );
				detail::PutValue( out, curve.built );
				detail::EndChunk( out, built );
			}
			if ( curve.hasBaked )
			{
				auto baked = detail::BeginChunk( out, BakedTag );
				detail::PutData( out, curve.baked );
				detail::EndChunk( out, baked );
			}
			if ( curve.lighting != CurveLightingAuto )
			{
				auto lighting = detail::BeginChunk( out, LightingTag );
				detail::PutValue( out, curve.lighting );
				detail::EndChunk( out, lighting );
			}
			if ( !curve.visgroups.empty() )
			{
				auto visgroups = detail::BeginChunk( out, VisGroupsTag );
				for ( std::int32_t id : curve.visgroups )
					detail::PutValue( out, id );
				detail::EndChunk( out, visgroups );
			}
			detail::EndChunk( out, start );
		}
		for ( const auto &heightmap : heightmaps )
		{
			auto start = detail::BeginChunk( out, HeightmapTag );
			detail::PutValue( out, HeightmapHeader{ heightmap.id, 0 } );
			auto grid = detail::BeginChunk( out, GridTag );
			detail::PutValue( out, heightmap.grid );
			detail::EndChunk( out, grid );
			// the tiles packed on every core, each on its own, then put in their order
			std::vector<const HeightTile *> tiles;
			for ( const auto &layer : heightmap.layers )
			{
				for ( const auto &tile : layer.tiles )
					tiles.push_back( &tile );
			}
			for ( const auto &tile : heightmap.baked )
				tiles.push_back( &tile );
			std::vector<std::vector<std::uint8_t>> packed( tiles.size() );
			{
				std::atomic<std::size_t> next{ 0 };
				auto pack = [&]() {
					for ( std::size_t i = next++; i < tiles.size(); i = next++ )
						detail::PutTile( packed[i], heightmap.grid, *tiles[i] );
				};
				std::vector<std::thread> threads;
				const std::size_t nThreads = std::min<std::size_t>( std::max( 1u, std::thread::hardware_concurrency() ), tiles.size() / 4 + 1 );
				for ( std::size_t t = 1; t < nThreads; t++ )
					threads.emplace_back( pack );
				pack();
				for ( std::thread &thread : threads )
					thread.join();
			}
			std::size_t nTile = 0;
			auto put = [&]() {
				const std::vector<std::uint8_t> &bytes = packed[nTile++];
				out.insert( out.end(), bytes.begin(), bytes.end() );
			};
			for ( const auto &layer : heightmap.layers )
			{
				auto layerStart = detail::BeginChunk( out, LayerTag );
				detail::PutValue( out, layer.id );
				if ( layer.sameAsBaked )
					detail::EndChunk( out, detail::BeginChunk( out, SameAsBakedTag ) );
				for ( std::size_t i = 0; i < layer.tiles.size(); i++ )
					put();
				detail::EndChunk( out, layerStart );
			}
			auto baked = detail::BeginChunk( out, BakedTag );
			for ( std::size_t i = 0; i < heightmap.baked.size(); i++ )
				put();
			detail::EndChunk( out, baked );
			if ( !heightmap.cuts.empty() )
			{
				auto cuts = detail::BeginChunk( out, CutsTag );
				detail::PutValue( out, (std::uint32_t)( heightmap.cuts.size() / 3 ) );
				for ( const auto &point : heightmap.cuts )
					detail::PutValue( out, point );
				detail::EndChunk( out, cuts );
			}
			for ( const auto &layer : heightmap.cutLayers )
			{
				auto cut = detail::BeginChunk( out, CutLayerTag );
				detail::PutValue( out, CutLayerHeader{ layer.curve, layer.toTop ? 1u : 0u, layer.sink } );
				for ( std::int32_t id : layer.visgroups )
					detail::PutValue( out, id );
				detail::EndChunk( out, cut );
			}
			detail::EndChunk( out, start );
		}
		return out;
	}

	inline std::vector<std::uint8_t> Write( const std::vector<Mesh> &meshes, const std::vector<Curve> &curves = {} )
	{
		return Write( meshes, curves, {} );
	}

	/// False and why when it's malformed
	inline bool Read( const std::uint8_t *data, std::size_t size, std::vector<Mesh> &meshes, std::vector<Curve> &curves,
		std::vector<Heightmap> &heightmaps, std::string *error = nullptr )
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
			if ( tag == CurveTag )
			{
				Curve curve;
				CurveHeader curveHeader{};
				if ( !contents.Get( curveHeader ) )
					return fail( "a curve is cut short" );
				curve.id = curveHeader.id;
				curve.collision = curveHeader.collision;
				if ( !detail::GetCurve( contents, curve ) )
					return fail( "a curve is malformed" );
				curves.push_back( std::move( curve ) );
				continue;
			}
			if ( tag == HeightmapTag )
			{
				Heightmap heightmap;
				HeightmapHeader heightmapHeader{};
				if ( !contents.Get( heightmapHeader ) )
					return fail( "a heightmap is cut short" );
				heightmap.id = heightmapHeader.id;
				if ( !detail::GetHeightmap( contents, heightmap ) )
					return fail( "a heightmap is malformed" );
				heightmaps.push_back( std::move( heightmap ) );
				continue;
			}
			if ( tag != MeshTag )
				continue;
			Mesh mesh;
			MeshHeader meshHeader{};
			if ( !contents.Get( meshHeader ) )
				return fail( "a mesh is cut short" );
			mesh.id = meshHeader.id;
			mesh.collision = meshHeader.collision;
			// GetData skips COLL and BAKD, which hold meshes' own chunks
			if ( !detail::GetData( contents, mesh.data ) )
				return fail( "a mesh is malformed" );
			std::uint32_t innerTag = 0;
			detail::Reader inner{};
			while ( contents.at < contents.end && contents.Chunk( innerTag, inner ) )
			{
				if ( innerTag == CollisionTag && !detail::GetData( inner, mesh.collisionMesh ) )
					return fail( "a collision mesh is malformed" );
				if ( innerTag == BakedTag )
				{
					if ( !detail::GetData( inner, mesh.baked ) )
						return fail( "a mesh's compiled geometry is malformed" );
					mesh.hasBaked = true;
				}
				if ( innerTag == InstancingTag )
				{
					InstancingHeader placed{};
					if ( !inner.Get( placed ) ||
						(std::uint64_t)placed.modelLength + (std::uint64_t)placed.count * sizeof( MeshInstance ) != (std::uint64_t)( inner.end - inner.at ) )
						return fail( "a mesh's instances are malformed" );
					MeshInstancing &instancing = mesh.instancing;
					instancing.skin = placed.skin;
					instancing.solid = ( placed.flags & InstancingSolid ) != 0;
					instancing.shadows = ( placed.flags & InstancingShadows ) != 0;
					instancing.fadeMin = placed.fadeMin;
					instancing.fadeMax = placed.fadeMax;
					instancing.model.assign( reinterpret_cast<const char *>( inner.at ), placed.modelLength );
					instancing.instances.resize( placed.count );
					if ( placed.count )
						std::memcpy( instancing.instances.data(), inner.at + placed.modelLength, (std::size_t)placed.count * sizeof( MeshInstance ) );
					mesh.hasInstancing = true;
				}
				if ( innerTag == BuildingsTag )
				{
					BuildingsHeader buildings{};
					bool bRead = inner.Get( buildings ) && buildings.faces == mesh.data.FaceCount();
					for ( std::uint32_t s = 0; s < buildings.styles && bRead; s++ )
					{
						std::uint32_t nLength = 0;
						bRead = inner.Get( nLength ) && nLength <= (std::size_t)( inner.end - inner.at );
						if ( bRead )
							mesh.buildings.styles.emplace_back( reinterpret_cast<const char *>( inner.at ), nLength );
						inner.at += bRead ? nLength : 0;
					}
					if ( bRead )
					{
						mesh.buildings.faces.resize( buildings.faces );
						const std::size_t nSize = mesh.buildings.faces.size() * sizeof( BuildingFace );
						bRead = ZSTD_decompress( mesh.buildings.faces.data(), nSize, inner.at, (std::size_t)( inner.end - inner.at ) ) == nSize;
					}
					if ( !bRead )
						return fail( "a mesh's buildings are malformed" );
					mesh.hasBuildings = true;
				}
				if ( innerTag == FoliageTag )
				{
					FoliageHeader foliage{};
					bool bRead = inner.Get( foliage );
					for ( std::uint32_t k = 0; k < foliage.kinds && bRead; k++ )
					{
						std::uint32_t nLength = 0;
						bRead = inner.Get( nLength ) && nLength <= (std::size_t)( inner.end - inner.at );
						if ( bRead )
							mesh.foliage.kinds.emplace_back( reinterpret_cast<const char *>( inner.at ), nLength );
						inner.at += bRead ? nLength : 0;
					}
					if ( bRead )
					{
						std::copy( foliage.origin, foliage.origin + 3, mesh.foliage.origin );
						mesh.foliage.points.resize( foliage.points );
						const std::size_t nSize = mesh.foliage.points.size() * sizeof( FoliagePoint );
						bRead = ZSTD_decompress( mesh.foliage.points.data(), nSize, inner.at, (std::size_t)( inner.end - inner.at ) ) == nSize;
					}
					if ( !bRead )
						return fail( "a mesh's foliage is malformed" );
					mesh.hasFoliage = true;
				}
			}
			meshes.push_back( std::move( mesh ) );
		}
		return true;
	}

	inline bool Read( const std::uint8_t *data, std::size_t size, std::vector<Mesh> &meshes, std::vector<Curve> &curves,
		std::string *error = nullptr )
	{
		std::vector<Heightmap> heightmaps;
		return Read( data, size, meshes, curves, heightmaps, error );
	}

	inline bool Read( const std::uint8_t *data, std::size_t size, std::vector<Mesh> &meshes, std::string *error = nullptr )
	{
		std::vector<Curve> curves;
		return Read( data, size, meshes, curves, error );
	}

	/// What the meshes and curves compile to, as meshes: each mesh's Compiled() with its collision mesh, each curve's
	/// geometry
	inline std::vector<Mesh> Compiled( const std::vector<Mesh> &meshes, const std::vector<Curve> &curves )
	{
		std::vector<Mesh> out;
		for ( const auto &mesh : meshes )
		{
			Mesh compiled;
			compiled.id = mesh.id;
			compiled.collision = mesh.collision;
			compiled.data = mesh.Compiled();
			compiled.collisionMesh = mesh.collisionMesh;
			out.push_back( std::move( compiled ) );
		}
		for ( const auto &curve : curves )
		{
			if ( curve.baked.Empty() )
				continue;
			Mesh compiled;
			compiled.id = curve.id;
			// curves have no collision mesh of their own
			compiled.collision = curve.collision == CollisionNone ? CollisionNone : CollisionFull;
			compiled.data = curve.baked;
			out.push_back( std::move( compiled ) );
		}
		return out;
	}
}

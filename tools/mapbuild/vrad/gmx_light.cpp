#include "vrad.h"
#include "gmx_light.h"
#include "trace_world.h"
#include "frames.h"
#include "gmxmaplib.h"
#include "mathlib/anorms.h"
#include "mathlib/bumpvects.h"
#include "mathlib/halton.h"
#include "coordsize.h"
#include "studio.h"
#include "optimize.h"
#include "pacifier.h"
#include "tier1/utlbuffer.h"

#ifdef GMX_VRAD_GPU
#include "gpu/gmx_gpu.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

bool LoadStudioModel( char const *pModelName, CUtlBuffer &buf );
bool LoadVTXFile( char const *pModelName, const studiohdr_t *pStudioHdr, CUtlBuffer &buf );

bool g_bGmxNoGpu = false;
bool g_bGmxAllowCpuFallback = false;

namespace
{
	// A ground or mesh triangle's ray id is its index in World::triangles, its low 24 bits as they are and the rest from
	// bit 27 up, past TRACE_ID_SKY, TRACE_ID_OPAQUE and TRACE_ID_STATICPROP. An instance's is TRACE_ID_STATICPROP and the
	// instance's index
	const std::uint32_t TriangleIdLow = 0x00FFFFFF;
	const int TriangleIdHighShift = 27;
	// up to the sign bit
	const std::size_t MaxTriangles = std::size_t( 1 ) << ( 24 + 31 - TriangleIdHighShift );

	int32 RayIdOf( std::uint32_t triangle )
	{
		return (int32)( ( triangle & TriangleIdLow ) | ( ( triangle >> 24 ) << TriangleIdHighShift ) );
	}

	std::uint32_t TriangleOfRayId( int32 id )
	{
		return ( (std::uint32_t)id & TriangleIdLow ) | ( ( (std::uint32_t)id >> TriangleIdHighShift ) << 24 );
	}
	const std::uint32_t None = 0xFFFFFFFFu;

	// how far a sample sits off its surface
	const double SampleNudge = 1.0;
	// rays a luxel gathers bounced light with
	const int BounceRays = 64;
	const unsigned MaxBounces = 8;
	// bouncing stops once a bounce changes the bounced light by less than this share of it
	const double BounceSettled = 0.005;
	// ambient samples through a tile's content. Those over the ground are gmxmap::GroundAmbientSide a chunk
	const double TileAmbientSpacing = 256.0;
	// a chunk gets a luxel a cell, or in one that something can shade, luxels about this far apart: what the importers
	// give roads and buildings
	const double ShadedLuxelSize = 128.0;
	// how far past a chunk something can shade it at most
	const double ShadowReach = 2048.0;
	// luxels on a chunk lightmap's side at most
	const int MostChunkLuxels = 4097;
	// the squares chunks are found by, seen from above
	const double ChunkSquare = 65536.0;
	// surfaces are placed, lit and written in batches of about this many samples, and ambient samples are lit this many at a time
	const std::size_t BatchSamples = 1 << 22;

	struct Triangle
	{
		// in World::surfaces, None for a surface without light
		std::uint32_t surface;
		// a mesh triangle's vertices in World::vertices, None for a heightmap chunk's
		std::uint32_t vertex[3];
	};

	// A heightmap chunk's lightmap or a mesh's chart, and a sample for each of its luxels that a triangle covers
	struct Surface
	{
		bool chunk = false;
		// in HEIGHTMAP_CHUNKS or MESHES
		std::uint32_t index = 0;
		int width = 0;
		int height = 0;
		// a chunk's cells between its luxels
		double cellsPerLuxel = 1.0;
		bool bumped = false;
		Vector reflectivity;
		// the corner its mesh's positions are from
		DVector corner;
		// by luxel, its sample or -1, and by sample, its luxel. Both empty when every luxel has the sample of its index
		std::vector<std::int32_t> slots;
		std::vector<std::int32_t> luxels;
		int samples = 0;
		// samples with no position or normal, which take no bounced light on the GPU
		std::vector<int> stray;
		// by sample, only while it's placed (Place)
		std::vector<DVector> positions;
		std::vector<Vector> normals;
		// three a sample when bumped
		std::vector<Vector> bumpNormals;
		// a MeshColourInLight mesh's: its vertices' colours there, which its lightmap takes on
		bool colourInLight = false;
		std::vector<Vector> colours;
		// a chunk's luxels under a mesh lying on the ground (MarkBuried)
		std::vector<char> buried;
		// by style: per map, a light per sample. Only while it's lit for writing
		std::map<int, std::vector<Vector>> direct;
		// by sample: style 0's direct light on the flat map, what bounces carry
		std::vector<Vector> lit;
		// flat, the latest bounce, empty before the first
		std::vector<Vector> bounced;
		std::vector<Vector> gathered;

		int Luxels() const { return width * height; }
		int Maps() const { return bumped ? NUM_BUMP_VECTS + 1 : 1; }
		int SlotOf( int luxel ) const { return slots.empty() ? luxel : slots[luxel]; }
		int LuxelOf( int sample ) const { return luxels.empty() ? sample : luxels[sample]; }
	};

	struct InstanceModel
	{
		bool loaded = false;
		CUtlBuffer mdl;
		CUtlBuffer vtx;
		studiohdr_t *hdr = nullptr;
	};

	struct World
	{
		std::string path;
		gmxmap::Bytes file;
		gmxmap::Map map;
		gmxmap::World world{};
		std::vector<std::string> strings;
		std::vector<gmxmap::Tile> tiles;
		std::vector<gmxmap::Heightmap> heightmaps;
		// by heightmap, the MATERIALS its slots name
		std::vector<std::vector<std::uint32_t>> slotMaterials;
		std::vector<gmxmap::HeightmapChunk> chunks;
		// by chunk, its data in HEIGHTMAP_CHUNKS, with no levels for an empty one
		std::vector<gmxmap::ChunkView> chunkViews;
		// by chunk, its box
		std::vector<std::pair<DVector, DVector>> chunkBounds;
		// the chunks whose boxes reach into each ChunkSquare, seen from above (SquareKey)
		std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> chunksAt;
		std::vector<gmxmap::Vertex> vertices;
		std::vector<std::uint32_t> indices;
		std::vector<gmxmap::Mesh> meshes;
		std::vector<gmxmap::Model> models;
		std::vector<gmxmap::Instance> instances;
		std::vector<gmxmap::Material> materials;
		// MESHES then LOD_MESHES, the first tileMeshes MESHES'
		std::uint32_t tileMeshes = 0;
		// by mesh, the corner its positions are from: its tile's or its LOD node's
		std::vector<DVector> meshCorner;
		// by mesh, how far its samples sit out from its surface: a LOD mesh's error, as it can be that far inside what it stands for
		std::vector<float> meshLift;

		std::vector<Surface> surfaces;
		std::vector<std::uint32_t> chunkSurface;
		// by chunk, its place in triangles, which every ray that lands on it reads. They come first
		std::vector<std::uint32_t> chunkTriangle;
		std::uint32_t chunkTriangles = 0;
		std::vector<std::uint32_t> meshSurface;
		std::vector<Triangle> triangles;
		std::map<std::string, std::unique_ptr<InstanceModel>> instanceModels;
		// by instance: its model, or null
		std::vector<InstanceModel *> instanceModel;
		std::vector<std::vector<Vector>> instanceLight;
		gmxmap::Ambient ambient;
		Vector skyAmbient;
		int bounces = 0;
		int bounceRays = BounceRays;
		// cosine weighted directions about +z, the same for every point
		std::vector<Vector> hemisphere;
#ifdef GMX_VRAD_GPU
		// everything the ray tracer has, for the GPU, each with its triangle in triangles or None for an instance's
		std::vector<gmxgpu::Triangle> traced;
#endif
	};

	World *g_pWorld = nullptr;

	// Lets go of a container's memory. v = {} only empties a vector
	template <class T>
	void Drop( T &v )
	{
		T().swap( v );
	}

	void NeedCpuTracer();

	// Keeps a triangle the ray tracer has for the GPU, with its triangle in triangles or None
	void TraceOnGpu( const DVector &a, const DVector &b, const DVector &c, std::uint32_t id )
	{
#ifdef GMX_VRAD_GPU
		gmxgpu::Triangle triangle;
		for ( int k = 0; k < 3; k++ )
		{
			triangle.a[k] = a[k];
			triangle.b[k] = b[k];
			triangle.c[k] = c[k];
		}
		triangle.id = id;
		g_pWorld->traced.push_back( triangle );
#endif
	}

	template <class T>
	std::vector<T> Records( int lump )
	{
		return gmxmap::RecordsOf<T>( g_pWorld->map.lumps[lump].data );
	}

	DVector TileCorner( const gmxmap::Tile &tile )
	{
		double size = g_pWorld->world.tileSize;
		return DVector( tile.index[0] * size, tile.index[1] * size, tile.index[2] * size );
	}

	Vector Unpacked( std::uint32_t normal )
	{
		float x, y, z;
		gmxmap::UnpackNormal( normal, x, y, z );
		Vector n( x, y, z );
		VectorNormalize( n );
		return n;
	}

	// ---- the heightmaps

	std::uint64_t SquareKey( int x, int y )
	{
		return ( std::uint64_t( std::uint32_t( x ) ) << 32 ) | std::uint32_t( y );
	}

	const gmxmap::Heightmap &HeightmapOf( std::uint32_t c )
	{
		return g_pWorld->heightmaps[g_pWorld->chunks[c].heightmap];
	}

	DVector Axis( const gmxmap::Heightmap &h, int k )
	{
		return DVector( h.axes[k][0], h.axes[k][1], h.axes[k][2] );
	}

	// A heightmap's point (i, j) at height
	DVector PointWorld( const gmxmap::Heightmap &h, double i, double j, double height )
	{
		return DVector( h.origin[0], h.origin[1], h.origin[2] ) + Axis( h, 0 ) * ( i * h.spacing[0] ) + Axis( h, 1 ) * ( j * h.spacing[1] ) +
			Axis( h, 2 ) * height;
	}

	// A point as a heightmap's i, j and height
	DVector LocalOf( const gmxmap::Heightmap &h, const DVector &point )
	{
		DVector from = point - DVector( h.origin[0], h.origin[1], h.origin[2] );
		return DVector( from.Dot( Axis( h, 0 ) ) / h.spacing[0], from.Dot( Axis( h, 1 ) ) / h.spacing[1], from.Dot( Axis( h, 2 ) ) );
	}

	double PointHeight( std::uint32_t c, std::uint32_t i, std::uint32_t j )
	{
		const auto &view = g_pWorld->chunkViews[c];
		const auto &chunk = g_pWorld->chunks[c];
		if ( view.levels.empty() )
			return chunk.base;
		return chunk.base + view.levels[0].Steps( i, j ) * HeightmapOf( c ).heightStep;
	}

	bool IsHole( std::uint32_t c, std::uint32_t i, std::uint32_t j )
	{
		const auto &view = g_pWorld->chunkViews[c];
		if ( view.levels.empty() )
			return true;
		return view.levels[0].holes && view.levels[0].Hole( i, j );
	}

	// The height in a chunk at u, v in its cells, holes or not. A cell is cut from (0, 0) to (1, 1) as the game cuts it, and
	// a cell cut along curves has its triangles' heights. A point on a cell's edge takes them from any cell it touches
	double SurfaceHeight( std::uint32_t c, double u, double v )
	{
		int cells = (int)HeightmapOf( c ).chunkCells;
		const auto &view = g_pWorld->chunkViews[c];
		// the cells the point touches: four on a corner, two on an edge
		int i0 = std::clamp( (int)ceil( u ) - 1, 0, cells - 1 ), i1 = std::clamp( (int)floor( u ), 0, cells - 1 );
		int j0 = std::clamp( (int)ceil( v ) - 1, 0, cells - 1 ), j1 = std::clamp( (int)floor( v ), 0, cells - 1 );
		int i = i1, j = j1;
		bool bPlane = false;
		const double slack = 1e-6;
		for ( int cj = j0; cj <= j1; cj++ )
		{
			for ( int ci = i0; ci <= i1; ci++ )
			{
				const auto *cut = view.Cut( ci, cj );
				if ( !cut )
				{
					if ( !bPlane )
						i = ci, j = cj, bPlane = true;
					continue;
				}
				for ( std::uint32_t t = cut->triangleFirst; t < cut->triangleFirst + cut->triangleCount; t++ )
				{
					const auto *p = view.cutPoints + (std::size_t)t * 3;
					double area = ( p[1].u - p[0].u ) * ( p[2].v - p[0].v ) - ( p[2].u - p[0].u ) * ( p[1].v - p[0].v );
					if ( fabs( area ) < 1e-12 )
						continue;
					double w1 = ( ( u - p[0].u ) * ( p[2].v - p[0].v ) - ( p[2].u - p[0].u ) * ( v - p[0].v ) ) / area;
					double w2 = ( ( p[1].u - p[0].u ) * ( v - p[0].v ) - ( u - p[0].u ) * ( p[1].v - p[0].v ) ) / area;
					if ( w1 >= -slack && w2 >= -slack && w1 + w2 <= 1.0 + slack )
						return g_pWorld->chunks[c].base + p[0].h * ( 1.0 - w1 - w2 ) + p[1].h * w1 + p[2].h * w2;
				}
			}
		}
		double fu = std::clamp( u - i, 0.0, 1.0 ), fv = std::clamp( v - j, 0.0, 1.0 );
		double h00 = PointHeight( c, i, j ), h10 = PointHeight( c, i + 1, j );
		double h01 = PointHeight( c, i, j + 1 ), h11 = PointHeight( c, i + 1, j + 1 );
		if ( fu >= fv )
			return h00 + ( h10 - h00 ) * fu + ( h11 - h10 ) * fv;
		return h00 + ( h11 - h01 ) * fu + ( h01 - h00 ) * fv;
	}

	// The same, false outside it or in a hole
	bool CellHeight( std::uint32_t c, double u, double v, double &height )
	{
		double cells = HeightmapOf( c ).chunkCells;
		if ( !( u >= 0.0 && v >= 0.0 && u <= cells && v <= cells ) )
			return false;
		auto i = (std::uint32_t)std::clamp( floor( u ), 0.0, cells - 1.0 ), j = (std::uint32_t)std::clamp( floor( v ), 0.0, cells - 1.0 );
		if ( IsHole( c, i, j ) )
			return false;
		height = SurfaceHeight( c, u, v );
		return true;
	}

	// The height of heightmap h at its point (i, j), holes or not, held at its edges
	double HeightmapHeight( std::uint32_t h, double i, double j )
	{
		const auto &record = g_pWorld->heightmaps[h];
		double cells = record.chunkCells;
		i = std::clamp( i, 0.0, record.pointsX - 1.0 );
		j = std::clamp( j, 0.0, record.pointsY - 1.0 );
		int cx = std::clamp( (int)floor( i / cells ), 0, (int)record.chunksX - 1 );
		int cy = std::clamp( (int)floor( j / cells ), 0, (int)record.chunksY - 1 );
		return SurfaceHeight( record.chunkFirst + cy * record.chunksX + cx, i - cx * cells, j - cy * cells );
	}

	// The way heightmap h faces at its point (i, j), from its heights a point to each side
	Vector GroundNormal( std::uint32_t h, double i, double j )
	{
		const auto &record = g_pWorld->heightmaps[h];
		double east = (std::min)( i + 1.0, record.pointsX - 1.0 ), west = (std::max)( i - 1.0, 0.0 );
		double north = (std::min)( j + 1.0, record.pointsY - 1.0 ), south = (std::max)( j - 1.0, 0.0 );
		double dx = east > west ? ( HeightmapHeight( h, east, j ) - HeightmapHeight( h, west, j ) ) / ( ( east - west ) * record.spacing[0] ) : 0.0;
		double dy = north > south ? ( HeightmapHeight( h, i, north ) - HeightmapHeight( h, i, south ) ) / ( ( north - south ) * record.spacing[1] ) : 0.0;
		Vector n = ToVector( Axis( record, 0 ) * -dx + Axis( record, 1 ) * -dy + Axis( record, 2 ) );
		VectorNormalize( n );
		return n;
	}

	const std::vector<std::uint32_t> &ChunksAt( double x, double y )
	{
		static const std::vector<std::uint32_t> none;
		auto found = g_pWorld->chunksAt.find( SquareKey( (int)floor( x / ChunkSquare ), (int)floor( y / ChunkSquare ) ) );
		return found == g_pWorld->chunksAt.end() ? none : found->second;
	}

	// Calls f(chunk) for each chunk filed in a square a box reaches, seen from above. A chunk can come more than once
	template <class F>
	void ForEachChunkNear( const DVector &low, const DVector &high, F f )
	{
		for ( int y = (int)floor( low.y / ChunkSquare ); y <= (int)floor( high.y / ChunkSquare ); y++ )
		{
			for ( int x = (int)floor( low.x / ChunkSquare ); x <= (int)floor( high.x / ChunkSquare ); x++ )
			{
				auto found = g_pWorld->chunksAt.find( SquareKey( x, y ) );
				if ( found == g_pWorld->chunksAt.end() )
					continue;
				for ( auto c : found->second )
					f( c );
			}
		}
	}

	// Under a heightmap without a bottom, or inside one with
	bool UnderGround( const DVector &point )
	{
		for ( auto c : ChunksAt( point.x, point.y ) )
		{
			const auto &h = HeightmapOf( c );
			const auto &chunk = g_pWorld->chunks[c];
			DVector local = LocalOf( h, point );
			double ground;
			if ( !CellHeight( c, local.x - chunk.x * (double)h.chunkCells, local.y - chunk.y * (double)h.chunkCells, ground ) )
				continue;
			if ( local.z < ground && ( h.depth <= 0.0 || local.z > ground - h.depth ) )
				return true;
		}
		return false;
	}

	// ---- surfaces

	bool Bumped( std::uint32_t material )
	{
		return material < g_pWorld->materials.size() && ( g_pWorld->materials[material].flags & gmxmap::MaterialBumped );
	}

	Vector ReflectivityOf( std::uint32_t material )
	{
		if ( material >= g_pWorld->materials.size() )
			return Vector( 0.5f, 0.5f, 0.5f );
		const auto &r = g_pWorld->materials[material].reflectivity;
		return Vector( r[0], r[1], r[2] );
	}

	// Whether a mesh blocks light: drawn opaque and not an overlay
	bool BlocksLight( const gmxmap::Mesh &mesh )
	{
		if ( mesh.flags & ( gmxmap::MeshTranslucent | gmxmap::MeshNoShadow ) )
			return false;
		if ( mesh.material >= g_pWorld->materials.size() )
			return true;
		return !( g_pWorld->materials[mesh.material].flags & ( gmxmap::MaterialTranslucent | gmxmap::MaterialWater | gmxmap::MaterialNoDraw ) );
	}

	void SetBumpNormals( Surface &surface, int sample, const Vector &s, const Vector &t )
	{
		Vector bumps[NUM_BUMP_VECTS];
		GetBumpNormals( s, t, surface.normals[sample], surface.normals[sample], bumps );
		for ( int k = 0; k < NUM_BUMP_VECTS; k++ )
			surface.bumpNormals[(std::size_t)sample * NUM_BUMP_VECTS + k] = bumps[k];
	}

	void Allocate( Surface &surface, int samples )
	{
		surface.samples = samples;
		surface.positions.assign( samples, DVector( 0, 0, 0 ) );
		surface.normals.assign( samples, Vector( 0, 0, 1 ) );
		if ( surface.bumped )
			surface.bumpNormals.assign( (std::size_t)samples * NUM_BUMP_VECTS, Vector( 0, 0, 1 ) );
		if ( surface.colourInLight )
			surface.colours.assign( samples, Vector( 1, 1, 1 ) );
	}

	// 0xAARRGGBB, 0 to 1
	Vector ColourOf( std::uint32_t colour )
	{
		return Vector( ( ( colour >> 16 ) & 255 ) / 255.0f, ( ( colour >> 8 ) & 255 ) / 255.0f, ( colour & 255 ) / 255.0f );
	}

	// Its slots' materials' reflectivity, by how much of each it has
	Vector ChunkReflectivity( std::uint32_t c )
	{
		const auto &view = g_pWorld->chunkViews[c];
		const auto &materials = g_pWorld->slotMaterials[g_pWorld->chunks[c].heightmap];
		if ( view.levels.empty() )
			return ReflectivityOf( None );
		// its coarsest copy is enough for a mean
		const auto &level = view.levels.back();
		Vector sum( 0, 0, 0 );
		double total = 0.0;
		for ( int k = 0; k < view.slotCount; k++ )
		{
			double amount = 0.0;
			for ( std::uint32_t j = 0; j < level.side; j++ )
			{
				for ( std::uint32_t i = 0; i < level.side; i++ )
					amount += level.Amount( k, i, j );
			}
			std::uint32_t slot = view.slots[k];
			sum += ReflectivityOf( slot < materials.size() ? materials[slot] : None ) * (float)amount;
			total += amount;
		}
		return total > 0.0 ? sum * (float)( 1.0 / total ) : ReflectivityOf( None );
	}

	// A luxel a cell, or about ShadedLuxelSize apart when shaded. A luxel with only holes around it gets no sample
	Surface ChunkSurface( std::uint32_t c, bool shaded )
	{
		const auto &h = HeightmapOf( c );
		Surface surface;
		surface.chunk = true;
		surface.index = c;
		int cells = (int)h.chunkCells, perCell = 1;
		while ( shaded && (std::max)( h.spacing[0], h.spacing[1] ) / perCell > ShadedLuxelSize * 1.5 && cells * perCell * 2 + 1 <= MostChunkLuxels )
			perCell *= 2;
		surface.width = surface.height = cells * perCell + 1;
		surface.cellsPerLuxel = 1.0 / perCell;
		surface.reflectivity = ChunkReflectivity( c );
		const auto &view = g_pWorld->chunkViews[c];
		if ( !view.levels.empty() && view.levels[0].holes )
		{
			surface.slots.assign( surface.Luxels(), -1 );
			for ( int luxel = 0; luxel < surface.Luxels(); luxel++ )
			{
				double u = ( luxel % surface.width ) * surface.cellsPerLuxel, v = ( luxel / surface.width ) * surface.cellsPerLuxel;
				// the cells the luxel touches: four on a corner, two on an edge
				int i0 = std::clamp( (int)ceil( u ) - 1, 0, cells - 1 ), i1 = std::clamp( (int)floor( u ), 0, cells - 1 );
				int j0 = std::clamp( (int)ceil( v ) - 1, 0, cells - 1 ), j1 = std::clamp( (int)floor( v ), 0, cells - 1 );
				bool open = false;
				for ( int j = j0; j <= j1 && !open; j++ )
				{
					for ( int i = i0; i <= i1 && !open; i++ )
						open = !IsHole( c, i, j );
				}
				if ( open )
				{
					surface.slots[luxel] = (std::int32_t)surface.luxels.size();
					surface.luxels.push_back( luxel );
				}
			}
			surface.samples = (int)surface.luxels.size();
		}
		else
			surface.samples = surface.Luxels();
		return surface;
	}

	void PlaceChunk( Surface &surface )
	{
		std::uint32_t c = surface.index;
		const auto &chunk = g_pWorld->chunks[c];
		const auto &h = HeightmapOf( c );
		double cells = h.chunkCells;
		Allocate( surface, surface.samples );
		for ( int sample = 0; sample < surface.samples; sample++ )
		{
			int luxel = surface.LuxelOf( sample );
			double u = ( luxel % surface.width ) * surface.cellsPerLuxel, v = ( luxel / surface.width ) * surface.cellsPerLuxel;
			double i = chunk.x * cells + u, j = chunk.y * cells + v;
			surface.positions[sample] = PointWorld( h, i, j, SurfaceHeight( c, u, v ) );
			surface.normals[sample] = GroundNormal( chunk.heightmap, i, j );
		}
	}

	// The texture's u and v directions over a triangle, as world vectors per texel
	void TextureAxes( const DVector p[3], const float uv[3][2], Vector &s, Vector &t )
	{
		DVector e1 = p[1] - p[0], e2 = p[2] - p[0];
		double du1 = uv[1][0] - uv[0][0], dv1 = uv[1][1] - uv[0][1];
		double du2 = uv[2][0] - uv[0][0], dv2 = uv[2][1] - uv[0][1];
		double det = du1 * dv2 - du2 * dv1;
		if ( fabs( det ) < 1e-12 )
		{
			s.Init( 1, 0, 0 );
			t.Init( 0, 1, 0 );
			return;
		}
		s = ToVector( ( e1 * dv2 - e2 * dv1 ) / det );
		t = ToVector( ( e2 * du1 - e1 * du2 ) / det );
		VectorNormalize( s );
		VectorNormalize( t );
	}

	// Each luxel whose centre a triangle covers takes its point there; luxels around the triangle up to a luxel away
	// that nothing covers take the triangle's nearest point. Into a surface with a sample for every luxel, and covered
	// marking the ones that got one: 2 on a triangle, 1 beside one.
	// A centre within half a luxel of an edge where the surface ends takes its point half a luxel in from it instead, as
	// vrad keeps samples inside a face: right on the edge, it's often at the foot of what the surface meets (the ground
	// at a road's side), shaded there and nowhere else, and the luxel stands for all round it
	void PlaceMeshSamples( Surface &surface, const gmxmap::Mesh &mesh, std::vector<char> &covered )
	{
		std::vector<float> distance( surface.Luxels(), 1e30f );
		covered.assign( surface.Luxels(), 0 );
		struct Corners
		{
			const gmxmap::Vertex *v[3];
			std::uint32_t index[3];
			DVector p[3];
			Vector2D luxel[3];
			Vector s, t;
			float area;
		};
		auto corners = [&]( std::uint32_t k, Corners &c ) {
			float uv[3][2];
			for ( int n = 0; n < 3; n++ )
			{
				c.index[n] = g_pWorld->indices[mesh.indexFirst + k + n];
				c.v[n] = &g_pWorld->vertices[mesh.vertexFirst + c.index[n]];
				c.p[n] = surface.corner + DVector( c.v[n]->position[0], c.v[n]->position[1], c.v[n]->position[2] );
				c.luxel[n] = Vector2D( c.v[n]->luxel[0], c.v[n]->luxel[1] );
				uv[n][0] = c.v[n]->uv[0];
				uv[n][1] = c.v[n]->uv[1];
			}
			TextureAxes( c.p, uv, c.s, c.t );
			const Vector2D &a = c.luxel[0], &b = c.luxel[1], &d = c.luxel[2];
			c.area = ( b.x - a.x ) * ( d.y - a.y ) - ( d.x - a.x ) * ( b.y - a.y );
			return fabs( c.area ) >= 1e-6f;
		};
		auto weights = [&]( const Corners &c, const Vector2D &q, float &w0, float &w1, float &w2 ) {
			const Vector2D &a = c.luxel[0], &b = c.luxel[1], &d = c.luxel[2];
			w1 = ( ( q.x - a.x ) * ( d.y - a.y ) - ( d.x - a.x ) * ( q.y - a.y ) ) / c.area;
			w2 = ( ( b.x - a.x ) * ( q.y - a.y ) - ( q.x - a.x ) * ( b.y - a.y ) ) / c.area;
			w0 = 1.0f - w1 - w2;
		};
		auto place = [&]( int luxel, const Corners &c, float c0, float c1, float c2 ) {
			surface.positions[luxel] = c.p[0] * c0 + c.p[1] * c1 + c.p[2] * c2;
			Vector normal = Unpacked( c.v[0]->normal ) * c0 + Unpacked( c.v[1]->normal ) * c1 + Unpacked( c.v[2]->normal ) * c2;
			VectorNormalize( normal );
			surface.normals[luxel] = normal;
			if ( surface.colourInLight )
				surface.colours[luxel] = ColourOf( c.v[0]->colour ) * c0 + ColourOf( c.v[1]->colour ) * c1 + ColourOf( c.v[2]->colour ) * c2;
			if ( surface.bumped )
				SetBumpNormals( surface, luxel, c.s, c.t );
		};
		auto box = [&]( const Corners &c, int &x0, int &y0, int &x1, int &y1 ) {
			const Vector2D &a = c.luxel[0], &b = c.luxel[1], &d = c.luxel[2];
			x0 = (std::max)( (int)floor( (std::min)( { a.x, b.x, d.x } ) ) - 1, 0 );
			y0 = (std::max)( (int)floor( (std::min)( { a.y, b.y, d.y } ) ) - 1, 0 );
			x1 = (std::min)( (int)ceil( (std::max)( { a.x, b.x, d.x } ) ) + 1, surface.width - 1 );
			y1 = (std::min)( (int)ceil( (std::max)( { a.y, b.y, d.y } ) ) + 1, surface.height - 1 );
		};

		// the edges only one triangle has
		std::unordered_map<std::uint64_t, int> edgeUses;
		auto edgeKey = []( std::uint32_t a, std::uint32_t b ) { return ( std::uint64_t( (std::min)( a, b ) ) << 32 ) | (std::max)( a, b ); };
		for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
		{
			for ( int n = 0; n < 3; n++ )
				edgeUses[edgeKey( g_pWorld->indices[mesh.indexFirst + k + n], g_pWorld->indices[mesh.indexFirst + k + ( n + 1 ) % 3] )]++;
		}
		// where luxels near those take their point instead, in luxels
		std::vector<Vector2D> inward;
		std::vector<int> moving;

		Corners c;
		for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
		{
			if ( !corners( k, c ) )
				continue;
			int x0, y0, x1, y1;
			box( c, x0, y0, x1, y1 );
			for ( int y = y0; y <= y1; y++ )
			{
				for ( int x = x0; x <= x1; x++ )
				{
					Vector2D q( x + 0.5f, y + 0.5f );
					float w0, w1, w2;
					weights( c, q, w0, w1, w2 );
					// outside: the nearest point, by clamping the weights
					float c0 = (std::max)( w0, 0.0f ), c1 = (std::max)( w1, 0.0f ), c2 = (std::max)( w2, 0.0f );
					float sum = c0 + c1 + c2;
					c0 /= sum;
					c1 /= sum;
					c2 /= sum;
					Vector2D nearest = c.luxel[0] * c0 + c.luxel[1] * c1 + c.luxel[2] * c2;
					bool inside = w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f;
					float away = inside ? 0.0f : ( nearest - q ).Length();
					int luxel = y * surface.width + x;
					if ( away > 1.0f || away >= distance[luxel] )
						continue;
					distance[luxel] = away;
					place( luxel, c, c0, c1, c2 );
					covered[luxel] = inside ? 2 : 1;
				}
			}
		}

		// the open edges, each with the way into its triangle, by the luxels within half a luxel of it
		struct OpenEdge
		{
			Vector2D from, along, across;
			float length;
		};
		std::vector<OpenEdge> open;
		std::unordered_map<int, std::vector<int>> nearLuxel;
		for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
		{
			if ( !corners( k, c ) )
				continue;
			for ( int n = 0; n < 3; n++ )
			{
				if ( edgeUses[edgeKey( c.index[n], c.index[( n + 1 ) % 3] )] != 1 )
					continue;
				const Vector2D &e0 = c.luxel[n], &e1 = c.luxel[( n + 1 ) % 3], &opposite = c.luxel[( n + 2 ) % 3];
				OpenEdge edge;
				edge.from = e0;
				edge.along = e1 - e0;
				edge.length = edge.along.Length();
				if ( edge.length < 1e-6f )
					continue;
				edge.along /= edge.length;
				edge.across = Vector2D( -edge.along.y, edge.along.x );
				if ( ( opposite - e0 ).Dot( edge.across ) < 0.0f )
					edge.across = -edge.across;
				const int index = (int)open.size();
				open.push_back( edge );
				const int x0 = (std::max)( (int)floor( (std::min)( e0.x, e1.x ) - 1.0f ), 0 ), x1 = (std::min)( (int)ceil( (std::max)( e0.x, e1.x ) + 1.0f ), surface.width - 1 );
				const int y0 = (std::max)( (int)floor( (std::min)( e0.y, e1.y ) - 1.0f ), 0 ), y1 = (std::min)( (int)ceil( (std::max)( e0.y, e1.y ) + 1.0f ), surface.height - 1 );
				for ( int y = y0; y <= y1; y++ )
				{
					for ( int x = x0; x <= x1; x++ )
						nearLuxel[y * surface.width + x].push_back( index );
				}
			}
		}
		// each luxel on the surface near one: half a luxel in from the nearest
		for ( const auto &[luxel, edges] : nearLuxel )
		{
			if ( covered[luxel] != 2 )
				continue;
			const Vector2D q( luxel % surface.width + 0.5f, luxel / surface.width + 0.5f );
			float nearest = 0.5f;
			Vector2D way( 0, 0 );
			for ( int e : edges )
			{
				const OpenEdge &edge = open[e];
				const float t = std::clamp( ( q - edge.from ).Dot( edge.along ), 0.0f, edge.length );
				const float d = ( q - ( edge.from + edge.along * t ) ).Length();
				if ( d >= nearest )
					continue;
				nearest = d;
				way = edge.across;
			}
			if ( nearest < 0.5f )
			{
				moving.push_back( luxel );
				inward.push_back( q + way * ( 0.5f - nearest ) );
			}
		}
		if ( moving.empty() )
			return;

		// each moved point on whichever triangle has it
		std::vector<int> target( surface.Luxels(), -1 );
		for ( int m = 0; m < (int)moving.size(); m++ )
			target[moving[m]] = m;
		std::vector<char> placed( moving.size(), 0 );
		for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
		{
			if ( !corners( k, c ) )
				continue;
			int x0, y0, x1, y1;
			box( c, x0, y0, x1, y1 );
			// a moved point is at most half a luxel from its luxel
			x0 = (std::max)( x0 - 1, 0 ), y0 = (std::max)( y0 - 1, 0 );
			x1 = (std::min)( x1 + 1, surface.width - 1 ), y1 = (std::min)( y1 + 1, surface.height - 1 );
			for ( int y = y0; y <= y1; y++ )
			{
				for ( int x = x0; x <= x1; x++ )
				{
					int m = target[y * surface.width + x];
					if ( m < 0 || placed[m] )
						continue;
					float w0, w1, w2;
					weights( c, inward[m], w0, w1, w2 );
					if ( w0 < 0.0f || w1 < 0.0f || w2 < 0.0f )
						continue;
					place( moving[m], c, w0, w1, w2 );
					placed[m] = 1;
				}
			}
		}
	}

	// Its samples are found the first time it's placed
	Surface MeshSurface( std::uint32_t m )
	{
		const auto &mesh = g_pWorld->meshes[m];
		Surface surface;
		surface.index = m;
		surface.width = mesh.chartWidth;
		surface.height = mesh.chartHeight;
		surface.bumped = Bumped( mesh.material );
		surface.colourInLight = ( mesh.flags & gmxmap::MeshColourInLight ) != 0;
		surface.reflectivity = ReflectivityOf( mesh.material );
		surface.corner = g_pWorld->meshCorner[m];
		return surface;
	}

	// Up-facing mesh faces this close over the ground, as a road or a floor lies on it, shade the ground under them
	constexpr double BuriedHeight = 64.0;

	// The tiles' meshes' up-facing triangles that block light, by squares seen from above (MarkBuried): mesh, then
	// first index
	struct LyingFaces
	{
		double cell = 512.0;
		std::unordered_map<std::uint64_t, std::vector<std::pair<std::uint32_t, std::uint32_t>>> squares;

		std::uint64_t Square( double x, double y ) const
		{
			return ( std::uint64_t( std::uint32_t( std::int32_t( floor( x / cell ) ) ) ) << 32 ) | std::uint32_t( std::int32_t( floor( y / cell ) ) );
		}
	};
	LyingFaces g_LyingFaces;

	// Whether an up-facing face lies over a point, from a little over it up to BuriedHeight, or reaches within LyingReach
	// of over it: a point on the edge of what lies on it is under it too. Its own surface's count, as ground left under
	// ground
	constexpr double LyingReach = 4.0;
	bool LiesUnder( const DVector &point )
	{
		const auto found = g_LyingFaces.squares.find( g_LyingFaces.Square( point.x, point.y ) );
		if ( found == g_LyingFaces.squares.end() )
			return false;
		const auto &world = *g_pWorld;
		for ( const auto &[m, k] : found->second )
		{
			const auto &mesh = world.meshes[m];
			DVector p[3];
			for ( int n = 0; n < 3; n++ )
			{
				const auto &v = world.vertices[mesh.vertexFirst + world.indices[mesh.indexFirst + k + n]];
				p[n] = world.meshCorner[m] + DVector( v.position[0], v.position[1], v.position[2] );
			}
			const double denominator = ( p[1].y - p[2].y ) * ( p[0].x - p[2].x ) + ( p[2].x - p[1].x ) * ( p[0].y - p[2].y );
			if ( fabs( denominator ) < 1e-12 )
				continue;
			const double w0 = ( ( p[1].y - p[2].y ) * ( point.x - p[2].x ) + ( p[2].x - p[1].x ) * ( point.y - p[2].y ) ) / denominator;
			const double w1 = ( ( p[2].y - p[0].y ) * ( point.x - p[2].x ) + ( p[0].x - p[2].x ) * ( point.y - p[2].y ) ) / denominator;
			const double w2 = 1.0 - w0 - w1;
			// the triangle's nearest point seen from above, by clamping the weights
			double c0 = (std::max)( w0, 0.0 ), c1 = (std::max)( w1, 0.0 ), c2 = (std::max)( w2, 0.0 );
			const double sum = c0 + c1 + c2;
			c0 /= sum, c1 /= sum, c2 /= sum;
			const DVector nearest = p[0] * c0 + p[1] * c1 + p[2] * c2;
			if ( ( nearest.x - point.x ) * ( nearest.x - point.x ) + ( nearest.y - point.y ) * ( nearest.y - point.y ) > LyingReach * LyingReach )
				continue;
			const double over = nearest.z - point.z;
			if ( over > 0.25 && over <= BuriedHeight )
				return true;
		}
		return false;
	}

	void PlaceMesh( Surface &surface )
	{
		Surface whole;
		whole.width = surface.width;
		whole.height = surface.height;
		whole.bumped = surface.bumped;
		whole.colourInLight = surface.colourInLight;
		whole.corner = surface.corner;
		Allocate( whole, whole.Luxels() );
		std::vector<char> covered;
		PlaceMeshSamples( whole, g_pWorld->meshes[surface.index], covered );

		// only the covered luxels' samples are kept
		if ( surface.slots.empty() )
		{
			surface.slots.assign( surface.Luxels(), -1 );
			for ( int luxel = 0; luxel < surface.Luxels(); luxel++ )
			{
				if ( covered[luxel] )
				{
					surface.slots[luxel] = (std::int32_t)surface.luxels.size();
					surface.luxels.push_back( luxel );
				}
			}
			// the luxels off its triangles take their light from those on them (FillBuried): their samples sit on an edge,
			// often where something meets it and shades it, as the ground under a road's edge, and filtering spreads that
			// over the surface
			if ( std::find( covered.begin(), covered.end(), 2 ) != covered.end() )
			{
				surface.buried.assign( surface.Luxels(), 1 );
				for ( int luxel = 0; luxel < surface.Luxels(); luxel++ )
					surface.buried[luxel] = covered[luxel] != 2;
				// and those facing up with something lying on them, as the ground left under a road
				for ( int luxel = 0; luxel < surface.Luxels(); luxel++ )
				{
					if ( covered[luxel] == 2 && whole.normals[luxel].z >= 0.5f && LiesUnder( whole.positions[luxel] ) )
						surface.buried[luxel] = 1;
				}
			}
		}
		Allocate( surface, (int)surface.luxels.size() );
		double lift = g_pWorld->meshLift[surface.index];
		for ( int sample = 0; sample < surface.samples; sample++ )
		{
			int luxel = surface.luxels[sample];
			surface.positions[sample] = whole.positions[luxel] + ToDVector( whole.normals[luxel] ) * lift;
			surface.normals[sample] = whole.normals[luxel];
			if ( surface.colourInLight )
				surface.colours[sample] = whole.colours[luxel];
			for ( int k = 0; k < NUM_BUMP_VECTS && surface.bumped; k++ )
				surface.bumpNormals[(std::size_t)sample * NUM_BUMP_VECTS + k] = whole.bumpNormals[(std::size_t)luxel * NUM_BUMP_VECTS + k];
		}
	}

	// A surface's samples' positions and normals, for as long as it's lit
	void Place( Surface &surface )
	{
		if ( surface.chunk )
			PlaceChunk( surface );
		else
			PlaceMesh( surface );
	}

	void Release( Surface &surface )
	{
		Drop( surface.positions );
		Drop( surface.normals );
		Drop( surface.bumpNormals );
		Drop( surface.colours );
	}

	// Places a surface once, for the luxels its triangles cover and its stray samples
	void ThreadMeasure( int iThread, int s )
	{
		Surface &surface = g_pWorld->surfaces[s];
		Place( surface );
		for ( int sample = 0; sample < surface.samples; sample++ )
		{
			// a ray from nowhere, or every way, would walk the whole scene
			const DVector &position = surface.positions[sample];
			const Vector &normal = surface.normals[sample];
			if ( !std::isfinite( position.x ) || !std::isfinite( position.y ) || !std::isfinite( position.z ) || !std::isfinite( normal.x ) ||
				!std::isfinite( normal.y ) || !std::isfinite( normal.z ) || normal.LengthSqr() < 0.5f )
				surface.stray.push_back( sample );
		}
		Release( surface );
	}

	// RunThreadsOnIndividual without its pacifier, for work in batches
	void RunQuietly( int count, ThreadWorkerFn fn )
	{
		SuppressPacifier( true );
		RunThreadsOnIndividual( count, false, fn );
		SuppressPacifier( false );
	}

	// vrad's pacifier over batches. RunThreadsOn starts that one again each run
	class Progress
	{
	public:
		explicit Progress( const char *name )
		{
			Msg( "%-20s ", name );
		}

		void To( double done )
		{
			int now = std::clamp( (int)( done * 40.0 ), drawn_, 40 );
			for ( ; drawn_ < now; )
			{
				drawn_++;
				if ( drawn_ % 4 == 0 )
					Msg( "%d", drawn_ / 4 );
				else if ( drawn_ != 40 )
					Msg( "." );
			}
		}

		void End()
		{
			To( 1.0 );
			Msg( "\n" );
		}

	private:
		int drawn_ = -1;
	};

	// the first surface of the batch the threads work on
	std::size_t g_BatchFirst = 0;

	void ThreadPlace( int iThread, int s )
	{
		Place( g_pWorld->surfaces[g_BatchFirst + s] );
	}

	void PlaceBatch( std::size_t first, std::size_t last )
	{
		g_BatchFirst = first;
		RunQuietly( (int)( last - first ), ThreadPlace );
	}

	// Calls f(first, last) for runs of surfaces of about BatchSamples samples in all, each run placed for it and let go after
	template <class F>
	void InBatches( const char *name, F f )
	{
		auto &surfaces = g_pWorld->surfaces;
		std::size_t total = 0, done = 0;
		for ( const auto &surface : surfaces )
			total += surface.samples;
		Progress progress( name );
		for ( std::size_t first = 0, last = 0; first < surfaces.size(); first = last )
		{
			std::size_t samples = 0;
			for ( last = first; last < surfaces.size() && ( last == first || samples + surfaces[last].samples <= BatchSamples ); last++ )
				samples += surfaces[last].samples;
			PlaceBatch( first, last );
			f( first, last );
			for ( std::size_t s = first; s < last; s++ )
				Release( surfaces[s] );
			done += samples;
			progress.To( total ? (double)done / total : 1.0 );
		}
		progress.End();
	}

	// ---- reading light back where a ray lands

	Vector TotalAt( const Surface &surface, int sample )
	{
		Vector light = surface.bounced.empty() ? Vector( 0, 0, 0 ) : surface.bounced[sample];
		if ( !surface.lit.empty() )
			light += surface.lit[sample];
		return light;
	}

	// Bilinear over the luxels, leaving out uncovered ones. u and v in luxels, centres at integers
	Vector LightAtLuxel( const Surface &surface, double u, double v )
	{
		u = std::clamp( u, 0.0, surface.width - 1.0 );
		v = std::clamp( v, 0.0, surface.height - 1.0 );
		int i = (std::min)( (int)u, surface.width - 2 ), j = (std::min)( (int)v, surface.height - 2 );
		i = (std::max)( i, 0 );
		j = (std::max)( j, 0 );
		double fu = u - i, fv = v - j;
		Vector sum( 0, 0, 0 );
		double weight = 0.0;
		for ( int k = 0; k < 4; k++ )
		{
			int x = (std::min)( i + ( k & 1 ), surface.width - 1 ), y = (std::min)( j + ( k >> 1 ), surface.height - 1 );
			int sample = surface.SlotOf( y * surface.width + x );
			if ( sample < 0 )
				continue;
			double w = ( k & 1 ? fu : 1.0 - fu ) * ( k >> 1 ? fv : 1.0 - fv );
			sum += TotalAt( surface, sample ) * (float)w;
			weight += w;
		}
		return weight > 0.0 ? sum * (float)( 1.0 / weight ) : sum;
	}

	// The light a triangle's surface holds at a point on it, and the surface's normal there
	bool LightOnTriangle( const Triangle &triangle, const DVector &point, Vector &light, Vector &normal )
	{
		if ( triangle.surface == None )
			return false;
		const Surface &surface = g_pWorld->surfaces[triangle.surface];
		if ( surface.chunk )
		{
			const auto &chunk = g_pWorld->chunks[surface.index];
			double cells = HeightmapOf( surface.index ).chunkCells;
			DVector local = LocalOf( HeightmapOf( surface.index ), point );
			light = LightAtLuxel( surface, ( local.x - chunk.x * cells ) / surface.cellsPerLuxel, ( local.y - chunk.y * cells ) / surface.cellsPerLuxel );
			normal = GroundNormal( chunk.heightmap, local.x, local.y );
			return true;
		}
		const gmxmap::Vertex *v[3];
		DVector p[3];
		for ( int n = 0; n < 3; n++ )
		{
			v[n] = &g_pWorld->vertices[triangle.vertex[n]];
			p[n] = surface.corner + DVector( v[n]->position[0], v[n]->position[1], v[n]->position[2] );
		}
		DVector e1 = p[1] - p[0], e2 = p[2] - p[0], d = point - p[0];
		double d11 = e1.Dot( e1 ), d12 = e1.Dot( e2 ), d22 = e2.Dot( e2 ), d1 = d.Dot( e1 ), d2 = d.Dot( e2 );
		double denominator = d11 * d22 - d12 * d12;
		if ( fabs( denominator ) < 1e-12 )
			return false;
		double w1 = ( d22 * d1 - d12 * d2 ) / denominator, w2 = ( d11 * d2 - d12 * d1 ) / denominator, w0 = 1.0 - w1 - w2;
		double u = v[0]->luxel[0] * w0 + v[1]->luxel[0] * w1 + v[2]->luxel[0] * w2 - 0.5;
		double vv = v[0]->luxel[1] * w0 + v[1]->luxel[1] * w1 + v[2]->luxel[1] * w2 - 0.5;
		light = LightAtLuxel( surface, u, vv );
		normal = Unpacked( v[0]->normal ) * (float)w0 + Unpacked( v[1]->normal ) * (float)w1 + Unpacked( v[2]->normal ) * (float)w2;
		VectorNormalize( normal );
		return true;
	}

	// What four rays from points in a frame land on: the light they bring back, reflected, and whether each left the
	// world (missed) or hit the back of a surface (inside), and how far each went. They pass through the triangles with
	// id skip
	void Gather4( const DVector &frame, const FourRays &rays, float maxDistance, Vector out[4], bool missed[4], bool inside[4], int32 skip = -1,
		float distances[4] = nullptr )
	{
		TraceWorldResult result;
		g_TraceWorld.Trace4Rays( frame, rays, Four_Zeros, ReplicateX4( maxDistance ), &result, skip );
		for ( int k = 0; k < 4; k++ )
		{
			out[k].Init( 0, 0, 0 );
			missed[k] = false;
			inside[k] = false;
			if ( result.m_Result.HitIds[k] == -1 || !result.m_pEnv[k] )
			{
				missed[k] = true;
				continue;
			}
			int32 id = result.m_pEnv[k]->OptimizedTriangleList[result.m_Result.HitIds[k]].m_Data.m_IntersectData.m_nTriangleID;
			if ( id & TRACE_ID_STATICPROP )
				continue;
			const Triangle &triangle = g_pWorld->triangles[TriangleOfRayId( id )];
			Vector direction = rays.direction.Vec( k );
			float distance = SubFloat( result.m_Result.HitDistance, k );
			if ( distances )
				distances[k] = distance;
			DVector point = frame + ToDVector( rays.origin.Vec( k ) + direction * distance );
			Vector light, normal;
			if ( !LightOnTriangle( triangle, point, light, normal ) )
				continue;
			if ( DotProduct( normal, direction ) > 0.0f )
			{
				inside[k] = true;
				continue;
			}
			const Surface &surface = g_pWorld->surfaces[triangle.surface];
			VectorMultiply( light, surface.reflectivity, out[k] );
		}
	}

	std::vector<Vector> HemisphereSamples( int count )
	{
		std::vector<Vector> samples;
		HaltonSequenceGenerator_t first( 2 ), second( 3 );
		for ( int k = 0; k < count; k++ )
		{
			float u1 = first.NextValue(), u2 = second.NextValue();
			float r = sqrt( u1 ), phi = 2.0f * M_PI_F * u2;
			samples.push_back( Vector( r * cos( phi ), r * sin( phi ), sqrt( (std::max)( 1.0f - u1, 0.0f ) ) ) );
		}
		return samples;
	}

	// The light bounced onto a point facing normal: the mean of what cosine weighted rays bring back
	Vector GatherBounce( const DVector &point, const Vector &normal )
	{
		const auto &samples = g_pWorld->hemisphere;
		int rays = (int)samples.size();
		Vector tangent, binormal;
		VectorVectors( normal, tangent, binormal );
		DVector start = point + ToDVector( normal ) * SampleNudge;
		DVector frame = FrameOrigin( start );
		Vector local = ToLocal( start, frame );
		Vector sum( 0, 0, 0 );
		for ( int k = 0; k < rays; k += 4 )
		{
			FourRays four;
			four.origin.DuplicateVector( local );
			Vector directions[4];
			for ( int n = 0; n < 4; n++ )
			{
				const Vector &s = samples[(std::min)( k + n, rays - 1 )];
				directions[n] = tangent * s.x + binormal * s.y + normal * s.z;
			}
			four.direction.LoadAndSwizzle( directions[0], directions[1], directions[2], directions[3] );
			Vector light[4];
			bool missed[4], inside[4];
			Gather4( frame, four, MAX_TRACE_LENGTH, light, missed, inside );
			for ( int n = 0; n < 4 && k + n < rays; n++ )
				sum += light[n];
		}
		return sum * ( 1.0f / rays );
	}

	// ---- direct light

	// While the lightmaps are lit for a RealtimeSun map: the game draws the sun's direct light itself
	bool g_bSkipDirectSun = false;

	// Adds the lights' light on up to four of a surface's samples, all in one frame
	void LightSamples( Surface &surface, const int *samples, int count, int iThread )
	{
		DVector frame = FrameOrigin( surface.positions[samples[0]] );
		Vector points[4], normals[NUM_BUMP_VECTS + 1][4];
		for ( int n = 0; n < 4; n++ )
		{
			int sample = samples[(std::min)( n, count - 1 )];
			points[n] = ToLocal( surface.positions[sample] + ToDVector( surface.normals[sample] ) * SampleNudge, frame );
			normals[0][n] = surface.normals[sample];
			for ( int k = 0; k < NUM_BUMP_VECTS && surface.bumped; k++ )
				normals[k + 1][n] = surface.bumpNormals[(std::size_t)sample * NUM_BUMP_VECTS + k];
		}
		FourVectors position;
		position.LoadAndSwizzle( points[0], points[1], points[2], points[3] );
		FourVectors fourNormals[NUM_BUMP_VECTS + 1];
		int maps = surface.Maps();
		for ( int k = 0; k < maps; k++ )
			fourNormals[k].LoadAndSwizzle( normals[k][0], normals[k][1], normals[k][2], normals[k][3] );

		for ( directlight_t *dl = activelights; dl != NULL; dl = dl->next )
		{
			if ( g_bSkipDirectSun && dl->light.type == emit_skylight )
				continue;
			SSE_sampleLightOutput_t out;
			GatherSampleLightSSE( frame, out, dl, -1, position, fourNormals, maps, iThread, 0, -1, 0.0f );
			auto &light = surface.direct[dl->light.style];
			if ( light.empty() )
				light.assign( (std::size_t)surface.samples * maps, Vector( 0, 0, 0 ) );
			for ( int n = 0; n < count; n++ )
			{
				float falloff = SubFloat( out.m_flFalloff, n );
				for ( int k = 0; k < maps; k++ )
					light[(std::size_t)k * surface.samples + samples[n]] += dl->light.intensity * ( falloff * SubFloat( out.m_flDot[k], n ) );
			}
		}
	}

	void ThreadDirect( int iThread, int s )
	{
		Surface &surface = g_pWorld->surfaces[g_BatchFirst + s];
		int batch[4];
		int count = 0;
		DVector frame;
		for ( int sample = 0; sample < surface.samples; sample++ )
		{
			DVector at = FrameOrigin( surface.positions[sample] );
			if ( count > 0 && ( count == 4 || at != frame ) )
			{
				LightSamples( surface, batch, count, iThread );
				count = 0;
			}
			frame = at;
			batch[count++] = sample;
		}
		if ( count > 0 )
			LightSamples( surface, batch, count, iThread );
	}

	void ThreadBounce( int iThread, int s )
	{
		Surface &surface = g_pWorld->surfaces[g_BatchFirst + s];
		surface.gathered.assign( surface.samples, Vector( 0, 0, 0 ) );
		for ( int sample = 0; sample < surface.samples; sample++ )
			surface.gathered[sample] = GatherBounce( surface.positions[sample], surface.normals[sample] );
	}

#ifdef GMX_VRAD_GPU
	// ---- light on the GPU

	// The GPU can't light the map: on the CPU with -allowcpufallback, stopping otherwise
	void CpuFallback( PRINTF_FORMAT_STRING const char *pszWhy, ... )
	{
		char szWhy[1024];
		va_list args;
		va_start( args, pszWhy );
		V_vsnprintf( szWhy, sizeof( szWhy ), pszWhy, args );
		va_end( args );
		if ( !g_bGmxAllowCpuFallback )
			Error( "GMX: %s. -allowcpufallback lights on the CPU instead, -nogpu on the CPU from the start\n", szWhy );
		Msg( "GMX: %s, lighting on the CPU\n", szWhy );
	}

	// What the GPU's direct light leaves out: 3D skyboxes, texture shadows and quake lights
	bool GpuLightsAll()
	{
		if ( ( num_sky_cameras > 0 && !g_bNoSkyRecurse ) || g_bTextureShadows )
			return false;
		for ( directlight_t *dl = activelights; dl != NULL; dl = dl->next )
		{
			if ( dl->light.type == emit_quakelight )
				return false;
		}
		return true;
	}

	// The active lights by style, as the GPU has them
	void GpuLights( std::map<int, std::vector<gmxgpu::Light>> &lights, std::map<int, std::vector<float>> &directions )
	{
		for ( directlight_t *dl = activelights; dl != NULL; dl = dl->next )
		{
			gmxgpu::Light light{};
			auto &rays = directions[dl->light.style];
			light.directionFirst = (std::uint32_t)( rays.size() / 4 );
			auto addRay = [&]( Vector way, float reach ) {
				rays.insert( rays.end(), { way.x, way.y, way.z, reach } );
				light.directionCount++;
			};
			switch ( dl->light.type )
			{
			case emit_skylight:
			{
				light.type = gmxgpu::LightType::Sun;
				// GatherSampleSkyLightSSE's rays
				float extent = dl->m_bHasSunAngularExtent ? dl->m_flSunAngularExtent : g_SunAngularExtent;
				int count = 1;
				if ( extent > 0.0f )
				{
					count = g_nSunSamplesAreaLight;
					if ( do_fast )
						count /= 4;
				}
				DirectionalSampler_t sampler;
				for ( int d = 0; d < count; d++ )
				{
					Vector delta = dl->light.normal * -MAX_TRACE_LENGTH;
					if ( d )
						delta += sampler.NextValue() * ( MAX_TRACE_LENGTH * extent );
					float reach = VectorNormalize( delta );
					addRay( delta, reach );
				}
				break;
			}
			case emit_skyambient:
			{
				light.type = gmxgpu::LightType::SkyAmbient;
				// GatherSampleAmbientSkySSE's rays
				int count = NUMVERTEXNORMALS;
				if ( do_fast )
					count /= 4;
				else
					count *= g_flSkySampleScale;
				DirectionalSampler_t sampler;
				for ( int d = 0; d < count; d++ )
					addRay( -sampler.NextValue(), MAX_TRACE_LENGTH );
				break;
			}
			case emit_point:
				light.type = gmxgpu::LightType::Point;
				break;
			case emit_spotlight:
				light.type = gmxgpu::LightType::Spot;
				break;
			default:
				light.type = gmxgpu::LightType::Surface;
				break;
			}
			for ( int k = 0; k < 3; k++ )
			{
				light.origin[k] = dl->m_vWorldOrigin[k];
				light.normal[k] = dl->light.normal[k];
				light.intensity[k] = dl->light.intensity[k];
			}
			light.capDistance = dl->m_flCapDist;
			light.exponent = dl->light.exponent;
			light.constantAttenuation = dl->light.constant_attn;
			light.linearAttenuation = dl->light.linear_attn;
			light.quadraticAttenuation = dl->light.quadratic_attn;
			light.stopdot = dl->light.stopdot;
			light.stopdot2 = dl->light.stopdot2;
			light.startFade = dl->m_flStartFadeDistance;
			light.endFade = dl->m_flEndFadeDistance;
			lights[dl->light.style].push_back( light );
		}
	}

	struct Gpu
	{
		std::unique_ptr<gmxgpu::Tracer> tracer;
		// whether it lights directly too (GpuLightsAll), and the lights by style
		bool direct = false;
		std::map<int, std::vector<gmxgpu::Light>> lights;
		std::map<int, std::vector<float>> directions;
		// by surface, its first sample in the light buffer
		std::vector<std::uint32_t> lightOffset;
		std::size_t lightSamples = 0;
		// the stray samples' places in the light buffer, in order, and by each the bounce samples before it
		std::vector<std::uint32_t> stray;
		std::vector<std::uint32_t> strayAfter;
		std::vector<float> hemisphere;

		// The surface a place in the light buffer is in
		std::size_t SurfaceAt( std::size_t at ) const
		{
			return std::upper_bound( lightOffset.begin(), lightOffset.end(), at ) - lightOffset.begin() - 1;
		}

		// A bounce sample's place in the light buffer. The stray samples aren't bounce samples
		std::size_t PlaceOf( std::size_t sample ) const
		{
			return sample + ( std::upper_bound( strayAfter.begin(), strayAfter.end(), sample ) - strayAfter.begin() );
		}
	};

	// Bounce samples first to first + count, their surfaces placed for it
	void GpuSamples( const Gpu &gpu, std::size_t first, std::size_t count, gmxgpu::Sample *out )
	{
		auto &surfaces = g_pWorld->surfaces;
		std::size_t at = gpu.PlaceOf( first );
		std::size_t from = gpu.SurfaceAt( at ), to = gpu.SurfaceAt( gpu.PlaceOf( first + count - 1 ) ) + 1;
		PlaceBatch( from, to );
		auto stray = std::lower_bound( gpu.stray.begin(), gpu.stray.end(), (std::uint32_t)at );
		std::size_t s = from;
		for ( std::size_t n = 0; n < count; n++, at++ )
		{
			while ( stray != gpu.stray.end() && *stray == at )
			{
				at++;
				stray++;
			}
			while ( at >= gpu.lightOffset[s] + surfaces[s].samples )
				s++;
			const auto &surface = surfaces[s];
			int sample = (int)( at - gpu.lightOffset[s] );
			for ( int k = 0; k < 3; k++ )
			{
				out[n].position[k] = surface.positions[sample][k];
				out[n].normal[k] = surface.normals[sample][k];
			}
		}
		for ( s = from; s < to; s++ )
			Release( surfaces[s] );
	}

	// The heightmap chunks that have surfaces, for the GPU to walk. Throws where the GPU fails
	void GpuGround( gmxgpu::Tracer &tracer )
	{
		const auto &world = *g_pWorld;
		std::vector<gmxgpu::GroundChunk> chunks;
		std::vector<float> heights;
		std::vector<std::uint32_t> holes;
		for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
		{
			if ( world.chunkTriangle[c] == None )
				continue;
			const auto &chunk = world.chunks[c];
			const auto &h = HeightmapOf( c );
			const auto &level = world.chunkViews[c].levels[0];
			std::uint32_t cells = h.chunkCells;
			gmxgpu::GroundChunk out{};
			DVector origin = PointWorld( h, chunk.x * (double)cells, chunk.y * (double)cells, chunk.base );
			for ( int k = 0; k < 3; k++ )
			{
				out.origin[k] = origin[k];
				out.x[k] = h.axes[0][k] * h.spacing[0];
				out.y[k] = h.axes[1][k] * h.spacing[1];
				out.up[k] = h.axes[2][k];
			}
			out.cells = cells;
			out.heightMin = chunk.heightMin;
			out.heightMax = chunk.heightMax;
			out.lookup = world.chunkTriangle[c];
			out.heightFirst = (std::uint32_t)heights.size();
			for ( std::uint32_t j = 0; j <= cells; j++ )
			{
				for ( std::uint32_t i = 0; i <= cells; i++ )
					heights.push_back( (float)( level.Steps( i, j ) * h.heightStep ) );
			}
			// the walker passes over a cut cell as a hole: its triangles are in the scene's
			const auto &view = world.chunkViews[c];
			out.holeFirst = gmxgpu::None;
			if ( level.holes || view.cutCellCount )
			{
				out.holeFirst = (std::uint32_t)holes.size();
				holes.resize( holes.size() + ( (std::size_t)cells * cells + 31 ) / 32 );
				for ( std::uint32_t j = 0; j < cells; j++ )
				{
					for ( std::uint32_t i = 0; i < cells; i++ )
					{
						std::uint32_t bit = j * cells + i;
						if ( ( level.holes && level.Hole( i, j ) ) || view.Cut( i, j ) )
							holes[out.holeFirst + bit / 32] |= 1u << ( bit % 32 );
					}
				}
			}
			if ( heights.size() > 0xFFFFFFFFull )
				throw std::runtime_error( "too many heights for the GPU" );
			chunks.push_back( out );
		}
		tracer.SetGround( chunks, heights, holes );
	}

	std::unique_ptr<Gpu> MakeGpu()
	{
		auto &world = *g_pWorld;
		std::string why;
		auto gpu = std::make_unique<Gpu>();
		gpu->tracer = gmxgpu::Tracer::Create( why );
		if ( !gpu->tracer )
		{
			CpuFallback( "no GPU (%s)", why.c_str() );
			return nullptr;
		}
		Msg( "GMX: lighting on %s\n", gpu->tracer->DeviceName().c_str() );
		gpu->direct = GpuLightsAll();
		if ( gpu->direct )
			GpuLights( gpu->lights, gpu->directions );

		std::vector<gmxgpu::LookupTriangle> lookupTriangles( world.triangles.size() );
		for ( std::size_t t = 0; t < world.triangles.size(); t++ )
		{
			lookupTriangles[t].surface = world.triangles[t].surface;
			for ( int n = 0; n < 3; n++ )
				lookupTriangles[t].vertex[n] = world.triangles[t].vertex[n];
		}
		// a chunk's: no vertices, then its place among GpuGround's chunks, for the triangles of its cut cells
		std::uint32_t walked = 0;
		for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
		{
			if ( world.chunkTriangle[c] != None )
				lookupTriangles[world.chunkTriangle[c]].vertex[1] = walked++;
		}
		std::vector<gmxgpu::LookupSurface> surfaces( world.surfaces.size() );
		std::size_t chartLuxels = 0;
		for ( const auto &surface : world.surfaces )
		{
			chartLuxels += surface.Luxels();
			gpu->lightSamples += surface.samples;
		}
		if ( gpu->lightSamples > 0xFFFFFFFFull / 3 || chartLuxels >= 0xFFFFFFFFull )
		{
			CpuFallback( "too many luxels for the GPU" );
			return nullptr;
		}
		std::vector<std::uint32_t> slots;
		slots.reserve( chartLuxels );
		std::uint32_t sampleOffset = 0;
		for ( std::size_t s = 0; s < world.surfaces.size(); s++ )
		{
			const auto &surface = world.surfaces[s];
			auto &out = surfaces[s];
			out.slotOffset = (std::uint32_t)slots.size();
			out.width = surface.width;
			out.height = surface.height;
			for ( int k = 0; k < 3; k++ )
				out.reflectivity[k] = surface.reflectivity[k];
			for ( int luxel = 0; luxel < surface.Luxels(); luxel++ )
			{
				int sample = surface.SlotOf( luxel );
				slots.push_back( sample < 0 ? gmxgpu::None : sampleOffset + (std::uint32_t)sample );
			}
			gpu->lightOffset.push_back( sampleOffset );
			for ( int sample : surface.stray )
			{
				gpu->strayAfter.push_back( sampleOffset + (std::uint32_t)sample - (std::uint32_t)gpu->stray.size() );
				gpu->stray.push_back( sampleOffset + (std::uint32_t)sample );
			}
			sampleOffset += (std::uint32_t)surface.samples;
		}
		if ( !gpu->stray.empty() )
			Warning( "GMX: %zu luxels have no position or normal, and take no bounced light\n", gpu->stray.size() );
		std::vector<gmxgpu::LookupVertex> vertices( world.vertices.size() );
		for ( std::size_t v = 0; v < world.vertices.size(); v++ )
		{
			vertices[v].luxel[0] = world.vertices[v].luxel[0];
			vertices[v].luxel[1] = world.vertices[v].luxel[1];
			Vector normal = Unpacked( world.vertices[v].normal );
			for ( int k = 0; k < 3; k++ )
				vertices[v].normal[k] = normal[k];
		}
		for ( const auto &h : world.hemisphere )
			gpu->hemisphere.insert( gpu->hemisphere.end(), { h.x, h.y, h.z } );
		try
		{
			gpu->tracer->SetScene( world.traced, lookupTriangles, surfaces, vertices, slots );
			// the GPU holds them from here
			Drop( world.traced );
			Drop( slots );
			GpuGround( *gpu->tracer );
			if ( world.bounces > 0 )
			{
				const Gpu *at = gpu.get();
				gpu->tracer->SetSamples( gpu->lightSamples - gpu->stray.size(),
					[at]( std::size_t first, std::size_t count, gmxgpu::Sample *out ) { GpuSamples( *at, first, count, out ); } );
			}
		}
		catch ( const std::exception &e )
		{
			CpuFallback( "the GPU can't hold the scene (%s)", e.what() );
			return nullptr;
		}
		return gpu;
	}

	// The light on every sample, for the GPU to read where rays land. Throws where the GPU fails
	void GpuSetLight( Gpu &gpu )
	{
		gpu.tracer->SetLight( gpu.lightSamples, [&gpu]( std::size_t first, std::size_t count, float *out ) {
			auto &surfaces = g_pWorld->surfaces;
			std::size_t s = gpu.SurfaceAt( first ), at = first;
			for ( std::size_t n = 0; n < count; n++, at++ )
			{
				while ( at >= gpu.lightOffset[s] + surfaces[s].samples )
					s++;
				Vector total = TotalAt( surfaces[s], (int)( at - gpu.lightOffset[s] ) );
				out[n * 3] = total.x;
				out[n * 3 + 1] = total.y;
				out[n * 3 + 2] = total.z;
			}
		} );
	}

	// A bounce on the GPU into each surface's bounced light. False when the GPU failed, part way through
	bool GpuGather( Gpu &gpu )
	{
		auto &world = *g_pWorld;
		try
		{
			GpuSetLight( gpu );
			// the GPU has the light it bounces, so the bounce goes over it
			for ( auto &surface : world.surfaces )
				surface.bounced.assign( surface.samples, Vector( 0, 0, 0 ) );
			gpu.tracer->Gather( gpu.hemisphere, (float)SampleNudge, MAX_TRACE_LENGTH, [&gpu, &world]( std::size_t i, const float *light ) {
				std::size_t at = gpu.PlaceOf( i ), s = gpu.SurfaceAt( at );
				world.surfaces[s].bounced[at - gpu.lightOffset[s]].Init( light[0], light[1], light[2] );
			} );
		}
		catch ( const std::exception &e )
		{
			CpuFallback( "the GPU failed (%s)", e.what() );
			return false;
		}
		return true;
	}


	// Direct light on the GPU into the placed surfaces' direct light, a million or so samples at a time. False when the GPU
	// fails
	bool GpuDirect( Gpu &gpu, std::size_t first, std::size_t last )
	{
		const std::size_t Batch = 1 << 20;
		auto &world = *g_pWorld;
		for ( std::size_t s = first; s < last; s++ )
		{
			auto &surface = world.surfaces[s];
			surface.direct.clear();
			for ( const auto &style : gpu.lights )
				surface.direct[style.first].assign( (std::size_t)surface.samples * surface.Maps(), Vector( 0, 0, 0 ) );
		}

		std::vector<gmxgpu::DirectSample> samples;
		std::vector<std::pair<std::uint32_t, int>> placed;
		auto flush = [&]() {
			for ( const auto &style : gpu.lights )
			{
				std::vector<gmxgpu::Light> lights = style.second;
				if ( g_bSkipDirectSun )
					lights.erase( std::remove_if( lights.begin(), lights.end(), []( const gmxgpu::Light &light ) { return light.type == gmxgpu::LightType::Sun; } ),
						lights.end() );
				gpu.tracer->SetLights( lights, gpu.directions[style.first] );
				auto lit = gpu.tracer->Direct( samples, g_bSoftenCosine, EQUAL_EPSILON, DIST_EPSILON );
				for ( std::size_t i = 0; i < placed.size(); i++ )
				{
					auto [s, sample] = placed[i];
					auto &surface = world.surfaces[s];
					auto &light = surface.direct[style.first];
					for ( int k = 0; k < surface.Maps(); k++ )
					{
						const float *c = &lit[i * 12 + k * 3];
						light[(std::size_t)k * surface.samples + sample] += Vector( c[0], c[1], c[2] );
					}
				}
			}
			samples.clear();
			placed.clear();
		};
		try
		{
			for ( std::size_t s = first; s < last; s++ )
			{
				const auto &surface = world.surfaces[s];
				for ( int index = 0; index < surface.samples; index++ )
				{
					gmxgpu::DirectSample sample{};
					DVector at = surface.positions[index] + ToDVector( surface.normals[index] ) * SampleNudge;
					for ( int k = 0; k < 3; k++ )
					{
						sample.position[k] = at[k];
						sample.normals[0][k] = surface.normals[index][k];
					}
					sample.maps = surface.Maps();
					for ( int b = 0; b < NUM_BUMP_VECTS && surface.bumped; b++ )
					{
						for ( int k = 0; k < 3; k++ )
							sample.normals[b + 1][k] = surface.bumpNormals[(std::size_t)index * NUM_BUMP_VECTS + b][k];
					}
					samples.push_back( sample );
					placed.push_back( { (std::uint32_t)s, index } );
					if ( samples.size() == Batch )
						flush();
				}
			}
			if ( !samples.empty() )
				flush();
		}
		catch ( const std::exception &e )
		{
			CpuFallback( "the GPU failed (%s)", e.what() );
			for ( std::size_t s = first; s < last; s++ )
				world.surfaces[s].direct.clear();
			return false;
		}
		return true;
	}
#else
	struct Gpu
	{
	};
#endif

	// The batch's direct light, on the GPU while it lasts
	void DirectBatch( std::size_t first, std::size_t last, std::unique_ptr<Gpu> &gpu )
	{
#ifdef GMX_VRAD_GPU
		if ( gpu && gpu->direct )
		{
			if ( GpuDirect( *gpu, first, last ) )
				return;
			gpu.reset();
		}
#endif
		NeedCpuTracer();
		g_BatchFirst = first;
		RunQuietly( (int)( last - first ), ThreadDirect );
	}

	// ---- instances

	matrix3x4_t InstanceMatrix( const gmxmap::Instance &instance, const DVector &frame )
	{
		Quaternion q( instance.rotation[0], instance.rotation[1], instance.rotation[2], instance.rotation[3] );
		matrix3x4_t m;
		QuaternionMatrix( q, Vector( 0, 0, 0 ), m );
		for ( int r = 0; r < 3; r++ )
		{
			for ( int c = 0; c < 3; c++ )
				m[r][c] *= instance.scale;
			m[r][3] = (float)( instance.origin[r] - frame[r] );
		}
		return m;
	}

	InstanceModel *ModelOf( std::uint32_t model )
	{
		if ( model >= g_pWorld->models.size() || g_pWorld->models[model].kind != gmxmap::StudioModel )
			return nullptr;
		const auto &name = g_pWorld->strings[g_pWorld->models[model].name];
		auto &slot = g_pWorld->instanceModels[name];
		if ( slot )
			return slot->loaded ? slot.get() : nullptr;
		slot = std::make_unique<InstanceModel>();
		if ( !LoadStudioModel( name.c_str(), slot->mdl ) )
			return nullptr;
		slot->hdr = (studiohdr_t *)slot->mdl.Base();
		if ( !LoadVTXFile( name.c_str(), slot->hdr, slot->vtx ) )
			return nullptr;
		// the vertex data, read once here: its cache isn't safe on threads
		for ( int body = 0; body < slot->hdr->numbodyparts; body++ )
		{
			mstudiobodyparts_t *part = slot->hdr->pBodypart( body );
			for ( int m = 0; m < part->nummodels; m++ )
			{
				mstudiomodel_t *studioModel = part->pModel( m );
				for ( int mesh = 0; mesh < studioModel->nummeshes; mesh++ )
					studioModel->pMesh( mesh )->GetVertexData( slot->hdr );
			}
		}
		slot->loaded = true;
		return slot.get();
	}

	// Calls f(position, normal) for each of the model's vertices in the instance's frame, in INSTANCE_LIGHT's order
	template <class F>
	void ForEachVertex( InstanceModel &model, const matrix3x4_t &m, F f )
	{
		for ( int body = 0; body < model.hdr->numbodyparts; body++ )
		{
			mstudiobodyparts_t *part = model.hdr->pBodypart( body );
			for ( int sm = 0; sm < part->nummodels; sm++ )
			{
				mstudiomodel_t *studioModel = part->pModel( sm );
				for ( int mesh = 0; mesh < studioModel->nummeshes; mesh++ )
				{
					mstudiomesh_t *studioMesh = studioModel->pMesh( mesh );
					const mstudio_meshvertexdata_t *data = studioMesh->GetVertexData( model.hdr );
					for ( int v = 0; v < studioMesh->numvertices; v++ )
					{
						Vector position, normal;
						VectorTransform( *data->Position( v ), m, position );
						VectorRotate( *data->Normal( v ), m, normal );
						VectorNormalize( normal );
						f( position, normal );
					}
				}
			}
		}
	}

	// Hands add each of an instance's triangles in the world, when it casts shadows
	template <class F>
	void InstanceTriangles( std::uint32_t i, F add )
	{
		const auto &instance = g_pWorld->instances[i];
		InstanceModel *model = g_pWorld->instanceModel[i];
		if ( !model || !( instance.flags & gmxmap::InstanceCastsShadows ) )
			return;
		DVector origin( instance.origin[0], instance.origin[1], instance.origin[2] );
		matrix3x4_t m = InstanceMatrix( instance, DVector( 0, 0, 0 ) );
		for ( int r = 0; r < 3; r++ )
			m[r][3] = 0.0f;
		OptimizedModel::FileHeader_t *vtx = (OptimizedModel::FileHeader_t *)model->vtx.Base();
		for ( int body = 0; body < model->hdr->numbodyparts; body++ )
		{
			OptimizedModel::BodyPartHeader_t *vtxPart = vtx->pBodyPart( body );
			mstudiobodyparts_t *part = model->hdr->pBodypart( body );
			for ( int sm = 0; sm < part->nummodels; sm++ )
			{
				// the root LOD's strips
				OptimizedModel::ModelLODHeader_t *lod = vtxPart->pModel( sm )->pLOD( 0 );
				mstudiomodel_t *studioModel = part->pModel( sm );
				for ( int mesh = 0; mesh < studioModel->nummeshes; mesh++ )
				{
					mstudiomesh_t *studioMesh = studioModel->pMesh( mesh );
					const mstudio_meshvertexdata_t *data = studioMesh->GetVertexData( model->hdr );
					OptimizedModel::MeshHeader_t *vtxMesh = lod->pMesh( mesh );
					for ( int g = 0; g < vtxMesh->numStripGroups; g++ )
					{
						OptimizedModel::StripGroupHeader_t *group = vtxMesh->pStripGroup( g );
						for ( int k = 0; k + 2 < group->numIndices; k += 3 )
						{
							DVector world[3];
							for ( int n = 0; n < 3; n++ )
							{
								int index = *group->pIndex( k + n );
								Vector local;
								VectorTransform( *data->Position( group->pVertex( index )->origMeshVertID ), m, local );
								world[n] = origin + ToDVector( local );
							}
							add( world[0], world[1], world[2] );
						}
					}
				}
			}
		}
	}

	// As ComputeDirectLightingAtPoint: the lights without a style, each from a point pushed toward it, through the
	// instance's own triangles as through a static prop's. A RealtimeSun map's sun stays out
	Vector InstanceDirect( const DVector &frame, const Vector &position, const Vector &normal, int iThread, std::uint32_t instance )
	{
		Vector color( 0, 0, 0 );
		for ( directlight_t *dl = activelights; dl != NULL; dl = dl->next )
		{
			if ( dl->light.style )
				continue;
			if ( dl->light.type == emit_skylight && g_pWorld->world.lighting == gmxmap::RealtimeSun )
				continue;
			Vector adjusted = position;
			if ( dl->light.type == emit_skyambient )
				adjusted += normal * 4.0f;
			else
			{
				Vector toward = dl->light.type == emit_skylight ? -dl->light.normal : ToLocal( dl->m_vWorldOrigin, frame ) - position;
				VectorNormalize( toward );
				adjusted += toward * 4.0f;
			}
			FourVectors position4, normal4;
			position4.DuplicateVector( adjusted );
			normal4.DuplicateVector( normal );
			SSE_sampleLightOutput_t out;
			GatherSampleLightSSE( frame, out, dl, -1, position4, &normal4, 1, iThread, GATHERLFLAGS_FORCE_FAST, (int)instance, 0.0f );
			color += dl->light.intensity * ( SubFloat( out.m_flFalloff, 0 ) * SubFloat( out.m_flDot[0], 0 ) );
		}
		return color;
	}

	// As ComputeIndirectLightingAtPoint with force_fast, which vrad lights static props' vertices with: rays from the
	// point in DirectionalSampler_t's directions in front of the normal, the light where they land times the surface's
	// reflectivity and 1 / (1 + (distance / 128)^2), summed and divided by the sum of their dots. Rays that leave the
	// world bring nothing: the sky's ambient light is direct light. They pass through the triangles with id skip
	Vector InstanceIndirect( const DVector &frame, const Vector &position, const Vector &normal, int32 skip )
	{
		int count = NUMVERTEXNORMALS / 4;
		DirectionalSampler_t sampler;
		std::vector<Vector> directions;
		float totalDot = 0.0f;
		for ( int j = 0; j < count; j++ )
		{
			Vector direction = sampler.NextValue();
			float dot = DotProduct( normal, direction );
			if ( dot <= EQUAL_EPSILON )
				continue;
			totalDot += dot;
			directions.push_back( direction );
		}
		Vector sum( 0, 0, 0 );
		for ( std::size_t k = 0; k < directions.size(); k += 4 )
		{
			FourRays four;
			four.origin.DuplicateVector( position );
			Vector ways[4];
			for ( std::size_t n = 0; n < 4; n++ )
				ways[n] = directions[(std::min)( k + n, directions.size() - 1 )];
			four.direction.LoadAndSwizzle( ways[0], ways[1], ways[2], ways[3] );
			Vector light[4];
			bool missed[4], inside[4];
			float distances[4] = {};
			Gather4( frame, four, MAX_TRACE_LENGTH, light, missed, inside, skip, distances );
			for ( std::size_t n = 0; n < 4 && k + n < directions.size(); n++ )
			{
				if ( missed[n] )
					continue;
				float scaled = distances[n] / 128.0f;
				sum += light[n] * ( 1.0f / ( 1.0f + scaled * scaled ) );
			}
		}
		return totalDot > 0.0f ? sum * ( 1.0f / totalDot ) : sum;
	}

	void ThreadInstance( int iThread, int i )
	{
		InstanceModel *model = g_pWorld->instanceModel[i];
		const auto &instance = g_pWorld->instances[i];
		if ( !model || ( instance.flags & gmxmap::InstanceNoVertexLight ) )
			return;
		DVector origin( instance.origin[0], instance.origin[1], instance.origin[2] );
		DVector frame = FrameOrigin( origin );
		matrix3x4_t m = InstanceMatrix( instance, frame );
		auto &light = g_pWorld->instanceLight[i];
		ForEachVertex( *model, m, [&]( const Vector &position, const Vector &normal ) {
			Vector color = InstanceDirect( frame, position, normal, iThread, (std::uint32_t)i );
			if ( g_pWorld->bounces > 0 )
				color += InstanceIndirect( frame, position, normal, TRACE_ID_STATICPROP | (int32)i );
			light.push_back( color );
		} );
	}

	// ---- ambient samples

	// Whether a point is inside something: more than two of six rays from it hit the backs of surfaces
	bool InSolid( const DVector &point )
	{
		DVector frame = FrameOrigin( point );
		FourRays four;
		four.origin.DuplicateVector( ToLocal( point, frame ) );
		static const Vector axes[8] = { Vector( 1, 0, 0 ), Vector( -1, 0, 0 ), Vector( 0, 1, 0 ), Vector( 0, -1, 0 ), Vector( 0, 0, 1 ),
			Vector( 0, 0, -1 ), Vector( 0, 0, 1 ), Vector( 0, 0, -1 ) };
		int backs = 0;
		for ( int k = 0; k < 8; k += 4 )
		{
			four.direction.LoadAndSwizzle( axes[k], axes[k + 1], axes[k + 2], axes[k + 3] );
			Vector light[4];
			bool missed[4], inside[4];
			Gather4( frame, four, MAX_TRACE_LENGTH, light, missed, inside );
			for ( int n = 0; n < 4 && k + n < 6; n++ )
				backs += inside[n] ? 1 : 0;
		}
		return backs > 2;
	}

	struct AmbientPoint
	{
		DVector position;
		Vector cube[6];
	};

	std::vector<AmbientPoint> g_AmbientPoints;

	// Where the ambient samples go, leaving out those under the ground
	std::vector<DVector> AmbientPlaces()
	{
		const auto &world = g_pWorld->world;
		std::vector<DVector> points;
		// over the ground, where the game looks for them
		for ( std::uint32_t c = 0; c < g_pWorld->chunks.size(); c++ )
		{
			if ( g_pWorld->chunkSurface[c] == None )
				continue;
			const auto &chunk = g_pWorld->chunks[c];
			const auto &h = HeightmapOf( c );
			double cells = h.chunkCells;
			for ( int j = 0; j < gmxmap::GroundAmbientSide; j++ )
			{
				for ( int i = 0; i < gmxmap::GroundAmbientSide; i++ )
				{
					double u = ( i + 0.5 ) * cells / gmxmap::GroundAmbientSide, v = ( j + 0.5 ) * cells / gmxmap::GroundAmbientSide;
					double ground;
					if ( !CellHeight( c, u, v, ground ) )
						continue;
					for ( double above : gmxmap::GroundAmbientHeights )
						points.push_back( PointWorld( h, chunk.x * cells + u, chunk.y * cells + v, ground + above ) );
				}
			}
		}
		// in each tile, where its content is: a sample in each cell of a TileAmbientSpacing grid that a triangle's box reaches,
		// and in the cell at each instance's middle
		int cells = (std::max)( 1, (int)std::lround( world.tileSize / TileAmbientSpacing ) );
		std::vector<bool> marked( (std::size_t)cells * cells * cells );
		for ( const auto &tile : g_pWorld->tiles )
		{
			if ( !tile.meshCount && !tile.instanceCount )
				continue;
			DVector corner = TileCorner( tile );
			std::fill( marked.begin(), marked.end(), false );
			auto mark = [&]( const DVector &low, const DVector &high ) {
				int from[3], to[3];
				for ( int axis = 0; axis < 3; axis++ )
				{
					from[axis] = std::clamp( (int)std::floor( ( low[axis] - corner[axis] ) / TileAmbientSpacing ), 0, cells - 1 );
					to[axis] = std::clamp( (int)std::floor( ( high[axis] - corner[axis] ) / TileAmbientSpacing ), 0, cells - 1 );
				}
				for ( int z = from[2]; z <= to[2]; z++ )
					for ( int y = from[1]; y <= to[1]; y++ )
						for ( int x = from[0]; x <= to[0]; x++ )
							marked[( (std::size_t)z * cells + y ) * cells + x] = true;
			};
			DVector reach( TileAmbientSpacing * 0.5, TileAmbientSpacing * 0.5, TileAmbientSpacing * 0.5 );
			for ( std::uint32_t m = tile.meshFirst; m < tile.meshFirst + tile.meshCount; m++ )
			{
				const auto &mesh = g_pWorld->meshes[m];
				for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
				{
					DVector low( 1e300, 1e300, 1e300 ), high( -1e300, -1e300, -1e300 );
					for ( int n = 0; n < 3; n++ )
					{
						const float *p = g_pWorld->vertices[mesh.vertexFirst + g_pWorld->indices[mesh.indexFirst + k + n]].position;
						AddPointToBounds( corner + DVector( p[0], p[1], p[2] ), low, high );
					}
					mark( low - reach, high + reach );
				}
			}
			for ( std::uint32_t i = tile.instanceFirst; i < tile.instanceFirst + tile.instanceCount; i++ )
			{
				const auto &instance = g_pWorld->instances[i];
				const auto &model = g_pWorld->models[instance.model];
				DVector middle( instance.origin[0], instance.origin[1],
					instance.origin[2] + ( model.boundsMin[2] + model.boundsMax[2] ) * 0.5 * instance.scale );
				mark( middle, middle );
			}
			for ( int z = 0; z < cells; z++ )
				for ( int y = 0; y < cells; y++ )
					for ( int x = 0; x < cells; x++ )
					{
						if ( marked[( (std::size_t)z * cells + y ) * cells + x] )
							points.push_back( corner + DVector( ( x + 0.5 ) * TileAmbientSpacing, ( y + 0.5 ) * TileAmbientSpacing,
								( z + 0.5 ) * TileAmbientSpacing ) );
					}
		}
		points.erase( std::remove_if( points.begin(), points.end(),
						  []( const DVector &point ) { return UnderGround( point ); } ),
			points.end() );
		points.shrink_to_fit();
		return points;
	}

	void ThreadAmbient( int iThread, int s )
	{
		AmbientPoint &ambient = g_AmbientPoints[s];
		// found solid already
		if ( ambient.position.z < -1e299 )
			return;
		if ( InSolid( ambient.position ) )
		{
			ambient.position.z = -1e300;
			return;
		}
		DVector frame = FrameOrigin( ambient.position );
		Vector local = ToLocal( ambient.position, frame );
		Vector radiance[NUMVERTEXNORMALS];
		for ( int k = 0; k < NUMVERTEXNORMALS; k += 4 )
		{
			FourRays four;
			four.origin.DuplicateVector( local );
			Vector directions[4];
			for ( int n = 0; n < 4; n++ )
				directions[n] = g_anorms[(std::min)( k + n, NUMVERTEXNORMALS - 1 )];
			four.direction.LoadAndSwizzle( directions[0], directions[1], directions[2], directions[3] );
			Vector light[4];
			bool missed[4], inside[4];
			Gather4( frame, four, MAX_TRACE_LENGTH, light, missed, inside );
			for ( int n = 0; n < 4 && k + n < NUMVERTEXNORMALS; n++ )
				radiance[k + n] = missed[n] ? g_pWorld->skyAmbient : light[n];
		}
		// as ComputeAmbientFromSphericalSamples
		static const Vector box[6] = { Vector( 1, 0, 0 ), Vector( -1, 0, 0 ), Vector( 0, 1, 0 ), Vector( 0, -1, 0 ), Vector( 0, 0, 1 ),
			Vector( 0, 0, -1 ) };
		for ( int j = 0; j < 6; j++ )
		{
			float total = 0.0f;
			ambient.cube[j].Init();
			for ( int k = 0; k < NUMVERTEXNORMALS; k++ )
			{
				float c = DotProduct( g_anorms[k], box[j] );
				if ( c > 0.0f )
				{
					total += c;
					ambient.cube[j] += radiance[k] * c;
				}
			}
			ambient.cube[j] *= 1.0f / total;
		}
	}

#ifdef GMX_VRAD_GPU
	// ThreadAmbient on the GPU, after GpuSetLight. False when the GPU fails
	bool GpuAmbient( Gpu &gpu )
	{
		std::vector<std::array<double, 3>> points;
		std::vector<std::size_t> which;
		for ( std::size_t s = 0; s < g_AmbientPoints.size(); s++ )
		{
			const auto &position = g_AmbientPoints[s].position;
			if ( position.z < -1e299 )
				continue;
			points.push_back( { position.x, position.y, position.z } );
			which.push_back( s );
		}
		std::vector<float> directions;
		for ( int k = 0; k < NUMVERTEXNORMALS; k++ )
			directions.insert( directions.end(), { g_anorms[k].x, g_anorms[k].y, g_anorms[k].z } );
		const float sky[3] = { g_pWorld->skyAmbient.x, g_pWorld->skyAmbient.y, g_pWorld->skyAmbient.z };
		std::vector<float> cubes;
		std::vector<char> inside;
		try
		{
			cubes = gpu.tracer->Ambient( points, directions, sky, MAX_TRACE_LENGTH, inside );
		}
		catch ( const std::exception &e )
		{
			CpuFallback( "the GPU failed (%s)", e.what() );
			return false;
		}
		for ( std::size_t i = 0; i < which.size(); i++ )
		{
			auto &ambient = g_AmbientPoints[which[i]];
			if ( inside[i] )
				ambient.position.z = -1e300;
			for ( int j = 0; j < 6; j++ )
				ambient.cube[j].Init( cubes[i * 18 + j * 3], cubes[i * 18 + j * 3 + 1], cubes[i * 18 + j * 3 + 2] );
		}
		return true;
	}
#endif

	gmxmap::ColorRGBExp32 Packed( const Vector &light )
	{
		ColorRGBExp32 color;
		VectorToColorRGBExp32( light, color );
		gmxmap::ColorRGBExp32 out;
		memcpy( &out, &color, sizeof( out ) );
		return out;
	}

	// by cell, z then y then x, its samples
	using AmbientCells = std::map<std::tuple<int, int, int>, std::vector<gmxmap::AmbientSample>>;

	void CollectAmbient( AmbientCells &cells )
	{
		const double size = g_pWorld->world.tileSize;
		for ( const auto &ambient : g_AmbientPoints )
		{
			if ( ambient.position.z < -1e299 )
				continue;
			int index[3];
			gmxmap::AmbientSample sample{};
			for ( int axis = 0; axis < 3; axis++ )
			{
				index[axis] = (int)floor( ambient.position[axis] / size );
				double within = ( ambient.position[axis] - index[axis] * size ) / size * 65536.0;
				sample.position[axis] = (std::uint16_t)std::clamp( (int)within, 0, 65535 );
			}
			for ( int j = 0; j < 6; j++ )
				sample.cube[j] = Packed( ambient.cube[j] );
			cells[{ index[2], index[1], index[0] }].push_back( sample );
		}
	}

	void SetAmbient( AmbientCells &cells )
	{
		auto &out = g_pWorld->ambient;
		out = {};
		for ( auto &[key, samples] : cells )
		{
			gmxmap::AmbientCell cell{ { std::get<2>( key ), std::get<1>( key ), std::get<0>( key ) }, (std::uint32_t)out.samples.size(),
				(std::uint32_t)samples.size() };
			out.cells.push_back( cell );
			out.samples.insert( out.samples.end(), samples.begin(), samples.end() );
			Drop( samples );
		}
	}

	// The tiles' meshes' up-facing faces that block light, filed for LiesUnder before any mesh is placed
	void FileLyingFaces()
	{
		auto &world = *g_pWorld;
		const double cell = g_LyingFaces.cell;
		for ( std::uint32_t m = 0; m < world.tileMeshes; m++ )
		{
			const auto &mesh = world.meshes[m];
			if ( !BlocksLight( mesh ) )
				continue;
			for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
			{
				DVector p[3];
				for ( int n = 0; n < 3; n++ )
				{
					const auto &v = world.vertices[mesh.vertexFirst + world.indices[mesh.indexFirst + k + n]];
					p[n] = world.meshCorner[m] + DVector( v.position[0], v.position[1], v.position[2] );
				}
				// clockwise seen from the front, so this points back
				DVector e1 = p[1] - p[0], e2 = p[2] - p[0];
				DVector normal( e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x );
				double length = normal.Length();
				if ( !( length > 0.0 ) || -normal.z / length < 0.5 )
					continue;
				double x0 = (std::min)( { p[0].x, p[1].x, p[2].x } ) - LyingReach, x1 = (std::max)( { p[0].x, p[1].x, p[2].x } ) + LyingReach;
				double y0 = (std::min)( { p[0].y, p[1].y, p[2].y } ) - LyingReach, y1 = (std::max)( { p[0].y, p[1].y, p[2].y } ) + LyingReach;
				for ( double y = floor( y0 / cell ) * cell; y <= y1; y += cell )
				{
					for ( double x = floor( x0 / cell ) * cell; x <= x1; x += cell )
						g_LyingFaces.squares[g_LyingFaces.Square( x + cell * 0.5, y + cell * 0.5 )].push_back( { m, k } );
				}
			}
		}
	}

	// The highest ground under a point, as a height in the world. False off every heightmap
	bool GroundZ( const DVector &point, double &z )
	{
		bool found = false;
		for ( auto c : ChunksAt( point.x, point.y ) )
		{
			const auto &h = HeightmapOf( c );
			const auto &chunk = g_pWorld->chunks[c];
			const double cells = h.chunkCells;
			DVector local = LocalOf( h, point );
			double ground;
			if ( !CellHeight( c, local.x - chunk.x * cells, local.y - chunk.y * cells, ground ) )
				continue;
			double at = PointWorld( h, local.x, local.y, ground ).z;
			if ( !found || at > z )
				z = at;
			found = true;
		}
		return found;
	}

	// By chunk, whether something can shade it: a tile's mesh triangle or an instance that blocks light and stands more
	// than BuriedHeight over the ground, within three times that height of it (ShadowReach at most), seen from above.
	// What lies on the ground, as a road, shades only what's under it
	std::vector<char> ShadedChunks()
	{
		auto &world = *g_pWorld;
		std::vector<char> shaded( world.chunks.size(), 0 );
		auto mark = [&]( DVector low, DVector high, double reach ) {
			low.x -= reach;
			low.y -= reach;
			high.x += reach;
			high.y += reach;
			ForEachChunkNear( low, high, [&]( std::uint32_t c ) {
				const auto &[chunkLow, chunkHigh] = world.chunkBounds[c];
				if ( chunkLow.x <= high.x && chunkHigh.x >= low.x && chunkLow.y <= high.y && chunkHigh.y >= low.y && high.z >= chunkLow.z )
					shaded[c] = 1;
			} );
		};
		// how high a point stands over the ground, 0 off every heightmap
		auto standing = [&]( const DVector &point ) {
			double z;
			return GroundZ( point, z ) ? point.z - z : 0.0;
		};
		for ( std::uint32_t m = 0; m < world.tileMeshes; m++ )
		{
			const auto &mesh = world.meshes[m];
			if ( !BlocksLight( mesh ) )
				continue;
			for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
			{
				DVector low( 1e300, 1e300, 1e300 ), high( -1e300, -1e300, -1e300 );
				double tallest = 0.0;
				for ( int n = 0; n < 3; n++ )
				{
					const float *p = world.vertices[mesh.vertexFirst + world.indices[mesh.indexFirst + k + n]].position;
					DVector point = world.meshCorner[m] + DVector( p[0], p[1], p[2] );
					AddPointToBounds( point, low, high );
					tallest = (std::max)( tallest, standing( point ) );
				}
				if ( tallest > BuriedHeight )
					mark( low, high, (std::min)( tallest * 3.0, ShadowReach ) );
			}
		}
		for ( const auto &instance : world.instances )
		{
			if ( !( instance.flags & gmxmap::InstanceCastsShadows ) || instance.model >= world.models.size() )
				continue;
			const auto &model = world.models[instance.model];
			// its model's box, turned any way
			double reach = 0.0;
			for ( int k = 0; k < 3; k++ )
				reach = (std::max)( { reach, fabs( (double)model.boundsMin[k] ), fabs( (double)model.boundsMax[k] ) } );
			reach *= sqrt( 3.0 ) * instance.scale;
			DVector origin( instance.origin[0], instance.origin[1], instance.origin[2] );
			double tallest = standing( origin + DVector( 0, 0, reach ) );
			if ( tallest > BuriedHeight )
				mark( origin - DVector( reach, reach, reach ), origin + DVector( reach, reach, reach ), (std::min)( tallest * 3.0, ShadowReach ) );
		}
		return shaded;
	}

	// The chunks' luxels under such faces. The ground there is in their shade, and filtering spreads it past their edges,
	// so these take their light from the nearest ones not under one (FillBuried)
	void MarkBuried()
	{
		auto &world = *g_pWorld;
		for ( std::uint32_t m = 0; m < world.tileMeshes; m++ )
		{
			const auto &mesh = world.meshes[m];
			DVector corner = world.meshCorner[m];
			for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
			{
				DVector p[3];
				for ( int n = 0; n < 3; n++ )
				{
					const auto &v = world.vertices[mesh.vertexFirst + world.indices[mesh.indexFirst + k + n]];
					p[n] = corner + DVector( v.position[0], v.position[1], v.position[2] );
				}
				// clockwise seen from the front, so this points back
				DVector e1 = p[1] - p[0], e2 = p[2] - p[0];
				DVector normal( e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x );
				double length = normal.Length();
				if ( !( length > 0.0 ) )
					continue;
				DVector low = p[0].Min( p[1] ).Min( p[2] ), high = p[0].Max( p[1] ).Max( p[2] );
				std::uint32_t last = None;
				ForEachChunkNear( low, high, [&]( std::uint32_t c ) {
					if ( c == last || world.chunkSurface[c] == None )
						return;
					last = c;
					const auto &h = HeightmapOf( c );
					// facing up from the chunk's ground
					if ( -normal.Dot( Axis( h, 2 ) ) / length < 0.5 )
						return;
					auto &surface = world.surfaces[world.chunkSurface[c]];
					const auto &chunk = world.chunks[c];
					double cells = h.chunkCells, step = surface.cellsPerLuxel;
					// the triangle in the chunk's cells
					DVector q[3];
					for ( int n = 0; n < 3; n++ )
					{
						q[n] = LocalOf( h, p[n] );
						q[n].x -= chunk.x * cells;
						q[n].y -= chunk.y * cells;
					}
					double denominator = ( q[1].y - q[2].y ) * ( q[0].x - q[2].x ) + ( q[2].x - q[1].x ) * ( q[0].y - q[2].y );
					if ( fabs( denominator ) < 1e-12 )
						return;
					int i0 = (std::max)( (int)ceil( (std::min)( { q[0].x, q[1].x, q[2].x } ) / step ), 0 );
					int i1 = (std::min)( (int)floor( (std::max)( { q[0].x, q[1].x, q[2].x } ) / step ), surface.width - 1 );
					int j0 = (std::max)( (int)ceil( (std::min)( { q[0].y, q[1].y, q[2].y } ) / step ), 0 );
					int j1 = (std::min)( (int)floor( (std::max)( { q[0].y, q[1].y, q[2].y } ) / step ), surface.height - 1 );
					for ( int j = j0; j <= j1; j++ )
					{
						for ( int i = i0; i <= i1; i++ )
						{
							double u = i * step, v = j * step;
							double w0 = ( ( q[1].y - q[2].y ) * ( u - q[2].x ) + ( q[2].x - q[1].x ) * ( v - q[2].y ) ) / denominator;
							double w1 = ( ( q[2].y - q[0].y ) * ( u - q[2].x ) + ( q[0].x - q[2].x ) * ( v - q[2].y ) ) / denominator;
							double w2 = 1.0 - w0 - w1;
							if ( w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9 )
								continue;
							double over = w0 * q[0].z + w1 * q[1].z + w2 * q[2].z - SurfaceHeight( c, u, v );
							if ( over < -1.0 || over > BuriedHeight )
								continue;
							if ( surface.buried.empty() )
								surface.buried.assign( surface.Luxels(), 0 );
							surface.buried[j * surface.width + i] = 1;
						}
					}
				} );
			}
		}
	}

	// Whether the ground is at u, v in chunk c's cells: in a cell that isn't a hole, and in a cut cell on one of its triangles
	bool GroundLeftAt( std::uint32_t c, double u, double v )
	{
		const auto &view = g_pWorld->chunkViews[c];
		int cells = (int)HeightmapOf( c ).chunkCells;
		// the cells the point touches: four on a corner, two on an edge
		int i0 = std::clamp( (int)ceil( u ) - 1, 0, cells - 1 ), i1 = std::clamp( (int)floor( u ), 0, cells - 1 );
		int j0 = std::clamp( (int)ceil( v ) - 1, 0, cells - 1 ), j1 = std::clamp( (int)floor( v ), 0, cells - 1 );
		const double slack = 1e-6;
		for ( int j = j0; j <= j1; j++ )
		{
			for ( int i = i0; i <= i1; i++ )
			{
				if ( IsHole( c, i, j ) )
					continue;
				const auto *cut = view.Cut( i, j );
				if ( !cut )
					return true;
				for ( std::uint32_t t = cut->triangleFirst; t < cut->triangleFirst + cut->triangleCount; t++ )
				{
					const auto *p = view.cutPoints + (std::size_t)t * 3;
					double area = ( p[1].u - p[0].u ) * ( p[2].v - p[0].v ) - ( p[2].u - p[0].u ) * ( p[1].v - p[0].v );
					if ( fabs( area ) < 1e-12 )
						continue;
					double w1 = ( ( u - p[0].u ) * ( p[2].v - p[0].v ) - ( p[2].u - p[0].u ) * ( v - p[0].v ) ) / area;
					double w2 = ( ( p[1].u - p[0].u ) * ( v - p[0].v ) - ( u - p[0].u ) * ( p[1].v - p[0].v ) ) / area;
					if ( w1 >= -slack && w2 >= -slack && w1 + w2 <= 1.0 + slack )
						return true;
				}
			}
		}
		return false;
	}

	// The chunks' luxels where a cut took their ground away, under a road whatever its height over them: they take their
	// light from the nearest ones with ground (FillBuried)
	void MarkCut()
	{
		auto &world = *g_pWorld;
		for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
		{
			if ( world.chunkSurface[c] == None || !world.chunkViews[c].cutCellCount )
				continue;
			auto &surface = world.surfaces[world.chunkSurface[c]];
			for ( int luxel = 0; luxel < surface.Luxels(); luxel++ )
			{
				double u = ( luxel % surface.width ) * surface.cellsPerLuxel, v = ( luxel / surface.width ) * surface.cellsPerLuxel;
				if ( GroundLeftAt( c, u, v ) )
					continue;
				if ( surface.buried.empty() )
					surface.buried.assign( surface.Luxels(), 0 );
				surface.buried[luxel] = 1;
			}
		}
	}

	// A buried luxel and its neighbours one step nearer the luxels that aren't, in the order they're filled: outward from
	// those, a ring at a time
	std::vector<std::pair<int, std::vector<int>>> FillOrder( const Surface &surface )
	{
		std::vector<std::pair<int, std::vector<int>>> order;
		if ( surface.buried.empty() )
			return order;
		int luxels = surface.Luxels();
		std::vector<int> ring( luxels, -1 );
		std::vector<int> frontier;
		for ( int luxel = 0; luxel < luxels; luxel++ )
		{
			if ( !surface.buried[luxel] )
			{
				ring[luxel] = 0;
				frontier.push_back( luxel );
			}
		}
		const int steps[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
		for ( int r = 1; !frontier.empty(); r++ )
		{
			std::vector<int> next;
			for ( int from : frontier )
			{
				int x = from % surface.width, y = from / surface.width;
				for ( const auto &step : steps )
				{
					int nx = x + step[0], ny = y + step[1];
					if ( nx < 0 || ny < 0 || nx >= surface.width || ny >= surface.height )
						continue;
					int to = ny * surface.width + nx;
					if ( ring[to] != -1 )
						continue;
					ring[to] = r;
					next.push_back( to );
				}
			}
			for ( int luxel : next )
			{
				std::vector<int> sources;
				int x = luxel % surface.width, y = luxel / surface.width;
				for ( const auto &step : steps )
				{
					int nx = x + step[0], ny = y + step[1];
					if ( nx >= 0 && ny >= 0 && nx < surface.width && ny < surface.height && ring[ny * surface.width + nx] == r - 1 )
						sources.push_back( ny * surface.width + nx );
				}
				order.push_back( { luxel, std::move( sources ) } );
			}
			frontier = std::move( next );
		}
		return order;
	}

	void FillBuried( const std::vector<std::pair<int, std::vector<int>>> &order, std::vector<Vector> &light )
	{
		for ( const auto &[luxel, sources] : order )
		{
			Vector sum( 0, 0, 0 );
			for ( int source : sources )
				sum += light[source];
			light[luxel] = sum * ( 1.0f / (float)sources.size() );
		}
	}

	// Hands add each triangle that blocks light, with its id and colour for the ray tracer: the tiles' meshes', each with
	// its Triangle, then the instances', without. The heightmap chunks' come first in triangles, and are walked on the GPU
	// (ForEachGroundTriangle)
	template <class F>
	void ForEachBlocker( F add )
	{
		auto &world = *g_pWorld;
		const Vector color( 1, 1, 1 ), fullCoverage( 1, 0, 0 );
		int32 id = (int32)world.chunkTriangles;

		// the tiles' meshes that block light
		for ( std::uint32_t t = 0; t < world.tiles.size(); t++ )
		{
			const auto &tile = world.tiles[t];
			DVector corner = TileCorner( tile );
			for ( std::uint32_t m = tile.meshFirst; m < tile.meshFirst + tile.meshCount; m++ )
			{
				const auto &mesh = world.meshes[m];
				if ( !BlocksLight( mesh ) )
					continue;
				for ( std::uint32_t k = 0; k + 2 < mesh.indexCount; k += 3 )
				{
					Triangle triangle{ world.meshSurface[m], {} };
					DVector p[3];
					for ( int n = 0; n < 3; n++ )
					{
						triangle.vertex[n] = mesh.vertexFirst + world.indices[mesh.indexFirst + k + n];
						const auto &v = world.vertices[triangle.vertex[n]];
						p[n] = corner + DVector( v.position[0], v.position[1], v.position[2] );
					}
					add( &triangle, id++, p[0], p[1], p[2], color );
				}
			}
		}

		// the instances, by their models' root LOD
		for ( std::uint32_t i = 0; i < world.instances.size(); i++ )
		{
			InstanceTriangles( i, [&]( const DVector &a, const DVector &b, const DVector &c ) {
				add( nullptr, TRACE_ID_STATICPROP | (int32)i, a, b, c, fullCoverage );
			} );
		}
	}

	// Hands add each triangle of a cut cell, the one from chunk c's point (i, j) on, in the world. False for a cell that
	// isn't cut
	template <class F>
	bool ForEachCutTriangle( std::uint32_t c, std::uint32_t i, std::uint32_t j, F add )
	{
		const auto &view = g_pWorld->chunkViews[c];
		const auto *cut = view.Cut( i, j );
		if ( !cut )
			return false;
		const auto &chunk = g_pWorld->chunks[c];
		const auto &h = HeightmapOf( c );
		double cells = h.chunkCells;
		auto at = [&]( const gmxmap::CutPoint &q ) { return PointWorld( h, chunk.x * cells + q.u, chunk.y * cells + q.v, chunk.base + q.h ); };
		for ( std::uint32_t t = cut->triangleFirst; t < cut->triangleFirst + cut->triangleCount; t++ )
		{
			const auto *p = view.cutPoints + (std::size_t)t * 3;
			add( at( p[0] ), at( p[1] ), at( p[2] ) );
		}
		return true;
	}

	// Hands add each heightmap chunk's triangles for the CPU's ray tracer, its holes left out, each with the chunk's place
	// in triangles
	template <class F>
	void ForEachGroundTriangle( F add )
	{
		auto &world = *g_pWorld;
		for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
		{
			if ( world.chunkTriangle[c] == None )
				continue;
			const auto &chunk = world.chunks[c];
			const auto &h = HeightmapOf( c );
			std::uint32_t cells = h.chunkCells;
			auto at = [&]( std::uint32_t i, std::uint32_t j ) {
				return PointWorld( h, chunk.x * (double)cells + i, chunk.y * (double)cells + j, PointHeight( c, i, j ) );
			};
			for ( std::uint32_t j = 0; j < cells; j++ )
			{
				for ( std::uint32_t i = 0; i < cells; i++ )
				{
					if ( IsHole( c, i, j ) )
						continue;
					if ( ForEachCutTriangle( c, i, j, [&]( const DVector &a, const DVector &b, const DVector &d ) { add( world.chunkTriangle[c], a, b, d ); } ) )
						continue;
					add( world.chunkTriangle[c], at( i, j ), at( i + 1, j ), at( i + 1, j + 1 ) );
					add( world.chunkTriangle[c], at( i, j ), at( i + 1, j + 1 ), at( i, j + 1 ) );
				}
			}
		}
	}

	bool g_bCpuTracer = false;

	// The CPU's ray tracer, built the first time anything traces on the CPU
	void NeedCpuTracer()
	{
		if ( g_bCpuTracer )
			return;
		g_bCpuTracer = true;
		ForEachGroundTriangle( []( std::uint32_t id, const DVector &a, const DVector &b, const DVector &c ) {
			g_TraceWorld.AddTriangle( RayIdOf( id ), a, b, c, Vector( 1, 1, 1 ) );
		} );
		ForEachBlocker( []( const Triangle *triangle, int32 id, const DVector &a, const DVector &b, const DVector &c, const Vector &color ) {
			g_TraceWorld.AddTriangle( triangle ? RayIdOf( (std::uint32_t)id ) : id, a, b, c, color );
		} );
		Msg( "Setting up ray-trace acceleration structure... " );
		double start = Plat_FloatTime();
		g_TraceWorld.SetupAccelerationStructure();
		Msg( "Done (%.2f seconds)\n", Plat_FloatTime() - start );
	}

	// ---- writing

	gmxmap::Lightmap LightmapOf( const Surface &surface )
	{
		gmxmap::Lightmap out;
		out.width = (std::uint16_t)surface.width;
		out.height = (std::uint16_t)surface.height;
		out.bumped = surface.bumped;
		// style 0 first, then the others, at most four
		std::vector<int> styles = { 0 };
		// a style's lights that light none of it leave it out
		for ( const auto &[style, light] : surface.direct )
		{
			if ( style != 0 && std::any_of( light.begin(), light.end(), []( const Vector &v ) { return v.x + v.y + v.z > 1e-3f; } ) )
				styles.push_back( style );
		}
		if ( styles.size() > MAXLIGHTMAPS )
		{
			Warning( "GMX: a lightmap has %d light styles, only %d are kept\n", (int)styles.size(), MAXLIGHTMAPS );
			styles.resize( MAXLIGHTMAPS );
		}
		int luxels = surface.Luxels();
		auto fill = FillOrder( surface );
		std::vector<Vector> light( luxels );
		for ( std::size_t s = 0; s < styles.size(); s++ )
		{
			out.styles[s] = (std::uint8_t)styles[s];
			auto found = surface.direct.find( styles[s] );
			for ( int k = 0; k < surface.Maps(); k++ )
			{
				std::fill( light.begin(), light.end(), Vector( 0, 0, 0 ) );
				for ( int sample = 0; sample < surface.samples; sample++ )
				{
					Vector &at = light[surface.LuxelOf( sample )];
					if ( found != surface.direct.end() )
						at = found->second[(std::size_t)k * surface.samples + sample];
					// bounced light falls the same way on every bump direction
					if ( styles[s] == 0 && !surface.bounced.empty() )
						at += surface.bounced[sample];
					if ( surface.colourInLight )
						at *= surface.colours[sample];
				}
				FillBuried( fill, light );
				for ( int luxel = 0; luxel < luxels; luxel++ )
					out.luxels.push_back( Packed( light[luxel] ) );
			}
		}
		return out;
	}

	std::vector<gmxmap::WorldLight> WorldLights()
	{
		std::vector<gmxmap::WorldLight> out;
		for ( directlight_t *dl = activelights; dl != NULL; dl = dl->next )
		{
			gmxmap::WorldLight light{};
			for ( int axis = 0; axis < 3; axis++ )
			{
				light.origin[axis] = dl->m_vWorldOrigin[axis];
				light.intensity[axis] = dl->light.intensity[axis] / 255.0f;
				light.normal[axis] = dl->light.normal[axis];
			}
			light.type = dl->light.type;
			light.style = dl->light.style;
			light.stopdot = dl->light.stopdot;
			light.stopdot2 = dl->light.stopdot2;
			light.exponent = dl->light.exponent;
			light.radius = dl->light.radius;
			light.constantAttn = dl->light.constant_attn;
			light.linearAttn = dl->light.linear_attn;
			light.quadraticAttn = dl->light.quadratic_attn;
			out.push_back( light );
		}
		return out;
	}

	// The map with its new lighting, written over the file
	void Write( gmxmap::Lightmaps &&lightmaps )
	{
		auto &world = *g_pWorld;
		auto lumps = std::move( world.map.lumps );
		bool compress = world.world.lightCompression == gmxmap::LzmaLight;
		auto set = [&]( int ldr, int hdr, gmxmap::Bytes data ) {
			auto &lump = lumps[g_bHDR ? hdr : ldr];
			lump.data = std::move( data );
			lump.compress = compress;
		};
		set( gmxmap::LightmapsLump, gmxmap::LightmapsHdrLump, gmxmap::WriteLightmaps( lightmaps ) );
		lightmaps = {};
		gmxmap::InstanceLight instanceLight( world.instances.size() );
		for ( std::size_t i = 0; i < world.instances.size(); i++ )
		{
			for ( const auto &light : world.instanceLight[i] )
				instanceLight[i].push_back( Packed( light ) );
			Drop( world.instanceLight[i] );
		}
		set( gmxmap::InstanceLightLump, gmxmap::InstanceLightHdrLump, gmxmap::WriteInstanceLight( instanceLight ) );
		Drop( instanceLight );
		set( gmxmap::AmbientLump, gmxmap::AmbientHdrLump, gmxmap::WriteAmbient( world.ambient ) );
		set( gmxmap::WorldLightsLump, gmxmap::WorldLightsHdrLump, gmxmap::BytesOf( WorldLights() ) );
		// the other dynamic range's lumps stay as they were, packed again
		for ( int lump = gmxmap::LightmapsLump; lump <= gmxmap::WorldLightsHdrLump; lump++ )
			lumps[lump].compress = compress;
		// the lumps hold all of this too
		Drop( world.triangles );
		Drop( world.vertices );
		Drop( world.indices );
		Drop( world.chunkViews );
		Drop( world.instanceModel );
		world.instanceModels.clear();

		gmxmap::Bytes out;
		std::string error;
		if ( !gmxmap::Rewrite( world.file, lumps, out, &error ) )
			Error( "GMX: %s: %s\n", world.path.c_str(), error.c_str() );
		FILE *file = fopen( world.path.c_str(), "wb" );
		if ( !file || fwrite( out.data(), 1, out.size(), file ) != out.size() )
			Error( "GMX: can't write %s\n", world.path.c_str() );
		fclose( file );
		Msg( "GMX: wrote %s lighting into %s, %.1f MB\n", g_bHDR ? "HDR" : "LDR", world.path.c_str(), out.size() / 1048576.0 );
	}
}

bool GmxLoadMap( const char *pFilename )
{
	gmxmap::Bytes file;
	FILE *in = fopen( pFilename, "rb" );
	if ( !in )
		return false;
	_fseeki64( in, 0, SEEK_END );
	file.resize( (std::size_t)_ftelli64( in ) );
	_fseeki64( in, 0, SEEK_SET );
	bool read = fread( file.data(), 1, file.size(), in ) == file.size();
	fclose( in );
	if ( !read || !gmxmap::HasDirectory( file.data(), file.size() ) )
		return false;

	g_pWorld = new World;
	auto &world = *g_pWorld;
	world.path = pFilename;
	world.file = std::move( file );
	std::string error;
	if ( !gmxmap::Load( world.file.data(), world.file.size(), world.map, &error ) )
		Error( "GMX: %s: %s\n", pFilename, error.c_str() );
	auto worlds = Records<gmxmap::World>( gmxmap::WorldLump );
	if ( worlds.size() != 1 )
		Error( "GMX: %s has no WORLD record\n", pFilename );
	world.world = worlds[0];
	if ( world.world.lighting != gmxmap::Lightmapped && world.world.lighting != gmxmap::RealtimeSun )
		Error( "GMX: %s has lighting %u, which this vrad doesn't know\n", pFilename, world.world.lighting );
	if ( !gmxmap::ReadStrings( world.map.lumps[gmxmap::StringsLump].data, world.strings, &error ) )
		Error( "GMX: %s: %s\n", pFilename, error.c_str() );
	world.tiles = Records<gmxmap::Tile>( gmxmap::TilesLump );
	world.vertices = Records<gmxmap::Vertex>( gmxmap::VerticesLump );
	world.indices = Records<std::uint32_t>( gmxmap::IndicesLump );
	world.meshes = Records<gmxmap::Mesh>( gmxmap::MeshesLump );
	world.models = Records<gmxmap::Model>( gmxmap::ModelsLump );
	world.instances = Records<gmxmap::Instance>( gmxmap::InstancesLump );
	world.materials = Records<gmxmap::Material>( gmxmap::MaterialsLump );

	const auto &heightmapLump = world.map.lumps[gmxmap::HeightmapsLump].data;
	if ( heightmapLump.size() < (std::size_t)world.world.heightmapCount * sizeof( gmxmap::Heightmap ) )
		Error( "GMX: %s: HEIGHTMAPS is cut short\n", pFilename );
	world.heightmaps.resize( world.world.heightmapCount );
	if ( world.world.heightmapCount )
		memcpy( world.heightmaps.data(), heightmapLump.data(), world.world.heightmapCount * sizeof( gmxmap::Heightmap ) );
	for ( const auto &h : world.heightmaps )
	{
		if ( (std::uint64_t)h.slotOffset + (std::uint64_t)h.slotCount * 4 > heightmapLump.size() )
			Error( "GMX: %s: a heightmap's slots are past HEIGHTMAPS\n", pFilename );
		auto &slots = world.slotMaterials.emplace_back( h.slotCount );
		if ( h.slotCount )
			memcpy( slots.data(), heightmapLump.data() + h.slotOffset, h.slotCount * 4 );
	}
	const auto &chunkLump = world.map.lumps[gmxmap::HeightmapChunksLump].data;
	if ( chunkLump.size() < (std::size_t)world.world.chunkCount * sizeof( gmxmap::HeightmapChunk ) )
		Error( "GMX: %s: HEIGHTMAP_CHUNKS is cut short\n", pFilename );
	world.chunks.resize( world.world.chunkCount );
	if ( world.world.chunkCount )
		memcpy( world.chunks.data(), chunkLump.data(), world.world.chunkCount * sizeof( gmxmap::HeightmapChunk ) );
	world.chunkViews.resize( world.chunks.size() );
	world.chunkBounds.resize( world.chunks.size() );
	for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
	{
		const auto &chunk = world.chunks[c];
		if ( chunk.heightmap >= world.heightmaps.size() )
			Error( "GMX: %s: a chunk's heightmap is past HEIGHTMAPS\n", pFilename );
		if ( chunk.flags & gmxmap::ChunkEmpty )
			continue;
		const auto &h = world.heightmaps[chunk.heightmap];
		if ( !gmxmap::ViewChunk( chunkLump, h, chunk, world.chunkViews[c], &error ) )
			Error( "GMX: %s: %s\n", pFilename, error.c_str() );
		DVector low( 1e300, 1e300, 1e300 ), high( -1e300, -1e300, -1e300 );
		double cells = h.chunkCells;
		for ( int corner = 0; corner < 8; corner++ )
		{
			AddPointToBounds( PointWorld( h, ( chunk.x + ( corner & 1 ) ) * cells, ( chunk.y + ( ( corner >> 1 ) & 1 ) ) * cells,
								  chunk.base + ( corner & 4 ? chunk.heightMax : chunk.heightMin ) ),
				low, high );
		}
		world.chunkBounds[c] = { low, high };
		for ( int y = (int)floor( low.y / ChunkSquare ); y <= (int)floor( high.y / ChunkSquare ); y++ )
		{
			for ( int x = (int)floor( low.x / ChunkSquare ); x <= (int)floor( high.x / ChunkSquare ); x++ )
				world.chunksAt[SquareKey( x, y )].push_back( c );
		}
	}

	world.tileMeshes = (std::uint32_t)world.meshes.size();
	world.meshCorner.assign( world.meshes.size(), DVector( 0, 0, 0 ) );
	world.meshLift.assign( world.meshes.size(), 0.0f );
	for ( std::uint32_t t = 0; t < world.tiles.size(); t++ )
	{
		for ( std::uint32_t m = 0; m < world.tiles[t].meshCount && world.tiles[t].meshFirst + m < world.meshes.size(); m++ )
			world.meshCorner[world.tiles[t].meshFirst + m] = TileCorner( world.tiles[t] );
	}
	// the LOD nodes' meshes, lit like the tiles' and never traced: they stand for them
	auto lodMeshes = Records<gmxmap::Mesh>( gmxmap::LodMeshesLump );
	for ( const auto &node : Records<gmxmap::LodNode>( gmxmap::LodNodesLump ) )
	{
		double width = ldexp( world.world.tileSize, (int)node.level );
		for ( std::uint32_t m = node.meshFirst; m < node.meshFirst + node.meshCount && m < lodMeshes.size(); m++ )
		{
			world.meshes.push_back( lodMeshes[m] );
			world.meshCorner.push_back( DVector( node.index[0] * width, node.index[1] * width, node.index[2] * width ) );
			world.meshLift.push_back( node.error );
		}
	}

	world.bounces = (int)(std::min)( numbounce, MaxBounces );
	world.bounceRays = (std::max)( 4, (int)( ( do_fast ? BounceRays / 4 : BounceRays ) * g_flSkySampleScale ) );
	world.hemisphere = HemisphereSamples( world.bounceRays );
	Msg( "GMX map: %d tiles, %d heightmaps in %d chunks, %d meshes, %d instances\n", (int)world.tiles.size(), (int)world.heightmaps.size(),
		(int)world.chunks.size(), (int)world.meshes.size(), (int)world.instances.size() );
	return true;
}

bool GmxIsMap()
{
	return g_pWorld != nullptr;
}

void GmxAddRayTraceGeometry()
{
	auto &world = *g_pWorld;
	world.chunkSurface.assign( world.chunks.size(), None );
	world.chunkTriangle.assign( world.chunks.size(), None );
	world.meshSurface.assign( world.meshes.size(), None );
	auto shaded = ShadedChunks();
	for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
	{
		if ( world.chunkViews[c].levels.empty() )
			continue;
		world.chunkSurface[c] = (std::uint32_t)world.surfaces.size();
		world.surfaces.push_back( ChunkSurface( c, shaded[c] != 0 ) );
	}
	for ( std::uint32_t m = 0; m < world.meshes.size(); m++ )
	{
		if ( world.meshes[m].chartWidth > 0 && world.meshes[m].chartHeight > 0 )
		{
			world.meshSurface[m] = (std::uint32_t)world.surfaces.size();
			world.surfaces.push_back( MeshSurface( m ) );
		}
	}
	FileLyingFaces();
	RunThreadsOnIndividual( (int)world.surfaces.size(), true, ThreadMeasure );
	MarkBuried();
	MarkCut();

	world.instanceModel.assign( world.instances.size(), nullptr );
	world.instanceLight.assign( world.instances.size(), {} );
	for ( std::uint32_t i = 0; i < world.instances.size(); i++ )
		world.instanceModel[i] = ModelOf( world.instances[i].model );
	for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
	{
		if ( world.chunkSurface[c] == None )
			continue;
		world.chunkTriangle[c] = (std::uint32_t)world.triangles.size();
		world.triangles.push_back( { world.chunkSurface[c], { None, None, None } } );
	}
	world.chunkTriangles = (std::uint32_t)world.triangles.size();
	for ( std::uint32_t c = 0; c < world.chunks.size(); c++ )
	{
		if ( world.chunkTriangle[c] == None || !world.chunkViews[c].cutCellCount )
			continue;
		const auto &view = world.chunkViews[c];
		std::uint32_t side = view.levels[0].side - 1;
		for ( std::uint32_t k = 0; k < view.cutCellCount; k++ )
		{
			ForEachCutTriangle( c, view.cutCells[k].cell % side, view.cutCells[k].cell / side,
				[&]( const DVector &a, const DVector &b, const DVector &d ) { TraceOnGpu( a, b, d, world.chunkTriangle[c] ); } );
		}
	}
	ForEachBlocker( [&world]( const Triangle *triangle, int32 id, const DVector &a, const DVector &b, const DVector &c, const Vector & ) {
		if ( !triangle )
		{
			TraceOnGpu( a, b, c, None );
			return;
		}
		if ( world.triangles.size() >= MaxTriangles )
			Error( "GMX: more than %zu triangles to trace\n", MaxTriangles );
		TraceOnGpu( a, b, c, (std::uint32_t)id );
		world.triangles.push_back( *triangle );
	} );

	std::size_t luxels = 0;
	for ( const auto &surface : world.surfaces )
		luxels += surface.chunk ? surface.samples : 0;
	Msg( "GMX: %d surfaces, %d heightmap chunks with %zu luxels, %d triangles to trace\n", (int)world.surfaces.size(), (int)world.chunkTriangles,
		luxels, (int)( world.triangles.size() - world.chunkTriangles ) );
}

void GmxLightAndWrite()
{
	auto &world = *g_pWorld;
	for ( directlight_t *dl = activelights; dl != NULL; dl = dl->next )
	{
		if ( dl->light.type == emit_skyambient )
			world.skyAmbient = dl->light.intensity;
	}

	std::unique_ptr<Gpu> gpu;
#ifdef GMX_VRAD_GPU
	if ( !g_bGmxNoGpu )
		gpu = MakeGpu();
#endif

	double start = Plat_FloatTime();
	InBatches( "Direct:", [&gpu]( std::size_t first, std::size_t last ) {
		DirectBatch( first, last, gpu );
		for ( std::size_t s = first; s < last; s++ )
		{
			auto &surface = g_pWorld->surfaces[s];
			auto found = surface.direct.find( 0 );
			if ( found != surface.direct.end() )
				surface.lit.assign( found->second.begin(), found->second.begin() + surface.samples );
			surface.direct.clear();
		}
	} );
	Msg( "GMX: direct light in %.1f s\n", Plat_FloatTime() - start );
	double last = 0.0;
	for ( int bounce = 0; bounce < world.bounces; bounce++ )
	{
		start = Plat_FloatTime();
#ifdef GMX_VRAD_GPU
		if ( gpu && !GpuGather( *gpu ) )
		{
			gpu.reset();
			// it went over the bounce before, so they start again
			for ( auto &surface : world.surfaces )
				Drop( surface.bounced );
			bounce = -1;
			last = 0.0;
			continue;
		}
#endif
		if ( !gpu )
		{
			NeedCpuTracer();
			InBatches( "Bounce:", []( std::size_t first, std::size_t last ) {
				g_BatchFirst = first;
				RunQuietly( (int)( last - first ), ThreadBounce );
			} );
			for ( auto &surface : world.surfaces )
			{
				surface.bounced.swap( surface.gathered );
				Drop( surface.gathered );
			}
		}
		Vector total( 0, 0, 0 );
		for ( const auto &surface : world.surfaces )
		{
			for ( const auto &light : surface.bounced )
				total += light;
		}
		double sum = total.x + total.y + total.z;
		Msg( "GMX: bounce %d in %.1f s, %.0f bounced in all\n", bounce + 1, Plat_FloatTime() - start, sum );
		// another bounce would add next to nothing
		if ( fabs( sum - last ) <= BounceSettled * sum )
			break;
		last = sum;
	}

	start = Plat_FloatTime();
	for ( std::uint32_t i = 0; i < world.instances.size(); i++ )
	{
		if ( world.instanceModel[i] && !( world.instances[i].flags & gmxmap::InstanceNoVertexLight ) )
		{
			NeedCpuTracer();
			break;
		}
	}
	RunThreadsOnIndividual( (int)world.instances.size(), true, ThreadInstance );
	Msg( "GMX: instances in %.1f s\n", Plat_FloatTime() - start );

	start = Plat_FloatTime();
	auto places = AmbientPlaces();
#ifdef GMX_VRAD_GPU
	if ( gpu )
	{
		try
		{
			GpuSetLight( *gpu );
		}
		catch ( const std::exception &e )
		{
			CpuFallback( "the GPU failed (%s)", e.what() );
			gpu.reset();
		}
	}
#endif
	AmbientCells cells;
	Progress progress( "Ambient:" );
	for ( std::size_t first = 0; first < places.size(); first += BatchSamples )
	{
		std::size_t count = (std::min)( BatchSamples, places.size() - first );
		g_AmbientPoints.assign( count, AmbientPoint{} );
		for ( std::size_t n = 0; n < count; n++ )
			g_AmbientPoints[n].position = places[first + n];
		bool lit = false;
#ifdef GMX_VRAD_GPU
		if ( gpu )
		{
			lit = GpuAmbient( *gpu );
			if ( !lit )
				gpu.reset();
		}
#endif
		if ( !lit )
		{
			NeedCpuTracer();
			RunQuietly( (int)count, ThreadAmbient );
		}
		CollectAmbient( cells );
		progress.To( (double)( first + count ) / places.size() );
	}
	progress.End();
	Drop( g_AmbientPoints );
	SetAmbient( cells );
	Msg( "GMX: %d ambient samples in %.1f s\n", (int)world.ambient.samples.size(), Plat_FloatTime() - start );
	Drop( places );
	cells = {};

	// the lightmaps, each surface's direct light lit again with its bump maps and styles, and let go as it's written
	start = Plat_FloatTime();
	gmxmap::Lightmaps lightmaps;
	lightmaps.chunks.resize( world.chunks.size() );
	lightmaps.meshes.resize( world.meshes.size() );
	g_bSkipDirectSun = world.world.lighting == gmxmap::RealtimeSun;
	if ( g_bSkipDirectSun )
		Msg( "GMX: the lightmaps leave out the sun's direct light, the game draws it\n" );
	InBatches( "Lightmaps:", [&gpu, &lightmaps]( std::size_t first, std::size_t last ) {
		DirectBatch( first, last, gpu );
		for ( std::size_t s = first; s < last; s++ )
		{
			auto &surface = g_pWorld->surfaces[s];
			( surface.chunk ? lightmaps.chunks : lightmaps.meshes )[surface.index] = LightmapOf( surface );
			surface.direct.clear();
			Drop( surface.lit );
			Drop( surface.bounced );
			Drop( surface.slots );
			Drop( surface.luxels );
			Drop( surface.buried );
		}
	} );
	Drop( world.surfaces );
	Msg( "GMX: lightmaps in %.1f s\n", Plat_FloatTime() - start );
	gpu.reset();

	Write( std::move( lightmaps ) );
}

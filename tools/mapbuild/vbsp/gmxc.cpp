// gmxbsp: vbsp's .vmf handling, then the world as GMX lumps instead of a BSP tree (gmxmap.h).
// The world's brushes become convex pieces and their faces meshes, displacements and overlays meshes of their own,
// prop_static entities become instances and Hammer's mesh objects colliding meshes. gmx_map's import brings a compiled
// map's world in the same way. vbsp then writes a stub map with the entities, the brush entities and one small brush,
// and the GMX lumps are added to it

#include "vbsp.h"
#include "KeyValues.h"
#include "disp_vbsp.h"
#include "builddisp.h"
#include "utilmatlib.h"
#include "gmxmaplib.h"
#include "map_utils.h"
#include "gmxbsplib.h"
#include "gmxc_triangles.h"
#include "gmxc_heightmaps.h"
#include "gmxc_liquids.h"
#include "gmxc_curves.h"
#include "gmxc_lights.h"
#include "gmxc_buildings.h"
#include "gmxc_source.h"
#include "gmxc_sweeps.h"
#include "hammer/hammermesh.h"
#include "hammer/signgeometry.h"
#include "gamebspfile.h"
#include "zip_utils.h"
#include "studio.h"
#include "filesystem.h"
#include "tier1/utlbuffer.h"
#include "mathlib/mathlib.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdio>
#include <execution>
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <numeric>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <string>
#include <vector>

namespace
{
	// A stock server turns every client away from a GMX map. A GMX server has a gmx table, and the guard does nothing
	const char *GuardCode =
		"if gmx then return end "
		"hook.Add('CheckPassword', 'gmx_map', function() return false, 'This server is on a GMX map without GMX installed, so it can\\'t take players.\\n"
		"GMX: https://github.com/ACF-Team/GMX/releases/latest' end)";

	/// What a brush keeps of its contents as a piece. Area portals, origins and hints aren't pieces
	const int PieceContents = CONTENTS_SOLID | CONTENTS_WINDOW | CONTENTS_AUX | CONTENTS_GRATE | CONTENTS_SLIME | CONTENTS_WATER |
		CONTENTS_BLOCKLOS | CONTENTS_OPAQUE | CONTENTS_MOVEABLE | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP | CONTENTS_LADDER;

	/// Faces with these aren't drawn
	const int UndrawnSurfaces = SURF_NODRAW | SURF_SKY | SURF_SKY2D | SURF_HINT | SURF_SKIP | SURF_TRIGGER;

	struct TileKey
	{
		int x, y, z;

		bool operator<( const TileKey &other ) const
		{
			if ( z != other.z )
				return z < other.z;
			if ( y != other.y )
				return y < other.y;
			return x < other.x;
		}
	};

	/// A face's lightmap is at most this many luxels on a side: larger faces get larger luxels
	const int MaxFaceLuxels = 256;
	/// A tile's meshes are by material, this bit on for the displacements' colliding meshes
	const std::uint32_t DisplacementMesh = 0x80000000u;
	/// And this one for overlays' meshes, drawn over faces and casting no shadow
	const std::uint32_t OverlayMesh = 0x40000000u;
	/// And this one for mesh objects' meshes, which collide
	const std::uint32_t ObjectMesh = 0x20000000u;
	/// With ObjectMesh, for mesh objects' meshes that don't collide
	const std::uint32_t NoCollideMesh = 0x10000000u;
	const std::uint32_t MeshKinds = DisplacementMesh | OverlayMesh | ObjectMesh | NoCollideMesh;
	/// Faces' lightmaps are laid out in rows at most this wide in a mesh's chart
	const int ChartWidth = 512;
	/// The white material far LOD meshes are drawn with (LodFlatLevel), in the map's pakfile
	const char *const LodFlatMaterial = "gmx/lod_flat";
	const char *const LodFlatVmt = "\"LightmappedGeneric\"\n{\n\t\"$basetexture\" \"lights/white\"\n}\n";
	/// Lit live, it takes the vertices' colours itself: there's no lightmap to have them
	const char *const LodFlatLiveVmt = "\"LightmappedGeneric\"\n{\n\t\"$basetexture\" \"lights/white\"\n\t\"$vertexcolor\" \"1\"\n}\n";

	struct MeshBuild
	{
		std::vector<gmxmap::Vertex> vertices;
		std::vector<std::uint32_t> indices;
		float luxelSize = 0.0f;

		/// A face's lightmap, w by h luxels, and its vertices from first up to the next face's
		struct Face
		{
			int w = 0;
			int h = 0;
			std::uint32_t first = 0;
		};
		std::vector<Face> faces;

		/// Takes a face's lightmap of w by h luxels, whose vertices come next. Its vertices' luxels are from its own corner
		/// (x and y are 0) until the chart is packed (PackChart)
		void Place( int w, int h, int &x, int &y )
		{
			faces.push_back( { w, h, (std::uint32_t)vertices.size() } );
			x = y = 0;
		}

		/// The face a vertex is in
		std::size_t FaceOf( std::uint32_t vertex ) const
		{
			auto after = std::upper_bound( faces.begin(), faces.end(), vertex, []( std::uint32_t v, const Face &face ) { return v < face.first; } );
			return (std::size_t)( after - faces.begin() ) - 1;
		}
	};

	/// Lays faces' lightmaps out in a chart: rows tallest first, a luxel between them. Each face's corner, and the chart's
	/// width and height
	void PackChart( const MeshBuild &mesh, const std::vector<std::size_t> &faces, std::vector<std::array<int, 2>> &corners, int &width,
		int &height )
	{
		std::size_t area = 0;
		int widest = 1;
		for ( auto f : faces )
		{
			area += (std::size_t)( mesh.faces[f].w + 1 ) * ( mesh.faces[f].h + 1 );
			widest = std::max( widest, mesh.faces[f].w );
		}
		int rowWidth = std::max( widest, std::min( ChartWidth, (int)ceil( sqrt( (double)area ) ) ) );
		std::vector<std::size_t> order( faces.size() );
		std::iota( order.begin(), order.end(), std::size_t{ 0 } );
		std::stable_sort( order.begin(), order.end(), [&]( std::size_t a, std::size_t b ) { return mesh.faces[faces[a]].h > mesh.faces[faces[b]].h; } );
		corners.assign( faces.size(), { 0, 0 } );
		int x = 0, y = 0, rowHeight = 0;
		width = 0;
		for ( auto k : order )
		{
			const auto &face = mesh.faces[faces[k]];
			if ( x > 0 && x + face.w > rowWidth )
			{
				y += rowHeight + 1;
				x = 0;
				rowHeight = 0;
			}
			corners[k] = { x, y };
			x += face.w + 1;
			rowHeight = std::max( rowHeight, face.h );
			width = std::max( width, corners[k][0] + face.w );
		}
		height = y + rowHeight;
	}

	struct TileBuild
	{
		DVector corner;
		std::map<std::uint32_t, MeshBuild> meshes;
		std::vector<gmxmap::Instance> instances;
		std::vector<std::uint32_t> hulls;
		bool solid = false;
		double mins[3] = { 1e300, 1e300, 1e300 };
		double maxs[3] = { -1e300, -1e300, -1e300 };

		void Add( const DVector &point )
		{
			for ( int i = 0; i < 3; ++i )
			{
				mins[i] = std::min( mins[i], point[i] );
				maxs[i] = std::max( maxs[i], point[i] );
			}
		}
	};

	struct MaterialInfo
	{
		std::uint32_t index = gmxmap::NoIndex;
		int width = 1;
		int height = 1;
		std::uint32_t flags = 0;
	};

	struct Sea
	{
		bool on = false;
		double surface = 0.0;
		double depth = 8192.0;
		std::string material;
		std::string underside;
	};

	/// How a face is textured and lightmapped: its texels are a point's dot with u and v plus the shifts, as texinfo_t's
	/// texture vectors, and its luxels go along luxelU and luxelV, luxelSize units apart
	struct FaceTexture
	{
		std::string name;
		DVector u, v;
		double shiftU = 0.0, shiftV = 0.0;
		DVector luxelU, luxelV;
		double luxelSize = 16.0;
	};

	/// A drawn face, for overlays to go on
	struct FaceTarget
	{
		std::vector<DVector> points;
		DVector normal;
		double dist = 0.0;
		FaceTexture texture;
	};

	/// How gmxbsp stores a mesh's triangles
	struct MeshStorage
	{
		double luxelSize = 16.0;
		bool collides = true;
	};

	/// A plant before its square's heights are known
	struct PendingPlant
	{
		std::uint16_t x, y;
		float z;
		std::uint8_t model, size, turn;
	};

	struct Builder
	{
		double tileSize = gmxmap::DefaultTileSize;
		gmxmap::StringTable strings;
		std::vector<gmxmap::Material> materials;
		std::map<std::string, MaterialInfo> materialInfo;
		std::vector<gmxmap::Hull> hulls;
		gmxmap::HullData hullData;
		std::vector<gmxmap::Model> models;
		std::map<std::string, std::uint32_t> modelIndex;
		std::vector<gmxmap::FoliageModel> foliageModels;
		/// By FOLIAGE_MODEL, the names of the lights on it
		std::vector<std::vector<std::string>> foliageLights;
		std::vector<gmxmap::Light> lights;
		std::vector<gmxmap::LightPlace> lightPlaces;
		/// By square, y then x
		std::map<std::pair<std::int32_t, std::int32_t>, std::vector<PendingPlant>> foliage;
		std::map<TileKey, TileBuild> tiles;
		Sea sea;
		/// The world's water brushes that are boxes
		std::vector<gmxmap::Sea> waterBoxes;
		/// gmx_map's lighting, worldgen and light_compression
		gmxmap::LightingMode lighting = gmxmap::Realtime;
		gmxmap::WorldGeneration worldGeneration = gmxmap::VbspGeneration;
		gmxmap::LightCompression lightCompression = gmxmap::LzmaLight;
		/// gmx_map's import: a compiled map brought in, moved by importOrigin
		std::string importMap;
		DVector importOrigin = DVector( 0, 0, 0 );
		int displacements = 0;
		int overlays = 0;
		int removedOverlays = 0;
		/// The world's drawn faces by side id, for overlays
		std::map<int, FaceTarget> drawnSides;
	};

	Builder *g_Builder = nullptr;

	std::string NormalizedPath( const char *text )
	{
		std::string out( text );
		for ( auto &c : out )
		{
			if ( c == '\\' )
				c = '/';
			c = (char)tolower( (unsigned char)c );
		}
		return out;
	}

	bool IsPowerOfTwo( double value )
	{
		if ( value < 1.0 || value != floor( value ) )
			return false;
		auto bits = (unsigned long long)value;
		return ( bits & ( bits - 1 ) ) == 0;
	}

	int TileIndex( double coordinate, double tileSize )
	{
		return (int)floor( coordinate / tileSize );
	}

	TileBuild &TileAt( const DVector &point )
	{
		auto &builder = *g_Builder;
		TileKey key{ TileIndex( point.x, builder.tileSize ), TileIndex( point.y, builder.tileSize ), TileIndex( point.z, builder.tileSize ) };
		auto found = builder.tiles.find( key );
		if ( found != builder.tiles.end() )
			return found->second;
		auto &tile = builder.tiles[key];
		tile.corner = DVector( key.x * builder.tileSize, key.y * builder.tileSize, key.z * builder.tileSize );
		return tile;
	}

	bool Equals( const char *a, const char *b )
	{
		return a && b && !stricmp( a, b );
	}

	bool True( const char *value )
	{
		return value && ( !strcmp( value, "1" ) || !stricmp( value, "true" ) );
	}

	const MaterialInfo &MaterialOf( const std::string &name )
	{
		auto &builder = *g_Builder;
		auto lower = NormalizedPath( name.c_str() );
		if ( lower.size() >= TEXTURE_NAME_LENGTH )
			Error( "gmxbsp: a material's name is too long: %s\n", lower.c_str() );
		auto found = builder.materialInfo.find( lower );
		if ( found != builder.materialInfo.end() )
			return found->second;

		MaterialInfo info;
		gmxmap::Material material{};
		material.name = builder.strings.Add( lower );
		material.surfaceProp = gmxmap::NoIndex;
		material.reflectivity[0] = material.reflectivity[1] = material.reflectivity[2] = 0.5f;
		material.surfaceFlags = (std::uint32_t)textureref[FindMiptex( lower.c_str() )].flags;
		bool exists = false;
		MaterialSystemMaterial_t handle = FindMaterial( lower.c_str(), &exists, false );
		if ( exists )
		{
			GetMaterialDimensions( handle, &info.width, &info.height );
			const char *surfaceProp = GetMaterialVar( handle, "$surfaceprop" );
			if ( surfaceProp && *surfaceProp )
				material.surfaceProp = builder.strings.Add( NormalizedPath( surfaceProp ) );
			GetMaterialReflectivity( handle, material.reflectivity );
			const char *shader = GetMaterialShaderName( handle );
			if ( Equals( shader, "Lightmapped_4WayBlend" ) )
				material.flags |= gmxmap::MaterialFourWayBlend;
			// the one it falls back to: Water_DX90
			if ( !V_strnicmp( shader, "Water", 5 ) )
				material.flags |= gmxmap::MaterialWater;
			if ( True( GetMaterialVar( handle, "$translucent" ) ) )
				material.flags |= gmxmap::MaterialTranslucent;
			// as vbsp's SURF_BUMPLIGHT: the shader says. Its $bumpmap is always there, set or not
			if ( GetMaterialShaderPropertyBool( handle, UTILMATLIB_NEEDS_BUMPED_LIGHTMAPS ) )
				material.flags |= gmxmap::MaterialBumped;
		}
		else
		{
			Warning( "gmxbsp: material %s isn't there\n", lower.c_str() );
		}
		info.width = std::max( info.width, 1 );
		info.height = std::max( info.height, 1 );
		info.flags = material.flags;
		info.index = (std::uint32_t)builder.materials.size();
		builder.materials.push_back( material );
		return builder.materialInfo.emplace( lower, info ).first->second;
	}

	/// What's taken off a texture coordinate so it stays small: whole textures
	double TextureOrigin( double coordinate, int size )
	{
		return floor( coordinate / size ) * size;
	}

	void SetBounds( float *mins, float *maxs, const TileBuild &tile )
	{
		for ( int i = 0; i < 3; ++i )
		{
			bool empty = tile.mins[i] > tile.maxs[i];
			mins[i] = empty ? 0.0f : (float)( tile.mins[i] - tile.corner[i] );
			maxs[i] = empty ? 0.0f : (float)( tile.maxs[i] - tile.corner[i] );
		}
	}

	FaceTexture TextureOf( const brush_texture_t &texture )
	{
		FaceTexture out;
		out.name = texture.name;
		double scaleU = texture.textureWorldUnitsPerTexel[0] ? texture.textureWorldUnitsPerTexel[0] : 1.0;
		double scaleV = texture.textureWorldUnitsPerTexel[1] ? texture.textureWorldUnitsPerTexel[1] : 1.0;
		out.u = texture.UAxis * ( 1.0 / scaleU );
		out.v = texture.VAxis * ( 1.0 / scaleV );
		out.shiftU = texture.shift[0];
		out.shiftV = texture.shift[1];
		out.luxelU = texture.UAxis;
		out.luxelV = texture.VAxis;
		VectorNormalize( out.luxelU );
		VectorNormalize( out.luxelV );
		out.luxelSize = texture.lightmapWorldUnitsPerLuxel > 0.0f ? texture.lightmapWorldUnitsPerLuxel : 16.0;
		return out;
	}

	/// Where a face's luxels are in its mesh's chart
	struct LuxelPlace
	{
		DVector axisU, axisV;
		double luxelSize = 16.0;
		double lowU = 0.0, lowV = 0.0;
		int chartX = 0, chartY = 0;

		void Set( gmxmap::Vertex &vertex, const DVector &p ) const
		{
			vertex.luxel[0] = (float)( DotProduct( p, axisU ) / luxelSize - lowU + 0.5 + chartX );
			vertex.luxel[1] = (float)( DotProduct( p, axisV ) / luxelSize - lowV + 0.5 + chartY );
		}
	};

	/// A face's lightmap as vbsp sizes one, placed in the mesh's chart: the texture's axes in luxels, from the luxel below
	/// its lowest point
	LuxelPlace PlaceLuxels( MeshBuild &mesh, const FaceTexture &texture, const DVector *points, int count )
	{
		LuxelPlace place;
		place.axisU = texture.luxelU;
		place.axisV = texture.luxelV;
		place.luxelSize = texture.luxelSize;
		double low[2], high[2];
		auto extents = [&]() {
			low[0] = low[1] = 1e300;
			high[0] = high[1] = -1e300;
			for ( int i = 0; i < count; ++i )
			{
				double at[2] = { DotProduct( points[i], place.axisU ) / place.luxelSize, DotProduct( points[i], place.axisV ) / place.luxelSize };
				for ( int k = 0; k < 2; ++k )
				{
					low[k] = std::min( low[k], at[k] );
					high[k] = std::max( high[k], at[k] );
				}
			}
		};
		extents();
		double widest = std::max( ceil( high[0] ) - floor( low[0] ), ceil( high[1] ) - floor( low[1] ) ) + 1.0;
		if ( widest > MaxFaceLuxels )
		{
			place.luxelSize *= widest / ( MaxFaceLuxels - 1 );
			extents();
		}
		place.lowU = floor( low[0] );
		place.lowV = floor( low[1] );
		int luxelsU = (int)( ceil( high[0] ) - place.lowU ) + 1;
		int luxelsV = (int)( ceil( high[1] ) - place.lowV ) + 1;
		mesh.Place( luxelsU, luxelsV, place.chartX, place.chartY );
		mesh.luxelSize = mesh.luxelSize > 0.0f ? std::min( mesh.luxelSize, (float)place.luxelSize ) : (float)place.luxelSize;
		return place;
	}

	/// A convex polygon's fan, clockwise seen from the front as Source's
	void AddFan( MeshBuild &mesh, std::uint32_t first, const DVector *points, int count, const DVector &front )
	{
		for ( int i = 1; i + 1 < count; ++i )
		{
			std::uint32_t a = first, b = first + i, c = first + i + 1;
			if ( DotProduct( CrossProduct( points[i] - points[0], points[i + 1] - points[0] ), front ) > 0.0 )
				std::swap( b, c );
			mesh.indices.push_back( a );
			mesh.indices.push_back( b );
			mesh.indices.push_back( c );
		}
	}

	/// A face as triangles in its tile's mesh of its material, clockwise seen from the front as Source's
	void AddFace( TileBuild &tile, const DVector *points, int count, const DVector &front, const FaceTexture &texture )
	{
		if ( count < 3 )
			return;
		const auto &material = MaterialOf( texture.name );
		auto &mesh = tile.meshes[material.index];
		auto first = (std::uint32_t)mesh.vertices.size();
		double originU = TextureOrigin( DotProduct( tile.corner, texture.u ) + texture.shiftU, material.width );
		double originV = TextureOrigin( DotProduct( tile.corner, texture.v ) + texture.shiftV, material.height );
		auto normal = gmxmap::PackNormal( (float)front.x, (float)front.y, (float)front.z );
		auto luxels = PlaceLuxels( mesh, texture, points, count );
		for ( int i = 0; i < count; ++i )
		{
			const DVector &p = points[i];
			gmxmap::Vertex vertex{};
			for ( int axis = 0; axis < 3; ++axis )
				vertex.position[axis] = (float)( p[axis] - tile.corner[axis] );
			vertex.normal = normal;
			vertex.uv[0] = (float)( DotProduct( p, texture.u ) + texture.shiftU - originU );
			vertex.uv[1] = (float)( DotProduct( p, texture.v ) + texture.shiftV - originV );
			luxels.Set( vertex, p );
			vertex.colour = 0xFFFFFFFFu;
			mesh.vertices.push_back( vertex );
			tile.Add( p );
		}
		AddFan( mesh, first, points, count, front );
	}

	/// A brush side: its plane and, unless it's a bevel, its face
	struct SideInput
	{
		DVector normal;
		double dist = 0.0;
		bool bevel = false;
		std::vector<DVector> points;
		/// No name for none
		FaceTexture texture;
		bool drawn = false;
	};

	/// A brush as a convex piece of its tile, and its drawn sides as faces
	void AddBrush( const std::vector<SideInput> &sides, int contents, const DVector &mins, const DVector &maxs )
	{
		auto &builder = *g_Builder;
		DVector center = ( mins + maxs ) * 0.5;
		auto &tile = TileAt( center );
		std::uint32_t brushMaterial = gmxmap::NoIndex;
		for ( const auto &side : sides )
		{
			if ( !side.bevel && !side.texture.name.empty() )
			{
				brushMaterial = MaterialOf( side.texture.name ).index;
				break;
			}
		}

		gmxmap::Hull hull{};
		hull.contents = (std::uint32_t)( contents & PieceContents );
		hull.material = brushMaterial;
		hull.vertexFirst = (std::uint32_t)builder.hullData.vertices.size();
		hull.planeFirst = (std::uint32_t)builder.hullData.planes.size();
		for ( const auto &side : sides )
		{
			gmxmap::HullPlane out{};
			for ( int axis = 0; axis < 3; ++axis )
				out.normal[axis] = (float)side.normal[axis];
			out.distance = (float)( side.dist - DotProduct( side.normal, tile.corner ) );
			out.material = !side.bevel && !side.texture.name.empty() ? MaterialOf( side.texture.name ).index : brushMaterial;
			builder.hullData.planes.push_back( out );
			if ( side.bevel || side.points.empty() )
				continue;
			for ( const auto &point : side.points )
			{
				DVector local = point - tile.corner;
				bool known = false;
				for ( std::uint32_t v = hull.vertexFirst; v < builder.hullData.vertices.size() && !known; ++v )
				{
					const float *at = builder.hullData.vertices[v].position;
					known = fabs( at[0] - local.x ) < 0.01 && fabs( at[1] - local.y ) < 0.01 && fabs( at[2] - local.z ) < 0.01;
				}
				if ( !known )
					builder.hullData.vertices.push_back( { { (float)local.x, (float)local.y, (float)local.z } } );
			}
			tile.Add( side.points[0] );
			if ( side.drawn )
				AddFace( tile, side.points.data(), (int)side.points.size(), side.normal, side.texture );
		}
		hull.vertexCount = (std::uint32_t)builder.hullData.vertices.size() - hull.vertexFirst;
		hull.planeCount = (std::uint32_t)builder.hullData.planes.size() - hull.planeFirst;
		tile.hulls.push_back( (std::uint32_t)builder.hulls.size() );
		builder.hulls.push_back( hull );
		tile.Add( mins );
		tile.Add( maxs );
		if ( contents & CONTENTS_SOLID )
			tile.solid = true;
	}

	/// MATERIALS' index of a water material's $bottommaterial, or none
	std::uint32_t BottomOf( const std::string &name )
	{
		bool exists = false;
		MaterialSystemMaterial_t handle = FindMaterial( NormalizedPath( name.c_str() ).c_str(), &exists, false );
		const char *bottom = exists ? GetMaterialVar( handle, "$bottommaterial" ) : nullptr;
		return bottom && *bottom ? MaterialOf( bottom ).index : gmxmap::NoIndex;
	}

	/// A water brush that's a box as a sea: its top face's material, and that material's $bottommaterial seen from under it.
	/// False for any other brush
	bool CollectWaterBox( mapbrush_t *b )
	{
		if ( !( b->contents & ( CONTENTS_WATER | CONTENTS_SLIME ) ) )
			return false;
		CMapFile *map = g_MainMap;
		const char *top = nullptr;
		int sides = 0;
		for ( int i = 0; i < b->numsides; ++i )
		{
			const side_t &side = b->original_sides[i];
			if ( side.bevel )
				continue;
			const plane_t &plane = map->mapplanes[side.planenum];
			int axes = 0;
			for ( int axis = 0; axis < 3; ++axis )
				axes += fabs( plane.normal[axis] ) > 0.999 ? 1 : 0;
			if ( axes != 1 )
				return false;
			if ( plane.normal[2] > 0.999 )
				top = map->side_brushtextures[&side - map->brushsides].name;
			sides++;
		}
		if ( sides != 6 || !top || !*top )
			return false;
		gmxmap::Sea sea{};
		sea.surface = b->maxs[2];
		sea.bottom = b->mins[2];
		for ( int axis = 0; axis < 2; ++axis )
		{
			sea.areaMin[axis] = b->mins[axis];
			sea.areaMax[axis] = b->maxs[axis];
		}
		sea.surfaceMaterial = MaterialOf( top ).index;
		sea.undersideMaterial = BottomOf( top );
		sea.contents = ( b->contents & CONTENTS_SLIME ) ? CONTENTS_SLIME : CONTENTS_WATER;
		g_Builder->waterBoxes.push_back( sea );
		return true;
	}

	/// Its faces aren't drawn without bDrawn
	void CollectBrush( mapbrush_t *b, bool bDrawn = true )
	{
		auto &builder = *g_Builder;
		if ( b->numsides <= 0 || !( b->contents & PieceContents ) )
			return;
		if ( b->mins[0] > b->maxs[0] )
			return;
		if ( CollectWaterBox( b ) )
			return;
		CMapFile *map = g_MainMap;
		std::vector<SideInput> sides( b->numsides );
		for ( int i = 0; i < b->numsides; ++i )
		{
			const side_t &side = b->original_sides[i];
			const plane_t &plane = map->mapplanes[side.planenum];
			const auto &texture = map->side_brushtextures[&side - map->brushsides];
			auto &in = sides[i];
			in.normal = plane.normal;
			in.dist = plane.dist;
			in.bevel = side.bevel != 0;
			if ( texture.name[0] )
				in.texture = TextureOf( texture );
			if ( !side.bevel && side.winding )
				in.points.assign( side.winding->p, side.winding->p + side.winding->numpoints );
			in.drawn = !in.bevel && in.points.size() >= 3 && !( side.surf & UndrawnSurfaces ) && texture.name[0];
			// a VMF's all have an id
			if ( in.drawn && side.id )
				builder.drawnSides[side.id] = { in.points, in.normal, in.dist, in.texture };
			in.drawn = in.drawn && bDrawn;
		}
		AddBrush( sides, b->contents, b->mins, b->maxs );
	}

	/// A displacement's base face and what's stored at its vertices
	struct DisplacementInput
	{
		DVector corners[4];
		DVector start;
		FaceTexture texture;
		int contents = 0;
		int power = 0;
		int minTess = 0;
		float smoothingAngle = 0.0f;
		/// Each vertex's offset as a direction and a distance, and its blend alpha
		const Vector *vectors = nullptr;
		const float *dists = nullptr;
		const float *alphas = nullptr;
		/// The corners' texels, null for where the texture has them
		const std::array<double, 2> *texels = nullptr;
	};

	/// A displacement as triangles in its tile's colliding mesh of its material: CCoreDispInfo built as
	/// DispMapToCoreDispInfo builds it, its texture coordinates spread from its base face's corners as the engine's, and a
	/// block of its mesh's chart for its luxels
	void AddDisplacement( const DisplacementInput &disp )
	{
		DVector center = ( disp.corners[0] + disp.corners[1] + disp.corners[2] + disp.corners[3] ) * 0.25;
		auto &tile = TileAt( center );
		const auto &material = MaterialOf( disp.texture.name );
		auto &mesh = tile.meshes[material.index | DisplacementMesh];
		const auto &texture = disp.texture;
		double originU = TextureOrigin( disp.texels ? disp.texels[0][0] : DotProduct( tile.corner, texture.u ) + texture.shiftU, material.width );
		double originV = TextureOrigin( disp.texels ? disp.texels[0][1] : DotProduct( tile.corner, texture.v ) + texture.shiftV, material.height );

		CCoreDispInfo core;
		CCoreDispSurface *surf = core.GetSurface();
		int contents = disp.contents;
		if ( !( contents & ( ALL_VISIBLE_CONTENTS | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP ) ) )
			contents |= CONTENTS_SOLID;
		surf->SetContents( contents );
		surf->SetPointCount( 4 );
		for ( int i = 0; i < 4; ++i )
		{
			const DVector &p = disp.corners[i];
			surf->SetPoint( i, ToVector( p - tile.corner ) );
			double u = disp.texels ? disp.texels[i][0] : DotProduct( p, texture.u ) + texture.shiftU;
			double v = disp.texels ? disp.texels[i][1] : DotProduct( p, texture.v ) + texture.shiftV;
			surf->SetTexCoord( i, Vector2D( (float)( u - originU ), (float)( v - originV ) ) );
		}
		surf->SetPointStart( ToVector( disp.start - tile.corner ) );
		surf->FindSurfPointStartIndex();
		surf->AdjustSurfPointData();
		Vector luxelU = ToVector( texture.luxelU * ( 1.0 / texture.luxelSize ) );
		Vector luxelV = ToVector( texture.luxelV * ( 1.0 / texture.luxelSize ) );
		int luxelSize = std::max( (int)texture.luxelSize, 1 );
		surf->CalcLuxelCoords( luxelSize, false, luxelU, luxelV );

		int size = ( ( 1 << disp.power ) + 1 ) * ( ( 1 << disp.power ) + 1 );
		static Vector vectors[MAX_DISPVERTS];
		static float dists[MAX_DISPVERTS];
		static float alphas[MAX_DISPVERTS];
		for ( int j = 0; j < size; ++j )
		{
			vectors[j] = disp.vectors[j];
			dists[j] = disp.dists[j];
			alphas[j] = disp.alphas[j];
		}
		core.InitDispInfo( disp.power, disp.minTess, disp.smoothingAngle, alphas, vectors, dists );
		core.Create();

		int chartX = 0, chartY = 0;
		mesh.Place( surf->GetLuxelU() + 1, surf->GetLuxelV() + 1, chartX, chartY );
		mesh.luxelSize = mesh.luxelSize > 0.0f ? std::min( mesh.luxelSize, (float)luxelSize ) : (float)luxelSize;
		auto first = (std::uint32_t)mesh.vertices.size();
		for ( int i = 0; i < core.GetSize(); ++i )
		{
			const Vector &p = core.GetVert( i );
			const Vector &n = core.GetNormal( i );
			Vector2D uv, luxel;
			core.GetTexCoord( i, uv );
			core.GetLuxelCoord( 0, i, luxel );
			gmxmap::Vertex vertex{};
			vertex.position[0] = p.x;
			vertex.position[1] = p.y;
			vertex.position[2] = p.z;
			vertex.normal = gmxmap::PackNormal( n.x, n.y, n.z );
			vertex.uv[0] = uv.x;
			vertex.uv[1] = uv.y;
			vertex.luxel[0] = luxel.x + chartX;
			vertex.luxel[1] = luxel.y + chartY;
			// the blend between its material's two textures, as vertex alpha
			auto alpha = (std::uint32_t)std::clamp( (int)( core.GetAlpha( i ) + 0.5f ), 0, 255 );
			vertex.colour = ( alpha << 24 ) | 0x00FFFFFFu;
			mesh.vertices.push_back( vertex );
			tile.Add( DVector( p.x, p.y, p.z ) + tile.corner );
		}
		for ( int t = 0; t < core.GetTriCount(); ++t )
		{
			unsigned short a, b, c;
			core.GetTriIndices( t, a, b, c );
			mesh.indices.push_back( first + a );
			mesh.indices.push_back( first + b );
			mesh.indices.push_back( first + c );
		}
		if ( contents & CONTENTS_SOLID )
			tile.solid = true;
		++g_Builder->displacements;
	}

	void CollectDisplacement( mapdispinfo_t &disp )
	{
		const face_t &face = disp.face;
		const side_t *side = face.originalface;
		const winding_t *w = face.w ? face.w : ( side ? side->winding : NULL );
		if ( !side || !w || w->numpoints != 4 || face.texinfo < 0 )
			return;
		CMapFile *map = g_MainMap;
		const auto &texture = map->side_brushtextures[side - map->brushsides];
		if ( !texture.name[0] || ( side->surf & UndrawnSurfaces ) )
			return;
		DisplacementInput in;
		for ( int i = 0; i < 4; ++i )
			in.corners[i] = w->p[i];
		in.start = disp.startPositionD;
		in.texture = TextureOf( texture );
		// vbsp's texinfo: its luxels may be larger than the side asked for
		const texinfo_t &info = texinfo[face.texinfo];
		Vector luxelU( info.lightmapVecsLuxelsPerWorldUnits[0][0], info.lightmapVecsLuxelsPerWorldUnits[0][1], info.lightmapVecsLuxelsPerWorldUnits[0][2] );
		if ( luxelU.Length() > 0.0f )
			in.texture.luxelSize = (int)( 1.0f / luxelU.Length() );
		in.contents = face.contents;
		in.power = disp.power;
		in.minTess = disp.minTess;
		in.smoothingAngle = disp.smoothingAngle;
		int size = ( ( 1 << disp.power ) + 1 ) * ( ( 1 << disp.power ) + 1 );
		static Vector vectors[MAX_DISPVERTS];
		static float dists[MAX_DISPVERTS];
		for ( int j = 0; j < size; ++j )
		{
			Vector v;
			VectorScale( disp.vectorDisps[j], disp.dispDists[j], v );
			VectorAdd( v, disp.vectorOffsets[j], v );
			dists[j] = VectorLength( v );
			VectorNormalize( v );
			vectors[j] = v;
		}
		in.vectors = vectors;
		in.dists = dists;
		in.alphas = disp.alphaValues;
		AddDisplacement( in );
	}

	/// One of a .gmxmap's: its base face is the one between its corners
	void CollectDisplacement( const gmxc::MapDisplacement &disp )
	{
		const int side = ( 1 << disp.power ) + 1, last = side - 1;
		auto at = [&]( int i, int j ) {
			const gmxc::MapPoint &p = disp.points[i * side + j];
			return DVector( p[0], p[1], p[2] );
		};
		DisplacementInput in;
		const int corners[4][2] = { { 0, 0 }, { last, 0 }, { last, last }, { 0, last } };
		std::array<double, 2> texels[4];
		for ( int k = 0; k < 4; ++k )
		{
			in.corners[k] = at( corners[k][0], corners[k][1] );
			texels[k] = disp.texels[corners[k][0] * side + corners[k][1]];
		}
		in.start = in.corners[0];
		in.texels = texels;
		in.texture.name = disp.material;
		in.texture.luxelU = DVector( disp.axes[0][0], disp.axes[0][1], disp.axes[0][2] );
		in.texture.luxelV = DVector( disp.axes[1][0], disp.axes[1][1], disp.axes[1][2] );
		VectorNormalize( in.texture.luxelU );
		VectorNormalize( in.texture.luxelV );
		in.texture.luxelSize = disp.lightmapScale;
		const textureref_t &material = textureref[FindMiptex( NormalizedPath( disp.material.c_str() ).c_str() )];
		if ( material.flags & UndrawnSurfaces )
			return;
		in.contents = material.contents;
		in.power = disp.power;
		std::vector<Vector> vectors( side * side );
		std::vector<float> dists( side * side );
		for ( int i = 0; i < side; ++i )
		{
			const double down = (double)i / last;
			const DVector from = in.corners[0] + ( in.corners[1] - in.corners[0] ) * down, to = in.corners[3] + ( in.corners[2] - in.corners[3] ) * down;
			for ( int j = 0; j < side; ++j )
			{
				Vector v = ToVector( at( i, j ) - ( from + ( to - from ) * ( (double)j / last ) ) );
				dists[i * side + j] = VectorNormalize( v );
				vectors[i * side + j] = v;
			}
		}
		in.vectors = vectors.data();
		in.dists = dists.data();
		in.alphas = disp.alphas.data();
		AddDisplacement( in );
	}

	struct Point2
	{
		double a = 0.0, b = 0.0;
	};

	double Cross2( const Point2 &from, const Point2 &to, const Point2 &p )
	{
		return ( to.a - from.a ) * ( p.b - from.b ) - ( to.b - from.b ) * ( p.a - from.a );
	}

	/// The polygon's part on the inside of the line from one point to another, inside being sign's side
	std::vector<Point2> ClipToLine( const std::vector<Point2> &polygon, const Point2 &from, const Point2 &to, double sign )
	{
		std::vector<Point2> out;
		for ( size_t i = 0; i < polygon.size(); ++i )
		{
			const auto &p = polygon[i];
			const auto &q = polygon[( i + 1 ) % polygon.size()];
			double dp = Cross2( from, to, p ) * sign;
			double dq = Cross2( from, to, q ) * sign;
			if ( dp >= 0.0 )
				out.push_back( p );
			if ( ( dp >= 0.0 ) != ( dq >= 0.0 ) )
			{
				double f = dp / ( dp - dq );
				out.push_back( { p.a + ( q.a - p.a ) * f, p.b + ( q.b - p.b ) * f } );
			}
		}
		return out;
	}

	/// s and t of a point in the quad, where corner 0 is 0, 0, corner 1 is 0, 1, corner 2 is 1, 1 and corner 3 is 1, 0:
	/// the bilinear map's inverse, by Newton's method
	void QuadCoords( const Point2 *quad, const Point2 &p, double &s, double &t )
	{
		Point2 alongS{ quad[3].a - quad[0].a, quad[3].b - quad[0].b };
		Point2 alongT{ quad[1].a - quad[0].a, quad[1].b - quad[0].b };
		Point2 twist{ quad[0].a - quad[1].a + quad[2].a - quad[3].a, quad[0].b - quad[1].b + quad[2].b - quad[3].b };
		s = t = 0.5;
		for ( int i = 0; i < 16; ++i )
		{
			double fa = quad[0].a + s * alongS.a + t * alongT.a + s * t * twist.a - p.a;
			double fb = quad[0].b + s * alongS.b + t * alongT.b + s * t * twist.b - p.b;
			double dsa = alongS.a + t * twist.a, dsb = alongS.b + t * twist.b;
			double dta = alongT.a + s * twist.a, dtb = alongT.b + s * twist.b;
			double det = dsa * dtb - dsb * dta;
			if ( fabs( det ) < 1e-12 )
				return;
			s -= ( fa * dtb - fb * dta ) / det;
			t -= ( dsa * fb - dsb * fa ) / det;
		}
	}

	/// An overlay's quad: its corners in its basis from its origin, and the texture coordinates across it
	struct OverlayShape
	{
		std::string material;
		DVector origin, u, v, normal;
		Point2 quad[4];
		double startU = 0.0, endU = 1.0, startV = 0.0, endV = 1.0;
	};

	/// An overlay as its pieces on the faces it's on, in their tiles' overlay meshes of its material. Each face goes into
	/// the overlay's basis, is clipped to the overlay's quad there and goes back onto the face along the basis normal.
	/// The quad's corners take StartU StartV, StartU EndV, EndU EndV and EndU StartV, as the engine's do.
	/// Its render order and fade distances aren't kept. False when it's on none of them
	bool AddOverlay( const OverlayShape &overlay, const std::vector<const FaceTarget *> &faces )
	{
		if ( overlay.material.empty() )
			return false;
		const Point2 *quad = overlay.quad;
		double area = 0.0;
		for ( int i = 0; i < 4; ++i )
			area += quad[i].a * quad[( i + 1 ) % 4].b - quad[( i + 1 ) % 4].a * quad[i].b;
		if ( fabs( area ) < 1e-6 )
			return false;
		const auto &material = MaterialOf( overlay.material );
		const DVector &origin = overlay.origin;
		bool placed = false;
		for ( const FaceTarget *face : faces )
		{
			double facing = DotProduct( face->normal, overlay.normal );
			if ( facing < 0.01 )
				continue;
			std::vector<Point2> polygon;
			for ( const auto &point : face->points )
			{
				DVector d = point - origin;
				polygon.push_back( { DotProduct( d, overlay.u ), DotProduct( d, overlay.v ) } );
			}
			for ( int k = 0; k < 4 && polygon.size() >= 3; ++k )
				polygon = ClipToLine( polygon, quad[k], quad[( k + 1 ) % 4], area > 0.0 ? 1.0 : -1.0 );
			if ( polygon.size() < 3 )
				continue;

			std::vector<DVector> points;
			for ( const auto &p : polygon )
			{
				DVector start = origin + overlay.u * p.a + overlay.v * p.b;
				points.push_back( start + overlay.normal * ( ( face->dist - DotProduct( face->normal, start ) ) / facing ) );
			}
			DVector center( 0, 0, 0 );
			for ( const auto &p : points )
				center += p;
			center *= 1.0 / points.size();
			auto &tile = TileAt( center );
			auto &mesh = tile.meshes[material.index | OverlayMesh];
			auto luxels = PlaceLuxels( mesh, face->texture, points.data(), (int)points.size() );
			auto normal = gmxmap::PackNormal( (float)face->normal.x, (float)face->normal.y, (float)face->normal.z );
			auto first = (std::uint32_t)mesh.vertices.size();
			for ( size_t i = 0; i < points.size(); ++i )
			{
				double s = 0.0, t = 0.0;
				QuadCoords( quad, polygon[i], s, t );
				gmxmap::Vertex vertex{};
				for ( int axis = 0; axis < 3; ++axis )
					vertex.position[axis] = (float)( points[i][axis] - tile.corner[axis] );
				vertex.normal = normal;
				vertex.uv[0] = (float)( ( overlay.startU + s * ( overlay.endU - overlay.startU ) ) * material.width );
				vertex.uv[1] = (float)( ( overlay.startV + t * ( overlay.endV - overlay.startV ) ) * material.height );
				luxels.Set( vertex, points[i] );
				vertex.colour = 0xFFFFFFFFu;
				mesh.vertices.push_back( vertex );
				tile.Add( points[i] );
			}
			AddFan( mesh, first, points.data(), (int)points.size(), face->normal );
			placed = true;
		}
		return placed;
	}

	/// An info_overlay on the world faces it lists
	bool CollectOverlay( const mapoverlay_t &overlay )
	{
		auto &builder = *g_Builder;
		OverlayShape shape;
		shape.material = overlay.szMaterialName;
		shape.origin = overlay.vecOrigin;
		for ( int i = 0; i < 4; ++i )
			shape.quad[i] = { overlay.vecUVPoints[i].x, overlay.vecUVPoints[i].y };
		shape.startU = overlay.flU[0];
		shape.endU = overlay.flU[1];
		shape.startV = overlay.flV[0];
		shape.endV = overlay.flV[1];
		const Vector *basis = overlay.vecBasis;
		shape.u = DVector( basis[0].x, basis[0].y, basis[0].z );
		shape.v = DVector( basis[1].x, basis[1].y, basis[1].z );
		shape.normal = DVector( basis[2].x, basis[2].y, basis[2].z );
		std::vector<const FaceTarget *> faces;
		for ( int i = 0; i < overlay.aSideList.Count(); ++i )
		{
			auto found = builder.drawnSides.find( overlay.aSideList[i] );
			if ( found != builder.drawnSides.end() )
				faces.push_back( &found->second );
		}
		return AddOverlay( shape, faces );
	}

	/// A game model in the library, once
	std::uint32_t StudioModelOf( const std::string &path )
	{
		auto &builder = *g_Builder;
		auto found = builder.modelIndex.find( path );
		if ( found != builder.modelIndex.end() )
			return found->second;
		gmxmap::Model model{};
		model.kind = gmxmap::StudioModel;
		model.name = builder.strings.Add( path );
		model.meshFirst = model.hullFirst = model.lodFirst = gmxmap::NoIndex;
		CUtlBuffer buffer;
		if ( g_pFullFileSystem->ReadFile( path.c_str(), NULL, buffer ) && buffer.TellPut() >= (int)sizeof( studiohdr_t ) &&
			!strncmp( (const char *)buffer.Base(), "IDST", 4 ) )
		{
			const studiohdr_t *header = (const studiohdr_t *)buffer.Base();
			for ( int i = 0; i < 3; ++i )
			{
				model.boundsMin[i] = header->hull_min[i];
				model.boundsMax[i] = header->hull_max[i];
			}
		}
		else
		{
			Warning( "gmxbsp: model %s isn't there\n", path.c_str() );
			for ( int i = 0; i < 3; ++i )
			{
				model.boundsMin[i] = -64.0f;
				model.boundsMax[i] = 64.0f;
			}
		}
		auto index = (std::uint32_t)builder.models.size();
		builder.models.push_back( model );
		builder.modelIndex.emplace( path, index );
		return index;
	}

	/// A static prop as an instance of its model in its tile
	void AddInstance( const std::string &path, const DVector &origin, const QAngle &angles, float scale, int skin, bool solid,
		bool castsShadows, bool vertexLit, float fadeMin, float fadeMax )
	{
		auto &builder = *g_Builder;
		Quaternion rotation;
		AngleQuaternion( angles, rotation );

		gmxmap::Instance instance{};
		instance.origin[0] = origin.x;
		instance.origin[1] = origin.y;
		instance.origin[2] = origin.z;
		instance.rotation[0] = rotation.x;
		instance.rotation[1] = rotation.y;
		instance.rotation[2] = rotation.z;
		instance.rotation[3] = rotation.w;
		instance.scale = scale > 0.0f ? scale : 1.0f;
		instance.model = StudioModelOf( path );
		instance.skin = (std::uint32_t)std::max( 0, skin );
		if ( solid )
			instance.flags |= gmxmap::InstanceSolid;
		if ( castsShadows )
			instance.flags |= gmxmap::InstanceCastsShadows;
		if ( !vertexLit )
			instance.flags |= gmxmap::InstanceNoVertexLight;
		instance.fadeMin = std::max( 0.0f, fadeMin );
		instance.fadeMax = std::max( 0.0f, fadeMax );

		auto &tile = TileAt( origin );
		tile.instances.push_back( instance );
		const auto &model = builder.models[instance.model];
		double radius = 0.0;
		for ( int i = 0; i < 3; ++i )
			radius = std::max( radius, (double)std::max( fabs( model.boundsMin[i] ), fabs( model.boundsMax[i] ) ) );
		radius *= instance.scale * sqrt( 3.0 );
		tile.Add( origin - DVector( radius, radius, radius ) );
		tile.Add( origin + DVector( radius, radius, radius ) );
	}

	void CollectStaticProp( entity_t *entity )
	{
		const char *modelName = ValueForKey( entity, "model" );
		if ( !*modelName )
			return;
		DVector origin;
		GetDVectorForKey( entity, "origin", origin );
		QAngle angles;
		GetAnglesForKey( entity, "angles", angles );
		AddInstance( NormalizedPath( modelName ), origin, angles, FloatForKeyWithDefault( entity, "modelscale", 1.0f ), IntForKey( entity, "skin" ),
			IntForKeyWithDefault( entity, "solid", 6 ) != 0, !IntForKey( entity, "disableshadows" ), !IntForKey( entity, "disablevertexlighting" ),
			FloatForKey( entity, "fademindist" ), FloatForKey( entity, "fademaxdist" ) );
	}

	/// The stub's faces as having no lightmaps: no styles and no samples. vbsp leaves each face four style 0 lightmaps at
	/// offset 0, which the engine reads out of the stub's 4 bytes of lighting, and moves about in them when it drops styles
	/// that are all dark (its face lighting setup, the memmove at engine.dll 0x180119763 in 2026.12.03), writing over the heap
	void UnlightStubFaces( std::vector<std::uint8_t> &stub )
	{
		dheader_t header;
		if ( stub.size() < sizeof( header ) )
			Error( "gmxbsp: the stub is too short to be a map\n" );
		memcpy( &header, stub.data(), sizeof( header ) );
		for ( int lump : { LUMP_FACES, LUMP_ORIGINALFACES, LUMP_FACES_HDR } )
		{
			const lump_t &l = header.lumps[lump];
			if ( l.filelen <= 0 )
				continue;
			if ( l.uncompressedSize != 0 || l.fileofs < 0 || (size_t)l.fileofs + l.filelen > stub.size() )
				Error( "gmxbsp: the stub's lump %d isn't plain face records\n", lump );
			for ( int at = 0; at + (int)sizeof( dface_t ) <= l.filelen; at += sizeof( dface_t ) )
			{
				std::uint8_t *face = stub.data() + l.fileofs + at;
				memset( face + offsetof( dface_t, styles ), 255, MAXLIGHTMAPS );
				const int none = -1;
				memcpy( face + offsetof( dface_t, lightofs ), &none, sizeof( none ) );
			}
		}
	}

	/// The world's brushes give way to one small one, out of the way, which keeps the stub a map the engine loads. The engine
	/// wants it to have faces, and lighting data: a map without any is drawn fullbright, models and all
	void MakeStubBrush( entity_t *world )
	{
		CMapFile *map = g_MainMap;
		for ( int i = 0; i < world->numbrushes; ++i )
			map->mapbrushes[world->firstbrush + i].numsides = 0;
		if ( map->nummapbrushsides + 6 > MAX_MAP_BRUSHSIDES )
			Error( "gmxbsp: no brush sides left for the stub\n" );
		if ( world->numbrushes == 0 )
		{
			if ( map->nummapbrushes >= MAX_MAP_BRUSHES )
				Error( "gmxbsp: no brushes left for the stub\n" );
			world->firstbrush = map->nummapbrushes++;
		}
		world->numbrushes = 1;
		mapbrush_t *b = &map->mapbrushes[world->firstbrush];
		b->entitynum = 0;
		b->brushnum = 0;
		b->original_sides = &map->brushsides[map->nummapbrushsides];
		b->numsides = 6;
		b->contents = CONTENTS_SOLID;
		map->nummapbrushsides += 6;

		DVector mins( -16, -16, -15040 ), maxs( 16, 16, -15008 );
		for ( int i = 0; i < 6; ++i )
		{
			int axis = i / 2;
			bool positive = ( i % 2 ) == 0;
			side_t *side = &b->original_sides[i];
			DVector normal( 0, 0, 0 );
			normal[axis] = positive ? 1.0 : -1.0;
			double dist = positive ? maxs[axis] : -mins[axis];
			side->planenum = map->FindFloatPlane( normal, dist );
			brush_texture_t &texture = map->side_brushtextures[side - map->brushsides];
			texture = brush_texture_t();
			V_strncpy( texture.name, "TOOLS/TOOLSBLACK", sizeof( texture.name ) );
			texture.UAxis = axis == 0 ? DVector( 0, 1, 0 ) : DVector( 1, 0, 0 );
			texture.VAxis = axis == 2 ? DVector( 0, -1, 0 ) : DVector( 0, 0, -1 );
			texture.shift[0] = texture.shift[1] = 0.0;
			texture.rotate = 0.0f;
			texture.textureWorldUnitsPerTexel[0] = texture.textureWorldUnitsPerTexel[1] = 0.25f;
			texture.lightmapWorldUnitsPerLuxel = 16.0f;
			int miptex = FindMiptex( texture.name );
			texture.flags = textureref[miptex].flags;
			side->contents = textureref[miptex].contents;
			side->surf = texture.flags;
			side->texinfo = TexinfoForBrushTexture( &map->mapplanes[side->planenum], &texture, DVector( 0, 0, 0 ) );
			side->pMapDisp = NULL;
			side->winding = NULL;
			side->original = NULL;
			side->bevel = false;
			side->visible = true;
			side->tested = false;
			side->next = NULL;
			side->id = -1;
			side->smoothingGroups = 0;
			side->m_bDynamicShadowsEnabled = true;
		}
		map->MakeBrushWindings( b );
		ClearBounds( map->map_mins, map->map_maxs );
		AddPointToBounds( b->mins, map->map_mins, map->map_maxs );
		AddPointToBounds( b->maxs, map->map_mins, map->map_maxs );
	}

	entity_t *AddEntity( const char *className )
	{
		if ( num_entities >= MAX_MAP_ENTITIES )
			Error( "gmxbsp: no room for a %s entity\n", className );
		entity_t *entity = &entities[num_entities++];
		memset( entity, 0, sizeof( *entity ) );
		SetKeyValue( entity, "classname", className );
		return entity;
	}

	std::string NearSource( const char *file )
	{
		if ( !*file || file[0] == '/' || file[0] == '\\' || ( file[0] && file[1] == ':' ) )
			return file;
		char folder[1024];
		V_strncpy( folder, g_szInput, sizeof( folder ) );
		V_StripFilename( folder );
		return std::string( folder ) + ( *folder ? "/" : "" ) + file;
	}

	bool ReadWholeFile( const std::string &path, std::vector<std::uint8_t> &out )
	{
		FILE *file = fopen( path.c_str(), "rb" );
		if ( !file )
			return false;
		fseek( file, 0, SEEK_END );
		long size = ftell( file );
		fseek( file, 0, SEEK_SET );
		out.resize( size > 0 ? (size_t)size : 0 );
		bool read = out.empty() || fread( out.data(), 1, out.size(), file ) == out.size();
		fclose( file );
		return read;
	}

	void ReadSettings( entity_t *settings )
	{
		auto &builder = *g_Builder;
		const char *tileSize = ValueForKey( settings, "tilesize" );
		if ( *tileSize )
		{
			builder.tileSize = atof( tileSize );
			if ( !IsPowerOfTwo( builder.tileSize ) || builder.tileSize < 1024.0 )
				Error( "gmxbsp: gmx_map's tilesize %s isn't a power of two of 1024 or more\n", tileSize );
		}

		const char *lighting = ValueForKey( settings, "lighting" );
		if ( !*lighting || !stricmp( lighting, "realtime" ) )
			builder.lighting = gmxmap::Realtime;
		else if ( !stricmp( lighting, "baked" ) || !stricmp( lighting, "lightmapped" ) )
			builder.lighting = gmxmap::Lightmapped;
		else
			Error( "gmxbsp: gmx_map's lighting is %s, not realtime or baked\n", lighting );
		const char *worldGeneration = ValueForKey( settings, "worldgen" );
		if ( *worldGeneration && stricmp( worldGeneration, "vbsp" ) )
			Error( "gmxbsp: gmx_map's worldgen is %s, not vbsp\n", worldGeneration );
		const char *compression = ValueForKey( settings, "light_compression" );
		if ( *compression && stricmp( compression, "lzma" ) )
			Error( "gmxbsp: gmx_map's light_compression is %s, not lzma\n", compression );

		builder.importMap = ValueForKey( settings, "import" );
		GetDVectorForKey( settings, "import_origin", builder.importOrigin );

		auto &sea = builder.sea;
		const char *seaMaterial = ValueForKey( settings, "sea_material" );
		if ( *seaMaterial )
		{
			sea.on = true;
			sea.material = seaMaterial;
			sea.underside = ValueForKey( settings, "sea_undersidematerial" );
			sea.surface = FloatForKey( settings, "sea_height" );
			const char *depth = ValueForKey( settings, "sea_depth" );
			if ( *depth )
				sea.depth = atof( depth );
		}
	}

	/// Entity lump text as each entity's keys and values, in order
	std::vector<std::vector<std::pair<std::string, std::string>>> ParseEntityText( const char *text, size_t length )
	{
		std::vector<std::vector<std::pair<std::string, std::string>>> out;
		size_t at = 0;
		auto skipSpace = [&]() {
			while ( at < length && ( isspace( (unsigned char)text[at] ) || !text[at] ) )
				++at;
		};
		auto quoted = [&]( std::string &value ) {
			skipSpace();
			if ( at >= length || text[at] != '"' )
				return false;
			size_t end = ++at;
			while ( end < length && text[end] != '"' )
				++end;
			value.assign( text + at, end - at );
			at = end + 1;
			return true;
		};
		for ( ;; )
		{
			skipSpace();
			if ( at >= length || text[at] != '{' )
				break;
			++at;
			auto &entity = out.emplace_back();
			for ( ;; )
			{
				skipSpace();
				if ( at < length && text[at] == '}' )
				{
					++at;
					break;
				}
				std::string key, value;
				if ( !quoted( key ) || !quoted( value ) )
					return out;
				entity.emplace_back( std::move( key ), std::move( value ) );
			}
		}
		return out;
	}

	/// Keeps a key the entity may have already, as outputs repeat theirs
	void AddKey( entity_t *entity, const std::string &key, const std::string &value )
	{
		epair_t *pair = (epair_t *)malloc( sizeof( epair_t ) );
		pair->key = copystring( key.c_str() );
		pair->value = copystring( value.c_str() );
		pair->next = entity->epairs;
		entity->epairs = pair;
	}

	/// The compiled map a gmx_map's import names: a .bsp path, near the .vmf when relative, or a map in the game's maps
	std::string ImportPath( const std::string &name )
	{
		if ( name.size() > 4 && !stricmp( name.c_str() + name.size() - 4, ".bsp" ) )
			return NearSource( name.c_str() );
		char full[MAX_PATH];
		std::string relative = "maps/" + name + ".bsp";
		if ( !g_pFullFileSystem->RelativePathToFullPath( relative.c_str(), "GAME", full, sizeof( full ) ) )
			Error( "gmxbsp: gmx_map's import %s isn't a map the game has\n", name.c_str() );
		return full;
	}

	/// The compiled map gmx_map's import names, moved by import_origin: its world brushes as pieces and faces, its
	/// displacements, overlays and static props, and its point entities, as this map's own. Its 3D skybox and brush
	/// entities are left out and its lighting is dropped. Its pakfile is searched for its materials and copied into this
	/// map's
	void ImportMap( entity_t *world )
	{
		auto &builder = *g_Builder;
		const DVector &offset = builder.importOrigin;
		auto path = ImportPath( builder.importMap );
		gmxbsp::Map bsp;
		std::string error;
		gmxbsp::LoadOptions options;
		options.skipUnwidened = true;
		if ( !gmxbsp::Load( path.c_str(), bsp, &error, options ) )
			Error( "gmxbsp: can't read %s: %s\n", path.c_str(), error.c_str() );
		g_pFullFileSystem->AddSearchPath( path.c_str(), "GAME", PATH_ADD_TO_HEAD );

		auto raw = [&]( int lump ) -> const gmxbsp::Bytes & { return bsp.stock[lump].data; };
		auto read32 = [&]( int lump, size_t index, size_t stride, size_t at ) {
			std::int32_t value = 0;
			const auto &data = raw( lump );
			if ( ( index + 1 ) * stride <= data.size() )
				memcpy( &value, data.data() + index * stride + at, 4 );
			return value;
		};

		gmxbsp::Bytes pak = raw( LUMP_PAKFILE );
		int packed = 0;
		if ( !pak.empty() )
		{
			IZip *zip = IZip::CreateZip();
			zip->ParseFromBuffer( pak.data(), (int)pak.size() );
			char name[MAX_PATH];
			int size = 0;
			for ( int id = zip->GetNextFilename( -1, name, sizeof( name ), size ); id != -1; id = zip->GetNextFilename( id, name, sizeof( name ), size ) )
			{
				CUtlBuffer buffer;
				if ( zip->ReadFileFromZip( name, false, buffer ) )
				{
					AddBufferToPak( GetPakFile(), name, buffer.Base(), buffer.TellPut(), false );
					++packed;
				}
			}
			IZip::ReleaseZip( zip );
		}

		auto textureName = [&]( int texinfo ) -> std::string {
			if ( texinfo < 0 || texinfo >= (int)bsp.texinfo.size() )
				return {};
			// dtexdata_t is 32 bytes, its name's string table index after the reflectivity
			int id = read32( LUMP_TEXDATA, (size_t)bsp.texinfo[texinfo].texdata, 32, 12 );
			int at = read32( LUMP_TEXDATA_STRING_TABLE, (size_t)id, 4, 0 );
			const auto &chars = raw( LUMP_TEXDATA_STRING_DATA );
			if ( at < 0 || (size_t)at >= chars.size() )
				return {};
			const char *start = (const char *)chars.data() + at;
			return std::string( start, strnlen( start, chars.size() - at ) );
		};
		auto faceTexture = [&]( int texinfo ) {
			FaceTexture out;
			const auto &info = bsp.texinfo[texinfo];
			out.name = textureName( texinfo );
			out.u = DVector( info.textureVecs[0][0], info.textureVecs[0][1], info.textureVecs[0][2] );
			out.v = DVector( info.textureVecs[1][0], info.textureVecs[1][1], info.textureVecs[1][2] );
			// texels stay where they were on the moved faces
			out.shiftU = info.textureVecs[0][3] - DotProduct( out.u, offset );
			out.shiftV = info.textureVecs[1][3] - DotProduct( out.v, offset );
			out.luxelU = DVector( info.lightmapVecs[0][0], info.lightmapVecs[0][1], info.lightmapVecs[0][2] );
			out.luxelV = DVector( info.lightmapVecs[1][0], info.lightmapVecs[1][1], info.lightmapVecs[1][2] );
			double perUnit = VectorLength( out.luxelU );
			out.luxelSize = perUnit > 0.0 ? 1.0 / perUnit : 16.0;
			VectorNormalize( out.luxelU );
			VectorNormalize( out.luxelV );
			return out;
		};
		auto drawn = [&]( int texinfo ) {
			return texinfo >= 0 && texinfo < (int)bsp.texinfo.size() && !( bsp.texinfo[texinfo].flags & UndrawnSurfaces ) && !textureName( texinfo ).empty();
		};
		const auto &text = raw( LUMP_ENTITIES );
		auto entities = ParseEntityText( (const char *)text.data(), text.size() );
		auto keyOf = []( const std::vector<std::pair<std::string, std::string>> &keys, const char *name ) -> std::string {
			for ( const auto &[key, value] : keys )
			{
				if ( key == name )
					return value;
			}
			return {};
		};

		// its 3D skybox: the empty leaves of the area sky_camera is in, as a box. GMX maps have none, and lit at load from
		// above it would shade the map under it
		DVector skyMins( 1e300, 1e300, 1e300 ), skyMaxs( -1e300, -1e300, -1e300 );
		for ( const auto &keys : entities )
		{
			double x = 0, y = 0, z = 0;
			if ( keyOf( keys, "classname" ) != "sky_camera" || sscanf( keyOf( keys, "origin" ).c_str(), "%lf %lf %lf", &x, &y, &z ) != 3 ||
				bsp.models.empty() )
				continue;
			int node = bsp.models[0].headnode;
			while ( node >= 0 )
			{
				const auto &plane = bsp.planes[bsp.nodes[node].planenum];
				double side = plane.normal[0] * x + plane.normal[1] * y + plane.normal[2] * z - plane.dist;
				node = bsp.nodes[node].children[side >= 0.0 ? 0 : 1];
			}
			int area = bsp.leafs[-1 - node].area;
			if ( area <= 0 )
				continue;
			for ( const auto &leaf : bsp.leafs )
			{
				if ( leaf.area != area || ( leaf.contents & CONTENTS_SOLID ) )
					continue;
				for ( int axis = 0; axis < 3; ++axis )
				{
					skyMins[axis] = std::min( skyMins[axis], leaf.mins[axis] );
					skyMaxs[axis] = std::max( skyMaxs[axis], leaf.maxs[axis] );
				}
			}
		}
		// in the imported map's coordinates
		auto inSky = [&]( const DVector &point ) {
			for ( int axis = 0; axis < 3; ++axis )
			{
				if ( point[axis] < skyMins[axis] || point[axis] > skyMaxs[axis] )
					return false;
			}
			return true;
		};
		int skyContent = 0;

		auto facePoints = [&]( const gmxbsp::Face &face ) {
			std::vector<DVector> points;
			for ( int e = 0; e < face.numedges; ++e )
			{
				int edge = read32( LUMP_SURFEDGES, (size_t)( face.firstedge + e ), 4, 0 );
				int vertex = edge < 0 ? bsp.edges[-edge].v[1] : bsp.edges[edge].v[0];
				const double *p = bsp.vertexes[vertex].point;
				points.push_back( DVector( p[0], p[1], p[2] ) + offset );
			}
			return points;
		};

		// the world's brushes are the ones in its model's leaves
		const auto &brushLump = raw( LUMP_BRUSHES );
		size_t brushCount = brushLump.size() / 12;
		std::vector<char> inWorld( brushCount, 0 );
		std::vector<int> stack{ bsp.models.empty() ? -1 : bsp.models[0].headnode };
		while ( !stack.empty() && !bsp.models.empty() )
		{
			int node = stack.back();
			stack.pop_back();
			if ( node < 0 )
			{
				const auto &leaf = bsp.leafs[-1 - node];
				for ( std::uint32_t k = 0; k < leaf.numleafbrushes; ++k )
				{
					auto brush = bsp.leafBrushes[leaf.firstleafbrush + k];
					if ( brush < brushCount )
						inWorld[brush] = 1;
				}
				continue;
			}
			stack.push_back( bsp.nodes[node].children[0] );
			stack.push_back( bsp.nodes[node].children[1] );
		}
		int brushes = 0;
		for ( size_t b = 0; b < brushCount; ++b )
		{
			int firstSide = read32( LUMP_BRUSHES, b, 12, 0 ), sideCount = read32( LUMP_BRUSHES, b, 12, 4 );
			int contents = read32( LUMP_BRUSHES, b, 12, 8 );
			if ( !inWorld[b] || !( contents & PieceContents ) || sideCount <= 0 )
				continue;
			std::vector<SideInput> sides( sideCount );
			for ( int i = 0; i < sideCount; ++i )
			{
				const auto &side = bsp.brushSides[firstSide + i];
				const auto &plane = bsp.planes[side.planenum];
				auto &in = sides[i];
				in.normal = DVector( plane.normal[0], plane.normal[1], plane.normal[2] );
				in.dist = plane.dist + DotProduct( in.normal, offset );
				in.bevel = side.bevel != 0;
				if ( side.texinfo >= 0 && side.texinfo < (int)bsp.texinfo.size() )
					in.texture = faceTexture( side.texinfo );
				in.drawn = !in.bevel && drawn( side.texinfo );
			}
			DVector mins( 1e300, 1e300, 1e300 ), maxs( -1e300, -1e300, -1e300 );
			for ( int i = 0; i < sideCount; ++i )
			{
				auto &in = sides[i];
				if ( in.bevel )
					continue;
				winding_t *w = BaseWindingForPlane( in.normal, in.dist );
				for ( int j = 0; j < sideCount && w; ++j )
				{
					if ( j != i && !sides[j].bevel )
						ChopWindingInPlace( &w, sides[j].normal * -1.0, -sides[j].dist, 0 );
				}
				if ( !w )
					continue;
				in.points.assign( w->p, w->p + w->numpoints );
				FreeWinding( w );
				for ( const auto &p : in.points )
				{
					for ( int axis = 0; axis < 3; ++axis )
					{
						mins[axis] = std::min( mins[axis], p[axis] );
						maxs[axis] = std::max( maxs[axis], p[axis] );
					}
				}
				in.drawn = in.drawn && in.points.size() >= 3;
			}
			if ( mins.x > maxs.x )
				continue;
			if ( inSky( ( mins + maxs ) * 0.5 - offset ) )
			{
				++skyContent;
				continue;
			}
			AddBrush( sides, contents, mins, maxs );
			++brushes;
		}

		int displacements = builder.displacements;
		const auto &dispVerts = raw( LUMP_DISP_VERTS );
		static Vector vectors[MAX_DISPVERTS];
		static float dists[MAX_DISPVERTS];
		static float alphas[MAX_DISPVERTS];
		const auto &model = bsp.models.empty() ? gmxbsp::Model{} : bsp.models[0];
		for ( int f = model.firstface; f < model.firstface + model.numfaces; ++f )
		{
			const auto &face = bsp.faces[f];
			if ( face.dispinfo < 0 || face.numedges != 4 || !drawn( face.texinfo ) )
				continue;
			const auto &d = bsp.dispInfo[face.dispinfo];
			int size = ( ( 1 << d.power ) + 1 ) * ( ( 1 << d.power ) + 1 );
			// CDispVert: a direction, a distance and an alpha
			if ( d.dispVertStart < 0 || ( (size_t)d.dispVertStart + size ) * 20 > dispVerts.size() )
				continue;
			for ( int j = 0; j < size; ++j )
			{
				float vert[5];
				memcpy( vert, dispVerts.data() + ( (size_t)d.dispVertStart + j ) * 20, sizeof( vert ) );
				vectors[j].Init( vert[0], vert[1], vert[2] );
				dists[j] = vert[3];
				alphas[j] = vert[4];
			}
			auto points = facePoints( face );
			if ( inSky( ( points[0] + points[1] + points[2] + points[3] ) * 0.25 - offset ) )
			{
				++skyContent;
				continue;
			}
			DisplacementInput in;
			for ( int i = 0; i < 4; ++i )
				in.corners[i] = points[i];
			in.start = DVector( d.startPosition[0], d.startPosition[1], d.startPosition[2] ) + offset;
			in.texture = faceTexture( face.texinfo );
			in.contents = d.contents;
			in.power = d.power;
			in.minTess = d.minTess;
			in.smoothingAngle = d.smoothingAngle;
			in.vectors = vectors;
			in.dists = dists;
			in.alphas = alphas;
			AddDisplacement( in );
		}
		displacements = builder.displacements - displacements;

		int overlays = 0, overlaysLeftOut = 0;
		for ( const auto &overlay : bsp.overlays )
		{
			if ( inSky( DVector( overlay.origin[0], overlay.origin[1], overlay.origin[2] ) ) )
			{
				++skyContent;
				continue;
			}
			OverlayShape shape;
			shape.material = textureName( overlay.texInfo );
			shape.origin = DVector( overlay.origin[0], overlay.origin[1], overlay.origin[2] ) + offset;
			for ( int i = 0; i < 4; ++i )
				shape.quad[i] = { overlay.uvPoints[i][0], overlay.uvPoints[i][1] };
			shape.startU = overlay.u[0];
			shape.endU = overlay.u[1];
			shape.startV = overlay.v[0];
			shape.endV = overlay.v[1];
			// vbsp keeps the basis's u in the corners' unused z, and whether v is flipped in the last one's
			shape.u = DVector( overlay.uvPoints[0][2], overlay.uvPoints[1][2], overlay.uvPoints[2][2] );
			shape.normal = DVector( overlay.basisNormal[0], overlay.basisNormal[1], overlay.basisNormal[2] );
			shape.v = CrossProduct( shape.normal, shape.u );
			if ( overlay.uvPoints[3][2] == 1.0f )
				shape.v = shape.v * -1.0;
			std::vector<FaceTarget> targets;
			int faceCount = (int)( overlay.faceCountAndRenderOrder & 0x3FFF );
			for ( int i = 0; i < faceCount && i < 64; ++i )
			{
				int f = overlay.faces[i];
				if ( f < 0 || f >= (int)bsp.faces.size() )
					continue;
				const auto &face = bsp.faces[f];
				if ( face.dispinfo >= 0 || face.texinfo < 0 || face.texinfo >= (int)bsp.texinfo.size() )
					continue;
				FaceTarget target;
				target.points = facePoints( face );
				const auto &plane = bsp.planes[face.planenum];
				target.normal = DVector( plane.normal[0], plane.normal[1], plane.normal[2] );
				target.dist = plane.dist;
				if ( face.side )
				{
					target.normal = target.normal * -1.0;
					target.dist = -target.dist;
				}
				target.dist += DotProduct( target.normal, offset );
				target.texture = faceTexture( face.texinfo );
				targets.push_back( std::move( target ) );
			}
			std::vector<const FaceTarget *> faces;
			for ( const auto &target : targets )
				faces.push_back( &target );
			++( AddOverlay( shape, faces ) ? overlays : overlaysLeftOut );
		}
		builder.overlays += overlays;
		builder.removedOverlays += overlaysLeftOut + (int)bsp.waterOverlays.size();

		const auto &props = bsp.staticProps;
		int propCount = 0;
		for ( const auto &prop : props.props )
		{
			if ( prop.propType >= props.names.size() )
				continue;
			if ( inSky( DVector( prop.origin[0], prop.origin[1], prop.origin[2] ) ) )
			{
				++skyContent;
				continue;
			}
			const auto &name = props.names[prop.propType];
			std::string path( name.data(), strnlen( name.data(), name.size() ) );
			AddInstance( NormalizedPath( path.c_str() ), DVector( prop.origin[0], prop.origin[1], prop.origin[2] ) + offset,
				QAngle( prop.angles[0], prop.angles[1], prop.angles[2] ), prop.uniformScale, prop.skin, prop.solid != 0,
				!( prop.flags & STATIC_PROP_NO_SHADOW ), !( prop.flags & STATIC_PROP_NO_PER_VERTEX_LIGHTING ), prop.fadeMinDist, prop.fadeMaxDist );
			++propCount;
		}

		int entityCount = 0, brushEntities = 0;
		for ( const auto &keys : entities )
		{
			std::string className, model;
			for ( const auto &[key, value] : keys )
			{
				if ( key == "classname" )
					className = value;
				else if ( key == "model" )
					model = value;
			}
			if ( className == "worldspawn" )
			{
				// the .vmf's own worldspawn keys win
				for ( const auto &[key, value] : keys )
				{
					if ( !*ValueForKey( world, const_cast<char *>( key.c_str() ) ) )
						SetKeyValue( world, key.c_str(), value.c_str() );
				}
				continue;
			}
			if ( className.empty() || className == "sky_camera" )
				continue;
			double x = 0, y = 0, z = 0;
			// the skybox's room also holds the map's fog, sun, sky paint and logic, kept wherever they are. What's seen there
			// and its lamps go
			bool shown = !model.empty() || className == "light" || className == "light_spot" || className == "light_dynamic";
			if ( shown && sscanf( keyOf( keys, "origin" ).c_str(), "%lf %lf %lf", &x, &y, &z ) == 3 && inSky( DVector( x, y, z ) ) )
			{
				++skyContent;
				continue;
			}
			// a brush entity's model is one of the map's own, which this map doesn't have
			if ( !model.empty() && model[0] == '*' )
			{
				++brushEntities;
				continue;
			}
			entity_t *entity = AddEntity( className.c_str() );
			for ( auto pair = keys.rbegin(); pair != keys.rend(); ++pair )
			{
				if ( pair->first == "classname" )
					continue;
				std::string value = pair->second;
				if ( pair->first == "origin" )
				{
					double x = 0, y = 0, z = 0;
					if ( sscanf( value.c_str(), "%lf %lf %lf", &x, &y, &z ) == 3 )
					{
						char moved[128];
						sprintf( moved, "%.17g %.17g %.17g", x + offset.x, y + offset.y, z + offset.z );
						value = moved;
					}
				}
				AddKey( entity, pair->first, value );
			}
			++entityCount;
		}

		Msg( "gmxbsp: imported %s: %d brushes, %d displacements, %d overlays, %d props, %d entities, %d files\n", path.c_str(), brushes,
			displacements, overlays, propCount, entityCount, packed );
		if ( skyContent )
			Warning( "gmxbsp: %s's 3D skybox left out: %d brushes, displacements, overlays, props and entities\n", path.c_str(), skyContent );
		if ( brushEntities )
			Warning( "gmxbsp: %d of %s's brush entities left out\n", brushEntities, path.c_str() );
	}

	/// Luxel axes as vbsp's texture axes go: the world axes nearest a face's plane, the floor's first
	void LuxelAxes( const DVector &normal, DVector &u, DVector &v )
	{
		double x = fabs( normal.x ), y = fabs( normal.y ), z = fabs( normal.z );
		if ( z >= x && z >= y )
		{
			u = DVector( 1, 0, 0 );
			v = DVector( 0, -1, 0 );
		}
		else if ( x >= y )
		{
			u = DVector( 0, 1, 0 );
			v = DVector( 0, 0, -1 );
		}
		else
		{
			u = DVector( 1, 0, 0 );
			v = DVector( 0, 0, -1 );
		}
	}

	/// LuxelAxes, but a floor's turned about the vertical to the smallest rectangle around its points seen from above,
	/// when that's clearly smaller. A road running across the world's axes gets a lightmap along it
	void TightLuxelAxes( const DVector &normal, const std::vector<DVector> &points, DVector &u, DVector &v )
	{
		LuxelAxes( normal, u, v );
		if ( !( fabs( normal.z ) >= fabs( normal.x ) && fabs( normal.z ) >= fabs( normal.y ) ) || points.size() < 3 )
			return;
		// the convex hull seen from above, by the monotone chain
		std::vector<std::array<double, 2>> flat;
		for ( const auto &p : points )
			flat.push_back( { p.x, p.y } );
		std::sort( flat.begin(), flat.end() );
		flat.erase( std::unique( flat.begin(), flat.end() ), flat.end() );
		if ( flat.size() < 3 )
			return;
		auto turn = []( const std::array<double, 2> &o, const std::array<double, 2> &a, const std::array<double, 2> &b ) {
			return ( a[0] - o[0] ) * ( b[1] - o[1] ) - ( a[1] - o[1] ) * ( b[0] - o[0] );
		};
		std::vector<std::array<double, 2>> hull( flat.size() * 2 );
		std::size_t k = 0;
		for ( std::size_t i = 0; i < flat.size(); ++i )
		{
			while ( k >= 2 && turn( hull[k - 2], hull[k - 1], flat[i] ) <= 0.0 )
				--k;
			hull[k++] = flat[i];
		}
		for ( std::size_t i = flat.size() - 1, lower = k + 1; i-- > 0; )
		{
			while ( k >= lower && turn( hull[k - 2], hull[k - 1], flat[i] ) <= 0.0 )
				--k;
			hull[k++] = flat[i];
		}
		hull.resize( k - 1 );

		auto area = [&]( double angle ) {
			double c = cos( angle ), s = sin( angle );
			double low[2] = { 1e300, 1e300 }, high[2] = { -1e300, -1e300 };
			for ( const auto &p : hull )
			{
				double at[2] = { p[0] * c + p[1] * s, p[0] * s - p[1] * c };
				for ( int axis = 0; axis < 2; ++axis )
				{
					low[axis] = std::min( low[axis], at[axis] );
					high[axis] = std::max( high[axis], at[axis] );
				}
			}
			return ( high[0] - low[0] ) * ( high[1] - low[1] );
		};
		double straight = area( 0.0 ), best = straight, bestAngle = 0.0;
		for ( std::size_t i = 0; i < hull.size(); ++i )
		{
			const auto &a = hull[i], &b = hull[( i + 1 ) % hull.size()];
			double angle = atan2( b[1] - a[1], b[0] - a[0] );
			double turned = area( angle );
			if ( turned < best )
			{
				best = turned;
				bestAngle = angle;
			}
		}
		if ( best > straight * 0.9 )
			return;
		u = DVector( cos( bestAngle ), sin( bestAngle ), 0.0 );
		v = DVector( sin( bestAngle ), -cos( bestAngle ), 0.0 );
	}

	/// Triangles as faces in their tiles' meshes: the triangles that touch, share a material and lie in one plane are a
	/// face, with a lightmap of its own in the mesh's chart. Faces facing up that touch share one instead
	void AddTriangleMesh( const gmxc::TriangleMesh &out, const MeshStorage &storage )
	{
		size_t count = out.triangles.size();
		auto at = [&]( std::uint32_t vertex ) {
			const double *p = out.vertices[vertex].position;
			return DVector( p[0], p[1], p[2] );
		};
		std::vector<DVector> normals( count );
		std::vector<double> dists( count );
		std::vector<bool> kept( count );
		std::vector<std::uint32_t> parent( count );
		std::vector<std::vector<std::uint32_t>> touching( out.vertices.size() );
		for ( size_t t = 0; t < count; ++t )
		{
			const auto &triangle = out.triangles[t];
			parent[t] = (std::uint32_t)t;
			if ( triangle.material >= out.materials.size() )
				continue;
			DVector a = at( triangle.vertices[0] ), b = at( triangle.vertices[1] ), c = at( triangle.vertices[2] );
			// clockwise seen from the front
			DVector normal = CrossProduct( c - a, b - a );
			double length = VectorLength( normal );
			if ( length < 1e-6 )
				continue;
			normals[t] = normal * ( 1.0 / length );
			dists[t] = DotProduct( normals[t], a );
			kept[t] = true;
			for ( auto vertex : triangle.vertices )
				touching[vertex].push_back( (std::uint32_t)t );
		}
		auto root = [&]( std::uint32_t t ) {
			while ( parent[t] != t )
				t = parent[t] = parent[parent[t]];
			return t;
		};
		// faces facing up are left apart: they share lightmaps in regions below, which keep to a size, where a flat run of
		// them (ground levelled along a road) can wind a long way
		const double RegionUp = 0.3;
		for ( const auto &around : touching )
		{
			for ( size_t i = 0; i < around.size(); ++i )
			{
				for ( size_t j = i + 1; j < around.size(); ++j )
				{
					auto p = around[i], q = around[j];
					if ( normals[p].z < RegionUp && out.triangles[p].material == out.triangles[q].material && DotProduct( normals[p], normals[q] ) > 0.9999 &&
						fabs( dists[p] - dists[q] ) < 0.05 )
						parent[root( p )] = root( q );
				}
			}
		}
		std::map<std::uint32_t, std::vector<std::uint32_t>> faces;
		for ( size_t t = 0; t < count; ++t )
		{
			if ( kept[t] )
				faces[root( (std::uint32_t)t )].push_back( (std::uint32_t)t );
		}

		struct Group
		{
			const std::vector<std::uint32_t> *triangles = nullptr;
			std::map<std::uint32_t, std::uint32_t> local;
			std::vector<std::uint32_t> order;
			std::vector<DVector> points;
			DVector mins{ 1e300, 1e300, 1e300 }, maxs{ -1e300, -1e300, -1e300 };
			double lowU = 1e300, lowV = 1e300;
			TileBuild *tile = nullptr;
			std::uint32_t meshKey = 0;
			DVector front;
			// faces facing up enough to be lit from above as one: their region, else -1
			std::int64_t region = -1;
		};
		std::vector<Group> groups;
		groups.reserve( faces.size() );
		for ( const auto &entry : faces )
		{
			Group &group = groups.emplace_back();
			group.triangles = &entry.second;
			for ( auto t : entry.second )
			{
				for ( auto vertex : out.triangles[t].vertices )
				{
					if ( group.local.count( vertex ) )
						continue;
					group.local[vertex] = (std::uint32_t)group.points.size();
					group.order.push_back( vertex );
					group.points.push_back( at( vertex ) );
					AddPointToBounds( group.points.back(), group.mins, group.maxs );
					group.lowU = std::min( group.lowU, out.vertices[vertex].texel[0] );
					group.lowV = std::min( group.lowV, out.vertices[vertex].texel[1] );
				}
			}
			group.tile = &TileAt( ( group.mins + group.maxs ) * 0.5 );
			const auto &material = MaterialOf( out.materials[out.triangles[entry.second[0]].material] );
			group.meshKey = material.index | ObjectMesh | ( storage.collides ? 0u : NoCollideMesh );
			group.front = normals[entry.second[0]];
		}

		// Faces that touch, share a tile and material and face up share one lightmap laid out from above, so their luxels
		// run on across their edges. A region grows face by face up to RegionLuxels across, onto faces within about 45
		// degrees of the one they touch (RegionTurn, the cosine): a fold, like a road's deck and the skirt down its side, would put both faces'
		// samples in the luxels along it, the skirt's under the ground
		const double RegionLuxels = 64.0, RegionTurn = 0.7;
		{
			// each point's groups, by a hash of the point in sixteenths: groups that share a point touch
			auto key = [&]( const DVector &p ) {
				std::uint64_t h = 1469598103934665603ull;
				for ( double v : { p.x, p.y, p.z } )
					h = ( h ^ (std::uint64_t)(std::int64_t)floor( v * 16.0 + 0.5 ) ) * 1099511628211ull;
				return h;
			};
			std::vector<std::pair<std::uint64_t, std::uint32_t>> byPoint;
			for ( std::uint32_t g = 0; g < groups.size(); ++g )
			{
				if ( groups[g].front.z < RegionUp )
					continue;
				for ( const DVector &p : groups[g].points )
					byPoint.push_back( { key( p ), g } );
			}
			std::sort( byPoint.begin(), byPoint.end() );
			auto touching = [&]( const DVector &p ) {
				const std::uint64_t k = key( p );
				return std::equal_range( byPoint.begin(), byPoint.end(), std::make_pair( k, 0u ),
					[]( const auto &a, const auto &b ) { return a.first < b.first; } );
			};
			std::int64_t nRegions = 0;
			for ( std::uint32_t g = 0; g < groups.size(); ++g )
			{
				if ( groups[g].front.z < RegionUp || groups[g].region >= 0 )
					continue;
				const std::int64_t region = nRegions++;
				DVector mins = groups[g].mins, maxs = groups[g].maxs;
				std::vector<std::uint32_t> open = { g };
				groups[g].region = region;
				while ( !open.empty() )
				{
					const Group &here = groups[open.back()];
					open.pop_back();
					for ( const DVector &p : here.points )
					{
						const auto range = touching( p );
						for ( auto it = range.first; it != range.second; ++it )
						{
							Group &next = groups[it->second];
							if ( next.region >= 0 || next.tile != here.tile || next.meshKey != here.meshKey ||
								DotProduct( next.front, here.front ) < RegionTurn )
								continue;
							DVector grownMins = mins, grownMaxs = maxs;
							AddPointToBounds( next.mins, grownMins, grownMaxs );
							AddPointToBounds( next.maxs, grownMins, grownMaxs );
							if ( std::max( grownMaxs.x - grownMins.x, grownMaxs.y - grownMins.y ) > RegionLuxels * storage.luxelSize )
								continue;
							mins = grownMins;
							maxs = grownMaxs;
							next.region = region;
							open.push_back( it->second );
						}
					}
				}
			}
		}
		std::map<std::int64_t, std::vector<std::uint32_t>> regions;
		for ( std::uint32_t g = 0; g < groups.size(); ++g )
			regions[groups[g].region >= 0 ? groups[g].region : -1 - (std::int64_t)g].push_back( g );

		for ( const auto &[region, members] : regions )
		{
			const Group &first = groups[members[0]];
			auto &tile = *first.tile;
			auto &mesh = tile.meshes[first.meshKey];
			const auto &name = out.materials[out.triangles[( *first.triangles )[0]].material];
			const auto &material = MaterialOf( name );
			FaceTexture texture;
			texture.name = name;
			texture.luxelSize = storage.luxelSize;
			LuxelPlace luxels;
			if ( members.size() == 1 )
			{
				TightLuxelAxes( first.front, first.points, texture.luxelU, texture.luxelV );
				luxels = PlaceLuxels( mesh, texture, first.points.data(), (int)first.points.size() );
			}
			else
			{
				// seen from above: luxel axes level, the region's points flattened onto the ground plane
				std::vector<DVector> flat;
				for ( auto g : members )
				{
					for ( const DVector &p : groups[g].points )
						flat.push_back( DVector( p.x, p.y, 0.0 ) );
				}
				// on the world's luxel grid, which its neighbours share so their luxels meet without a seam, unless turning
				// it saves half its luxels (a road going across the grid)
				DVector gridU, gridV;
				LuxelAxes( DVector( 0, 0, 1 ), gridU, gridV );
				TightLuxelAxes( DVector( 0, 0, 1 ), flat, texture.luxelU, texture.luxelV );
				auto area = [&]( const DVector &u, const DVector &v ) {
					double low[2] = { 1e300, 1e300 }, high[2] = { -1e300, -1e300 };
					for ( const DVector &p : flat )
					{
						const double at[2] = { DotProduct( p, u ), DotProduct( p, v ) };
						for ( int k = 0; k < 2; ++k )
							low[k] = std::min( low[k], at[k] ), high[k] = std::max( high[k], at[k] );
					}
					return ( high[0] - low[0] + texture.luxelSize ) * ( high[1] - low[1] + texture.luxelSize );
				};
				if ( area( texture.luxelU, texture.luxelV ) > 0.5 * area( gridU, gridV ) )
				{
					texture.luxelU = gridU;
					texture.luxelV = gridV;
				}
				luxels = PlaceLuxels( mesh, texture, flat.data(), (int)flat.size() );

				// its faces share vertices where they meet, normals averaged over the faces round each that face within
				// about 25 degrees of each other: shaded smoothly, as the heightfield ground is
				double lowU = 1e300, lowV = 1e300;
				for ( auto g : members )
					lowU = std::min( lowU, groups[g].lowU ), lowV = std::min( lowV, groups[g].lowV );
				const double originU = TextureOrigin( lowU, material.width ), originV = TextureOrigin( lowV, material.height );
				using SharedKey = std::tuple<std::int64_t, std::int64_t, std::int64_t, float, float, std::uint32_t, std::uint32_t>;
				std::map<SharedKey, std::vector<std::pair<DVector, std::uint32_t>>> shared;
				const auto first = (std::uint32_t)mesh.vertices.size();
				std::vector<DVector> sums;
				std::vector<std::uint32_t> index;
				for ( auto g : members )
				{
					const Group &group = groups[g];
					index.assign( group.points.size(), 0 );
					for ( size_t i = 0; i < group.points.size(); ++i )
					{
						const DVector &p = group.points[i];
						gmxmap::Vertex vertex{};
						for ( int axis = 0; axis < 3; ++axis )
							vertex.position[axis] = (float)( p[axis] - tile.corner[axis] );
						vertex.uv[0] = (float)( out.vertices[group.order[i]].texel[0] - originU );
						vertex.uv[1] = (float)( out.vertices[group.order[i]].texel[1] - originV );
						luxels.Set( vertex, DVector( p.x, p.y, 0.0 ) );
						vertex.colour = out.vertices[group.order[i]].colour;
						vertex.blend = out.vertices[group.order[i]].blend;
						auto &candidates = shared[{ (std::int64_t)floor( p.x * 16.0 + 0.5 ), (std::int64_t)floor( p.y * 16.0 + 0.5 ),
							(std::int64_t)floor( p.z * 16.0 + 0.5 ), vertex.uv[0], vertex.uv[1], vertex.colour, vertex.blend }];
						auto found = std::find_if( candidates.begin(), candidates.end(),
							[&]( const auto &candidate ) { return DotProduct( candidate.first, group.front ) > 0.9; } );
						if ( found != candidates.end() )
						{
							index[i] = found->second;
							continue;
						}
						index[i] = (std::uint32_t)mesh.vertices.size();
						candidates.push_back( { group.front, index[i] } );
						mesh.vertices.push_back( vertex );
						sums.push_back( DVector( 0, 0, 0 ) );
						tile.Add( p );
					}
					for ( auto t : *group.triangles )
					{
						const auto &corners = out.triangles[t].vertices;
						const double area = VectorLength( CrossProduct( at( corners[2] ) - at( corners[0] ), at( corners[1] ) - at( corners[0] ) ) );
						for ( auto vertex : corners )
						{
							const std::uint32_t to = index[group.local.at( vertex )];
							mesh.indices.push_back( to );
							sums[to - first] += group.front * area;
						}
					}
				}
				for ( std::uint32_t v = first; v < mesh.vertices.size(); ++v )
				{
					DVector normal = sums[v - first];
					const double length = VectorLength( normal );
					normal = length > 1e-12 ? normal * ( 1.0 / length ) : DVector( 0, 0, 1 );
					mesh.vertices[v].normal = gmxmap::PackNormal( (float)normal.x, (float)normal.y, (float)normal.z );
				}
				tile.solid = true;
				continue;
			}
			for ( auto g : members )
			{
				const Group &group = groups[g];
				double originU = TextureOrigin( group.lowU, material.width );
				double originV = TextureOrigin( group.lowV, material.height );
				auto normal = gmxmap::PackNormal( (float)group.front.x, (float)group.front.y, (float)group.front.z );
				auto base = (std::uint32_t)mesh.vertices.size();
				for ( size_t i = 0; i < group.points.size(); ++i )
				{
					const DVector &p = group.points[i];
					gmxmap::Vertex vertex{};
					for ( int axis = 0; axis < 3; ++axis )
						vertex.position[axis] = (float)( p[axis] - tile.corner[axis] );
					vertex.normal = normal;
					vertex.uv[0] = (float)( out.vertices[group.order[i]].texel[0] - originU );
					vertex.uv[1] = (float)( out.vertices[group.order[i]].texel[1] - originV );
					luxels.Set( vertex, p );
					vertex.colour = out.vertices[group.order[i]].colour;
					vertex.blend = out.vertices[group.order[i]].blend;
					mesh.vertices.push_back( vertex );
					tile.Add( p );
				}
				for ( auto t : *group.triangles )
				{
					for ( auto vertex : out.triangles[t].vertices )
						mesh.indices.push_back( base + group.local.at( vertex ) );
				}
			}
			tile.solid = true;
		}
	}

	/// One mesh's faces as triangle meshes, one per lightmap scale. Colours and blends from its vertices
	/// matrix: to the world, for one that isn't in it
	void AddMeshData( const hammermesh::MeshData &data, bool bCollides, const char *pszMaterialOverride = nullptr, const double ( *matrix )[4] = nullptr )
	{
		// inside out
		bool mirrored = false;
		if ( matrix )
		{
			auto column = [&]( int k ) { return DVector( matrix[0][k], matrix[1][k], matrix[2][k] ); };
			mirrored = DotProduct( CrossProduct( column( 0 ), column( 1 ) ), column( 2 ) ) < 0.0;
		}
		std::map<int, gmxc::TriangleMesh> outputs;
		// each output's vertices made from a mesh vertex: faces share them where their corners are the same
		std::map<int, std::unordered_map<std::uint32_t, std::vector<std::uint32_t>>> made;
		std::vector<std::uint32_t> triangle, corners;
		for ( std::uint32_t f = 0; f < data.FaceCount(); f++ )
		{
			int nLuxel = data.LightmapScale( f ) > 0 ? data.LightmapScale( f ) : 16;
			auto &out = outputs[nLuxel];
			auto &fromSource = made[nLuxel];
			const std::uint32_t nFaceMaterial = data.Material( f );
			std::string material = pszMaterialOverride ? pszMaterialOverride :
				nFaceMaterial < data.materials.size() ? data.materials[nFaceMaterial] : std::string( "tools/toolsnodraw" );
			auto found = std::find( out.materials.begin(), out.materials.end(), material );
			auto nMaterial = (std::uint32_t)( found - out.materials.begin() );
			if ( found == out.materials.end() )
				out.materials.push_back( material );
			const hammermesh::FaceMapping &mapping = data.Mapping( f );
			const std::uint32_t nFirst = data.FaceStart( f );
			corners.clear();
			for ( std::uint32_t c = nFirst; c < nFirst + data.FaceSize( f ); c++ )
			{
				const std::uint32_t nSource = data.cornerVerts[c];
				const hammermesh::Double3 &position = data.positions[nSource];
				gmxc::MeshVertex vertex{};
				vertex.position[0] = position.x;
				vertex.position[1] = position.y;
				vertex.position[2] = position.z;
				for ( int axis = 0; matrix && axis < 3; ++axis )
					vertex.position[axis] = matrix[axis][0] * position.x + matrix[axis][1] * position.y + matrix[axis][2] * position.z + matrix[axis][3];
				const hammermesh::Float2 uv = data.Uv( c );
				double u = uv.u, v = uv.v;
				if ( mapping.mapping == hammermesh::BrushMapping )
					hammermesh::BrushTexel( mapping, &position.x, u, v );
				vertex.texel[0] = u;
				vertex.texel[1] = v;
				const hammermesh::Byte4 colour = data.Colour( nSource ), blend = data.Blend( nSource );
				vertex.colour = ( std::uint32_t( colour.v[3] ) << 24 ) | ( std::uint32_t( colour.v[0] ) << 16 ) | ( std::uint32_t( colour.v[1] ) << 8 ) |
					colour.v[2];
				// as the heightfield's blend becomes the engine's vertex specular
				vertex.blend = ( std::uint32_t( blend.v[2] ) << 24 ) | ( std::uint32_t( blend.v[0] ) << 8 ) | blend.v[1];
				auto &same = fromSource[nSource];
				auto found = std::find_if( same.begin(), same.end(), [&]( std::uint32_t v ) {
					return out.vertices[v].texel[0] == vertex.texel[0] && out.vertices[v].texel[1] == vertex.texel[1];
				} );
				if ( found != same.end() )
				{
					corners.push_back( *found );
					continue;
				}
				corners.push_back( (std::uint32_t)out.vertices.size() );
				same.push_back( corners.back() );
				out.vertices.push_back( vertex );
			}
			hammermesh::Triangulate( data, f, triangle );
			for ( size_t k = 0; k + 2 < triangle.size(); k += 3 )
			{
				gmxc::MeshTriangle out3{};
				for ( int c = 0; c < 3; ++c )
					out3.vertices[mirrored ? 2 - c : c] = corners[triangle[k + c] - nFirst];
				out3.material = nMaterial;
				out.triangles.push_back( out3 );
			}
		}
		for ( auto &[nLuxel, out] : outputs )
		{
			MeshStorage storage;
			storage.luxelSize = nLuxel;
			storage.collides = bCollides;
			AddTriangleMesh( out, storage );
		}
	}

	void CollectSign( entity_t *entity );

	/// The gmx_signs a world partition keeps in its region files (<map>_regions/*.vmf: a region chunk of objects, the
	/// signs its entity chunks), collected as the map's own are. How many
	int CollectRegionSigns()
	{
		std::vector<std::string> names;
		std::error_code ec;
		for ( const auto &entry : std::filesystem::directory_iterator( std::string( g_szInput ) + "_regions", ec ) )
		{
			if ( entry.path().extension() == ".vmf" )
				names.push_back( entry.path().string() );
		}
		std::sort( names.begin(), names.end() );
		using Keys = std::vector<std::pair<std::string, std::string>>;
		std::vector<std::vector<Keys>> found( names.size() );
		curvegeometry::detail::ForEach( names.size(), 1, [&]( std::size_t n ) {
			FILE *file = fopen( names[n].c_str(), "rb" );
			if ( !file )
				return;
			// a line a key and its value, a chunk's name, or a brace
			std::vector<std::string> chunks;
			Keys keys;
			std::string last;
			char line[4096];
			while ( fgets( line, sizeof( line ), file ) )
			{
				const char *at = line;
				while ( *at == ' ' || *at == '\t' )
					at++;
				if ( *at == '{' )
				{
					chunks.push_back( last );
					if ( chunks.size() == 2 && last == "entity" )
						keys.clear();
				}
				else if ( *at == '}' )
				{
					if ( chunks.size() == 2 && chunks.back() == "entity" &&
						std::any_of( keys.begin(), keys.end(), []( const auto &key ) { return !stricmp( key.first.c_str(), "classname" ) && key.second == "gmx_sign"; } ) )
						found[n].push_back( std::move( keys ) );
					if ( !chunks.empty() )
						chunks.pop_back();
				}
				else if ( *at == '"' )
				{
					// the entity's own keys, not those of the chunks in it
					const char *keyEnd = strchr( at + 1, '"' );
					const char *valueStart = keyEnd ? strchr( keyEnd + 1, '"' ) : nullptr;
					const char *valueEnd = valueStart ? strrchr( valueStart + 1, '"' ) : nullptr;
					if ( valueEnd && chunks.size() == 2 && chunks.back() == "entity" )
						keys.emplace_back( std::string( at + 1, keyEnd ), std::string( valueStart + 1, valueEnd ) );
				}
				else
				{
					last.clear();
					while ( *at && *at != '\r' && *at != '\n' && *at != ' ' && *at != '\t' )
						last += *at++;
				}
			}
			fclose( file );
		} );
		int signs = 0;
		for ( const std::vector<Keys> &region : found )
		{
			for ( const Keys &keys : region )
			{
				entity_t entity = {};
				for ( const auto &[key, value] : keys )
					SetKeyValue( &entity, key.c_str(), value.c_str() );
				CollectSign( &entity );
				++signs;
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
		return signs;
	}

	/// A gmx_sign: its model placed, its text and panel (hammer/signgeometry.h) quads the game makes with the sweeps, or
	/// a lightmapped mesh when curves are baked
	void CollectSign( entity_t *entity )
	{
		DVector origin;
		GetDVectorForKey( entity, "origin", origin );
		QAngle angles;
		GetAnglesForKey( entity, "angles", angles );
		const char *model = ValueForKey( entity, "model" );
		// lit as a whole, not vertex by vertex: a sign is too small for its light to change across it
		if ( *model )
			AddInstance( NormalizedPath( model ), origin, angles, 1.0f, IntForKey( entity, "skin" ), true, true, false, -1.0f, 0.0f );

		signgeometry::Settings settings;
		if ( *ValueForKey( entity, "textorigin" ) )
		{
			DVector at;
			GetDVectorForKey( entity, "textorigin", at );
			settings.origin[0] = at.x, settings.origin[1] = at.y, settings.origin[2] = at.z;
		}
		settings.flTextHeight = FloatForKeyWithDefault( entity, "textheight", 8.0f );
		settings.bTwoSided = IntForKeyWithDefault( entity, "twosided", 1 ) != 0;
		settings.flThickness = FloatForKeyWithDefault( entity, "thickness", 0.25f );
		settings.text = ValueForKey( entity, "text" );
		const std::string panel = ValueForKey( entity, "panelmaterial" );
		settings.bPanel = !panel.empty();
		settings.flPanelWidth = FloatForKey( entity, "panelwidth" );
		settings.flPanelHeight = FloatForKeyWithDefault( entity, "panelheight", 16.0f );
		const std::string fontName = ValueForKey( entity, "fontmaterial" );
		static const signgeometry::Font s_NoFont;
		const signgeometry::Font *font = &s_NoFont;
		bool hasFont = false;
		if ( !fontName.empty() && !settings.text.empty() )
		{
			// each font's read once
			static std::map<std::string, std::pair<bool, signgeometry::Font>> s_Fonts;
			auto [known, bNew] = s_Fonts.insert( { fontName, {} } );
			MaterialSystemMaterial_t handle = {};
			if ( bNew )
				handle = FindMaterial( NormalizedPath( fontName.c_str() ).c_str(), &hasFont, false );
			if ( !bNew )
			{
				hasFont = known->second.first;
				font = &known->second.second;
			}
			else if ( hasFont )
			{
				int width = 0, height = 0;
				GetMaterialDimensions( handle, &width, &height );
				// copies, as a var's string is only good until the next one is read
				auto var = [&]( const char *name ) {
					const char *value = GetMaterialVar( handle, name );
					return std::string( value ? value : "" );
				};
				const std::string grid = var( "%fontgrid" ), first = var( "%fontfirst" ), widths = var( "%fontwidths" ), cap = var( "%fontcap" );
				known->second = { true, signgeometry::ParseFont( grid.c_str(), first.c_str(), widths.c_str(), cap.c_str(), width, height ) };
				font = &known->second.second;
			}
			else
				Warning( "gmxbsp: a gmx_sign's font material %s isn't one the game has\n", fontName.c_str() );
		}
		if ( !hasFont )
			settings.text.clear();
		const std::vector<signgeometry::Quad> quads = signgeometry::Build( settings, *font );
		if ( quads.empty() )
			return;

		Vector forward, right, up;
		AngleVectors( angles, &forward, &right, &up );
		if ( !g_bGMXBakeCurves )
		{
			// made by the game with the roads, lit as they are: a lightmap for every letter is a lot of light for a sign
			for ( int font = 0; font < 2; font++ )
			{
				const std::string &name = font ? fontName : panel;
				std::vector<DVector> corners;
				std::vector<std::pair<double, double>> texels;
				for ( const signgeometry::Quad &quad : quads )
				{
					if ( quad.bFont != ( font != 0 ) )
						continue;
					const MaterialInfo &info = MaterialOf( name );
					for ( const signgeometry::Vertex &corner : quad.corners )
					{
						// y is to the sign's left
						corners.push_back( origin + DVector( forward ) * corner.position[0] - DVector( right ) * corner.position[1] + DVector( up ) * corner.position[2] );
						texels.push_back( { corner.uv[0] * info.width, corner.uv[1] * info.height } );
					}
				}
				if ( !corners.empty() )
					GmxcAddSweepQuads( corners, texels, MaterialOf( name ).index, false );
			}
			return;
		}
		gmxc::TriangleMesh mesh;
		// the panel's, then the font's
		const std::uint32_t fontMaterial = settings.bPanel ? 1u : 0u;
		if ( settings.bPanel )
			mesh.materials.push_back( panel );
		if ( hasFont )
			mesh.materials.push_back( fontName );
		for ( const signgeometry::Quad &quad : quads )
		{
			const std::uint32_t material = quad.bFont ? fontMaterial : 0u;
			const MaterialInfo &info = MaterialOf( mesh.materials[material] );
			const auto first = (std::uint32_t)mesh.vertices.size();
			for ( const signgeometry::Vertex &corner : quad.corners )
			{
				// y is to the sign's left
				const DVector at = origin + DVector( forward ) * corner.position[0] - DVector( right ) * corner.position[1] + DVector( up ) * corner.position[2];
				gmxc::MeshVertex vertex{};
				vertex.position[0] = at.x, vertex.position[1] = at.y, vertex.position[2] = at.z;
				vertex.texel[0] = corner.uv[0] * info.width;
				vertex.texel[1] = corner.uv[1] * info.height;
				vertex.colour = 0xFFFFFFFFu;
				mesh.vertices.push_back( vertex );
			}
			mesh.triangles.push_back( { { first, first + 1, first + 2 }, material } );
			mesh.triangles.push_back( { { first, first + 2, first + 3 }, material } );
		}
		MeshStorage storage;
		storage.luxelSize = 4.0;
		storage.collides = false;
		AddTriangleMesh( mesh, storage );
	}

	/// Its materials as the world's, which the game draws foliage with, packed as gmxmap::FoliageMaterial names them
	void PackFoliageMaterials( const std::string &path )
	{
		static std::set<std::string> packed;
		CUtlBuffer buffer;
		if ( !g_pFullFileSystem->ReadFile( path.c_str(), NULL, buffer ) || buffer.TellPut() < (int)sizeof( studiohdr_t ) || strncmp( (const char *)buffer.Base(), "IDST", 4 ) )
			return;
		char mapName[MAX_PATH];
		V_FileBase( source, mapName, sizeof( mapName ) );
		const studiohdr_t *header = (const studiohdr_t *)buffer.Base();
		for ( int t = 0; t < header->numtextures; ++t )
		{
			for ( int f = 0; f < header->numcdtextures; ++f )
			{
				const std::string name = NormalizedPath( ( std::string( header->pCdtexture( f ) ) + header->pTexture( t )->pszName() ).c_str() );
				bool exists = false;
				MaterialSystemMaterial_t material = FindMaterial( name.c_str(), &exists, false );
				if ( !exists )
					continue;
				if ( packed.insert( name ).second )
				{
					const char *base = GetMaterialVar( material, "$basetexture" );
					std::string text = "\"LightmappedGeneric\"\n{\n\t\"$basetexture\" \"" + std::string( base ? base : "" ) + "\"\n";
					// the first two are flags, which aren't among a material's variables
					KeyValues *file = new KeyValues( "vmt" );
					if ( file->LoadFromFile( g_pFullFileSystem, ( "materials/" + name + ".vmt" ).c_str(), "GAME" ) )
					{
						for ( KeyValues *entry = file->GetFirstValue(); entry; entry = entry->GetNextValue() )
						{
							const char *key = entry->GetName();
							static const char *const taken[] = { "$alphatest", "$nocull", "$alphatestreference", "$surfaceprop", "$selfillummask", "$selfillumtint" };
							if ( *entry->GetString() && ( !V_strnicmp( key, "$gmx_glow", 9 ) || std::any_of( std::begin( taken ), std::end( taken ), [&]( const char *name ) { return !V_stricmp( key, name ); } ) ) )
								text += "\t\"" + std::string( key ) + "\" \"" + entry->GetString() + "\"\n";
						}
					}
					file->deleteThis();
					text += "}\n";
					AddBufferToPak( GetPakFile(), ( "materials/" + gmxmap::FoliageMaterial( mapName, name ) + ".vmt" ).c_str(), (void *)text.data(), (int)text.size(), true );
				}
				break;
			}
		}
	}

	/// The names in a list of them, commas in between
	std::vector<std::string> NamesIn( const std::string &list )
	{
		std::vector<std::string> names;
		for ( std::size_t at = 0; ( at = list.find_first_not_of( ", ", at ) ) != std::string::npos; )
		{
			const std::size_t end = std::min( list.find( ',', at ), list.size() );
			names.push_back( list.substr( at, list.find_last_not_of( ' ', end - 1 ) + 1 - at ) );
			at = end;
		}
		return names;
	}

	/// What a gmx_foliage has on its models, none on a map with lightmaps
	std::vector<std::string> LightsOf( entity_t *foliage )
	{
		std::vector<std::string> names = NamesIn( ValueForKey( foliage, "lights" ) );
		if ( g_Builder->lighting != gmxmap::Realtime )
		{
			if ( !names.empty() )
				Warning( "gmxbsp: gmx_foliage %s: only a map with live lighting has lights on its foliage\n", ValueForKey( foliage, "targetname" ) );
			names.clear();
		}
		return names;
	}

	/// The map's gmx_foliage entities taken out of it: each name's FOLIAGE_MODELS
	std::map<std::string, std::vector<std::uint8_t>> CollectFoliageKinds()
	{
		std::map<std::string, std::vector<std::uint8_t>> kinds;
		auto &models = g_Builder->foliageModels;
		for ( int i = 0; i < num_entities; ++i )
		{
			entity_t *entity = &entities[i];
			if ( strcmp( ValueForKey( entity, "classname" ), "gmx_foliage" ) )
				continue;
			auto &kind = kinds[ValueForKey( entity, "targetname" )];
			std::uint32_t flags = 0;
			if ( IntForKeyWithDefault( entity, "solid", 1 ) )
				flags |= gmxmap::InstanceSolid;
			if ( !IntForKey( entity, "disableshadows" ) )
				flags |= gmxmap::InstanceCastsShadows;
			const std::vector<std::string> lights = LightsOf( entity );
			auto &lit = g_Builder->foliageLights;
			for ( const std::string &name : NamesIn( ValueForKey( entity, "models" ) ) )
			{
				const std::string path = NormalizedPath( name.c_str() );
				const gmxmap::FoliageModel model{ StudioModelOf( path ), flags };
				PackFoliageMaterials( path );
				std::size_t place = 0;
				while ( place < models.size() && ( memcmp( &models[place], &model, sizeof( model ) ) || lit[place] != lights ) )
					++place;
				if ( place == models.size() )
				{
					if ( place == 256 )
						Error( "gmxbsp: the map's gmx_foliages have over 256 models\n" );
					models.push_back( model );
					lit.push_back( lights );
				}
				kind.push_back( (std::uint8_t)place );
			}
			entity->epairs = NULL;
		}
		return kinds;
	}

	void AddFoliage( const hammermesh::MeshFoliage &foliage )
	{
		static const std::map<std::string, std::vector<std::uint8_t>> kinds = CollectFoliageKinds();
		static std::set<std::string> missing;
		std::vector<const std::vector<std::uint8_t> *> found;
		for ( const std::string &name : foliage.kinds )
		{
			const auto kind = kinds.find( name );
			found.push_back( kind == kinds.end() || kind->second.empty() ? nullptr : &kind->second );
			if ( !found.back() && missing.insert( name ).second )
				Warning( "gmxbsp: no gmx_foliage with models is named %s, its plants are left out\n", name.c_str() );
		}
		auto &builder = *g_Builder;
		for ( const hammermesh::FoliagePoint &point : foliage.points )
		{
			if ( point.kind >= found.size() || !found[point.kind] )
				continue;
			const auto &models = *found[point.kind];
			const std::uint8_t model = models[( point.turn * 40503u >> 8 ) % models.size()];
			const float natural = builder.models[builder.foliageModels[model].model].boundsMax[2];
			const float scale = point.height > 0.0f && natural > 0.0f ? point.height / natural : 1.0f;
			const double x = ( foliage.origin[0] + point.position[0] ) / gmxmap::FoliageCellSize, y = ( foliage.origin[1] + point.position[1] ) / gmxmap::FoliageCellSize;
			PendingPlant plant;
			plant.x = (std::uint16_t)( ( x - floor( x ) ) * gmxmap::FoliagePlaces );
			plant.y = (std::uint16_t)( ( y - floor( y ) ) * gmxmap::FoliagePlaces );
			plant.turn = (std::uint8_t)( ( point.turn + 256u ) >> 9 & ( gmxmap::FoliageTurns - 1 ) );
			const DVector at( foliage.origin[0] + point.position[0], foliage.origin[1] + point.position[1], foliage.origin[2] + point.position[2] );
			// what stands on the ground stays on it
			plant.z = (float)( at.z + GmxcGroundMoved( at ) );
			plant.model = model;
			plant.size = (std::uint8_t)std::lround(
				std::clamp( ( scale - gmxmap::FoliageLeastScale ) / gmxmap::FoliageScaleStep, 0.0f, gmxmap::FoliageSizes - 1.0f ) );
			builder.foliage[{ (std::int32_t)floor( y ), (std::int32_t)floor( x ) }].push_back( plant );
		}
	}

	std::uint32_t FlatMaterial();
	std::uint32_t AverageColour( std::uint32_t material );

	/// The map's gmx_building_style entities, by name, taken out of it
	std::map<std::string, GmxcBuildingStyle> CollectBuildingStyles()
	{
		std::map<std::string, GmxcBuildingStyle> styles;
		for ( int i = 0; i < num_entities; ++i )
		{
			entity_t *entity = &entities[i];
			if ( strcmp( ValueForKey( entity, "classname" ), "gmx_building_style" ) )
				continue;
			GmxcBuildingStyle record;
			auto number = [&]( const char *key, double fallback ) {
				const char *value = ValueForKey( entity, (char *)key );
				return *value ? atof( value ) : fallback;
			};
			auto material = [&]( const char *key ) -> const MaterialInfo * {
				const char *value = ValueForKey( entity, (char *)key );
				return *value ? &MaterialOf( NormalizedPath( value ) ) : nullptr;
			};
			const MaterialInfo *wall = material( "wallmaterial" );
			if ( !wall )
			{
				Warning( "gmxbsp: a gmx_building_style without a wall material is left out\n" );
				entity->epairs = NULL;
				continue;
			}
			record.wall = wall->index;
			record.wallTiles = std::max( (int)number( "wallbays", 4 ), 1 );
			record.wallTexels[0] = (float)wall->width / record.wallTiles;
			record.wallTexels[1] = (float)( wall->height / std::max( number( "wallstoreys", 4 ), 1.0 ) );
			record.ground = gmxmap::NoIndex;
			record.groundTiles = 1;
			if ( const MaterialInfo *ground = material( "groundmaterial" ) )
			{
				record.ground = ground->index;
				record.groundTiles = std::max( (int)number( "groundbays", 4 ), 1 );
				record.groundTexels[0] = (float)ground->width / record.groundTiles;
				record.groundTexels[1] = (float)ground->height;
			}
			const MaterialInfo *flat = material( "roofmaterial" ), *pitched = material( "pitchedmaterial" );
			record.roofFlat = flat ? flat->index : record.wall;
			record.roofPitched = pitched ? pitched->index : record.roofFlat;
			record.flat = FlatMaterial();
			record.storeyHeight = (float)number( "storeyheight", 160 );
			record.bayWidth = (float)number( "baywidth", 200 );
			record.parapet = (float)number( "parapet", 40 );
			record.parapetWidth = (float)std::max( number( "parapetwidth", 10 ), 0.0 );
			record.overhang = (float)number( "overhang", 24 );
			record.pitch = (float)tan( number( "roofpitch", 20 ) * M_PI / 180.0 );
			record.roofRise = (float)std::max( number( "roofrise", 260 ), 0.0 );
			record.roofScale = (float)number( "roofscale", 0.5 );
			const std::string roof = ValueForKey( entity, "roof" );
			record.roof = roof == "gabled" ? GmxcRoofGabled : roof == "hipped" ? GmxcRoofHipped : GmxcRoofFlat;
			// "r g b, r g b, ..."
			const char *at = ValueForKey( entity, "tints" );
			int r, g, b;
			while ( sscanf( at, "%d %d %d", &r, &g, &b ) == 3 )
			{
				auto linear = []( int c ) { return (std::uint32_t)std::lround( pow( std::clamp( c, 0, 255 ) / 255.0, 2.2 ) * 255.0 ); };
				record.tints.push_back( 0xFF000000u | linear( r ) << 16 | linear( g ) << 8 | linear( b ) );
				const char *next = strchr( at, ',' );
				if ( !next )
					break;
				at = next + 1;
			}
			record.wallColour = AverageColour( record.wall );
			record.flatColour = AverageColour( record.roofFlat );
			record.pitchedColour = AverageColour( record.roofPitched );
			styles[ValueForKey( entity, "targetname" )] = record;
			entity->epairs = NULL;
		}
		return styles;
	}

	/// SEAS: gmx_map's own, then the water brushes that are boxes
	std::vector<gmxmap::Sea> MapSeas()
	{
		const auto &builder = *g_Builder;
		std::vector<gmxmap::Sea> seas;
		if ( builder.sea.on )
		{
			gmxmap::Sea sea{};
			sea.surface = builder.sea.surface;
			sea.bottom = builder.sea.surface - builder.sea.depth;
			// the whole map, and more
			sea.areaMin[0] = sea.areaMin[1] = -GMX_MAX_COORD;
			sea.areaMax[0] = sea.areaMax[1] = GMX_MAX_COORD;
			sea.surfaceMaterial = MaterialOf( builder.sea.material ).index;
			sea.undersideMaterial = builder.sea.underside.empty() ? gmxmap::NoIndex : MaterialOf( builder.sea.underside ).index;
			sea.contents = CONTENTS_WATER;
			seas.push_back( sea );
		}
		seas.insert( seas.end(), builder.waterBoxes.begin(), builder.waterBoxes.end() );
		return seas;
	}

	/// The key a func_water_analog has the id of the curve it's tied to in, and those entities by it
	char LiquidKey[] = "gmx_liquid";
	std::map<int, int> &LiquidEntities()
	{
		static std::map<int, int> s_Entities;
		return s_Entities;
	}

	/// How far an entity takes its liquid. One that doesn't say has Open full, as it's drawn, and Close as far down as it takes to
	/// be gone. Full or empty at the start is startposition, 1 or 0
	void MoveLiquid( entity_t *entity, double deepest, double &low, double &high )
	{
		const auto has = [&]( const char *key ) { return *ValueForKey( entity, (char *)key ) != 0; };
		const double start = has( "startposition" ) ? std::clamp( atof( ValueForKey( entity, "startposition" ) ), 0.0, 1.0 ) : has( "movedir" ) || has( "movedistance" ) ? 0.0 : 1.0;
		char value[128];
		if ( !has( "movedir" ) && !has( "movedistance" ) )
		{
			low = deepest;
			high = 0.0;
			double origin[3] = {};
			sscanf( ValueForKey( entity, "origin" ), "%lf %lf %lf", &origin[0], &origin[1], &origin[2] );
			SetKeyValue( entity, "movedir", "-90 0 0" );
			snprintf( value, sizeof( value ), "%.12g", deepest );
			SetKeyValue( entity, "movedistance", value );
			snprintf( value, sizeof( value ), "%.12g %.12g %.12g", origin[0], origin[1], origin[2] - deepest * ( 1.0 - start ) );
			SetKeyValue( entity, "origin", value );
			snprintf( value, sizeof( value ), "%.12g", start );
			SetKeyValue( entity, "startposition", value );
			return;
		}
		// Source's own then: it's drawn where startposition says it is
		double angles[3] = {};
		sscanf( ValueForKey( entity, "movedir" ), "%lf %lf %lf", &angles[0], &angles[1], &angles[2] );
		const double up = -sin( angles[0] * M_PI / 180.0 ), distance = atof( ValueForKey( entity, "movedistance" ) );
		if ( fabs( up ) < 0.999 )
		{
			Warning( "gmxbsp: a func_water_analog only moves its water up and down, %s doesn't\n", ValueForKey( entity, "targetname" ) );
			return;
		}
		const double closed = ( up > 0.0 ? -distance : distance ) * start, open = closed + ( up > 0.0 ? distance : -distance );
		low = std::max( -std::min( closed, open ), 0.0 );
		high = std::max( std::max( closed, open ), 0.0 );
	}

	/// Hammer's mesh and curve objects, from the .meshes file beside the VMF. Meshes compile (modifiers applied) to
	/// lightmapped meshes, with what they collide as; one that places a model becomes its instances. A curve's geometry
	/// lying on the ground is left for the game to make (gmxc_sweeps.h), the rest of it compiles as a mesh does
	void CollectMeshes()
	{
		GmxcObjects &objects = GmxcMapObjects( g_szInput );
		int faces = 0, placed = 0, bakedMeshes = 0;
		// placed once the ground has its shape
		std::vector<hammermesh::MeshFoliage> foliage;
		static const std::map<std::string, GmxcBuildingStyle> styles = CollectBuildingStyles();
		std::set<std::string> missing;
		auto styleOf = [&]( const std::string &name ) -> const GmxcBuildingStyle * {
			const auto found = styles.find( name );
			if ( found == styles.end() && missing.insert( name ).second )
				Warning( "gmxbsp: no gmx_building_style is named %s, its buildings are left out\n", name.c_str() );
			return found == styles.end() ? nullptr : &found->second;
		};
		for ( auto &entry : objects.meshes )
		{
			const gmxc::MapMesh own = std::move( entry );
			const hammermesh::Mesh &mesh = own.mesh;
			if ( mesh.hasInstancing )
			{
				const hammermesh::MeshInstancing &instancing = mesh.instancing;
				const std::string model = NormalizedPath( instancing.model.c_str() );
				for ( const hammermesh::MeshInstance &instance : instancing.instances )
				{
					AddInstance( model, DVector( instance.origin[0], instance.origin[1], instance.origin[2] ),
						QAngle( instance.angles[0], instance.angles[1], instance.angles[2] ), instance.scale, instancing.skin, instancing.solid,
						instancing.shadows, true, instancing.fadeMin, instancing.fadeMax );
					placed++;
				}
				continue;
			}
			if ( mesh.hasFoliage )
			{
				foliage.push_back( mesh.foliage );
				continue;
			}
			if ( mesh.hasBuildings )
			{
				GmxcAddBuildings( mesh, styleOf );
				continue;
			}
			AddMeshData( mesh.Compiled(), mesh.collision == hammermesh::CollisionFull, nullptr, own.matrix );
			// the collision mesh collides, unseen
			if ( mesh.collision == hammermesh::CollisionSimplified && !mesh.collisionMesh.Empty() )
				AddMeshData( mesh.collisionMesh, true, "tools/toolsnodraw", own.matrix );
			faces += (int)mesh.Compiled().FaceCount();
			bakedMeshes++;
		}
		std::vector<gmxc::MapMesh>().swap( objects.meshes );
		int bakedCurves = 0;
		// the heightmaps first: read, they're smaller than in the file's objects
		GmxcLoadHeightmaps( g_szInput );
		GmxcTakeLiquids( objects, []( const std::string &name, GmxcLiquidMaterial &out ) {
			const int contents = textureref[FindMiptex( NormalizedPath( name.c_str() ).c_str() )].contents & ( CONTENTS_WATER | CONTENTS_SLIME );
			if ( !contents )
			{
				bool found = false;
				const MaterialSystemMaterial_t handle = FindMaterial( NormalizedPath( name.c_str() ).c_str(), &found, false );
				out.water = found && !V_strnicmp( GetMaterialShaderName( handle ), "Water", 5 );
				return false;
			}
			out = { MaterialOf( name ).index, BottomOf( name ), contents & CONTENTS_SLIME ? (std::uint32_t)CONTENTS_SLIME : (std::uint32_t)CONTENTS_WATER };
			return true;
		}, []( int curve ) {
			const auto found = LiquidEntities().find( curve );
			if ( found == LiquidEntities().end() )
				return -1;
			AddLiquidEntity( found->second );
			return found->second;
		} );
		GmxcResolveCurves( objects );
		GmxcShapeHeightmaps( g_szInput );
		GmxcGroundLiquids( MapSeas(), []( int entity, double deepest, double &low, double &high ) { MoveLiquid( &entities[entity], deepest, low, high ); } );
		for ( const hammermesh::MeshFoliage &plants : foliage )
			AddFoliage( plants );
		std::vector<hammermesh::MeshFoliage>().swap( foliage );
		GmxcGroundBuildings();
		GmxcSweepHooks hooks;
		// lit live, a curve takes no light from the ground under it
		hooks.onGround = g_Builder->lighting == gmxmap::Realtime ? []( const DVector & ) { return true; } : GmxcOnGround;
		hooks.material = []( const std::string &name ) { return MaterialOf( name ).index; };
		hooks.bake = [&]( const hammermesh::MeshData &mesh, bool collides ) {
			AddMeshData( mesh, collides );
			faces += (int)mesh.FaceCount();
			bakedCurves++;
		};
		GmxcSortCurves( objects, g_bGMXBakeCurves, hooks );
		objects = {};
		Msg( "gmxbsp: %d meshes and %d curves baked, %d faces\n", bakedMeshes, bakedCurves, faces );
		if ( placed )
			Msg( "gmxbsp: %d models placed by meshes\n", placed );
	}

}

void GmxcWorldBounds( DVector &mins, DVector &maxs )
{
	auto &builder = *g_Builder;
	ClearBounds( mins, maxs );
	for ( const auto &entry : builder.tiles )
	{
		const auto &tile = entry.second;
		if ( tile.mins[0] > tile.maxs[0] )
			continue;
		AddPointToBounds( DVector( tile.mins[0], tile.mins[1], tile.mins[2] ), mins, maxs );
		AddPointToBounds( DVector( tile.maxs[0], tile.maxs[1], tile.maxs[2] ), mins, maxs );
	}
	if ( mins.x > maxs.x )
		mins = maxs = DVector( 0, 0, 0 );
}

// Every file in a game folder and the folders in it into the map's pak, as found through GAME
static void PackFolder( const std::string &folder, int &packed )
{
	FileFindHandle_t handle;
	std::vector<std::string> files, folders;
	for ( const char *name = g_pFullFileSystem->FindFirstEx( ( folder + "/*" ).c_str(), "GAME", &handle ); name;
		  name = g_pFullFileSystem->FindNext( handle ) )
	{
		if ( !strcmp( name, "." ) || !strcmp( name, ".." ) )
			continue;
		( g_pFullFileSystem->FindIsDirectory( handle ) ? folders : files ).push_back( folder + "/" + name );
	}
	g_pFullFileSystem->FindClose( handle );
	for ( const auto &file : files )
	{
		CUtlBuffer buffer;
		if ( !g_pFullFileSystem->ReadFile( file.c_str(), "GAME", buffer ) )
			continue;
		AddBufferToPak( GetPakFile(), file.c_str(), buffer.Base(), buffer.TellPut(), V_stricmp( V_GetFileExtension( file.c_str() ), "vmt" ) == 0 );
		packed++;
	}
	for ( const auto &inner : folders )
		PackFolder( inner, packed );
}

// The grass types worldspawn names, unless they're the game's own.
// Of a map's own files GMod only takes the kinds on its list and skips the others (filesystem_stdio.dll 0x180017930 in
// 2026.09.17). A .vbsp isn't on it, maps/*.txt is
void GmxcPackDetails()
{
	std::string name = NormalizedPath( ValueForKey( &entities[0], "detailvbsp" ) );
	if ( name.empty() || !V_stricmp( name.c_str(), "detail.vbsp" ) )
		return;
	CUtlBuffer buffer;
	if ( !g_pFullFileSystem->ReadFile( name.c_str(), "GAME", buffer ) )
	{
		Warning( "gmxbsp: worldspawn's detailvbsp %s isn't in the game's folders, the map has no grass\n", name.c_str() );
		return;
	}
	char mapName[MAX_PATH];
	V_FileBase( source, mapName, sizeof( mapName ) );
	const std::string packed = NormalizedPath( ( std::string( "maps/" ) + mapName + "_detail.txt" ).c_str() );
	AddBufferToPak( GetPakFile(), packed.c_str(), buffer.Base(), buffer.TellPut(), false );
	SetKeyValue( &entities[0], "detailvbsp", packed.c_str() );
	Msg( "gmxbsp: %s packed as %s\n", name.c_str(), packed.c_str() );
}

// The light and light_spot entities of a map with live lighting go into its LIGHTS, once they have their styles. One of each name
// stays, for what's fired at it
void GmxcCollectLights()
{
	auto &builder = *g_Builder;
	if ( builder.lighting != gmxmap::Realtime )
		return;
	std::map<std::string, entity_t *> targets;
	gmxlights::Map map;
	for ( int i = 1; i < num_entities; ++i )
	{
		entity_t *entity = &entities[i];
		const char *name = ValueForKey( entity, "targetname" );
		if ( *name )
			targets.emplace( name, entity );
		const char *className = ValueForKey( entity, "classname" );
		if ( !strcmp( className, "gmx_foliage" ) )
		{
			for ( std::string &light : LightsOf( entity ) )
				map.unused.push_back( std::move( light ) );
		}
		if ( strcmp( className, "light" ) && strcmp( className, "light_spot" ) )
			continue;
		DVector origin;
		GetDVectorForKey( entity, "origin", origin );
		map.lights.push_back( { (std::size_t)i, { origin.x, origin.y, origin.z }, [entity]( const char *key ) { return ValueForKey( entity, (char *)key ); } } );
	}
	map.target = [&]( const char *name, double ( &origin )[3] ) {
		const auto target = targets.find( name );
		if ( target == targets.end() )
		{
			Warning( "gmxbsp: no entity is named %s, the target of a light\n", name );
			return false;
		}
		DVector at;
		GetDVectorForKey( target->second, "origin", at );
		std::copy_n( &at.x, 3, origin );
		return true;
	};
	map.string = [&]( const std::string &text ) { return builder.strings.Add( text ); };
	for ( std::size_t m = 0; m < builder.foliageModels.size(); ++m )
		map.models.push_back( { builder.foliageLights[m], builder.models[builder.foliageModels[m].model].boundsMax[2] } );

	gmxlights::Lights lights = gmxlights::Collect( map );
	for ( const std::string &name : lights.missing )
		Warning( "gmxbsp: no light is named %s, a gmx_foliage has it\n", name.c_str() );
	for ( std::size_t i : lights.gone )
		entities[i].epairs = NULL;
	for ( std::size_t i : lights.kept )
		SetKeyValue( &entities[i], "classname", "light" );
	if ( !map.lights.empty() )
		Msg( "gmxbsp: %zu lights, %zu different ones, %zu for outputs\n", map.lights.size(), lights.lights.size(), lights.kept.size() );
	builder.lights = std::move( lights.lights );
	builder.lightPlaces = std::move( lights.places );
}

// What the map's own list says to pack
static void PackMarked()
{
	gmxc::MapSource *map = GmxcOpenedMap();
	// not for a view of it
	if ( !map || g_bGMXNoMeshes )
		return;
	std::string game = gamedir;
	while ( !game.empty() && ( game.back() == '/' || game.back() == '\\' ) )
		game.pop_back();
	const gmxc::MapFiles packed = map->ReadPacked( game.substr( 0, game.find_last_of( "/\\" ) ) );
	int count = 0;
	double size = 0.0;
	for ( const auto &file : packed.files )
	{
		if ( FileExistsInPak( GetPakFile(), file.first.c_str() ) )
			continue;
		AddBufferToPak( GetPakFile(), file.first.c_str(), (void *)file.second.data(), (int)file.second.size(), false );
		++count;
		size += (double)file.second.size();
	}
	for ( const std::string &line : packed.warnings )
		Warning( "gmxbsp: %s\n", line.c_str() );
	if ( count )
		Msg( "gmxbsp: %d marked files packed, %.1f MB\n", count, size / 1048576.0 );
}

void GmxcCollect()
{
	char mapName[MAX_PATH];
	V_FileBase( g_szInput, mapName, sizeof( mapName ) );
	// the map's own materials and models go with it, the models' textures too
	for ( const char *folder : { "materials/", "materials/models/", "models/" } )
	{
		int packed = 0;
		PackFolder( folder + std::string( mapName ), packed );
		if ( packed )
			Msg( "gmxbsp: %d files of %s%s packed\n", packed, folder, mapName );
	}
	PackMarked();
	// what's made for it goes by the name it's played by
	V_FileBase( source, mapName, sizeof( mapName ) );
	GmxcHeightmapMaterials(
		mapName,
		[]( const std::string &material, std::string &baseTexture, int &width, int &height, std::string &surfaceProp ) {
			bool exists = false;
			MaterialSystemMaterial_t handle = FindMaterial( NormalizedPath( material.c_str() ).c_str(), &exists, false );
			if ( !exists )
				return false;
			const char *base = GetMaterialVar( handle, "$basetexture" );
			const char *prop = GetMaterialVar( handle, "$surfaceprop" );
			baseTexture = base ? base : "";
			surfaceProp = prop ? prop : "";
			GetMaterialDimensions( handle, &width, &height );
			width = std::max( width, 1 );
			height = std::max( height, 1 );
			return true;
		},
		[]( const std::string &path, const std::string &text ) { AddBufferToPak( GetPakFile(), path.c_str(), (void *)text.data(), (int)text.size(), true ); } );
	g_Builder = new Builder();
	auto &builder = *g_Builder;

	entity_t *settings = NULL;
	bool guarded = false;
	for ( int i = 0; i < num_entities; ++i )
	{
		const char *className = ValueForKey( &entities[i], "classname" );
		if ( !strcmp( className, gmxmap::MapEntity ) )
			settings = &entities[i];
		if ( !strcmp( className, "lua_run" ) && !strcmp( ValueForKey( &entities[i], "targetname" ), "gmx_guard" ) )
			guarded = true;
	}
	if ( !settings )
		settings = AddEntity( gmxmap::MapEntity );
	ReadSettings( settings );
	const char *flatVmt = g_Builder->lighting == gmxmap::Realtime ? LodFlatLiveVmt : LodFlatVmt;
	AddBufferToPak( GetPakFile(), ( std::string( "materials/" ) + LodFlatMaterial + ".vmt" ).c_str(), (void *)flatVmt, (int)strlen( flatVmt ), true );

	entity_t *world = &entities[0];
	for ( int i = 0; i < world->numbrushes; ++i )
		CollectBrush( &g_MainMap->mapbrushes[world->firstbrush + i] );
	std::vector<gmxc::MapDisplacement> displacements;
	if ( gmxc::MapSource *map = GmxcOpenedMap() )
	{
		std::vector<gmxc::MapMesh> &meshes = GmxcOwnObjects().meshes;
		for ( size_t i = 0; i < map->SolidCount(); ++i )
		{
			gmxc::MapSolid solid = map->TakeSolid( i );
			for ( const gmxc::MapBrush &brush : solid.brushes )
				GmxcLoadBrush( brush, [&]( mapbrush_t &b ) { CollectBrush( &b, brush.drawn ); } );
			for ( gmxc::MapDisplacement &disp : solid.displacements )
				displacements.push_back( std::move( disp ) );
			for ( gmxc::MapMesh &mesh : solid.meshes )
				meshes.push_back( std::move( mesh ) );
		}
	}
	// vbsp keeps a displacement's brush out of the world, and its displacement here
	for ( int i = 0; i < nummapdispinfo; ++i )
	{
		if ( mapdispinfo[i].entitynum == 0 )
			CollectDisplacement( mapdispinfo[i] );
	}
	for ( const gmxc::MapDisplacement &disp : displacements )
		CollectDisplacement( disp );
	if ( !builder.importMap.empty() )
		ImportMap( world );
	// they're the GMX map's: the stub keeps none
	nummapdispinfo = 0;
	for ( int i = 0; i < g_aMapOverlays.Count(); ++i )
		++( CollectOverlay( g_aMapOverlays[i] ) ? builder.overlays : builder.removedOverlays );
	g_aMapOverlays.Purge();
	// overlays on water's edges
	builder.removedOverlays += g_aMapWaterOverlays.Count();
	g_aMapWaterOverlays.Purge();

	int props = 0, signs = 0;
	for ( int i = 0; i < num_entities; ++i )
	{
		entity_t *entity = &entities[i];
		const char *className = ValueForKey( entity, "classname" );
		if ( const char *curve = ValueForKey( entity, LiquidKey ); *curve )
		{
			LiquidEntities()[atoi( curve )] = i;
			for ( epair_t **pair = &entity->epairs; *pair; )
				stricmp( ( *pair )->key, LiquidKey ) ? (void)( pair = &( *pair )->next ) : (void)( *pair = ( *pair )->next );
		}
		if ( !strcmp( className, "prop_static" ) )
		{
			CollectStaticProp( entity );
			entity->epairs = NULL;
			++props;
		}
		else if ( !strcmp( className, "gmx_sign" ) )
		{
			CollectSign( entity );
			entity->epairs = NULL;
			++signs;
		}
		// named overlays' handles, to overlays the stub doesn't have
		else if ( !strcmp( className, "info_overlay_accessor" ) )
			entity->epairs = NULL;
	}
	if ( gmxc::MapSource *map = GmxcOpenedMap() )
	{
		GmxcTakeOwnEntities( [&]( entity_t &entity ) {
			const bool isSign = !strcmp( ValueForKey( &entity, "classname" ), "gmx_sign" );
			isSign ? CollectSign( &entity ) : CollectStaticProp( &entity );
			++( isSign ? signs : props );
		} );
		GmxcObjects &objects = GmxcOwnObjects();
		for ( hammermesh::Mesh &mesh : map->TakePlaced() )
			objects.meshes.emplace_back().mesh = std::move( mesh );
		objects.curves = map->TakeCurves();
		for ( const std::string &line : map->Warnings() )
			Warning( "gmxbsp: %s\n", line.c_str() );
	}
	else
		signs += CollectRegionSigns();
	CollectMeshes();
	MakeStubBrush( world );
	g_MainMap->entities[0] = *world;
	for ( auto *lighting : { &dlightdataLDR, &dlightdataHDR } )
	{
		lighting->SetCount( 4 );
		memset( lighting->Base(), 0, 4 );
	}

	if ( !guarded )
	{
		entity_t *guard = AddEntity( "lua_run" );
		SetKeyValue( guard, "targetname", "gmx_guard" );
		SetKeyValue( guard, "spawnflags", "1" );
		SetKeyValue( guard, "Code", GuardCode );
	}

	Msg( "gmxbsp: %d pieces, %d displacements, %d overlays, %d props in %d tiles of %g units\n", (int)builder.hulls.size(),
		builder.displacements, builder.overlays, props, (int)builder.tiles.size(), builder.tileSize );
	if ( signs )
		Msg( "gmxbsp: %d signs\n", signs );
	if ( builder.removedOverlays )
		Warning( "gmxbsp: %d overlays left out\n", builder.removedOverlays );
}

namespace
{
	/// A mesh build's records: split for 16 bit indices when drawn, each with its own chart of the faces it has. key: its
	/// tile's key for it, its material and kind
	void WriteMesh( std::uint32_t key, const MeshBuild &mesh, std::vector<gmxmap::Mesh> &meshes, std::vector<gmxmap::Vertex> &vertices,
		std::vector<std::uint32_t> &indices, std::uint32_t flags = 0 )
	{
		const auto &builder = *g_Builder;
		size_t triangle = 0;
		while ( triangle * 3 < mesh.indices.size() )
		{
			gmxmap::Mesh record{};
			record.material = key & ~MeshKinds;
			record.vertexFirst = (std::uint32_t)vertices.size();
			record.indexFirst = (std::uint32_t)indices.size();
			const auto &info = builder.materials[record.material];
			record.flags = gmxmap::MeshLightmapped | flags;
			if ( ( key & ( DisplacementMesh | ObjectMesh ) ) && !( key & NoCollideMesh ) )
				record.flags |= gmxmap::MeshCollides;
			if ( key & OverlayMesh )
				record.flags |= gmxmap::MeshNoShadow;
			record.luxelSize = mesh.luxelSize;
			if ( info.flags & gmxmap::MaterialTranslucent )
				record.flags |= gmxmap::MeshTranslucent;
			std::map<std::uint32_t, std::uint32_t> remap;
			for ( ; triangle * 3 < mesh.indices.size(); ++triangle )
			{
				if ( remap.size() + 3 > 65535 )
					break;
				for ( int k = 0; k < 3; ++k )
				{
					auto from = mesh.indices[triangle * 3 + k];
					auto found = remap.find( from );
					if ( found == remap.end() )
					{
						found = remap.emplace( from, (std::uint32_t)( vertices.size() - record.vertexFirst ) ).first;
						vertices.push_back( mesh.vertices[from] );
					}
					indices.push_back( found->second );
				}
			}
			record.vertexCount = (std::uint32_t)vertices.size() - record.vertexFirst;
			record.indexCount = (std::uint32_t)indices.size() - record.indexFirst;
			if ( builder.lighting == gmxmap::Realtime )
			{
				for ( std::uint32_t v = record.vertexFirst; v < vertices.size(); v++ )
					vertices[v].luxel[0] = vertices[v].luxel[1] = 0.0f;
				meshes.push_back( record );
				continue;
			}

			// its own chart, of the faces it has
			std::vector<std::size_t> faces;
			for ( const auto &[from, to] : remap )
			{
				if ( !mesh.faces.empty() )
					faces.push_back( mesh.FaceOf( from ) );
			}
			std::sort( faces.begin(), faces.end() );
			faces.erase( std::unique( faces.begin(), faces.end() ), faces.end() );
			std::vector<std::array<int, 2>> corners;
			int width = 0, height = 0;
			PackChart( mesh, faces, corners, width, height );
			for ( const auto &[from, to] : remap )
			{
				if ( faces.empty() )
					break;
				auto face = std::lower_bound( faces.begin(), faces.end(), mesh.FaceOf( from ) ) - faces.begin();
				auto &vertex = vertices[record.vertexFirst + to];
				vertex.luxel[0] += (float)corners[face][0];
				vertex.luxel[1] += (float)corners[face][1];
			}
			record.chartWidth = (std::uint16_t)std::min( width, 65535 );
			record.chartHeight = (std::uint16_t)std::min( height, 65535 );
			meshes.push_back( record );
		}
	}

	// ---- LOD: a tree over the tiles, a node 2^level tiles on a side, each node's content its children's simplified

	/// A node's simplification moves its surface at most its width times this
	const double LodErrorShare = 1.0 / 1024.0;
	/// A unit this far off is a pixel across a 90 degree view 1920 pixels wide
	const double LodPixelDistance = 960.0;
	/// A node's luxels are its width over this apart, and stay under LodLuxelPixels pixels where it's drawn
	const double LodLuxelsAcross = 128.0;
	const double LodLuxelPixels = 8.0;
	/// Triangles facing within this of a face's first one join its lightmap
	const double LodFaceNormalDot = 0.95;
	/// From this level up, a node's meshes are drawn in their materials' average colours, all in one white material: by
	/// then a texture's detail, as windows, is under a pixel
	const int LodFlatLevel = 3;
	/// A node gets meshes of its own only with at most this share of the triangles drawn in its place, else its children
	/// are drawn
	const double LodKeepShare = 0.5;
	/// Flat colour channels the same to this are one colour, so their materials simplify as one surface
	const double LodColourStep = 1.0 / 32.0;

	/// LodFlatMaterial in MATERIALS, added the first time
	std::uint32_t FlatMaterial()
	{
		auto &builder = *g_Builder;
		auto found = builder.materialInfo.find( LodFlatMaterial );
		if ( found != builder.materialInfo.end() )
			return found->second.index;
		gmxmap::Material material{};
		material.name = builder.strings.Add( LodFlatMaterial );
		material.surfaceProp = gmxmap::NoIndex;
		material.reflectivity[0] = material.reflectivity[1] = material.reflectivity[2] = 1.0f;
		MaterialInfo info;
		info.index = (std::uint32_t)builder.materials.size();
		builder.materials.push_back( material );
		builder.materialInfo.emplace( LodFlatMaterial, info );
		return info.index;
	}

	/// A material's average colour as a vertex's, 0xAARRGGBB, linear
	std::uint32_t AverageColour( std::uint32_t material )
	{
		const auto &reflectivity = g_Builder->materials[material].reflectivity;
		std::uint32_t colour = 0xFF000000u;
		for ( int k = 0; k < 3; ++k )
			colour |= (std::uint32_t)std::clamp( (int)std::lround( reflectivity[k] * 255.0f ), 0, 255 ) << ( 16 - 8 * k );
		return colour;
	}

	/// By material, the first material of its flat colour (LodColourStep)
	std::vector<std::uint32_t> g_lodColourOf;

	void FindLodColours()
	{
		const auto &materials = g_Builder->materials;
		std::map<std::array<long, 3>, std::uint32_t> first;
		g_lodColourOf.resize( materials.size() );
		for ( std::uint32_t m = 0; m < materials.size(); ++m )
		{
			std::array<long, 3> key;
			for ( int k = 0; k < 3; ++k )
				key[k] = std::lround( materials[m].reflectivity[k] / LodColourStep );
			g_lodColourOf[m] = first.emplace( key, m ).first->second;
		}
	}

	/// What a node holds, in the world, for the node above it
	struct LodContent
	{
		std::vector<gmxmap::Vertex> vertices;
		std::vector<DVector> positions;
		std::vector<std::uint32_t> indices;
		/// By triangle, in MATERIALS
		std::vector<std::uint32_t> materials;
		/// The most its surface is from the full detail one
		double error = 0.0;
	};

	struct LodBuild
	{
		gmxmap::LodNode node{};
		/// In the level below
		std::vector<std::uint32_t> children;
		LodContent content;
		std::map<std::uint32_t, MeshBuild> meshes;
		/// Triangles drawn in its place: its own, or its children's
		long long drawn = 0;
	};

	/// Whether a tile's mesh goes into the LOD: drawn opaque, not an overlay
	bool InLod( std::uint32_t key )
	{
		if ( key & OverlayMesh )
			return false;
		auto material = key & ~MeshKinds;
		return !( g_Builder->materials[material].flags & ( gmxmap::MaterialTranslucent | gmxmap::MaterialWater | gmxmap::MaterialNoDraw ) );
	}

	void AddTileContent( LodContent &content, const TileBuild &tile )
	{
		for ( const auto &entry : tile.meshes )
		{
			if ( !InLod( entry.first ) )
				continue;
			const auto &mesh = entry.second;
			auto material = entry.first & ~MeshKinds;
			auto base = (std::uint32_t)content.vertices.size();
			for ( const auto &vertex : mesh.vertices )
			{
				content.vertices.push_back( vertex );
				content.positions.push_back( tile.corner + DVector( vertex.position[0], vertex.position[1], vertex.position[2] ) );
			}
			for ( auto index : mesh.indices )
				content.indices.push_back( base + index );
			content.materials.insert( content.materials.end(), mesh.indices.size() / 3, material );
		}
	}

	/// By material, its texture's size in texels
	std::vector<std::array<double, 2>> g_lodTextureSize;

	/// A face's texels are from its own origin, a whole number of textures from its neighbours'. Faces of a material that
	/// meet where their textures run on are moved to one origin, so the simplifier sees one surface
	void ContinueTextures( std::vector<gmxc::MeshVertex> &vertices, const std::vector<gmxc::MeshTriangle> &triangles )
	{
		// faces: triangles sharing vertices
		std::vector<std::uint32_t> parent( vertices.size() );
		std::iota( parent.begin(), parent.end(), 0u );
		auto root = [&]( std::uint32_t v ) {
			while ( parent[v] != v )
				v = parent[v] = parent[parent[v]];
			return v;
		};
		std::vector<std::uint32_t> material( vertices.size(), gmxmap::NoIndex );
		for ( const auto &triangle : triangles )
		{
			for ( int k = 0; k < 3; ++k )
			{
				material[triangle.vertices[k]] = triangle.material;
				parent[root( triangle.vertices[k] )] = root( triangle.vertices[0] );
			}
		}
		std::map<std::uint32_t, std::vector<std::uint32_t>> faces;
		std::map<std::tuple<double, double, double, std::uint32_t>, std::vector<std::uint32_t>> at;
		for ( std::uint32_t v = 0; v < vertices.size(); ++v )
		{
			if ( material[v] == gmxmap::NoIndex )
				continue;
			faces[root( v )].push_back( v );
			at[{ vertices[v].position[0], vertices[v].position[1], vertices[v].position[2], material[v] }].push_back( v );
		}
		std::map<std::uint32_t, std::array<double, 2>> moved;
		std::vector<std::uint32_t> queue;
		for ( const auto &start : faces )
		{
			if ( moved.count( start.first ) )
				continue;
			moved[start.first] = { 0.0, 0.0 };
			queue.assign( 1, start.first );
			for ( std::size_t i = 0; i < queue.size(); ++i )
			{
				auto face = queue[i];
				auto by = moved[face];
				for ( auto v : faces[face] )
				{
					const auto &size = g_lodTextureSize[material[v]];
					for ( auto w : at[{ vertices[v].position[0], vertices[v].position[1], vertices[v].position[2], material[v] }] )
					{
						auto other = root( w );
						if ( moved.count( other ) )
							continue;
						std::array<double, 2> step;
						bool runsOn = true;
						for ( int k = 0; k < 2; ++k )
						{
							double d = vertices[v].texel[k] + by[k] - vertices[w].texel[k];
							step[k] = std::round( d / size[k] ) * size[k];
							runsOn = runsOn && std::abs( d - step[k] ) < 0.05;
						}
						if ( !runsOn )
							continue;
						moved[other] = step;
						queue.push_back( other );
					}
				}
			}
		}
		for ( std::uint32_t v = 0; v < vertices.size(); ++v )
		{
			if ( material[v] == gmxmap::NoIndex )
				continue;
			const auto &by = moved[root( v )];
			vertices[v].texel[0] += by[0];
			vertices[v].texel[1] += by[1];
		}
	}

	/// Parts' content together, simplified to within error of the full detail surface: what's left of error after theirs.
	/// Vertices on the lines of grid stay. Flat, textures don't count and materials of one flat colour are one
	LodContent SimplifiedContent( const std::vector<const LodContent *> &parts, double error, double grid, bool flat )
	{
		std::vector<gmxc::MeshVertex> vertices;
		std::vector<gmxc::MeshTriangle> triangles;
		std::vector<std::pair<const LodContent *, std::uint32_t>> from;
		double below = 0.0;
		for ( const auto *part : parts )
		{
			below = std::max( below, part->error );
			auto base = (std::uint32_t)vertices.size();
			for ( std::uint32_t v = 0; v < part->vertices.size(); ++v )
			{
				gmxc::MeshVertex vertex{};
				for ( int axis = 0; axis < 3; ++axis )
					vertex.position[axis] = part->positions[v][axis];
				if ( !flat )
				{
					vertex.texel[0] = part->vertices[v].uv[0];
					vertex.texel[1] = part->vertices[v].uv[1];
				}
				vertices.push_back( vertex );
				from.push_back( { part, v } );
			}
			for ( std::size_t t = 0; t < part->materials.size(); ++t )
			{
				gmxc::MeshTriangle triangle{};
				for ( int k = 0; k < 3; ++k )
					triangle.vertices[k] = base + part->indices[t * 3 + k];
				triangle.material = flat ? g_lodColourOf[part->materials[t]] : part->materials[t];
				triangles.push_back( triangle );
			}
		}
		if ( !flat )
			ContinueTextures( vertices, triangles );
		LodContent out;
		std::vector<gmxc::MeshTriangle> kept;
		out.error = below + gmxc::SimplifyMesh( vertices, triangles, std::max( error - below, 0.0 ), grid, kept );
		std::vector<std::uint32_t> placed( vertices.size(), gmxmap::NoIndex );
		for ( const auto &triangle : kept )
		{
			for ( auto v : triangle.vertices )
			{
				if ( placed[v] == gmxmap::NoIndex )
				{
					placed[v] = (std::uint32_t)out.vertices.size();
					out.vertices.push_back( from[v].first->vertices[from[v].second] );
					out.vertices.back().uv[0] = (float)vertices[v].texel[0];
					out.vertices.back().uv[1] = (float)vertices[v].texel[1];
					out.positions.push_back( from[v].first->positions[from[v].second] );
				}
				out.indices.push_back( placed[v] );
			}
			out.materials.push_back( triangle.material );
		}
		return out;
	}

	/// A node's content as meshes from its corner, one a material. Triangles touching and facing near one way make a face,
	/// with its own lightmap of luxels luxelSize apart
	std::map<std::uint32_t, MeshBuild> LodMeshes( const LodContent &content, const DVector &corner, double luxelSize, std::uint32_t flat )
	{
		std::map<std::uint32_t, MeshBuild> meshes;
		std::size_t count = content.materials.size();
		std::vector<DVector> normals( count );
		std::map<std::array<double, 3>, std::vector<std::uint32_t>> touching;
		for ( std::size_t t = 0; t < count; ++t )
		{
			const DVector &a = content.positions[content.indices[t * 3]];
			const DVector &b = content.positions[content.indices[t * 3 + 1]];
			const DVector &c = content.positions[content.indices[t * 3 + 2]];
			// clockwise seen from the front
			DVector normal = CrossProduct( c - a, b - a );
			double length = VectorLength( normal );
			normals[t] = length > 1e-9 ? normal * ( 1.0 / length ) : DVector( 0, 0, 0 );
			for ( int k = 0; k < 3; ++k )
			{
				const DVector &p = content.positions[content.indices[t * 3 + k]];
				touching[{ p.x, p.y, p.z }].push_back( (std::uint32_t)t );
			}
		}
		std::vector<bool> taken( count );
		std::vector<std::uint32_t> face;
		for ( std::size_t seed = 0; seed < count; ++seed )
		{
			if ( taken[seed] )
				continue;
			// the seed's neighbours facing near its way, and theirs
			face.assign( 1, (std::uint32_t)seed );
			taken[seed] = true;
			const DVector front = normals[seed];
			bool facing = VectorLength( front ) > 0.5;
			for ( std::size_t i = 0; i < face.size() && facing; ++i )
			{
				auto t = face[i];
				for ( int k = 0; k < 3; ++k )
				{
					const DVector &p = content.positions[content.indices[t * 3 + k]];
					for ( auto other : touching[{ p.x, p.y, p.z }] )
					{
						if ( taken[other] || content.materials[other] != content.materials[seed] || DotProduct( normals[other], front ) < LodFaceNormalDot )
							continue;
						taken[other] = true;
						face.push_back( other );
					}
				}
			}

			std::map<std::uint32_t, std::uint32_t> local;
			std::vector<std::uint32_t> order;
			std::vector<DVector> points;
			for ( auto t : face )
			{
				for ( int k = 0; k < 3; ++k )
				{
					auto v = content.indices[t * 3 + k];
					if ( local.emplace( v, (std::uint32_t)order.size() ).second )
					{
						order.push_back( v );
						points.push_back( content.positions[v] );
					}
				}
			}
			auto &mesh = meshes[flat != gmxmap::NoIndex ? flat : content.materials[seed]];
			FaceTexture texture;
			TightLuxelAxes( facing ? front : DVector( 0, 0, 1 ), points, texture.luxelU, texture.luxelV );
			texture.luxelSize = luxelSize;
			auto luxels = PlaceLuxels( mesh, texture, points.data(), (int)points.size() );
			auto base = (std::uint32_t)mesh.vertices.size();
			for ( std::size_t i = 0; i < order.size(); ++i )
			{
				gmxmap::Vertex vertex = content.vertices[order[i]];
				if ( flat != gmxmap::NoIndex )
					vertex.colour = AverageColour( content.materials[seed] );
				for ( int axis = 0; axis < 3; ++axis )
					vertex.position[axis] = (float)( points[i][axis] - corner[axis] );
				luxels.Set( vertex, points[i] );
				mesh.vertices.push_back( vertex );
			}
			for ( auto t : face )
			{
				for ( int k = 0; k < 3; ++k )
					mesh.indices.push_back( base + local[content.indices[t * 3 + k]] );
			}
		}
		return meshes;
	}

	/// Index halved toward minus infinity: the node of the level above it's in
	int LodParentIndex( int index )
	{
		return index >= 0 ? index / 2 : -( ( -index + 1 ) / 2 );
	}

	/// The LOD tree over tiles, each tile's leaf set. Its nodes' meshes go in lodMeshes, their vertices and indices after
	/// the tiles'. The root is first and a node's children are together
	void WriteLod( std::vector<gmxmap::Tile> &tiles, std::vector<gmxmap::LodNode> &nodes, std::vector<gmxmap::Mesh> &lodMeshes,
		std::vector<gmxmap::Vertex> &vertices, std::vector<std::uint32_t> &indices )
	{
		auto &builder = *g_Builder;
		double tileSize = builder.tileSize;
		std::uint32_t flatMaterial = FlatMaterial();
		FindLodColours();
		g_lodTextureSize.assign( builder.materials.size(), { 1.0, 1.0 } );
		for ( const auto &entry : builder.materialInfo )
		{
			if ( entry.second.index < g_lodTextureSize.size() )
				g_lodTextureSize[entry.second.index] = { (double)std::max( entry.second.width, 1 ), (double)std::max( entry.second.height, 1 ) };
		}
		std::vector<const TileBuild *> tileBuilds;
		std::vector<std::vector<LodBuild>> levels( 1 );
		for ( const auto &entry : builder.tiles )
		{
			LodBuild leaf;
			leaf.node.index[0] = entry.first.x;
			leaf.node.index[1] = entry.first.y;
			leaf.node.index[2] = entry.first.z;
			leaf.node.firstChild = gmxmap::NoIndex;
			leaf.node.atlas = gmxmap::NoIndex;
			for ( const auto &mesh : entry.second.meshes )
			{
				if ( InLod( mesh.first ) )
					leaf.drawn += (long long)mesh.second.indices.size() / 3;
			}
			levels[0].push_back( std::move( leaf ) );
			tileBuilds.push_back( &entry.second );
		}
		int triangles = 0;
		while ( levels.back().size() > 1 )
		{
			int level = (int)levels.size();
			auto &below = levels.back();
			std::map<std::array<int, 3>, std::uint32_t> placed;
			std::vector<LodBuild> above;
			for ( std::uint32_t i = 0; i < below.size(); ++i )
			{
				std::array<int, 3> key;
				for ( int axis = 0; axis < 3; ++axis )
					key[axis] = LodParentIndex( below[i].node.index[axis] );
				auto found = placed.emplace( key, (std::uint32_t)above.size() );
				if ( found.second )
				{
					LodBuild node;
					node.node.level = (std::uint32_t)level;
					for ( int axis = 0; axis < 3; ++axis )
						node.node.index[axis] = key[axis];
					node.node.atlas = gmxmap::NoIndex;
					above.push_back( std::move( node ) );
				}
				above[found.first->second].children.push_back( i );
			}
			// nodes either side of 0 on an axis never share a parent: one root over what's left, its corner the origin
			bool root = above.size() == below.size();
			if ( root )
			{
				above.assign( 1, LodBuild() );
				above[0].node.level = (std::uint32_t)level;
				above[0].node.atlas = gmxmap::NoIndex;
				above[0].children.resize( below.size() );
				std::iota( above[0].children.begin(), above[0].children.end(), 0u );
			}

			double width = ldexp( tileSize, level );
			double luxelSize = width / LodLuxelsAcross;
			std::atomic<long long> in{ 0 };
			std::vector<std::uint32_t> order( above.size() );
			std::iota( order.begin(), order.end(), 0u );
			std::for_each( std::execution::par, order.begin(), order.end(), [&]( std::uint32_t n ) {
				auto &node = above[n];
				std::vector<const LodContent *> parts;
				LodContent tilesContent;
				if ( level == 1 )
				{
					for ( auto child : node.children )
						AddTileContent( tilesContent, *tileBuilds[child] );
					parts.push_back( &tilesContent );
				}
				else
				{
					for ( auto child : node.children )
						parts.push_back( &below[child].content );
				}
				for ( const auto *part : parts )
					in += (long long)part->materials.size();
				long long instead = 0;
				for ( auto child : node.children )
					instead += below[child].drawn;
				node.content = SimplifiedContent( parts, width * LodErrorShare, root ? 0.0 : width, level >= LodFlatLevel );
				node.node.error = (float)node.content.error;
				node.node.switchDistance = (float)std::max( node.content.error * LodPixelDistance, luxelSize * LodPixelDistance / LodLuxelPixels );
				node.drawn = (long long)node.content.materials.size();
				if ( node.drawn > instead * LodKeepShare )
				{
					node.drawn = instead;
					return;
				}
				DVector corner( node.node.index[0] * width, node.node.index[1] * width, node.node.index[2] * width );
				node.meshes = LodMeshes( node.content, corner, luxelSize, level >= LodFlatLevel ? flatMaterial : gmxmap::NoIndex );
			} );
			for ( auto &node : below )
				node.content = LodContent();
			long long out = 0, kept = 0;
			int keptNodes = 0;
			double worst = 0.0;
			for ( const auto &node : above )
			{
				out += (long long)node.content.materials.size();
				worst = std::max( worst, node.content.error );
				if ( !node.meshes.empty() )
				{
					kept += (long long)node.content.materials.size();
					++keptNodes;
				}
			}
			triangles += (int)kept;
			Msg( "LOD level %d: %lld triangles from %lld, error at most %.2f of %.2f, %d of %d nodes kept with %lld\n", level, out, in.load(), worst,
				width * LodErrorShare, keptNodes, (int)above.size(), kept );
			levels.push_back( std::move( above ) );
		}

		// root first, then each node's children together
		std::vector<std::pair<int, std::uint32_t>> order;
		std::map<std::pair<int, std::uint32_t>, std::uint32_t> at;
		for ( std::uint32_t i = 0; i < levels.back().size(); ++i )
			order.push_back( { (int)levels.size() - 1, i } );
		for ( std::size_t k = 0; k < order.size(); ++k )
		{
			auto [level, i] = order[k];
			auto &build = levels[level][i];
			at[order[k]] = (std::uint32_t)k;
			if ( level > 0 )
			{
				build.node.firstChild = (std::uint32_t)order.size();
				build.node.childCount = (std::uint32_t)build.children.size();
				for ( auto child : build.children )
					order.push_back( { level - 1, child } );
			}
			build.node.meshFirst = (std::uint32_t)lodMeshes.size();
			for ( const auto &entry : build.meshes )
				WriteMesh( entry.first, entry.second, lodMeshes, vertices, indices, entry.first == flatMaterial ? gmxmap::MeshColourInLight : 0 );
			build.node.meshCount = (std::uint32_t)lodMeshes.size() - build.node.meshFirst;
			build.meshes.clear();
			nodes.push_back( build.node );
		}
		for ( std::uint32_t t = 0; t < tiles.size(); ++t )
			tiles[t].lodNode = at[{ 0, t }];
		Msg( "gmxbsp: LOD of %d levels, %d nodes, %d meshes, %d triangles\n", (int)levels.size(), (int)nodes.size(), (int)lodMeshes.size(), triangles );
	}
}

namespace
{
	/// A light key's colour and brightness as vrad reads them, over 255: its HDR half when there's one and hdr. False without
	/// the key
	bool LightKey( entity_t *entity, const char *key, bool hdr, Vector &light )
	{
		float colour[3];
		if ( !gmxlights::ColourOf( ValueForKey( entity, (char *)key ), hdr, colour ) )
			return false;
		light.Init( colour[0], colour[1], colour[2] );
		return true;
	}

	/// A Realtime map's sun and sky, from its first light_environment
	std::vector<gmxmap::WorldLight> LiveLights( bool hdr )
	{
		std::vector<gmxmap::WorldLight> lights;
		int directional = 0;
		for ( int e = 0; e < num_entities; e++ )
		{
			entity_t *entity = &entities[e];
			const char *name = ValueForKey( entity, "classname" );
			directional += !stricmp( name, "light_directional" );
			if ( stricmp( name, "light_environment" ) || !lights.empty() )
				continue;
			Vector sun( 0, 0, 0 ), sky( 0, 0, 0 );
			if ( !hdr || !LightKey( entity, "_lightHDR", true, sun ) )
				LightKey( entity, "_light", hdr, sun );
			if ( !( hdr && LightKey( entity, "_ambientHDR", true, sky ) ) && !LightKey( entity, "_ambient", hdr, sky ) )
				sky = sun * 0.5f;
			if ( hdr )
			{
				sun *= *ValueForKey( entity, "_lightscaleHDR" ) ? FloatForKey( entity, "_lightscaleHDR" ) : 1.0f;
				sky *= *ValueForKey( entity, "_AmbientScaleHDR" ) ? FloatForKey( entity, "_AmbientScaleHDR" ) : 1.0f;
			}
			DVector origin, angles;
			GetDVectorForKey( entity, "origin", origin );
			GetDVectorForKey( entity, "angles", angles );
			gmxmap::WorldLight light{};
			for ( int i = 0; i < 3; i++ )
			{
				light.origin[i] = origin[i];
				light.intensity[i] = sun[i];
			}
			Vector normal;
			SetupLightNormalFromProps( QAngle( (float)angles.x, (float)angles.y, (float)angles.z ), FloatForKey( entity, "angle" ), FloatForKey( entity, "pitch" ), normal );
			for ( int i = 0; i < 3; i++ )
				light.normal[i] = normal[i];
			light.type = emit_skylight;
			lights.push_back( light );
			for ( int i = 0; i < 3; i++ )
			{
				light.intensity[i] = sky[i];
				light.normal[i] = 0.0f;
			}
			light.type = emit_skyambient;
			lights.push_back( light );
		}
		if ( lights.empty() )
			Warning( "gmxbsp: no light_environment, a Realtime map without one is drawn fullbright\n" );
		if ( directional && !hdr )
			Warning( "gmxbsp: %d light_directionals, which only shine on a map with lightmaps\n", directional );
		return lights;
	}
}

void GmxcWrite()
{
	auto &builder = *g_Builder;
	std::array<gmxmap::Lump, gmxmap::LumpCount> lumps{};

	gmxmap::World world{};
	world.tileSize = builder.tileSize;
	world.lighting = builder.lighting;
	world.worldGeneration = builder.worldGeneration;
	world.lightCompression = builder.lightCompression;
	GmxcHeightmaps heightmaps;
	GmxcCompileHeightmaps( g_szInput, builder.tileSize, []( const std::string &name ) { return MaterialOf( name ).index; }, heightmaps );

	std::vector<gmxmap::Tile> tiles;
	std::vector<gmxmap::Mesh> meshes;
	std::vector<gmxmap::Vertex> vertices;
	std::vector<std::uint32_t> indices;
	std::vector<gmxmap::Instance> instances;
	std::vector<gmxmap::Piece> pieces;
	for ( int i = 0; i < 3; ++i )
	{
		world.tileMin[i] = INT_MAX;
		world.tileMax[i] = INT_MIN;
	}
	for ( auto &entry : builder.tiles )
	{
		const auto &key = entry.first;
		auto &tile = entry.second;
		gmxmap::Tile out{};
		out.index[0] = key.x;
		out.index[1] = key.y;
		out.index[2] = key.z;
		out.flags = tile.solid ? gmxmap::TileSolid : 0;
		out.lodNode = gmxmap::NoIndex;
		out.meshFirst = (std::uint32_t)meshes.size();
		for ( auto &meshEntry : tile.meshes )
			WriteMesh( meshEntry.first, meshEntry.second, meshes, vertices, indices );
		out.meshCount = (std::uint32_t)meshes.size() - out.meshFirst;
		out.instanceFirst = (std::uint32_t)instances.size();
		instances.insert( instances.end(), tile.instances.begin(), tile.instances.end() );
		out.instanceCount = (std::uint32_t)tile.instances.size();
		out.pieceFirst = (std::uint32_t)pieces.size();
		for ( auto hull : tile.hulls )
			pieces.push_back( { hull, gmxmap::NoIndex } );
		out.pieceCount = (std::uint32_t)tile.hulls.size();
		SetBounds( out.boundsMin, out.boundsMax, tile );
		tiles.push_back( out );
		int index[3] = { key.x, key.y, key.z };
		for ( int i = 0; i < 3; ++i )
		{
			world.tileMin[i] = std::min( world.tileMin[i], index[i] );
			world.tileMax[i] = std::max( world.tileMax[i], index[i] );
		}
	}
	if ( tiles.empty() )
	{
		for ( int i = 0; i < 3; ++i )
			world.tileMin[i] = world.tileMax[i] = 0;
	}
	std::vector<gmxmap::LodNode> lodNodes;
	std::vector<gmxmap::Mesh> lodMeshes;
	WriteLod( tiles, lodNodes, lodMeshes, vertices, indices );
	world.tileCount = (std::uint32_t)tiles.size();
	world.heightmapCount = (std::uint32_t)heightmaps.heightmaps.size();
	world.chunkCount = (std::uint32_t)heightmaps.chunks.size();

	const std::vector<gmxmap::Sea> seas = MapSeas();
	world.seaCount = (std::uint32_t)seas.size();

	lumps[gmxmap::WorldLump].data = gmxmap::BytesOf( std::vector<gmxmap::World>{ world } );
	lumps[gmxmap::TilesLump].data = gmxmap::BytesOf( tiles );
	lumps[gmxmap::HeightmapsLump].data = std::move( heightmaps.heightmapLump );
	lumps[gmxmap::HeightmapChunksLump].data = std::move( heightmaps.chunkLump );
	lumps[gmxmap::VerticesLump].data = gmxmap::BytesOf( vertices );
	lumps[gmxmap::IndicesLump].data = gmxmap::BytesOf( indices );
	lumps[gmxmap::MeshesLump].data = gmxmap::BytesOf( meshes );
	lumps[gmxmap::LodNodesLump].data = gmxmap::BytesOf( lodNodes );
	lumps[gmxmap::LodMeshesLump].data = gmxmap::BytesOf( lodMeshes );
	lumps[gmxmap::ModelsLump].data = gmxmap::BytesOf( builder.models );
	lumps[gmxmap::HullsLump].data = gmxmap::BytesOf( builder.hulls );
	lumps[gmxmap::HullDataLump].data = gmxmap::WriteHullData( builder.hullData );
	lumps[gmxmap::PiecesLump].data = gmxmap::BytesOf( pieces );
	lumps[gmxmap::InstancesLump].data = gmxmap::BytesOf( instances );
	lumps[gmxmap::SeasLump].data = gmxmap::BytesOf( seas );
	gmxsweep::Data sweeps;
	{
		gmxrecipes::Writer writer( [&]( const std::string &text ) { return builder.strings.Add( text ); }, g_bGMXFast ? 1 : 9 );
		sweeps = GmxcTakeSweeps( writer );
		GmxcWriteBuildings( writer, sweeps );
		GmxcWriteLiquids( writer, seas, []( int entity ) { return atoi( ValueForKey( &entities[entity], "model" ) + 1 ); } );
		gmxrecipes::Lumps recipes = writer.Take();
		const std::pair<int, gmxmap::Bytes *> parts[] = { { gmxmap::RecipesLump, &recipes.recipes }, { gmxmap::RecipeTextLump, &recipes.text },
			{ gmxmap::RecipeListsLump, &recipes.lists }, { gmxmap::RecipeCellsLump, &recipes.cells }, { gmxmap::RecipeDataLump, &recipes.data } };
		for ( const auto &[lump, bytes] : parts )
		{
			lumps[lump].data = std::move( *bytes );
			lumps[lump].needed = true;
		}
	}
	auto take = []( auto &records ) {
		gmxmap::Bytes bytes = gmxmap::BytesOf( records );
		records = std::decay_t<decltype( records )>();
		return bytes;
	};
	lumps[gmxmap::SweepProfilesLump].data = take( sweeps.profiles );
	lumps[gmxmap::SweepSectionsLump].data = take( sweeps.sections );
	lumps[gmxmap::SweepPointsLump].data = take( sweeps.points );
	lumps[gmxmap::SweepCellsLump].data = take( sweeps.cells );
	lumps[gmxmap::SweepsLump].data = take( sweeps.sweeps );
	lumps[gmxmap::SweepRowsLump].data = take( sweeps.rows );
	{
		std::vector<gmxmap::FoliageCell> cells;
		std::vector<gmxmap::Foliage> plants;
		for ( auto &[key, pending] : builder.foliage )
		{
			// along a curve through it, so what's near is near in the file
			std::sort( pending.begin(), pending.end(), []( const PendingPlant &a, const PendingPlant &b ) {
				auto key = []( const PendingPlant &p ) { return std::tuple( p.y >> 10, ( p.y >> 10 ) & 1 ? 15 - ( p.x >> 10 ) : p.x >> 10, p.model, p.y, p.x ); };
				return key( a ) < key( b );
			} );
			float low = FLT_MAX, high = -FLT_MAX;
			for ( const PendingPlant &plant : pending )
				low = std::min( low, plant.z ), high = std::max( high, plant.z );
			const float step = std::max( ( high - low ) / ( gmxmap::FoliagePlaces - 1 ), 1.0f / 64.0f );
			cells.push_back( { { key.second, key.first }, (std::uint32_t)plants.size(), (std::uint32_t)pending.size(), low, step } );
			for ( const PendingPlant &plant : pending )
				{
				gmxmap::Foliage record{};
				record.x = plant.x, record.y = plant.y, record.turn = plant.turn, record.size = plant.size, record.model = plant.model;
				record.z = (std::uint64_t)std::clamp<long>( std::lround( ( plant.z - low ) / step ), 0, gmxmap::FoliagePlaces - 1 );
				plants.push_back( record );
			}
			std::vector<PendingPlant>().swap( pending );
		}
		builder.foliage.clear();
		if ( !plants.empty() )
			Msg( "gmxbsp: %zu plants of %zu models in %zu squares\n", plants.size(), builder.foliageModels.size(), cells.size() );
		lumps[gmxmap::FoliageModelsLump].data = gmxmap::BytesOf( builder.foliageModels );
		lumps[gmxmap::FoliageCellsLump].data = take( cells );
		lumps[gmxmap::FoliageLump].data = take( plants );
	}
	lumps[gmxmap::MaterialsLump].data = gmxmap::BytesOf( builder.materials );
	if ( builder.lighting == gmxmap::Realtime )
	{
		lumps[gmxmap::WorldLightsLump].data = gmxmap::BytesOf( LiveLights( false ) );
		lumps[gmxmap::WorldLightsHdrLump].data = gmxmap::BytesOf( LiveLights( true ) );
		lumps[gmxmap::LightsLump].data = gmxmap::BytesOf( builder.lights );
		lumps[gmxmap::LightPlacesLump].data = gmxmap::BytesOf( builder.lightPlaces );
	}
	// last: MaterialOf adds strings
	lumps[gmxmap::StringsLump].data = builder.strings.Write();
	// Zstandard where it's smaller
	for ( auto &lump : lumps )
		lump.compress = true;
	// its blocks are packed already, each to be read on its own
	lumps[gmxmap::RecipeDataLump].compress = false;

	char fileName[1024];
	V_strncpy( fileName, source, sizeof( fileName ) );
	V_DefaultExtension( fileName, ".bsp", sizeof( fileName ) );
	std::vector<std::uint8_t> stub;
	if ( !ReadWholeFile( fileName, stub ) )
		Error( "gmxbsp: can't read back %s\n", fileName );
	UnlightStubFaces( stub );
	std::string error;
	std::uint64_t size = 0;
	if ( !gmxmap::AttachToFile( stub, lumps, fileName, size, &error ) )
		Error( "gmxbsp: %s: %s\n", fileName, error.c_str() );
	double luxels = 0.0, lodLuxels = 0.0;
	for ( const auto &mesh : meshes )
		luxels += (double)mesh.chartWidth * mesh.chartHeight;
	for ( const auto &mesh : lodMeshes )
		lodLuxels += (double)mesh.chartWidth * mesh.chartHeight;
	Msg( "gmxbsp: wrote %s, %d tiles, %d meshes, %d vertices, %.1fM luxels in mesh charts and %.1fM in LOD ones, %d instances, %d heightmap chunks, %d seas, %.1f MB\n",
		fileName, (int)tiles.size(), (int)meshes.size(), (int)vertices.size(), luxels / 1e6, lodLuxels / 1e6, (int)instances.size(), (int)heightmaps.chunks.size(),
		(int)seas.size(), size / 1048576.0 );
	delete g_Builder;
	g_Builder = nullptr;
}

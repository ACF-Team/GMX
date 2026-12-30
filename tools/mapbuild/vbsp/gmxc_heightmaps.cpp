// gmxc: Hammer's heightmap objects as HEIGHTMAPS and HEIGHTMAP_CHUNKS. Their placement comes from the VMF, their
// heights, material amounts and holes from the .meshes file beside it (each one's layers put together, as Hammer saves
// them for compilers). Where they overlap, the hidden ground of the lower one becomes holes and the higher one's blend
// border is baked into its heights, as Hammer draws them

#include "vbsp.h"
#include "gmxc_heightmaps.h"
#include "gmxc_curves.h"
#include "hammer/hammermesh.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory_resource>
#include <unordered_map>

namespace
{
	struct V3
	{
		double x = 0.0, y = 0.0, z = 0.0;
	};

	V3 operator+( const V3 &a, const V3 &b ) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	V3 operator-( const V3 &a, const V3 &b ) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	V3 operator*( const V3 &a, double s ) { return { a.x * s, a.y * s, a.z * s }; }
	double Dot( const V3 &a, const V3 &b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }

	double Number( const GmxcKeys &keys, const char *pszKey, double flDefault )
	{
		for ( const auto &[key, value] : keys )
		{
			if ( key == pszKey )
				return atof( value.c_str() );
		}
		return flDefault;
	}

	const std::string *Value( const GmxcKeys &keys, const char *pszKey )
	{
		for ( const auto &[key, value] : keys )
		{
			if ( key == pszKey )
				return &value;
		}
		return nullptr;
	}

	void Numbers( const GmxcKeys &keys, const char *pszKey, double *pOut, int n )
	{
		const std::string *pValue = Value( keys, pszKey );
		const char *p = pValue ? pValue->c_str() : "";
		for ( int i = 0; i < n; i++ )
		{
			char *pEnd;
			pOut[i] = strtod( p, &pEnd );
			p = pEnd;
		}
	}

	struct Source
	{
		GmxcKeys keys;
		std::vector<GmxcKeys> layers;
	};

	std::vector<Source> &Sources()
	{
		static std::vector<Source> s_Sources;
		return s_Sources;
	}

	// One heightmap as the compiler works on it: every point's height, slot amounts and holes
	struct Field
	{
		int id = 0;
		V3 center;
		V3 axes[3];
		double sizeX = 0.0, sizeY = 0.0;
		double stepX = 0.0, stepY = 0.0;
		int order = 0;
		double blendBorder = 0.0;
		bool customBox = false;
		double boxMargin = 256.0;
		V3 boxMins, boxMaxs;
		bool holesCollide = true;
		std::vector<std::string> materials;
		std::uint32_t pointsX = 0, pointsY = 0;
		std::vector<float> heights;
		// as they were before the curves moved them, once they have
		std::vector<float> unmoved;
		// a plane per slot after the first, 0 to 255. The first has what they leave
		std::vector<std::vector<std::uint8_t>> amounts;
		// a cell each, from its point on x and y
		std::vector<std::uint8_t> holes;
		float low = 0.0f, high = 0.0f;

		float Height( std::uint32_t i, std::uint32_t j ) const { return heights[(std::size_t)j * pointsX + i]; }
		V3 LocalToWorld( const V3 &l ) const { return center + axes[0] * l.x + axes[1] * l.y + axes[2] * l.z; }
		V3 WorldToLocal( const V3 &w ) const
		{
			const V3 d = w - center;
			return { Dot( d, axes[0] ), Dot( d, axes[1] ), Dot( d, axes[2] ) };
		}
		V3 PointLocal( std::uint32_t i, std::uint32_t j, double h ) const { return { i * stepX - sizeX * 0.5, j * stepY - sizeY * 0.5, h }; }
		bool Hole( std::uint32_t i, std::uint32_t j ) const
		{
			return i + 1 < pointsX && j + 1 < pointsY && holes[(std::size_t)j * ( pointsX - 1 ) + i];
		}

		void Box( V3 &mins, V3 &maxs ) const
		{
			if ( customBox )
			{
				mins = boxMins;
				maxs = boxMaxs;
				return;
			}
			mins = { -sizeX * 0.5 - boxMargin, -sizeY * 0.5 - boxMargin, low - boxMargin };
			maxs = { sizeX * 0.5 + boxMargin, sizeY * 0.5 + boxMargin, high + boxMargin };
		}

		bool Covers( const V3 &world ) const
		{
			const V3 l = WorldToLocal( world );
			if ( fabs( l.x ) > sizeX * 0.5 || fabs( l.y ) > sizeY * 0.5 )
				return false;
			V3 mins, maxs;
			Box( mins, maxs );
			return l.x >= mins.x && l.y >= mins.y && l.z >= mins.z && l.x <= maxs.x && l.y <= maxs.y && l.z <= maxs.z;
		}

		// The ground's height at a local x and y, as its two triangles a cell split from (0, 0) to (1, 1) give it.
		// False off it and in its holes
		bool GroundAt( double lx, double ly, double &h, bool bUnmoved = false ) const
		{
			const std::vector<float> &from = bUnmoved ? unmoved : heights;
			const double u = ( lx + sizeX * 0.5 ) / stepX, v = ( ly + sizeY * 0.5 ) / stepY;
			if ( u < 0.0 || v < 0.0 || u > pointsX - 1.0 || v > pointsY - 1.0 )
				return false;
			const std::uint32_t i = std::min( (std::uint32_t)u, pointsX - 2 ), j = std::min( (std::uint32_t)v, pointsY - 2 );
			if ( Hole( i, j ) )
				return false;
			const double fu = u - i, fv = v - j;
			const std::size_t at = (std::size_t)j * pointsX + i;
			const double h00 = from[at], h10 = from[at + 1], h01 = from[at + pointsX], h11 = from[at + pointsX + 1];
			h = fu >= fv ? h00 + ( h10 - h00 ) * fu + ( h11 - h10 ) * fv : h00 + ( h01 - h00 ) * fv + ( h11 - h01 ) * fu;
			return true;
		}

		// Where a line along up through a world point meets the ground, as a height along that up. Only for one
		// that faces the same way: a turned one isn't met along the line
		bool GroundUnder( const V3 &world, const V3 &up, double &along ) const
		{
			if ( Dot( up, axes[2] ) < 0.999 )
				return false;
			const V3 l = WorldToLocal( world );
			double h;
			if ( !GroundAt( l.x, l.y, h ) )
				return false;
			along = Dot( LocalToWorld( { l.x, l.y, h } ) - world, up );
			return true;
		}
	};

	// Turns pitch, yaw and roll in degrees into x, y and up, as Source's AngleMatrix' columns
	void AnglesToAxes( const double angles[3], V3 axes[3] )
	{
		const double d = 3.14159265358979323846 / 180.0;
		const double sp = sin( angles[0] * d ), cp = cos( angles[0] * d );
		const double sy = sin( angles[1] * d ), cy = cos( angles[1] * d );
		const double sr = sin( angles[2] * d ), cr = cos( angles[2] * d );
		axes[0] = { cp * cy, cp * sy, -sp };
		axes[1] = { sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp };
		axes[2] = { cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp };
	}

	std::uint32_t PointsFor( double size, double spacing )
	{
		return std::max( 2u, (std::uint32_t)llround( size / std::max( spacing, 1e-6 ) ) + 1 );
	}

	bool ReadFile( const std::string &name, std::vector<std::uint8_t> &bytes )
	{
		FILE *file = fopen( name.c_str(), "rb" );
		if ( !file )
			return false;
		fseek( file, 0, SEEK_END );
		const long size = ftell( file );
		fseek( file, 0, SEEK_SET );
		bytes.resize( size > 0 ? (std::size_t)size : 0 );
		const bool ok = bytes.empty() || fread( bytes.data(), 1, bytes.size(), file ) == bytes.size();
		fclose( file );
		return ok;
	}

	Field MakeField( const Source &source, const hammermesh::Heightmap *pData )
	{
		Field f;
		const GmxcKeys &keys = source.keys;
		f.id = (int)Number( keys, "id", 0 );
		double origin[3], angles[3], size[2], mins[3], maxs[3];
		Numbers( keys, "origin", origin, 3 );
		Numbers( keys, "angles", angles, 3 );
		Numbers( keys, "size", size, 2 );
		f.center = { origin[0], origin[1], origin[2] };
		AnglesToAxes( angles, f.axes );
		f.sizeX = size[0];
		f.sizeY = size[1];
		const double spacing = Number( keys, "spacing", 64.0 );
		f.order = (int)Number( keys, "order", 0 );
		f.blendBorder = std::max( Number( keys, "blendborder", 0.0 ), 0.0 );
		const std::string *pBox = Value( keys, "box" );
		f.customBox = pBox && *pBox == "custom";
		f.boxMargin = Number( keys, "boxmargin", 256.0 );
		Numbers( keys, "boxmins", mins, 3 );
		Numbers( keys, "boxmaxs", maxs, 3 );
		f.boxMins = { mins[0], mins[1], mins[2] };
		f.boxMaxs = { maxs[0], maxs[1], maxs[2] };
		f.holesCollide = Number( keys, "holecollision", 1.0 ) != 0.0;
		for ( int s = 0;; s++ )
		{
			char szKey[32];
			snprintf( szKey, sizeof( szKey ), s ? "material%d" : "material", s );
			const std::string *pMaterial = Value( keys, szKey );
			if ( !pMaterial )
				break;
			f.materials.push_back( *pMaterial );
		}
		if ( f.materials.empty() )
			f.materials.push_back( "dev/dev_blendmeasure" );

		f.pointsX = pData ? pData->grid.pointsX : PointsFor( f.sizeX, spacing );
		f.pointsY = pData ? pData->grid.pointsY : PointsFor( f.sizeY, spacing );
		f.pointsX = std::max( f.pointsX, 2u );
		f.pointsY = std::max( f.pointsY, 2u );
		f.stepX = f.sizeX / ( f.pointsX - 1 );
		f.stepY = f.sizeY / ( f.pointsY - 1 );
		const std::size_t points = (std::size_t)f.pointsX * f.pointsY;
		f.heights.assign( points, 0.0f );
		f.amounts.assign( f.materials.size() - 1, std::vector<std::uint8_t>( points, 0 ) );
		f.holes.assign( (std::size_t)( f.pointsX - 1 ) * ( f.pointsY - 1 ), 0 );
		if ( !pData )
			return f;

		std::vector<float> holeAmount;
		for ( const auto &tile : pData->baked )
		{
			std::uint32_t w, h;
			hammermesh::TileSize( pData->grid, tile.x, tile.y, w, h );
			if ( tile.values.size() < (std::size_t)w * h )
				continue;
			const std::uint32_t x0 = tile.x * pData->grid.tilePoints, y0 = tile.y * pData->grid.tilePoints;
			for ( std::uint32_t y = 0; y < h; y++ )
			{
				for ( std::uint32_t x = 0; x < w; x++ )
				{
					const float v = tile.values[(std::size_t)y * w + x];
					const std::size_t at = (std::size_t)( y0 + y ) * f.pointsX + x0 + x;
					if ( tile.channel == hammermesh::ChannelHeight )
						f.heights[at] = v;
					else if ( tile.channel == hammermesh::ChannelHoles )
					{
						if ( holeAmount.empty() )
							holeAmount.assign( points, 0.0f );
						holeAmount[at] = v;
					}
					else if ( tile.channel > hammermesh::ChannelMaterial )
					{
						const std::size_t s = tile.channel - hammermesh::ChannelMaterial;
						if ( s < f.materials.size() )
							f.amounts[s - 1][at] = (std::uint8_t)std::clamp( lround( v * 255.0f ), 0L, 255L );
					}
				}
			}
		}
		// a cell is a hole where its corners are, on the whole
		if ( !holeAmount.empty() )
		{
			for ( std::uint32_t j = 0; j + 1 < f.pointsY; j++ )
			{
				for ( std::uint32_t i = 0; i + 1 < f.pointsX; i++ )
				{
					const std::size_t a = (std::size_t)j * f.pointsX + i;
					const float sum = holeAmount[a] + holeAmount[a + 1] + holeAmount[a + f.pointsX] + holeAmount[a + f.pointsX + 1];
					f.holes[(std::size_t)j * ( f.pointsX - 1 ) + i] = sum > 2.0f;
				}
			}
		}
		const auto range = std::minmax_element( f.heights.begin(), f.heights.end() );
		f.low = *range.first;
		f.high = *range.second;
		return f;
	}

	bool BoxesMeet( const Field &a, const Field &b )
	{
		// each box's corners in the world, compared as world boxes
		auto bounds = []( const Field &f, V3 &lo, V3 &hi ) {
			V3 mins, maxs;
			f.Box( mins, maxs );
			lo = { 1e300, 1e300, 1e300 };
			hi = { -1e300, -1e300, -1e300 };
			for ( int c = 0; c < 8; c++ )
			{
				const V3 w = f.LocalToWorld( { c & 1 ? maxs.x : mins.x, c & 2 ? maxs.y : mins.y, c & 4 ? maxs.z : mins.z } );
				lo = { std::min( lo.x, w.x ), std::min( lo.y, w.y ), std::min( lo.z, w.z ) };
				hi = { std::max( hi.x, w.x ), std::max( hi.y, w.y ), std::max( hi.z, w.z ) };
			}
		};
		V3 alo, ahi, blo, bhi;
		bounds( a, alo, ahi );
		bounds( b, blo, bhi );
		return alo.x <= bhi.x && blo.x <= ahi.x && alo.y <= bhi.y && blo.y <= ahi.y && alo.z <= bhi.z && blo.z <= ahi.z;
	}

	// Blend borders into the heights, then the ground higher ones hide cut out as holes
	void ResolveOverlaps( std::vector<Field> &fields )
	{
		const std::size_t n = fields.size();
		std::vector<std::vector<std::size_t>> above( n ), below( n );
		for ( std::size_t a = 0; a < n; a++ )
		{
			for ( std::size_t b = 0; b < n; b++ )
			{
				if ( a == b || fields[a].order == fields[b].order || !BoxesMeet( fields[a], fields[b] ) )
					continue;
				( fields[b].order > fields[a].order ? above : below )[a].push_back( b );
			}
			std::sort( below[a].begin(), below[a].end(), [&]( std::size_t p, std::size_t q ) { return fields[p].order > fields[q].order; } );
		}

		// borders first, from the lowest up, so a border meets the lower ground as it's finally drawn
		std::vector<std::size_t> byOrder( n );
		for ( std::size_t i = 0; i < n; i++ )
			byOrder[i] = i;
		std::sort( byOrder.begin(), byOrder.end(), [&]( std::size_t p, std::size_t q ) { return fields[p].order < fields[q].order; } );
		for ( std::size_t a : byOrder )
		{
			Field &f = fields[a];
			if ( f.blendBorder <= 0.0 || below[a].empty() )
				continue;
			std::vector<float> blended = f.heights;
			curvegeometry::detail::ForEach( f.pointsY, 1, [&]( std::size_t j ) {
				for ( std::uint32_t i = 0; i < f.pointsX; i++ )
				{
					const double lx = i * f.stepX, ly = j * f.stepY;
					const double in = std::min( { lx, f.sizeX - lx, ly, f.sizeY - ly } );
					if ( in >= f.blendBorder )
						continue;
					const double h = f.Height( i, (std::uint32_t)j );
					const V3 at = f.LocalToWorld( f.PointLocal( i, (std::uint32_t)j, h ) );
					for ( std::size_t b : below[a] )
					{
						double along;
						if ( !fields[b].GroundUnder( at, f.axes[2], along ) )
							continue;
						const double low = h + along;
						double t = std::clamp( in / f.blendBorder, 0.0, 1.0 );
						t = t * t * ( 3.0 - 2.0 * t );
						blended[j * f.pointsX + i] = (float)( low + ( h - low ) * t );
						break;
					}
				}
			} );
			f.heights = std::move( blended );
			const auto range = std::minmax_element( f.heights.begin(), f.heights.end() );
			f.low = *range.first;
			f.high = *range.second;
		}

		// a cell all of whose corners a higher one covers is a hole
		for ( std::size_t a = 0; a < n; a++ )
		{
			Field &f = fields[a];
			if ( above[a].empty() )
				continue;
			std::vector<std::uint8_t> hidden( (std::size_t)f.pointsX * f.pointsY, 0 );
			curvegeometry::detail::ForEach( f.pointsY, 1, [&]( std::size_t j ) {
				for ( std::uint32_t i = 0; i < f.pointsX; i++ )
				{
					const V3 at = f.LocalToWorld( f.PointLocal( i, (std::uint32_t)j, f.Height( i, (std::uint32_t)j ) ) );
					for ( std::size_t b : above[a] )
					{
						if ( fields[b].Covers( at ) )
						{
							hidden[j * f.pointsX + i] = 1;
							break;
						}
					}
				}
			} );
			std::size_t cut = 0;
			for ( std::uint32_t j = 0; j + 1 < f.pointsY; j++ )
			{
				for ( std::uint32_t i = 0; i + 1 < f.pointsX; i++ )
				{
					const std::size_t p = (std::size_t)j * f.pointsX + i;
					if ( hidden[p] && hidden[p + 1] && hidden[p + f.pointsX] && hidden[p + f.pointsX + 1] )
					{
						std::uint8_t &hole = f.holes[(std::size_t)j * ( f.pointsX - 1 ) + i];
						cut += !hole;
						hole = 1;
					}
				}
			}
			Msg( "gmxbsp: heightmap %d: %zu cells under higher ones cut out\n", f.id, cut );
			// hidden ground isn't there to stand on either
			if ( cut )
				f.holesCollide = true;
		}
	}

	struct Encoded
	{
		gmxmap::HeightmapChunk record{};
		gmxmap::Bytes data;
	};

	Encoded EncodeChunk( const Field &f, const gmxmap::Heightmap &out, std::uint32_t cx, std::uint32_t cy )
	{
		Encoded e;
		auto &r = e.record;
		r.x = (std::uint16_t)cx;
		r.y = (std::uint16_t)cy;
		const std::uint32_t cells = out.chunkCells;
		const std::uint32_t i0 = cx * cells, j0 = cy * cells;
		// points past the heightmap's last repeat its last
		auto pi = [&]( std::uint32_t i ) { return std::min( i0 + i, f.pointsX - 1 ); };
		auto pj = [&]( std::uint32_t j ) { return std::min( j0 + j, f.pointsY - 1 ); };
		const std::uint32_t side = cells + 1;
		if ( g_bGMXNoMeshes )
		{
			// ground no curve moved is drawn by what asked for this
			bool bMoved = false;
			for ( std::uint32_t j = 0; j < side && !bMoved; j++ )
			{
				for ( std::uint32_t i = 0; i < side && !bMoved; i++ )
				{
					const std::size_t p = (std::size_t)pj( j ) * f.pointsX + pi( i );
					bMoved = f.heights[p] != f.unmoved[p];
				}
			}
			if ( !bMoved )
			{
				r.slotCount = 1;
				r.flags = gmxmap::ChunkHoles | gmxmap::ChunkEmpty;
				std::vector<gmxmap::ChunkLevel> levels;
				for ( std::uint32_t l = 0; l <= out.lodCount; l++ )
				{
					gmxmap::ChunkLevel level;
					level.side = ( cells >> l ) + 1;
					level.steps.assign( (std::size_t)level.side * level.side, 0 );
					level.holes.assign( (std::size_t)( level.side - 1 ) * ( level.side - 1 ), 1 );
					levels.push_back( std::move( level ) );
				}
				e.data = gmxmap::EncodeChunk( { 0 }, 0, levels );
				return e;
			}
		}

		float low = 1e30f, high = -1e30f;
		std::vector<double> totals( f.materials.size(), 0.0 );
		std::size_t holes = 0, cellsIn = 0;
		for ( std::uint32_t j = 0; j < side; j++ )
		{
			for ( std::uint32_t i = 0; i < side; i++ )
			{
				const float h = f.Height( pi( i ), pj( j ) );
				low = std::min( low, h );
				high = std::max( high, h );
				const std::size_t p = (std::size_t)pj( j ) * f.pointsX + pi( i );
				int left = 255;
				for ( std::size_t s = 1; s < f.materials.size(); s++ )
				{
					totals[s] += f.amounts[s - 1][p];
					left -= f.amounts[s - 1][p];
				}
				totals[0] += std::max( left, 0 );
				if ( i < cells && j < cells )
				{
					// cells past the heightmap's edge are holes
					const bool outside = i0 + i + 1 >= f.pointsX || j0 + j + 1 >= f.pointsY;
					cellsIn += !outside;
					holes += outside || f.Hole( i0 + i, j0 + j );
				}
			}
		}
		// the slots it uses, the most used first
		std::vector<std::uint8_t> slots;
		for ( std::size_t s = 0; s < totals.size(); s++ )
		{
			if ( totals[s] > 0.0 )
				slots.push_back( (std::uint8_t)s );
		}
		if ( slots.empty() )
			slots.push_back( 0 );
		std::stable_sort( slots.begin(), slots.end(), [&]( std::uint8_t a, std::uint8_t b ) { return totals[a] > totals[b]; } );

		r.base = low;
		const double step = out.heightStep;
		const std::uint32_t highest = (std::uint32_t)std::min( llround( ( high - low ) / step ), (long long)UINT32_MAX );
		const int bits = gmxmap::BitsFor( highest );
		r.bits = (std::uint8_t)bits;
		r.slotCount = (std::uint8_t)slots.size();
		r.heightMin = 0.0f;
		r.heightMax = (float)( highest * step );
		r.flags = holes ? gmxmap::ChunkHoles : 0;
		if ( holes == (std::size_t)cells * cells || cellsIn == 0 )
			r.flags |= gmxmap::ChunkEmpty;

		std::vector<gmxmap::ChunkLevel> levels;
		for ( std::uint32_t l = 0; l <= out.lodCount; l++ )
		{
			gmxmap::ChunkLevel level;
			const std::uint32_t stride = 1u << l;
			level.side = ( cells >> l ) + 1;
			const std::size_t points = (std::size_t)level.side * level.side;
			level.steps.resize( points );
			level.amounts.resize( points * ( slots.size() - 1 ) );
			for ( std::uint32_t j = 0; j < level.side; j++ )
			{
				for ( std::uint32_t i = 0; i < level.side; i++ )
				{
					const std::uint32_t fi = pi( i * stride ), fj = pj( j * stride );
					const std::size_t k = (std::size_t)j * level.side + i;
					level.steps[k] = (std::uint32_t)std::clamp( llround( ( f.Height( fi, fj ) - low ) / step ), 0LL, (long long)highest );
					const std::size_t p = (std::size_t)fj * f.pointsX + fi;
					for ( std::size_t s = 1; s < slots.size(); s++ )
					{
						const std::uint8_t slot = slots[s];
						std::uint8_t amount;
						if ( slot == 0 )
						{
							int left = 255;
							for ( std::size_t o = 1; o < f.materials.size(); o++ )
								left -= f.amounts[o - 1][p];
							amount = (std::uint8_t)std::max( left, 0 );
						}
						else
							amount = f.amounts[slot - 1][p];
						level.amounts[( s - 1 ) * points + k] = amount;
					}
				}
			}
			if ( holes )
			{
				// a coarse cell is a hole where at least half its fine ones are
				const std::uint32_t coarse = level.side - 1;
				level.holes.assign( (std::size_t)coarse * coarse, 0 );
				for ( std::uint32_t j = 0; j < coarse; j++ )
				{
					for ( std::uint32_t i = 0; i < coarse; i++ )
					{
						std::uint32_t count = 0;
						for ( std::uint32_t y = 0; y < stride; y++ )
						{
							for ( std::uint32_t x = 0; x < stride; x++ )
							{
								const std::uint32_t ci = i0 + i * stride + x, cj = j0 + j * stride + y;
								count += ci + 1 >= f.pointsX || cj + 1 >= f.pointsY || f.Hole( ci, cj );
							}
						}
						level.holes[(std::size_t)j * coarse + i] = count * 2 >= stride * stride;
					}
				}
			}
			levels.push_back( std::move( level ) );
		}
		e.data = gmxmap::EncodeChunk( slots, bits, levels );
		return e;
	}
}

void GmxcHeightmapMaterials( const char *pszMap, const GmxcMaterialLook &look, const std::function<void( const std::string &path, const std::string &text )> &pack )
{
	for ( std::size_t h = 0; h < Sources().size(); h++ )
	{
		std::vector<std::string> materials;
		for ( int s = 0;; s++ )
		{
			char szKey[32];
			snprintf( szKey, sizeof( szKey ), s ? "material%d" : "material", s );
			const std::string *pMaterial = Value( Sources()[h].keys, szKey );
			if ( !pMaterial )
				break;
			materials.push_back( *pMaterial );
		}
		if ( materials.empty() )
			materials.push_back( "dev/dev_blendmeasure" );
		struct Look
		{
			std::string base, surfaceProp;
			int width = 1, height = 1;
		};
		std::vector<Look> looks( materials.size() );
		for ( std::size_t s = 0; s < materials.size(); s++ )
		{
			if ( !look( materials[s], looks[s].base, looks[s].width, looks[s].height, looks[s].surfaceProp ) )
				Warning( "gmxbsp: heightmap material %s isn't there\n", materials[s].c_str() );
		}
		// every few of its slots, from the lowest up
		const int n = (int)materials.size(), count = std::min( n, gmxmap::BlendSlots );
		std::vector<int> pick( count );
		for ( int k = 0; k < count; k++ )
			pick[k] = k;
		int made = 0;
		while ( true )
		{
			const Look &first = looks[pick[0]];
			std::string text = "\"Lightmapped_4WayBlend\"\n{\n";
			for ( int k = 0; k < count; k++ )
			{
				const Look &l = looks[pick[k]];
				text += "\t\"$basetexture" + ( k ? std::to_string( k + 1 ) : std::string() ) + "\" \"" + l.base + "\"\n";
				if ( k )
				{
					// the mesh's texture coordinates are the first texture's texels
					char sz[192];
					snprintf( sz, sizeof( sz ), "\t\"$texture%d_uvscale\" \"[%g %g]\"\n\t\"$texture%d_blendstart\" \"0\"\n\t\"$texture%d_blendend\" \"1\"\n",
						k + 1, (double)first.width / l.width, (double)first.height / l.height, k + 1, k + 1 );
					text += sz;
				}
			}
			if ( !first.surfaceProp.empty() )
				text += "\t\"$surfaceprop\" \"" + first.surfaceProp + "\"\n";
			text += "}\n";
			pack( "materials/" + gmxmap::BlendMaterialName( pszMap, (std::uint32_t)h, pick.data(), count ) + ".vmt", text );
			made++;
			// the next pick in order
			int k = count - 1;
			while ( k >= 0 && pick[k] == n - count + k )
				k--;
			if ( k < 0 )
				break;
			pick[k]++;
			for ( int j = k + 1; j < count; j++ )
				pick[j] = pick[j - 1] + 1;
		}
		Msg( "gmxbsp: heightmap %d: %d blend materials\n", (int)Number( Sources()[h].keys, "id", 0 ), made );
	}
}

void GmxcAddHeightmap( const GmxcKeys &keys, const std::vector<GmxcKeys> &layers )
{
	// lowest order first, as HEIGHTMAPS has them
	auto &sources = Sources();
	const double order = Number( keys, "order", 0 );
	auto at = std::find_if( sources.begin(), sources.end(), [&]( const Source &s ) { return Number( s.keys, "order", 0 ) > order; } );
	sources.insert( at, { keys, layers } );
}

// Its points moved to the curves that shape the ground: up where one crosses a dip, then down where the ground would stand
// over one. Each undoes a little of the other where roads are close on a slope, so a few times over. Down is last
static void ShapeUnderCurves( std::vector<Field> &fields, std::size_t nField, const GmxcObjects &objects )
{
	Field &f = fields[nField];
	// how far under a road the ground can be before it's filled, and how far under it's filled to
	const double Dip = 10.0, Filled = 5.0;
	const double Under = 4.0, Step = 64.0;
	// ground this far over a road is over it, not in its way
	const double Over = 4096.0;
	// and this little over isn't: it'd be moved by rounding for ever
	const double Settled = 1.0 / 64.0;
	std::atomic<std::size_t> pressed{ 0 }, filled{ 0 };
	const int Rounds = 4;
	const double RowsAtOnce = 32.0;
	const int nBands = (int)( f.pointsY / RowsAtOnce ) + 1;
	auto rowOf = [&]( const DVector &p ) { return ( f.WorldToLocal( { p.x, p.y, p.z } ).y + f.sizeY * 0.5 ) / f.stepY; };
	// whether the ground there is another heightmap's, over this one
	auto hidden = [&]( const DVector &p ) {
		for ( std::size_t n = nField + 1; n < fields.size(); n++ )
		{
			const V3 l = fields[n].WorldToLocal( { p.x, p.y, p.z } );
			if ( fabs( l.x ) < fields[n].sizeX * 0.5 - f.stepX * 2.0 && fabs( l.y ) < fields[n].sizeY * 0.5 - f.stepY * 2.0 )
				return true;
		}
		return false;
	};
	// A stretch of a piece's rows, or a curve's joins, in a band
	struct Stretch
	{
		std::uint32_t curve, piece, rowFirst, rowLast;
		// the columns it covers, and the last pass of each kind that found nothing to move, from 1
		std::uint32_t columnFirst = ~0u, columnLast = 0;
		int still[2] = {};
	};
	const std::uint32_t Joins = ~0u;
	const std::uint32_t RowsInStretch = 8;
	struct Deck
	{
		double height = 0.0;
		bool has = false;
	};
	std::vector<Deck> decks( objects.curves.size() );
	std::vector<std::vector<std::pair<int, Stretch>>> found( objects.curves.size() );
	curvegeometry::detail::ForEach( objects.curves.size(), 64, [&]( std::size_t c ) {
		const curvegeometry::FileCurve &file = objects.file[c];
		if ( !file.bResolved || file.settings.nShapeGround == curvegeometry::ShapeGroundOff )
			return;
		// to its deck's height, or its cross-section's lowest without one
		double deck0, deck1;
		const hammermesh::CurveData *bevel = file.pBevel ? &file.pBevel->data : nullptr;
		decks[c].has = curvegeometry::DeckExtent( file.settings, bevel, deck0, deck1, decks[c].height ) ||
			curvegeometry::SectionExtent( file.settings, bevel, deck0, deck1, decks[c].height );
		if ( !decks[c].has )
			return;
		bool seen = false;
		auto bandsOf = [&]( double low, double high, auto fn ) {
			for ( int band = std::max( 0, (int)floor( low / RowsAtOnce ) ); low <= high && band <= std::min( nBands - 1, (int)floor( high / RowsAtOnce ) ); band++ )
				fn( band );
		};
		double low = 1e300, high = -1e300;
		for ( const curvegeometry::JoinSurface &surface : file.resolved.joins )
		{
			for ( const DVector &p : surface.vertices )
			{
				seen = seen || !hidden( p );
				low = std::min( low, rowOf( p ) ), high = std::max( high, rowOf( p ) );
			}
		}
		bandsOf( low, high, [&]( int band ) { found[c].push_back( { band, { (std::uint32_t)c, Joins, 0, 0 } } ); } );
		const double wide = 2048.0 / f.stepY;
		for ( std::uint32_t n = 0; n < file.resolved.pieces.size(); n++ )
		{
			const auto &rows = file.resolved.pieces[n].rows;
			for ( const curvegeometry::Row &row : rows )
				seen = seen || !hidden( row.position );
			for ( std::uint32_t first = 0; first + 1 < rows.size(); first += RowsInStretch )
			{
				const std::uint32_t last = std::min<std::uint32_t>( first + RowsInStretch, (std::uint32_t)rows.size() - 1 );
				low = 1e300, high = -1e300;
				for ( std::uint32_t r = first; r <= last; r++ )
				{
					const double row = rowOf( rows[r].position );
					low = std::min( low, row - wide ), high = std::max( high, row + wide );
				}
				bandsOf( low, high, [&]( int band ) { found[c].push_back( { band, { (std::uint32_t)c, n, first, last } } ); } );
			}
		}
		if ( !seen )
			found[c].clear();
	} );
	std::vector<std::vector<Stretch>> reach( nBands );
	for ( auto &stretches : found )
	{
		for ( const auto &[band, stretch] : stretches )
			reach[band].push_back( stretch );
	}
	found.clear();
	// by band, the last pass that moved anything in each 32 columns of it
	const std::uint32_t Columns = 32;
	const std::size_t nBlocks = f.pointsX / Columns + 1;
	std::vector<int> moved( ( nBands + 1 ) * nBlocks, 0 );
	// a band moves points of its own rows and the next one's first: every other band at once
	for ( int n = 0; n < Rounds * 2; n++ )
	for ( int odd = 0; odd < 2; odd++ )
	curvegeometry::detail::ForEach( ( nBands + 1 - odd ) / 2, 1, [&, pass = n % 2]( std::size_t half ) {
	const int band = (int)half * 2 + odd;
	const double firstRow = band * RowsAtOnce, endRow = firstRow + RowsAtOnce;
	const int now = n * 2 + odd + 1;
	std::size_t movedDown = 0, movedUp = 0;
	for ( Stretch &stretch : reach[band] )
	{
		const curvegeometry::FileCurve &file = objects.file[stretch.curve];
		if ( !pass && file.settings.nShapeGround != curvegeometry::ShapeGroundLowerAndRaise )
			continue;
		// nothing to move the last time, and nothing moved there since
		if ( stretch.still[pass] )
		{
			bool same = true;
			for ( std::uint32_t b = stretch.columnFirst / Columns; same && stretch.columnFirst <= stretch.columnLast && b <= ( stretch.columnLast + 1 ) / Columns; b++ )
				same = moved[band * nBlocks + b] < stretch.still[pass] && moved[( band + 1 ) * nBlocks + b] < stretch.still[pass];
			if ( same )
				continue;
		}
		const double deck = decks[stretch.curve].height;
		const std::size_t movedBefore = movedDown + movedUp;
		bool tunnel = false;
		auto press = [&]( double u, double v, double z ) {
			// where a road leaves the ground is on its border
			const double Border = 1e-6;
			if ( u < -Border || v < -Border || u > f.pointsX - 1.0 + Border || v > f.pointsY - 1.0 + Border )
				return;
			u = std::clamp( u, 0.0, f.pointsX - 1.0 ), v = std::clamp( v, 0.0, f.pointsY - 1.0 );
			if ( v < firstRow || v >= endRow )
				return;
			const std::uint32_t column = std::min( (std::uint32_t)u, f.pointsX - 2 ), row = std::min( (std::uint32_t)v, f.pointsY - 2 );
			stretch.columnFirst = std::min( stretch.columnFirst, column ), stretch.columnLast = std::max( stretch.columnLast, column );
			const std::size_t at = (std::size_t)row * f.pointsX + column;
			const double du = u - column, dv = v - row;
			const std::size_t corners[3] = { at, du >= dv ? at + 1 : at + f.pointsX, at + f.pointsX + 1 };
			const double weights[3] = { 1.0 - std::max( du, dv ), fabs( du - dv ), std::min( du, dv ) };
			double ground = 0.0, squares = 0.0;
			for ( int i = 0; i < 3; i++ )
				ground += f.heights[corners[i]] * weights[i], squares += weights[i] * weights[i];
			double over = ground - ( z - Under );
			if ( !pass )
			{
				if ( over > Under - Dip )
					return;
				over = ground - ( z - Filled );
				movedUp++;
			}
			else
			{
				tunnel = tunnel || over > Over;
				if ( over <= Settled || over > Over )
					return;
				movedDown++;
			}
			for ( int i = 0; i < 3; i++ )
			{
				f.heights[corners[i]] -= (float)( over * weights[i] / squares );
				moved[( corners[i] / f.pointsX - (std::size_t)firstRow ) / (std::size_t)RowsAtOnce * nBlocks + band * nBlocks + corners[i] % f.pointsX / Columns] = now;
			}
		};
		// a flat piece of road: ground and road are flat between the ground's lines, so the road's own corners, where its
		// edges cross those lines and the ground's points under it are all there is to look at
		auto pressFlat = [&]( const DVector *corners, int count ) {
			struct Point
			{
				double u, v, z;
			};
			Point at[4];
			double low = 1e300, high = -1e300;
			for ( int i = 0; i < count; i++ )
			{
				const V3 l = f.WorldToLocal( { corners[i].x, corners[i].y, corners[i].z } );
				at[i] = { ( l.x + f.sizeX * 0.5 ) / f.stepX, ( l.y + f.sizeY * 0.5 ) / f.stepY, l.z };
				low = std::min( low, at[i].v ), high = std::max( high, at[i].v );
			}
			if ( high < firstRow || low >= endRow )
				return;
			tunnel = false;
			for ( int i = 0; i < count; i++ )
			{
				const Point &p = at[i], &q = at[( i + 1 ) % count];
				press( p.u, p.v, p.z );
				// the lines along y, along x, and the squares' diagonals
				const double from[3] = { p.u, p.v, p.u - p.v }, to[3] = { q.u, q.v, q.u - q.v };
				for ( int k = 0; k < 3; k++ )
				{
					const double last = std::max( from[k], to[k] );
					for ( double line = floor( std::min( from[k], to[k] ) ) + 1.0; line < last; line += 1.0 )
					{
						const double t = ( line - from[k] ) / ( to[k] - from[k] );
						press( p.u + ( q.u - p.u ) * t, p.v + ( q.v - p.v ) * t, p.z + ( q.z - p.z ) * t );
					}
				}
			}
			auto pressInside = [&]( double stepU, double stepV ) {
				for ( double v = std::max( ceil( low / stepV ) * stepV, firstRow ); v <= high && v < endRow; v += stepV )
				{
					Point left{ 1e300, v, 0.0 }, right{ -1e300, v, 0.0 };
					for ( int i = 0; i < count; i++ )
					{
						const Point &p = at[i], &q = at[( i + 1 ) % count];
						if ( ( p.v < v ) == ( q.v < v ) )
							continue;
						const double t = ( v - p.v ) / ( q.v - p.v ), u = p.u + ( q.u - p.u ) * t, z = p.z + ( q.z - p.z ) * t;
						if ( u < left.u )
							left = { u, v, z };
						if ( u > right.u )
							right = { u, v, z };
					}
					for ( double u = ceil( left.u / stepU ) * stepU; u <= right.u; u += stepU )
						press( u, v, left.z + ( right.z - left.z ) * ( u - left.u ) / std::max( right.u - left.u, 1e-9 ) );
				}
			};
			pressInside( 1.0, 1.0 );
			// where it goes into a hill, the ground to move can start between them
			if ( tunnel )
				pressInside( std::min( Step / f.stepX, 1.0 ), std::min( Step / f.stepY, 1.0 ) );
		};
		for ( const curvegeometry::JoinSurface &surface : file.resolved.joins )
		{
			for ( std::size_t t = 0; stretch.piece == Joins && surface.bTop && t + 2 < surface.triangles.size(); t += 3 )
			{
				DVector corners[3];
				for ( int i = 0; i < 3; i++ )
					corners[i] = surface.vertices[surface.triangles[t + i]] - DVector( 0, 0, surface.flRaised );
				const DVector ab = corners[1] - corners[0], ac = corners[2] - corners[0];
				if ( fabs( ab.x * ac.y - ab.y * ac.x ) >= 1.0 )
					pressFlat( corners, 3 );
			}
		}
		if ( stretch.piece != Joins )
		{
			const curvegeometry::SweptPiece &piece = file.resolved.pieces[stretch.piece];
			double x0 = 1e300, x1 = -1e300;
			for ( const curvegeometry::Section &section : piece.sections.empty() ? file.resolved.sections : piece.sections )
			{
				for ( const auto &p : section.points )
					x0 = std::min( x0, p.x + file.settings.flOffset ), x1 = std::max( x1, p.x + file.settings.flOffset );
			}
			auto side = [&]( std::size_t r, double x ) {
				const curvegeometry::Row &row = piece.rows[r];
				return row.position + ( row.right * x + row.up * deck ) * piece.radii[r];
			};
			for ( std::size_t r = stretch.rowFirst + 1; r <= stretch.rowLast; r++ )
			{
				const DVector corners[4] = { side( r - 1, x0 ), side( r - 1, x1 ), side( r, x1 ), side( r, x0 ) };
				pressFlat( corners, 4 );
			}
		}
		stretch.still[pass] = movedDown + movedUp == movedBefore ? now : 0;
	}
	pressed += movedDown;
	filled += movedUp;
	} );
	if ( pressed )
		Msg( "gmxbsp: heightmap %d: ground brought up under curves at %zu places, taken down at %zu\n", f.id, filled.load(), pressed.load() );
}

// The heightmaps as fields, from GmxcLoadHeightmaps until they're compiled
static std::vector<Field> &Fields()
{
	static std::vector<Field> s_Fields;
	return s_Fields;
}
static bool s_bFieldsLoaded = false, s_bFieldsShaped = false;

struct RiverBed
{
	std::vector<gmx::liquid::RiverRow> rows;
	bool raise;
};

struct LakeBed
{
	gmx::liquid::Area area;
	double height, depth;
	bool raise;
};

static std::vector<RiverBed> s_RiverBeds;
static std::vector<LakeBed> s_LakeBeds;

void GmxcAddBed( std::vector<gmx::liquid::RiverRow> rows, bool raise )
{
	s_RiverBeds.push_back( { std::move( rows ), raise } );
}

void GmxcAddBed( const gmx::liquid::Area &area, double height, double depth, bool raise )
{
	s_LakeBeds.push_back( { area, height, depth, raise } );
}

// Ground this far over a bed is over it, as with a road
static const double OverBed = 4096.0;
// How far the banks are over the surface where the ground lies right at it
static const double Bank = 8.0;

// under: how far the bed is under the surface there, less than 0 beside it. lower: whether the ground can go down
static void MoveToBed( float &ground, double surface, double under, double step, bool lower, bool raise, std::size_t &moved )
{
	const double before = ground, beside = -under;
	double now = before;
	if ( under > 0.0 )
		now = raise ? surface - under : std::min( now, surface - under );
	else
	{
		now = std::min( now, surface + std::max( beside, Bank ) );
		if ( beside <= 3.0 * step && ( raise || now > surface - Bank ) )
			now = std::max( now, surface + Bank * ( 1.0 - beside / ( 4.0 * step ) ) );
		else if ( raise )
			now = std::max( now, surface + Bank - ( beside - 3.0 * step ) * 0.5 );
	}
	if ( before - surface > OverBed || now == before || ( now < before && !lower ) )
		return;
	ground = (float)now;
	moved++;
}

static std::size_t DigRiver( Field &f, const RiverBed &bed )
{
	const double step = std::max( f.stepX, f.stepY );
	// a point of the ground, and the nearest place of the river to it
	struct Near
	{
		double away, surface, half, depth;
	};
	std::unordered_map<std::size_t, Near> near_;
	for ( std::size_t r = 0; r + 1 < bed.rows.size(); r++ )
	{
		const gmx::liquid::RiverRow &a = bed.rows[r], &b = bed.rows[r + 1];
		if ( a.drop )
			continue;
		const V3 p = f.WorldToLocal( { a.x, a.y, a.z } ), q = f.WorldToLocal( { b.x, b.y, b.z } );
		const double halfA = std::max( a.width * 0.5, step ), halfB = std::max( b.width * 0.5, step );
		const double reach = std::max( halfA, halfB ) + std::max( std::max( a.depth, b.depth ), 3.0 * step ) + ( bed.raise ? 2048.0 : 0.0 );
		const auto from = []( double at, double size, double by ) { return (long long)ceil( ( at + size * 0.5 ) / by ); };
		const auto to = []( double at, double size, double by ) { return (long long)floor( ( at + size * 0.5 ) / by ); };
		const long long i0 = std::max( from( std::min( p.x, q.x ) - reach, f.sizeX, f.stepX ), 0ll ), i1 = std::min( to( std::max( p.x, q.x ) + reach, f.sizeX, f.stepX ), (long long)f.pointsX - 1 );
		const long long j0 = std::max( from( std::min( p.y, q.y ) - reach, f.sizeY, f.stepY ), 0ll ), j1 = std::min( to( std::max( p.y, q.y ) + reach, f.sizeY, f.stepY ), (long long)f.pointsY - 1 );
		const double dx = q.x - p.x, dy = q.y - p.y, square = dx * dx + dy * dy;
		for ( long long j = j0; j <= j1; j++ )
		{
			for ( long long i = i0; i <= i1; i++ )
			{
				const V3 l = f.PointLocal( (std::uint32_t)i, (std::uint32_t)j, 0.0 );
				const double t = square > 0.0 ? std::clamp( ( ( l.x - p.x ) * dx + ( l.y - p.y ) * dy ) / square, 0.0, 1.0 ) : 0.0;
				const double away = hypot( l.x - p.x - dx * t, l.y - p.y - dy * t );
				if ( away > reach )
					continue;
				const auto [at, fresh] = near_.try_emplace( (std::size_t)j * f.pointsX + (std::size_t)i, Near{ 1e300, 0, 0, 0 } );
				if ( away < at->second.away )
					at->second = { away, p.z + ( q.z - p.z ) * t, halfA + ( halfB - halfA ) * t, a.depth + ( b.depth - a.depth ) * t };
			}
		}
	}
	const auto narrow = std::find_if( bed.rows.begin(), bed.rows.end(), [&]( const gmx::liquid::RiverRow &row ) { return row.width < 2.0 * step; } );
	if ( !near_.empty() && narrow != bed.rows.end() )
		Warning( "gmxbsp: a river is narrower than the ground's points at %g %g %g, its bed is as wide as they are\n", narrow->x, narrow->y, narrow->z );
	std::size_t moved = 0;
	for ( const auto &[at, n] : near_ )
	{
		const double share = n.away / n.half;
		const double under = share < 1.0 ? n.depth * ( 1.0 - share * share ) : n.half - n.away;
		if ( bed.raise || -under <= std::max( n.depth, 3.0 * step ) )
			MoveToBed( f.heights[at], n.surface, under, step, true, bed.raise, moved );
	}
	return moved;
}

static std::size_t DigLake( Field &f, const LakeBed &bed )
{
	const double step = std::max( f.stepX, f.stepY );
	const int Beside = 4;
	double low[2] = { 1e300, 1e300 }, high[2] = { -1e300, -1e300 };
	for ( int corner = 0; corner < 4; corner++ )
	{
		const V3 l = f.WorldToLocal( { corner & 1 ? bed.area.areaMax[0] : bed.area.areaMin[0], corner & 2 ? bed.area.areaMax[1] : bed.area.areaMin[1], bed.height } );
		const double at[2] = { ( l.x + f.sizeX * 0.5 ) / f.stepX, ( l.y + f.sizeY * 0.5 ) / f.stepY };
		for ( int axis = 0; axis < 2; axis++ )
			low[axis] = std::min( low[axis], at[axis] ), high[axis] = std::max( high[axis], at[axis] );
	}
	const long long i0 = (long long)std::max( floor( low[0] ) - Beside, 0.0 ), i1 = (long long)std::min( ceil( high[0] ) + Beside, f.pointsX - 1.0 );
	const long long j0 = (long long)std::max( floor( low[1] ) - Beside, 0.0 ), j1 = (long long)std::min( ceil( high[1] ) + Beside, f.pointsY - 1.0 );
	if ( i0 > i1 || j0 > j1 )
		return 0;
	// how far each point is from the nearest on the other side of the shore, from its neighbours'
	const std::size_t wide = (std::size_t)( i1 - i0 + 1 ), tall = (std::size_t)( j1 - j0 + 1 );
	std::vector<std::uint8_t> inside( wide * tall );
	std::vector<float> away( wide * tall, 1e30f );
	for ( std::size_t j = 0; j < tall; j++ )
	{
		for ( std::size_t i = 0; i < wide; i++ )
		{
			const V3 w = f.LocalToWorld( f.PointLocal( (std::uint32_t)( i0 + i ), (std::uint32_t)( j0 + j ), 0.0 ) );
			inside[j * wide + i] = bed.area.Inside( w.x, w.y );
		}
	}
	const float across[3] = { (float)f.stepX, (float)f.stepY, (float)hypot( f.stepX, f.stepY ) };
	const auto look = [&]( std::size_t at, std::size_t i, std::size_t j, int di, int dj ) {
		const long long x = (long long)i + di, y = (long long)j + dj;
		if ( x < 0 || y < 0 || x >= (long long)wide || y >= (long long)tall )
			return;
		const std::size_t other = (std::size_t)y * wide + (std::size_t)x;
		const float by = across[di && dj ? 2 : dj ? 1 : 0];
		away[at] = std::min( away[at], inside[other] != inside[at] ? by * 0.5f : away[other] + by );
	};
	for ( std::size_t n = 0; n < wide * tall; n++ )
	{
		for ( const auto &[di, dj] : { std::pair( -1, 0 ), std::pair( -1, -1 ), std::pair( 0, -1 ), std::pair( 1, -1 ) } )
			look( n, n % wide, n / wide, di, dj );
	}
	for ( std::size_t n = wide * tall; n-- > 0; )
	{
		for ( const auto &[di, dj] : { std::pair( 1, 0 ), std::pair( 1, 1 ), std::pair( 0, 1 ), std::pair( -1, 1 ) } )
			look( n, n % wide, n / wide, di, dj );
	}
	std::size_t moved = 0;
	const double surface = f.WorldToLocal( { bed.area.areaMin[0], bed.area.areaMin[1], bed.height } ).z;
	for ( std::size_t n = 0; n < wide * tall; n++ )
	{
		// the shore's inside the outline, which the surface ends at
		const double in = ( inside[n] ? away[n] : -away[n] ) - 1.5 * step;
		// down one in four
		const double under = in > 0.0 ? std::min( in * 0.25, bed.depth ) : in;
		if ( in > 0.0 || -in <= ( bed.raise ? 2048.0 : 3.0 * step ) )
			MoveToBed( f.heights[(std::size_t)( j0 + n / wide ) * f.pointsX + (std::size_t)i0 + n % wide], surface, under, step, inside[n] != 0, bed.raise, moved );
	}
	return moved;
}

static void DigBeds( Field &f )
{
	if ( f.axes[2].z < 0.999 )
		return;
	std::size_t moved = 0;
	for ( const LakeBed &bed : s_LakeBeds )
		moved += DigLake( f, bed );
	for ( const RiverBed &bed : s_RiverBeds )
		moved += DigRiver( f, bed );
	if ( moved )
		Msg( "gmxbsp: heightmap %d: %zu points of the ground moved for the beds of liquids\n", f.id, moved );
}

void GmxcLoadHeightmaps( const char *pszSource )
{
	if ( s_bFieldsLoaded || Sources().empty() )
		return;
	s_bFieldsLoaded = true;
	const std::string name = std::string( pszSource ) + ".meshes";
	std::vector<hammermesh::Heightmap> data = GmxcTakeHeightmaps( pszSource );

	std::vector<Field> &fields = Fields();
	for ( const Source &source : Sources() )
	{
		const int id = (int)Number( source.keys, "id", 0 );
		const auto found = std::find_if( data.begin(), data.end(), [&]( const hammermesh::Heightmap &h ) { return h.id == id; } );
		if ( found == data.end() )
			Msg( "gmxbsp: heightmap %d has no heights in %s: flat\n", id, name.c_str() );
		fields.push_back( MakeField( source, found == data.end() ? nullptr : &*found ) );
		if ( found != data.end() )
			*found = {};
	}
}

void GmxcShapeHeightmaps( const char *pszSource )
{
	if ( s_bFieldsShaped )
		return;
	s_bFieldsShaped = true;
	std::vector<Field> &fields = Fields();
	for ( std::size_t n = 0; n < fields.size(); n++ )
	{
		fields[n].unmoved = fields[n].heights;
		DigBeds( fields[n] );
		ShapeUnderCurves( fields, n, GmxcMapObjects( pszSource ) );
	}
	ResolveOverlaps( fields );
	std::vector<RiverBed>().swap( s_RiverBeds );
	std::vector<LakeBed>().swap( s_LakeBeds );
}

double GmxcGroundStep( double x, double y )
{
	const auto &fields = Fields();
	for ( auto f = fields.rbegin(); f != fields.rend(); ++f )
	{
		double height;
		const V3 l = f->WorldToLocal( { x, y, f->center.z } );
		if ( f->axes[2].z >= 0.999 && f->GroundAt( l.x, l.y, height ) )
			return std::max( f->stepX, f->stepY );
	}
	return 0.0;
}

double GmxcGroundMoved( const DVector &point )
{
	const double Near = 4.0;
	const auto &fields = Fields();
	for ( auto f = fields.rbegin(); f != fields.rend(); ++f )
	{
		double before, after;
		const V3 l = f->WorldToLocal( { point.x, point.y, point.z } );
		if ( f->axes[2].z < 0.999 || f->unmoved.empty() || !f->GroundAt( l.x, l.y, before, true ) || !f->GroundAt( l.x, l.y, after ) )
			continue;
		if ( fabs( l.z - before ) <= Near )
			return after - before;
	}
	return 0.0;
}

bool GmxcGroundAt( double x, double y, double &height )
{
	const auto &fields = Fields();
	for ( auto f = fields.rbegin(); f != fields.rend(); ++f )
	{
		const V3 l = f->WorldToLocal( { x, y, f->center.z } );
		if ( f->axes[2].z < 0.999 || !f->GroundAt( l.x, l.y, height ) )
			continue;
		height += f->center.z;
		return true;
	}
	return false;
}

bool GmxcOnGround( const DVector &point )
{
	const V3 up{ 0.0, 0.0, 1.0 };
	const V3 p{ point.x, point.y, point.z };
	auto within = [&]( double over ) { return over <= curvegeometry::OnGroundHeight && over >= -curvegeometry::UnderGroundDepth; };
	for ( const Field &f : Fields() )
	{
		double along;
		if ( f.GroundUnder( p, up, along ) && within( -along ) )
			return true;
	}
	return false;
}

bool GmxcLowestGround( const gmx::liquid::Area &area, double &height )
{
	height = 1e300;
	for ( const Field &f : Fields() )
	{
		std::vector<double> lowest( f.pointsY, 1e300 );
		curvegeometry::detail::ForEach( f.pointsY, 64, [&]( std::size_t j ) {
			for ( std::uint32_t i = 0; i < f.pointsX; i++ )
			{
				const V3 p = f.LocalToWorld( f.PointLocal( i, (std::uint32_t)j, f.Height( i, (std::uint32_t)j ) ) );
				if ( p.z < lowest[j] && area.Inside( p.x, p.y ) )
					lowest[j] = p.z;
			}
		} );
		height = std::min( height, *std::min_element( lowest.begin(), lowest.end() ) );
	}
	return height < 1e300;
}

void GmxcCompileHeightmaps( const char *pszSource, double tileSize, const std::function<std::uint32_t( const std::string & )> &materialIndex,
	GmxcHeightmaps &out )
{
	out = {};
	if ( Sources().empty() )
		return;
	GmxcLoadHeightmaps( pszSource );
	GmxcShapeHeightmaps( pszSource );
	std::vector<Field> fields = std::move( Fields() );
	Fields().clear();

	std::vector<gmxmap::Bytes> chunkData;
	for ( const Field &f : fields )
	{
		gmxmap::Heightmap h{};
		const V3 corner = f.LocalToWorld( { -f.sizeX * 0.5, -f.sizeY * 0.5, 0.0 } );
		h.origin[0] = corner.x;
		h.origin[1] = corner.y;
		h.origin[2] = corner.z;
		for ( int a = 0; a < 3; a++ )
		{
			h.axes[a][0] = f.axes[a].x;
			h.axes[a][1] = f.axes[a].y;
			h.axes[a][2] = f.axes[a].z;
		}
		h.spacing[0] = f.stepX;
		h.spacing[1] = f.stepY;
		h.heightStep = gmxmap::DefaultHeightStep;
		h.depth = 0.0;
		// Hammer's texture scale, as it draws them
		h.texelSize = 0.25;
		h.pointsX = f.pointsX;
		h.pointsY = f.pointsY;
		h.chunkCells = gmxmap::ChunkCellsFor( std::max( f.stepX, f.stepY ), tileSize );
		h.chunksX = ( f.pointsX - 2 ) / h.chunkCells + 1;
		h.chunksY = ( f.pointsY - 2 ) / h.chunkCells + 1;
		h.chunkFirst = (std::uint32_t)out.chunks.size();
		h.slotCount = (std::uint32_t)f.materials.size();
		while ( ( h.chunkCells >> h.lodCount ) > 1 )
			h.lodCount++;
		h.flags = f.holesCollide ? gmxmap::HeightmapHolesCollide : 0;

		std::vector<Encoded> encoded( (std::size_t)h.chunksX * h.chunksY );
		curvegeometry::detail::ForEach( encoded.size(), 1, [&]( std::size_t k ) {
			encoded[k] = EncodeChunk( f, h, (std::uint32_t)( k % h.chunksX ), (std::uint32_t)( k / h.chunksX ) );
		} );
		std::size_t bytesOut = 0, empty = 0;
		int widest = 0;
		for ( Encoded &e : encoded )
		{
			e.record.heightmap = (std::uint32_t)out.heightmaps.size();
			bytesOut += e.data.size();
			empty += ( e.record.flags & gmxmap::ChunkEmpty ) != 0;
			widest = std::max( widest, (int)e.record.bits );
			out.chunks.push_back( e.record );
			chunkData.push_back( std::move( e.data ) );
		}
		Msg( "gmxbsp: heightmap %d: %u x %u points, %u x %u chunks of %u cells (%zu empty), %u coarser copies, up to %d bits, %.1f MB\n",
			f.id, h.pointsX, h.pointsY, h.chunksX, h.chunksY, h.chunkCells, empty, h.lodCount, widest, bytesOut / 1048576.0 );
		out.heightmaps.push_back( h );
		out.slots.push_back( {} );
		for ( const std::string &material : f.materials )
			out.slots.back().push_back( materialIndex( material ) );
	}

	// HEIGHTMAPS: the records, then the slots
	out.heightmapLump = gmxmap::BytesOf( out.heightmaps );
	for ( std::size_t i = 0; i < out.heightmaps.size(); i++ )
	{
		out.heightmaps[i].slotOffset = (std::uint32_t)out.heightmapLump.size();
		const auto &slots = out.slots[i];
		out.heightmapLump.resize( out.heightmapLump.size() + slots.size() * sizeof( std::uint32_t ) );
		memcpy( out.heightmapLump.data() + out.heightmaps[i].slotOffset, slots.data(), slots.size() * sizeof( std::uint32_t ) );
	}
	memcpy( out.heightmapLump.data(), out.heightmaps.data(), out.heightmaps.size() * sizeof( gmxmap::Heightmap ) );

	// HEIGHTMAP_CHUNKS: the records, then their data
	std::size_t at = out.chunks.size() * sizeof( gmxmap::HeightmapChunk );
	for ( std::size_t c = 0; c < out.chunks.size(); c++ )
	{
		at = ( at + 7 ) & ~(std::size_t)7;
		out.chunks[c].dataOffset = at;
		out.chunks[c].dataLength = chunkData[c].size();
		at += chunkData[c].size();
	}
	out.chunkLump.assign( at, 0 );
	memcpy( out.chunkLump.data(), out.chunks.data(), out.chunks.size() * sizeof( gmxmap::HeightmapChunk ) );
	for ( std::size_t c = 0; c < out.chunks.size(); c++ )
	{
		if ( !chunkData[c].empty() )
			memcpy( out.chunkLump.data() + out.chunks[c].dataOffset, chunkData[c].data(), chunkData[c].size() );
	}
}

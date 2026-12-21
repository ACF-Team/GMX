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
#include <thread>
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
		// a plane per slot after the first, 0 to 255. The first has what they leave
		std::vector<std::vector<std::uint8_t>> amounts;
		// a cell each, from its point on x and y
		std::vector<std::uint8_t> holes;
		float low = 0.0f, high = 0.0f;
		// where Hammer's Level to Curves cuts its ground away: triangles, three points each, in its own frame
		std::vector<V3> cuts;
		// by cell, j * (pointsX - 1) + i, the first points of the cuts that reach it (IndexCuts)
		std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> cutsAt;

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
		bool GroundAt( double lx, double ly, double &h ) const
		{
			const double u = ( lx + sizeX * 0.5 ) / stepX, v = ( ly + sizeY * 0.5 ) / stepY;
			if ( u < 0.0 || v < 0.0 || u > pointsX - 1.0 || v > pointsY - 1.0 )
				return false;
			const std::uint32_t i = std::min( (std::uint32_t)u, pointsX - 2 ), j = std::min( (std::uint32_t)v, pointsY - 2 );
			if ( Hole( i, j ) )
				return false;
			const double fu = u - i, fv = v - j;
			const double h00 = Height( i, j ), h10 = Height( i + 1, j ), h01 = Height( i, j + 1 ), h11 = Height( i + 1, j + 1 );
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

	template <typename Fn>
	void ParallelFor( std::size_t n, Fn fn )
	{
		const std::size_t threads = std::max<std::size_t>( 1, std::min<std::size_t>( std::thread::hardware_concurrency(), n ) );
		std::atomic<std::size_t> next{ 0 };
		std::vector<std::thread> pool;
		for ( std::size_t t = 0; t < threads; t++ )
		{
			pool.emplace_back( [&]() {
				for ( std::size_t i = next++; i < n; i = next++ )
					fn( i );
			} );
		}
		for ( auto &thread : pool )
			thread.join();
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
		for ( const auto &p : pData->cuts )
			f.cuts.push_back( { p.x, p.y, p.z } );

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
			ParallelFor( f.pointsY, [&]( std::size_t j ) {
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
			ParallelFor( f.pointsY, [&]( std::size_t j ) {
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

	// A cut triangle further than this over the ground (a bridge) or under it (a tunnel) at all its points isn't cut into it
	const double CutReach = 256.0;
	// pieces of a cut cell smaller than this, in cells, are left out
	const double MinPieceArea = 1e-7;

	// A point seen from above, in points from the heightmap's first
	struct Flat
	{
		double u, v;
	};

	// A cut cell's lists are in a block its thread keeps: the tools' allocator is slow with every core in it at once
	using Outline = std::pmr::vector<Flat>;
	using OutlineList = std::pmr::vector<Outline>;

	template <class Points>
	double SignedArea( const Points &p )
	{
		double a = 0.0;
		for ( std::size_t k = 0; k < p.size(); k++ )
		{
			const Flat &s = p[k], &t = p[( k + 1 ) % p.size()];
			a += s.u * t.v - t.u * s.v;
		}
		return a * 0.5;
	}

	// What's left of a convex polygon outside a triangle, as convex polygons. False when the triangle doesn't reach it
	bool Subtract( const Outline &polygon, const Flat triangle[3], OutlineList &out )
	{
		std::pmr::memory_resource *memory = out.get_allocator().resource();
		// anticlockwise: its inside is left of each edge
		Flat t[3] = { triangle[0], triangle[1], triangle[2] };
		const double area = ( t[1].u - t[0].u ) * ( t[2].v - t[0].v ) - ( t[2].u - t[0].u ) * ( t[1].v - t[0].v );
		if ( fabs( area ) < 1e-12 )
			return false;
		if ( area < 0.0 )
			std::swap( t[1], t[2] );
		auto side = [&]( int e, const Flat &p ) {
			const Flat &a = t[e], &b = t[( e + 1 ) % 3];
			return ( b.u - a.u ) * ( p.v - a.v ) - ( b.v - a.v ) * ( p.u - a.u );
		};
		// all of it outside one edge: untouched
		for ( int e = 0; e < 3; e++ )
		{
			if ( std::all_of( polygon.begin(), polygon.end(), [&]( const Flat &p ) { return side( e, p ) <= 0.0; } ) )
				return false;
		}
		Outline inside( polygon, memory );
		for ( int e = 0; e < 3 && inside.size() >= 3; e++ )
		{
			Outline in( memory ), outside( memory );
			for ( std::size_t k = 0; k < inside.size(); k++ )
			{
				const Flat &p = inside[k], &q = inside[( k + 1 ) % inside.size()];
				const double sp = side( e, p ), sq = side( e, q );
				if ( sp >= 0.0 )
					in.push_back( p );
				if ( sp <= 0.0 )
					outside.push_back( p );
				if ( ( sp > 0.0 && sq < 0.0 ) || ( sp < 0.0 && sq > 0.0 ) )
				{
					const double s = sp / ( sp - sq );
					const Flat x{ p.u + ( q.u - p.u ) * s, p.v + ( q.v - p.v ) * s };
					in.push_back( x );
					outside.push_back( x );
				}
			}
			if ( outside.size() >= 3 && fabs( SignedArea( outside ) ) > MinPieceArea )
				out.push_back( std::move( outside ) );
			inside = std::move( in );
		}
		return true;
	}

	// The outlines of what convex pieces cover between them, anticlockwise. Subtract leaves points along the pieces'
	// straight edges where a cut's line went on across them: those go, but for the ones keep wants, so an outline has no
	// point its neighbour across an edge lacks. False when the pieces leave a hole or their edges don't close
	template <class Keep>
	bool Outlines( const OutlineList &pieces, const Keep &keep, OutlineList &loops )
	{
		std::pmr::memory_resource *memory = loops.get_allocator().resource();
		const double near = 1e-7;
		Outline points( memory );
		auto index = [&]( const Flat &p ) {
			for ( std::size_t k = 0; k < points.size(); k++ )
			{
				if ( fabs( points[k].u - p.u ) < near && fabs( points[k].v - p.v ) < near )
					return (std::uint32_t)k;
			}
			points.push_back( p );
			return (std::uint32_t)( points.size() - 1 );
		};
		std::pmr::vector<std::pmr::vector<std::uint32_t>> rings( memory );
		for ( const auto &piece : pieces )
		{
			std::pmr::vector<std::uint32_t> ring( memory );
			for ( const Flat &p : piece )
			{
				const std::uint32_t at = index( p );
				if ( ring.empty() || ( ring.back() != at && ring.front() != at ) )
					ring.push_back( at );
			}
			if ( ring.size() < 3 )
				continue;
			if ( SignedArea( piece ) < 0.0 )
				std::reverse( ring.begin(), ring.end() );
			rings.push_back( std::move( ring ) );
		}
		// each edge in steps between the points that lie along it: then an edge two pieces share is in both, opposite ways
		std::pmr::map<std::pair<std::uint32_t, std::uint32_t>, int> edges( memory );
		std::pmr::vector<std::pair<double, std::uint32_t>> along( memory );
		for ( const auto &ring : rings )
		{
			for ( std::size_t k = 0; k < ring.size(); k++ )
			{
				const std::uint32_t a = ring[k], b = ring[( k + 1 ) % ring.size()];
				const Flat &pa = points[a], &pb = points[b];
				const double du = pb.u - pa.u, dv = pb.v - pa.v, length = du * du + dv * dv;
				along.clear();
				for ( std::uint32_t w = 0; w < points.size() && length > 0.0; w++ )
				{
					if ( w == a || w == b )
						continue;
					const double t = ( ( points[w].u - pa.u ) * du + ( points[w].v - pa.v ) * dv ) / length;
					if ( t <= 0.0 || t >= 1.0 )
						continue;
					const double eu = pa.u + du * t - points[w].u, ev = pa.v + dv * t - points[w].v;
					if ( eu * eu + ev * ev < near * near )
						along.push_back( { t, w } );
				}
				std::sort( along.begin(), along.end() );
				std::uint32_t from = a;
				for ( const auto &step : along )
				{
					edges[{ from, step.second }]++;
					from = step.second;
				}
				edges[{ from, b }]++;
			}
		}
		// the edges nothing shares are the outline's
		std::pmr::multimap<std::uint32_t, std::uint32_t> next( memory );
		for ( const auto &edge : edges )
		{
			if ( !edges.count( { edge.first.second, edge.first.first } ) )
				next.insert( edge.first );
		}
		while ( !next.empty() )
		{
			std::pmr::vector<std::uint32_t> loop( memory );
			std::uint32_t first = next.begin()->first, from = first, at = next.begin()->second;
			next.erase( next.begin() );
			loop.push_back( first );
			while ( at != first )
			{
				if ( loop.size() > points.size() * 4 )
					return false;
				loop.push_back( at );
				// where outlines touch at a point, the edge furthest to the left keeps to this one
				auto range = next.equal_range( at );
				if ( range.first == range.second )
					return false;
				auto best = range.first;
				double bestTurn = -1e300;
				const double iu = points[at].u - points[from].u, iv = points[at].v - points[from].v;
				for ( auto it = range.first; it != range.second; ++it )
				{
					const double ou = points[it->second].u - points[at].u, ov = points[it->second].v - points[at].v;
					const double turn = atan2( iu * ov - iv * ou, iu * ou + iv * ov );
					if ( turn > bestTurn )
					{
						bestTurn = turn;
						best = it;
					}
				}
				from = at;
				at = best->second;
				next.erase( best );
			}
			// the points along its straight edges
			bool changed = true;
			while ( changed && loop.size() > 3 )
			{
				changed = false;
				for ( std::size_t k = 0; k < loop.size() && loop.size() > 3; k++ )
				{
					const Flat &a = points[loop[( k + loop.size() - 1 ) % loop.size()]], &b = points[loop[k]], &c = points[loop[( k + 1 ) % loop.size()]];
					const double cross = ( b.u - a.u ) * ( c.v - b.v ) - ( b.v - a.v ) * ( c.u - b.u );
					const double span = fabs( c.u - a.u ) + fabs( c.v - a.v );
					if ( fabs( cross ) <= near * span && !keep( b ) )
					{
						loop.erase( loop.begin() + (std::ptrdiff_t)k );
						changed = true;
						k--;
					}
				}
			}
			Outline outline( memory );
			for ( std::uint32_t k : loop )
				outline.push_back( points[k] );
			const double area = SignedArea( outline );
			if ( area < -MinPieceArea )
				return false;
			if ( area > MinPieceArea )
				loops.push_back( std::move( outline ) );
		}
		return true;
	}

	// Its cut triangles in points from its first point at their own heights, by the cells they reach: those that come
	// within CutReach of the ground
	void IndexCuts( Field &f )
	{
		f.cutsAt.clear();
		for ( std::size_t t = 0; t + 2 < f.cuts.size(); t += 3 )
		{
			bool near = false;
			double u0 = 1e300, v0 = 1e300, u1 = -1e300, v1 = -1e300;
			for ( int k = 0; k < 3; k++ )
			{
				const V3 &p = f.cuts[t + k];
				double h;
				near = near || ( f.GroundAt( p.x, p.y, h ) && fabs( p.z - h ) <= CutReach );
				const double u = ( p.x + f.sizeX * 0.5 ) / f.stepX, v = ( p.y + f.sizeY * 0.5 ) / f.stepY;
				u0 = std::min( u0, u ), v0 = std::min( v0, v ), u1 = std::max( u1, u ), v1 = std::max( v1, v );
			}
			if ( !near )
				continue;
			const long long i0 = std::max( (long long)floor( u0 ), 0LL ), i1 = std::min( (long long)floor( u1 ), (long long)f.pointsX - 2 );
			const long long j0 = std::max( (long long)floor( v0 ), 0LL ), j1 = std::min( (long long)floor( v1 ), (long long)f.pointsY - 2 );
			for ( long long j = j0; j <= j1; j++ )
			{
				for ( long long i = i0; i <= i1; i++ )
					f.cutsAt[(std::uint64_t)j * ( f.pointsX - 1 ) + i].push_back( (std::uint32_t)t );
			}
		}
	}

	// Cell (i, j)'s ground with the cut triangles that reach it taken out: triangles, three points each, in points from
	// the heightmap's first point and its own heights, clockwise seen from above. False when they leave it whole
	bool CutCell( const Field &f, std::uint32_t i, std::uint32_t j, const std::vector<std::uint32_t> &cuts, std::vector<V3> &triangles )
	{
		thread_local std::vector<std::byte> block( 1 << 18 );
		std::pmr::monotonic_buffer_resource memory( block.data(), block.size() );
		// the cuts in points
		std::pmr::vector<V3> c( &memory );
		for ( std::uint32_t t : cuts )
		{
			for ( int k = 0; k < 3; k++ )
			{
				const V3 &p = f.cuts[t + k];
				c.push_back( { ( p.x + f.sizeX * 0.5 ) / f.stepX, ( p.y + f.sizeY * 0.5 ) / f.stepY, p.z } );
			}
		}
		const double h00 = f.Height( i, j ), h10 = f.Height( i + 1, j ), h01 = f.Height( i, j + 1 ), h11 = f.Height( i + 1, j + 1 );
		// the cell's two triangles, each cut on its own: the ground between the cuts stays on its own plane
		const Flat corners[2][3] = { { { 0, 0 }, { 1, 0 }, { 1, 1 } }, { { 0, 0 }, { 1, 1 }, { 0, 1 } } };
		bool cut = false;
		std::pmr::vector<std::pair<int, Outline>> pieces( &memory );
		// a point an outline keeps though it's along a straight edge: a corner of the cell's, or of a cut, where the
		// neighbour across the edge or what the cut was made for has one too
		auto keep = [&]( const Flat &p ) {
			const double du = p.u - i, dv = p.v - j;
			if ( ( fabs( du ) < 1e-7 || fabs( du - 1.0 ) < 1e-7 ) && ( fabs( dv ) < 1e-7 || fabs( dv - 1.0 ) < 1e-7 ) )
				return true;
			for ( const V3 &q : c )
			{
				if ( fabs( q.x - p.u ) < 1e-7 && fabs( q.y - p.v ) < 1e-7 )
					return true;
			}
			return false;
		};
		for ( int half = 0; half < 2; half++ )
		{
			OutlineList left( &memory );
			left.emplace_back();
			for ( const Flat &corner : corners[half] )
				left.back().push_back( { i + corner.u, j + corner.v } );
			for ( std::size_t t = 0; t + 2 < c.size(); t += 3 )
			{
				const Flat triangle[3] = { { c[t].x, c[t].y }, { c[t + 1].x, c[t + 1].y }, { c[t + 2].x, c[t + 2].y } };
				OutlineList next( &memory );
				next.reserve( left.size() + 4 );
				for ( auto &polygon : left )
				{
					if ( Subtract( polygon, triangle, next ) )
						cut = true;
					else
						next.push_back( std::move( polygon ) );
				}
				left = std::move( next );
			}
			// one outline for each part of what's left, so its triangles meet at their corners. With a hole in it, the
			// pieces as they are
			OutlineList outlines( &memory );
			if ( !Outlines( left, keep, outlines ) )
				outlines = std::move( left );
			for ( auto &polygon : outlines )
				pieces.emplace_back( half, std::move( polygon ) );
		}
		if ( !cut )
			return false;

		// on a cut's edge, its height there
		auto onCut = [&]( const Flat &p, double &h ) {
			double sum = 0.0;
			int count = 0;
			for ( std::size_t t = 0; t + 2 < c.size(); t += 3 )
			{
				for ( int k = 0; k < 3; k++ )
				{
					const V3 &a = c[t + k], &b = c[t + ( k + 1 ) % 3];
					const double du = b.x - a.x, dv = b.y - a.y, length = du * du + dv * dv;
					const double s = length > 1e-18 ? std::clamp( ( ( p.u - a.x ) * du + ( p.v - a.y ) * dv ) / length, 0.0, 1.0 ) : 0.0;
					const double eu = a.x + du * s - p.u, ev = a.y + dv * s - p.v;
					if ( eu * eu + ev * ev < 1e-10 )
					{
						sum += a.z + ( b.z - a.z ) * s;
						count++;
					}
				}
			}
			if ( count )
				h = sum / count;
			return count > 0;
		};
		// the cell's four sides and its diagonal: how far along one a point on it is
		auto along = [&]( const Flat &p, int line, double &t ) {
			const double du = p.u - i, dv = p.v - j, tiny = 1e-7;
			t = line < 2 ? du : line < 4 ? dv : du;
			return line == 0 ? fabs( dv ) < tiny : line == 1 ? fabs( dv - 1.0 ) < tiny : line == 2 ? fabs( du ) < tiny : line == 3 ? fabs( du - 1.0 ) < tiny : fabs( du - dv ) < tiny;
		};
		// along those the ground runs straight between the corners and the cuts' edges that cross them, as it does in
		// the cell on the other side, whatever other points a piece has there
		using Line = std::pmr::vector<std::pair<double, double>>;
		Line fixed[5] = { Line( { { 0.0, h00 }, { 1.0, h10 } }, &memory ), Line( { { 0.0, h01 }, { 1.0, h11 } }, &memory ),
			Line( { { 0.0, h00 }, { 1.0, h01 } }, &memory ), Line( { { 0.0, h10 }, { 1.0, h11 } }, &memory ), Line( { { 0.0, h00 }, { 1.0, h11 } }, &memory ) };
		for ( const auto &[half, polygon] : pieces )
		{
			for ( const Flat &p : polygon )
			{
				double h, t;
				if ( !onCut( p, h ) )
					continue;
				for ( int line = 0; line < 5; line++ )
				{
					if ( along( p, line, t ) && t > 1e-7 && t < 1.0 - 1e-7 )
						fixed[line].push_back( { t, h } );
				}
			}
		}
		for ( auto &line : fixed )
			std::sort( line.begin(), line.end() );
		// anywhere else the ground's, on its half's plane
		auto height = [&]( int half, const Flat &p ) {
			double h, t;
			if ( onCut( p, h ) )
				return h;
			for ( int line = 0; line < 5; line++ )
			{
				if ( !along( p, line, t ) )
					continue;
				const auto &points = fixed[line];
				auto next = std::lower_bound( points.begin(), points.end(), std::make_pair( t, -1e300 ) );
				if ( next == points.begin() )
					return next->second;
				if ( next == points.end() )
					return points.back().second;
				const auto before = next - 1;
				const double span = next->first - before->first;
				return span > 1e-12 ? before->second + ( next->second - before->second ) * ( t - before->first ) / span : next->second;
			}
			const double fu = p.u - i, fv = p.v - j;
			return half == 0 ? h00 + ( h10 - h00 ) * fu + ( h11 - h10 ) * fv : h00 + ( h01 - h00 ) * fv + ( h11 - h01 ) * fu;
		};
		std::vector<std::uint32_t> ears;
		for ( auto &[half, polygon] : pieces )
		{
			// clockwise seen from above
			if ( SignedArea( polygon ) > 0.0 )
				std::reverse( polygon.begin(), polygon.end() );
			// what's left beside a cut is seldom convex
			std::pmr::vector<V3> at( &memory );
			for ( const Flat &p : polygon )
				at.push_back( { p.u, p.v, 0.0 } );
			hammermesh::TriangulatePolygon( (std::uint32_t)at.size(), [&]( std::uint32_t k ) { return (const double *)&at[k].x; }, ears );
			for ( std::size_t k = 0; k + 2 < ears.size(); k += 3 )
			{
				const Flat ear[3] = { polygon[ears[k]], polygon[ears[k + 1]], polygon[ears[k + 2]] };
				const double area = ( ear[1].u - ear[0].u ) * ( ear[2].v - ear[0].v ) - ( ear[2].u - ear[0].u ) * ( ear[1].v - ear[0].v );
				if ( fabs( area ) * 0.5 <= MinPieceArea )
					continue;
				for ( const Flat &p : ear )
					triangles.push_back( { p.u, p.v, height( half, p ) } );
			}
		}
		return true;
	}

	std::uint32_t ChunkCellsFor( double spacing, double tileSize )
	{
		// about a world tile, 32 to 256 cells
		const double want = tileSize / std::max( spacing, 1e-6 );
		std::uint32_t cells = 32;
		while ( cells < 256 && cells * 1.5 < want )
			cells *= 2;
		return cells;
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

		// its own cells that cuts reach, in cells from its first point and heights from its base
		gmxmap::ChunkCuts cuts;
		if ( !f.cutsAt.empty() && !( r.flags & gmxmap::ChunkEmpty ) )
		{
			std::vector<V3> triangles;
			for ( std::uint32_t j = 0; j < cells; j++ )
			{
				for ( std::uint32_t i = 0; i < cells; i++ )
				{
					const std::uint32_t gi = i0 + i, gj = j0 + j;
					if ( gi + 1 >= f.pointsX || gj + 1 >= f.pointsY || f.Hole( gi, gj ) )
						continue;
					const auto found = f.cutsAt.find( (std::uint64_t)gj * ( f.pointsX - 1 ) + gi );
					triangles.clear();
					if ( found == f.cutsAt.end() || !CutCell( f, gi, gj, found->second, triangles ) )
						continue;
					cuts.cells.push_back( { j * cells + i, (std::uint32_t)( cuts.points.size() / 3 ), (std::uint32_t)( triangles.size() / 3 ) } );
					for ( const V3 &p : triangles )
					{
						const float h = (float)( p.z - low );
						cuts.points.push_back( { (float)( p.x - i0 ), (float)( p.y - j0 ), h } );
						r.heightMin = std::min( r.heightMin, h );
						r.heightMax = std::max( r.heightMax, h );
					}
				}
			}
			if ( !cuts.cells.empty() )
			{
				r.flags |= gmxmap::ChunkCut;
				r.cutCells = (std::uint32_t)cuts.cells.size();
			}
		}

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
		e.data = gmxmap::EncodeChunk( slots, bits, levels, cuts );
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

// What a heightmap's layers that cut take away, made from the map's curves as Hammer's Level to Curves makes it
static void MakeCuts( Field &f, const std::vector<hammermesh::HeightCutLayer> &layers, const GmxcObjects &objects )
{
	const DVector origin( f.center.x, f.center.y, f.center.z );
	const DVector axes[3] = { DVector( f.axes[0].x, f.axes[0].y, f.axes[0].z ), DVector( f.axes[1].x, f.axes[1].y, f.axes[1].z ),
		DVector( f.axes[2].x, f.axes[2].y, f.axes[2].z ) };
	std::vector<std::size_t> order( objects.curves.size() );
	for ( std::size_t c = 0; c < order.size(); c++ )
		order[c] = c;
	std::sort( order.begin(), order.end(), [&]( std::size_t a, std::size_t b ) { return objects.curves[a].id < objects.curves[b].id; } );
	std::vector<DVector> triangles;
	for ( const hammermesh::HeightCutLayer &layer : layers )
	{
		for ( std::size_t c : order )
		{
			const hammermesh::Curve &curve = objects.curves[c];
			bool taken = layer.curve && curve.id == layer.curve;
			for ( std::int32_t group : curve.visgroups )
				taken = taken || std::find( layer.visgroups.begin(), layer.visgroups.end(), group ) != layer.visgroups.end();
			if ( !taken || !curve.hasSettings )
				continue;
			const curvegeometry::FileCurve &file = objects.file[c];
			curvegeometry::GroundCuts( curve.data, file.settings, file.pBevel ? &file.pBevel->data : nullptr, file.settings.bJunctions ? &file.joins : nullptr,
				layer.toTop, layer.sink, origin, axes, triangles );
		}
	}
	for ( const DVector &p : triangles )
		f.cuts.push_back( { p.x, p.y, p.z } );
}

// Its points moved to the roads that lie on it: up where a road crosses a dip, then down where the ground would stand
// over one. Going down never puts the ground over another road, so once over them all does it
static void PressUnderRoads( std::vector<Field> &fields, std::size_t nField, const GmxcObjects &objects )
{
	Field &f = fields[nField];
	// how far under a road the ground can be before it's filled, and how far under it's filled to
	const double Dip = 64.0, Filled = 24.0;
	const double Under = 4.0, Step = 64.0;
	// ground this far over a road is over it, not in its way
	const double Over = 4096.0;
	std::atomic<std::size_t> pressed{ 0 }, filled{ 0 };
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
	// by band of rows, the roads that reach it
	std::vector<std::vector<std::uint32_t>> reach( nBands );
	for ( std::size_t c = 0; c < objects.curves.size(); c++ )
	{
		const curvegeometry::FileCurve &file = objects.file[c];
		if ( !file.bResolved || file.settings.bJunctions || !file.pBevel )
			continue;
		double low = 1e300, high = -1e300;
		bool seen = false;
		auto take = [&]( const DVector &p, double wide ) {
			seen = seen || !hidden( p );
			const double row = rowOf( p );
			low = std::min( low, row - wide / f.stepY ), high = std::max( high, row + wide / f.stepY );
		};
		for ( const curvegeometry::JoinSurface &surface : file.resolved.joins )
		{
			for ( const DVector &p : surface.vertices )
				take( p, 0.0 );
		}
		for ( const curvegeometry::SweptPiece &piece : file.resolved.pieces )
		{
			for ( const curvegeometry::Row &row : piece.rows )
				take( row.position, 2048.0 );
		}
		if ( !seen )
			continue;
		for ( int band = std::max( 0, (int)floor( low / RowsAtOnce ) ); band <= std::min( nBands - 1, (int)floor( high / RowsAtOnce ) ); band++ )
			reach[band].push_back( (std::uint32_t)c );
	}
	// a band moves points of its own rows and the next one's first: every other band at once
	for ( int pass = 0; pass < 2; pass++ )
	for ( int odd = 0; odd < 2; odd++ )
	ParallelFor( ( nBands + 1 - odd ) / 2, [&]( std::size_t half ) {
	const int band = (int)half * 2 + odd;
	const double firstRow = band * RowsAtOnce, endRow = firstRow + RowsAtOnce;
	std::size_t movedDown = 0, movedUp = 0;
	for ( std::uint32_t c : reach[band] )
	{
		const curvegeometry::FileCurve &file = objects.file[c];
		double deck0, deck1, deck;
		if ( !file.bResolved || file.settings.bJunctions || !file.pBevel || !curvegeometry::DeckExtent( file.settings, &file.pBevel->data, deck0, deck1, deck ) )
			continue;
		// a bridge has an underside: nothing's filled in under it
		if ( !pass && std::any_of( file.resolved.sections.begin(), file.resolved.sections.end(), [&]( const curvegeometry::Section &section ) {
				 return !section.bClosed && std::any_of( section.points.begin(), section.points.end(), [&]( const auto &p ) { return p.y < deck - 1.0; } ) &&
					 std::none_of( section.points.begin(), section.points.end(), [&]( const auto &p ) { return p.y > deck - 1.0; } );
			 } ) )
			continue;
		auto press = [&]( const DVector &p ) {
			const V3 l = f.WorldToLocal( { p.x, p.y, p.z } );
			const double u = ( l.x + f.sizeX * 0.5 ) / f.stepX, v = ( l.y + f.sizeY * 0.5 ) / f.stepY;
			if ( u < 0.0 || v < 0.0 || u >= f.pointsX - 1.0 || v >= f.pointsY - 1.0 || v < firstRow || v >= endRow )
				return;
			const std::size_t at = (std::size_t)v * f.pointsX + (std::size_t)u;
			const double du = u - floor( u ), dv = v - floor( v );
			const std::size_t corners[3] = { at, du >= dv ? at + 1 : at + f.pointsX, at + f.pointsX + 1 };
			const double weights[3] = { 1.0 - std::max( du, dv ), fabs( du - dv ), std::min( du, dv ) };
			double ground = 0.0, squares = 0.0;
			for ( int i = 0; i < 3; i++ )
				ground += f.heights[corners[i]] * weights[i], squares += weights[i] * weights[i];
			double over = ground - ( l.z - Under );
			if ( !pass )
			{
				if ( over > Under - Dip )
					return;
				over = ground - ( l.z - Filled );
				movedUp++;
			}
			else
			{
				if ( over <= 0.0 || over > Over )
					return;
				movedDown++;
			}
			for ( int i = 0; i < 3; i++ )
				f.heights[corners[i]] -= (float)( over * weights[i] / squares );
		};
		for ( const curvegeometry::JoinSurface &surface : file.resolved.joins )
		{
			for ( std::size_t t = 0; surface.bTop && t + 2 < surface.triangles.size(); t += 3 )
			{
				const DVector &a = surface.vertices[surface.triangles[t]], &b = surface.vertices[surface.triangles[t + 1]], &c2 = surface.vertices[surface.triangles[t + 2]];
				if ( fabs( ( b.x - a.x ) * ( c2.y - a.y ) - ( b.y - a.y ) * ( c2.x - a.x ) ) < 1.0 )
					continue;
				const int n = std::max( 1, (int)ceil( std::max( ( b - a ).Length(), ( c2 - a ).Length() ) / Step ) );
				for ( int i = 0; i <= n; i++ )
				{
					for ( int k = 0; k <= n - i; k++ )
						press( a + ( b - a ) * ( (double)i / n ) + ( c2 - a ) * ( (double)k / n ) - DVector( 0, 0, surface.material.empty() ? 0.0 : 8.0 ) );
				}
			}
		}
		for ( const curvegeometry::SweptPiece &piece : file.resolved.pieces )
		{
			double x0 = 1e300, x1 = -1e300;
			for ( const curvegeometry::Section &section : piece.sections.empty() ? file.resolved.sections : piece.sections )
			{
				for ( const auto &p : section.points )
					x0 = std::min( x0, p.x + file.settings.flOffset ), x1 = std::max( x1, p.x + file.settings.flOffset );
			}
			const int across = std::max( 1, (int)ceil( ( x1 - x0 ) / Step ) );
			for ( std::size_t r = 1; r < piece.rows.size(); r++ )
			{
				const curvegeometry::Row &a = piece.rows[r - 1], &b = piece.rows[r];
				const double rowA = rowOf( a.position ), rowB = rowOf( b.position ), wide = 2048.0 / f.stepY;
				if ( std::max( rowA, rowB ) + wide < firstRow || std::min( rowA, rowB ) - wide > endRow )
					continue;
				const int along = std::max( 1, (int)ceil( ( b.position - a.position ).Length() / Step ) );
				for ( int s = 0; s <= along; s++ )
				{
					const double t = (double)s / along;
					const DVector middle = a.position + ( b.position - a.position ) * t, right = a.right + ( b.right - a.right ) * t, up = a.up + ( b.up - a.up ) * t;
					const double radius = piece.radii[r - 1] + ( piece.radii[r] - piece.radii[r - 1] ) * t;
					for ( int k = 0; k <= across; k++ )
					{
						const DVector p = middle + right * ( ( x0 + ( x1 - x0 ) * k / across ) * radius ) + up * ( deck * radius );
						press( p );
					}
				}
			}
		}
	}
	pressed += movedDown;
	filled += movedUp;
	} );
	if ( pressed )
		Msg( "gmxbsp: heightmap %d: filled in under roads at %zu places, pressed down at %zu\n", f.id, filled.load(), pressed.load() );
}

// The heightmaps as fields, from GmxcLoadHeightmaps until they're compiled
static std::vector<Field> &Fields()
{
	static std::vector<Field> s_Fields;
	return s_Fields;
}
static bool s_bFieldsLoaded = false;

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
		if ( found != data.end() && !found->cutLayers.empty() )
			MakeCuts( fields.back(), found->cutLayers, GmxcMapObjects( pszSource ) );
		if ( found != data.end() )
			*found = {};
	}
	data.clear();
	for ( std::size_t n = 0; n < fields.size(); n++ )
		PressUnderRoads( fields, n, GmxcMapObjects( pszSource ) );
	ResolveOverlaps( fields );
	for ( Field &f : fields )
		IndexCuts( f );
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
		// in a cut the ground has for it, it lies on the ground there
		if ( f.cutsAt.empty() )
			continue;
		const V3 l = f.WorldToLocal( p );
		const double u = ( l.x + f.sizeX * 0.5 ) / f.stepX, v = ( l.y + f.sizeY * 0.5 ) / f.stepY;
		if ( u < 0.0 || v < 0.0 || u >= f.pointsX - 1.0 || v >= f.pointsY - 1.0 )
			continue;
		const auto found = f.cutsAt.find( (std::uint64_t)v * ( f.pointsX - 1 ) + (std::uint64_t)u );
		if ( found == f.cutsAt.end() )
			continue;
		for ( std::uint32_t t : found->second )
		{
			const V3 &a = f.cuts[t], &b = f.cuts[t + 1], &c = f.cuts[t + 2];
			const double area = ( b.x - a.x ) * ( c.y - a.y ) - ( c.x - a.x ) * ( b.y - a.y );
			if ( fabs( area ) < 1e-9 )
				continue;
			const double w1 = ( ( l.x - a.x ) * ( c.y - a.y ) - ( c.x - a.x ) * ( l.y - a.y ) ) / area;
			const double w2 = ( ( b.x - a.x ) * ( l.y - a.y ) - ( l.x - a.x ) * ( b.y - a.y ) ) / area;
			if ( w1 < -1e-6 || w2 < -1e-6 || w1 + w2 > 1.0 + 1e-6 )
				continue;
			if ( within( l.z - ( a.z * ( 1.0 - w1 - w2 ) + b.z * w1 + c.z * w2 ) ) )
				return true;
		}
	}
	return false;
}

void GmxcCompileHeightmaps( const char *pszSource, double tileSize, const std::function<std::uint32_t( const std::string & )> &materialIndex,
	GmxcHeightmaps &out )
{
	out = {};
	if ( Sources().empty() )
		return;
	GmxcLoadHeightmaps( pszSource );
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
		h.chunkCells = ChunkCellsFor( std::max( f.stepX, f.stepY ), tileSize );
		h.chunksX = ( f.pointsX - 2 ) / h.chunkCells + 1;
		h.chunksY = ( f.pointsY - 2 ) / h.chunkCells + 1;
		h.chunkFirst = (std::uint32_t)out.chunks.size();
		h.slotCount = (std::uint32_t)f.materials.size();
		while ( ( h.chunkCells >> h.lodCount ) > 1 )
			h.lodCount++;
		h.flags = f.holesCollide ? gmxmap::HeightmapHolesCollide : 0;

		std::vector<Encoded> encoded( (std::size_t)h.chunksX * h.chunksY );
		ParallelFor( encoded.size(), [&]( std::size_t k ) {
			encoded[k] = EncodeChunk( f, h, (std::uint32_t)( k % h.chunksX ), (std::uint32_t)( k / h.chunksX ) );
		} );
		std::size_t bytesOut = 0, empty = 0, cutCells = 0;
		int widest = 0;
		for ( Encoded &e : encoded )
		{
			e.record.heightmap = (std::uint32_t)out.heightmaps.size();
			bytesOut += e.data.size();
			empty += ( e.record.flags & gmxmap::ChunkEmpty ) != 0;
			cutCells += e.record.cutCells;
			widest = std::max( widest, (int)e.record.bits );
			out.chunks.push_back( e.record );
			chunkData.push_back( std::move( e.data ) );
		}
		Msg( "gmxbsp: heightmap %d: %u x %u points, %u x %u chunks of %u cells (%zu empty, %zu cells cut along curves), %u coarser copies, up to %d bits, %.1f MB\n",
			f.id, h.pointsX, h.pointsY, h.chunksX, h.chunksY, h.chunkCells, empty, cutCells, h.lodCount, widest, bytesOut / 1048576.0 );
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

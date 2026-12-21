#pragma once

// Where curves with Junctions on touch or overlap, their surfaces made as one: the decks merged, the corners between
// them rounded, what's beside the decks (a road's sidewalks) carried round, and the heights blended.
// Included by curvegeometry.h. Needs Clipper2

#include "clipper2/clipper.h"

#include <cstring>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace curvejoins
{
	using namespace hammermesh;
	using curvegeometry::JoinSurface;
	using curvegeometry::Row;

	// What a cross-section has beside its deck on one side, as a band: how far out it goes and how high over the deck
	struct Side
	{
		double flWidth = 0.0;
		double flHeight = 0.0;
		std::string material;
	};

	// A spline as joins see it. Across is the cross-section's x with the offset in, before a row's radius scales it
	struct Road
	{
		uint32_t nCurve = 0, nSpline = 0;
		std::vector<Row> rows;
		double flDeckMin = 0.0, flDeckMax = 0.0, flDeckY = 0.0;
		// towards flDeckMin, towards flDeckMax
		Side sides[2];
		double flDepth = 0.0;
		double flCornerRadius = 0.0;
		// it has an underside, a section reaching across under the deck (a bridge's slab), in this material
		bool bUnderside = false;
		std::string underside;
		// where the deck has points across
		std::vector<double> across;
	};

	// What joins do to a road: the stretches cut out of it, by its rows' distances, and the surfaces it makes
	struct RoadJoins
	{
		std::vector<std::pair<double, double>> cuts;
		std::vector<JoinSurface> surfaces;
	};

	// A curve's splines as roads, each numbered nCurve. Nothing for a curve that has no deck
	inline void RoadsOf( const CurveData &data, const curvegeometry::Settings &settings, const CurveData *pBevel, uint32_t nCurve, std::vector<Road> &roads );
	// roads[i]'s joins in joins[i]
	inline void Make( const std::vector<Road> &roads, std::vector<RoadJoins> &joins, curvegeometry::JoinCache *pCache = nullptr );

	namespace detail
	{
		using Clipper2Lib::Path64;
		using Clipper2Lib::Paths64;
		using Clipper2Lib::Point64;

		// Clipper's units in one of ours
		inline constexpr double Scale = 256.0;
		// roads this far apart in height pass over each other
		inline constexpr double PassOver = 64.0;
		// roads closer than this are joined, and a gap this narrow in a join is closed
		inline constexpr double Gap = 48.0;
		// how far a rounded corner's straight pieces may be from its arc
		inline constexpr double ArcTolerance = 2.0;
		// roads closer to parallel than this make no corner
		inline constexpr double Parallel = 0.0873;
		inline constexpr double Pi = 3.14159265358979323846;

		struct P2
		{
			double x, y;
		};
		inline P2 operator-( const P2 &a, const P2 &b ) { return { a.x - b.x, a.y - b.y }; }
		inline P2 operator+( const P2 &a, const P2 &b ) { return { a.x + b.x, a.y + b.y }; }
		inline P2 operator*( const P2 &a, double f ) { return { a.x * f, a.y * f }; }
		inline double Dot( const P2 &a, const P2 &b ) { return a.x * b.x + a.y * b.y; }
		inline double Cross( const P2 &a, const P2 &b ) { return a.x * b.y - a.y * b.x; }
		inline double Length( const P2 &a ) { return sqrt( Dot( a, a ) ); }

		inline Point64 ToInt( const P2 &p ) { return Point64( (int64_t)llround( p.x * Scale ), (int64_t)llround( p.y * Scale ) ); }
		inline P2 FromInt( const Point64 &p ) { return { p.x / Scale, p.y / Scale }; }

		struct PointHash
		{
			size_t operator()( const Point64 &p ) const { return std::hash<int64_t>()( p.x * 73856093 ^ p.y * 19349663 ); }
		};
		struct EdgeHash
		{
			size_t operator()( const std::pair<Point64, Point64> &e ) const { return PointHash()( e.first ) * 31 + PointHash()( e.second ); }
		};
		using EdgeSet = std::unordered_set<std::pair<Point64, Point64>, EdgeHash>;

		// A row's point across at the deck's height
		inline DVector RowPoint( const Road &road, const Row &row, double flAcross, double flUp = 0.0 )
		{
			return row.position + ( row.right * flAcross + row.up * road.flDeckY ) * row.flRadius + DVector( 0, 0, flUp );
		}
		inline P2 Flat( const DVector &v ) { return { v.x, v.y }; }

		inline double FullMin( const Road &road ) { return road.flDeckMin - road.sides[0].flWidth; }
		inline double FullMax( const Road &road ) { return road.flDeckMax + road.sides[1].flWidth; }

		// A road between two rows, its whole width
		struct Span
		{
			uint32_t nRoad;
			uint32_t nRow;
			// anticlockwise
			P2 corners[4];
			P2 mins, maxs;
		};

		// Square to the way it goes, and on past each end as far as the bend there takes its outer edge
		inline void MakeSpan( const Road &road, uint32_t nRoad, uint32_t nRow, Span &span )
		{
			const Row &a = road.rows[nRow], &b = road.rows[nRow + 1];
			span.nRoad = nRoad;
			span.nRow = nRow;
			const P2 pa = Flat( a.position ), pb = Flat( b.position );
			P2 along = pb - pa;
			const double flLength = Length( along );
			if ( flLength < 1e-9 )
			{
				for ( P2 &corner : span.corners )
					corner = pa;
				span.mins = span.maxs = pa;
				return;
			}
			along = along * ( 1.0 / flLength );
			P2 normal = { along.y, -along.x };
			if ( Dot( normal, Flat( a.right ) + Flat( b.right ) ) < 0.0 )
				normal = normal * -1.0;
			const double flWide = std::max( fabs( FullMin( road ) ), fabs( FullMax( road ) ) );
			auto past = [&]( uint32_t nFrom, uint32_t nTo, double flRadius ) {
				const P2 other = Flat( road.rows[nTo].position ) - Flat( road.rows[nFrom].position );
				const double flOther = Length( other );
				if ( flOther < 1e-9 )
					return 0.0;
				const double flCos = std::clamp( Dot( other, along ) / flOther, -1.0, 1.0 );
				// the tangent of half the turn
				return flWide * flRadius * std::min( sqrt( ( 1.0 - flCos ) / ( 1.0 + flCos + 1e-12 ) ), 2.0 );
			};
			const double flBefore = nRow > 0 ? past( nRow - 1, nRow, a.flRadius ) : 0.0;
			const double flAfter = nRow + 2 < road.rows.size() ? past( nRow + 1, nRow + 2, b.flRadius ) : 0.0;
			const P2 from = pa - along * flBefore, to = pb + along * flAfter;
			span.corners[0] = from + normal * ( FullMin( road ) * a.flRadius );
			span.corners[1] = to + normal * ( FullMin( road ) * b.flRadius );
			span.corners[2] = to + normal * ( FullMax( road ) * b.flRadius );
			span.corners[3] = from + normal * ( FullMax( road ) * a.flRadius );
			double flArea = 0.0;
			for ( int k = 0; k < 4; k++ )
				flArea += Cross( span.corners[k], span.corners[( k + 1 ) % 4] );
			if ( flArea < 0.0 )
				std::swap( span.corners[1], span.corners[3] );
			span.mins = span.maxs = span.corners[0];
			for ( int k = 1; k < 4; k++ )
			{
				span.mins.x = std::min( span.mins.x, span.corners[k].x ), span.mins.y = std::min( span.mins.y, span.corners[k].y );
				span.maxs.x = std::max( span.maxs.x, span.corners[k].x ), span.maxs.y = std::max( span.maxs.y, span.corners[k].y );
			}
		}

		// What of a polygon lies in a span grown by so much
		inline void Clip( std::vector<P2> &polygon, const Span &span, double flGrow )
		{
			std::vector<P2> next;
			for ( int k = 0; k < 4 && !polygon.empty(); k++ )
			{
				const P2 a = span.corners[k], b = span.corners[( k + 1 ) % 4];
				const P2 along = b - a;
				const double flLength = Length( along );
				if ( flLength < 1e-9 )
					continue;
				// inside is on the left
				auto side = [&]( const P2 &p ) { return Cross( along, p - a ) / flLength + flGrow; };
				next.clear();
				for ( size_t i = 0; i < polygon.size(); i++ )
				{
					const P2 &p = polygon[i], &q = polygon[( i + 1 ) % polygon.size()];
					const double dp = side( p ), dq = side( q );
					if ( dp >= 0.0 )
						next.push_back( p );
					if ( ( dp >= 0.0 ) != ( dq >= 0.0 ) )
						next.push_back( p + ( q - p ) * ( dp / ( dp - dq ) ) );
				}
				polygon.swap( next );
			}
		}

		// Where a point is on a span: how far along between its rows (0 to 1), and across
		inline void OnSpan( const Road &road, uint32_t nRow, const P2 &p, double &t, double &flAcross )
		{
			const Row &a = road.rows[nRow], &b = road.rows[nRow + 1];
			const P2 pa = Flat( a.position ), pb = Flat( b.position );
			const P2 along = pb - pa;
			const double flLength = Dot( along, along );
			t = flLength > 1e-12 ? Dot( p - pa, along ) / flLength : 0.0;
			const double tc = std::clamp( t, 0.0, 1.0 );
			const P2 at = pa + along * tc;
			P2 right = Flat( a.right * a.flRadius ) * ( 1.0 - tc ) + Flat( b.right * b.flRadius ) * tc;
			const double flRight = Dot( right, right );
			flAcross = flRight > 1e-12 ? Dot( p - at, right ) / flRight : 0.0;
		}

		// The deck's height over a point of a span
		inline double HeightOn( const Road &road, uint32_t nRow, double t, double flAcross )
		{
			const Row &a = road.rows[nRow], &b = road.rows[nRow + 1];
			const double tc = std::clamp( t, 0.0, 1.0 );
			const double za = a.position.z + ( a.right.z * flAcross + a.up.z * road.flDeckY ) * a.flRadius;
			const double zb = b.position.z + ( b.right.z * flAcross + b.up.z * road.flDeckY ) * b.flRadius;
			return za + ( zb - za ) * tc;
		}

		inline uint64_t Bits( double flValue )
		{
			uint64_t nBits;
			memcpy( &nBits, &flValue, sizeof( nBits ) );
			return nBits;
		}

		// Everything about a road that its joins are made from
		inline uint64_t Hash( const Road &road )
		{
			uint64_t nHash = 14695981039346656037ull;
			auto mix = [&]( uint64_t n ) { nHash = ( nHash ^ n ) * 1099511628211ull; };
			for ( double flValue : { road.flDeckMin, road.flDeckMax, road.flDeckY, road.flDepth, road.flCornerRadius, road.sides[0].flWidth, road.sides[0].flHeight,
					  road.sides[1].flWidth, road.sides[1].flHeight } )
				mix( Bits( flValue ) );
			for ( const Side &side : road.sides )
				mix( std::hash<std::string>()( side.material ) );
			mix( road.bUnderside );
			mix( std::hash<std::string>()( road.underside ) );
			for ( double flAcross : road.across )
				mix( Bits( flAcross ) );
			for ( const Row &row : road.rows )
			{
				for ( double flValue : { row.position.x, row.position.y, row.position.z, row.right.x, row.right.y, row.right.z, row.up.x, row.up.y, row.up.z,
						  row.flRadius, row.flDistance } )
					mix( Bits( flValue ) );
			}
			return nHash;
		}

		// A stretch of a road in a join
		struct Stretch
		{
			uint32_t nRoad;
			double flFrom, flTo;
			int nJoin = -1;
		};

		inline void Add( Paths64 &paths, const P2 &a, const P2 &b, const P2 &c, const P2 &d )
		{
			Path64 path = { ToInt( a ), ToInt( b ), ToInt( c ), ToInt( d ) };
			if ( !Clipper2Lib::IsPositive( path ) )
				std::reverse( path.begin(), path.end() );
			if ( fabs( Clipper2Lib::Area( path ) ) > 0.0 )
				paths.push_back( std::move( path ) );
		}

		// Paths as one, without the points along straight edges
		inline Paths64 Merge( const Paths64 &paths, const Paths64 *pMore = nullptr )
		{
			Clipper2Lib::Clipper64 clipper;
			clipper.PreserveCollinear( false );
			clipper.AddSubject( paths );
			if ( pMore )
				clipper.AddSubject( *pMore );
			Paths64 merged;
			clipper.Execute( Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, merged );
			return merged;
		}

		// Small holes filled in
		inline void FillHoles( Paths64 &paths, double flArea )
		{
			paths.erase( std::remove_if( paths.begin(), paths.end(),
							 [&]( const Path64 &path ) {
								 const double a = Clipper2Lib::Area( path );
								 return a < 0.0 && -a < flArea * Scale * Scale;
							 } ),
				paths.end() );
		}
		inline void DropSmall( Paths64 &paths, double flArea )
		{
			paths.erase( std::remove_if( paths.begin(), paths.end(), [&]( const Path64 &path ) { return fabs( Clipper2Lib::Area( path ) ) < flArea * Scale * Scale; } ),
				paths.end() );
		}

		// Gaps in them too narrow to be anything closed: between two side by side, and the needle where two part
		inline void CloseGaps( Paths64 &paths )
		{
			using namespace Clipper2Lib;
			const double flHalf = Gap * 0.5 * Scale, flOverlap = 0.05 * Scale;
			const Paths64 closed = InflatePaths( InflatePaths( paths, flHalf, JoinType::Miter, EndType::Polygon, 4.0 ), -flHalf, JoinType::Miter, EndType::Polygon, 4.0 );
			// only what that adds, not its edges along their own, which are a hair off them
			Paths64 added = Difference( closed, InflatePaths( paths, flOverlap, JoinType::Miter, EndType::Polygon, 4.0 ), FillRule::NonZero );
			DropSmall( added, 4.0 );
			if ( added.empty() )
				return;
			added = InflatePaths( added, flOverlap * 2.0, JoinType::Miter, EndType::Polygon, 4.0 );
			paths = Merge( paths, &added );
		}

		// Points in a grid, to go through those near an edge in the order they were given
		struct PointGrid
		{
			const std::vector<Point64> &points;
			std::unordered_map<Point64, std::vector<uint32_t>, PointHash> cells;
			mutable std::vector<uint32_t> found;

			static int64_t Cell( int64_t v ) { return (int64_t)floor( (double)v / ( 128.0 * Scale ) ); }

			explicit PointGrid( const std::vector<Point64> &points ) : points( points )
			{
				for ( uint32_t i = 0; i < points.size(); i++ )
					cells[Point64( Cell( points[i].x ), Cell( points[i].y ) )].push_back( i );
			}

			// every point in the box, and some past it
			template <class Fn>
			void In( int64_t x0, int64_t y0, int64_t x1, int64_t y1, Fn fn ) const
			{
				const int64_t cx0 = Cell( x0 ), cy0 = Cell( y0 ), cx1 = Cell( x1 ), cy1 = Cell( y1 );
				if ( (double)( cx1 - cx0 + 1 ) * (double)( cy1 - cy0 + 1 ) > (double)points.size() )
				{
					for ( const Point64 &p : points )
						fn( p );
					return;
				}
				found.clear();
				for ( int64_t y = cy0; y <= cy1; y++ )
				{
					for ( int64_t x = cx0; x <= cx1; x++ )
					{
						const auto it = cells.find( Point64( x, y ) );
						if ( it != cells.end() )
							found.insert( found.end(), it->second.begin(), it->second.end() );
					}
				}
				std::sort( found.begin(), found.end() );
				for ( uint32_t i : found )
					fn( points[i] );
			}
		};

		// Points that lie on a path's edges become its vertices, so what shares the edge has the same ones
		inline void Conform( Paths64 &paths, const PointGrid &points )
		{
			std::vector<std::pair<double, Point64>> on;
			for ( Path64 &path : paths )
			{
				Path64 made;
				const size_t n = path.size();
				for ( size_t i = 0; i < n; i++ )
				{
					const Point64 a = path[i], b = path[( i + 1 ) % n];
					made.push_back( a );
					const double dx = (double)( b.x - a.x ), dy = (double)( b.y - a.y );
					const double flLength = dx * dx + dy * dy;
					if ( flLength < 1.0 )
						continue;
					const int64_t x0 = std::min( a.x, b.x ) - 32, x1 = std::max( a.x, b.x ) + 32, y0 = std::min( a.y, b.y ) - 32, y1 = std::max( a.y, b.y ) + 32;
					on.clear();
					points.In( x0, y0, x1, y1, [&]( const Point64 &p ) {
						if ( p.x < x0 || p.x > x1 || p.y < y0 || p.y > y1 || p == a || p == b )
							return;
						const double px = (double)( p.x - a.x ), py = (double)( p.y - a.y );
						const double t = ( px * dx + py * dy ) / flLength;
						if ( t <= 0.0 || t >= 1.0 )
							return;
						const double flOff = ( px * dy - py * dx ) / sqrt( flLength );
						if ( fabs( flOff ) <= 0.1 * Scale )
							on.push_back( { t, p } );
					} );
					std::sort( on.begin(), on.end(), []( const auto &u, const auto &v ) { return u.first < v.first; } );
					for ( const auto &[t, p] : on )
					{
						if ( made.back() != p )
							made.push_back( p );
					}
				}
				path.swap( made );
			}
		}

		// Points under half a unit apart are one point: each gets the first given that it's beside
		struct Welder
		{
			std::unordered_map<Point64, Point64, PointHash> cells;
			std::unordered_map<Point64, Point64, PointHash> known;

			Point64 Weld( const Point64 &p )
			{
				auto it = known.find( p );
				if ( it != known.end() )
					return it->second;
				const int64_t Cell = (int64_t)( 0.5 * Scale );
				const Point64 cell( (int64_t)floor( (double)p.x / Cell ), (int64_t)floor( (double)p.y / Cell ) );
				Point64 found = p;
				bool bFound = false;
				for ( int64_t y = cell.y - 1; y <= cell.y + 1 && !bFound; y++ )
				{
					for ( int64_t x = cell.x - 1; x <= cell.x + 1 && !bFound; x++ )
					{
						auto at = cells.find( Point64( x, y ) );
						if ( at == cells.end() )
							continue;
						const int64_t dx = at->second.x - p.x, dy = at->second.y - p.y;
						if ( dx * dx + dy * dy <= Cell * Cell )
							found = at->second, bFound = true;
					}
				}
				if ( !bFound )
					cells[cell] = p;
				known[p] = found;
				return found;
			}

			// a path's points welded, and what that leaves of it: no point twice running, no going out and straight back
			void Weld( Paths64 &paths )
			{
				Paths64 kept;
				for ( const Path64 &path : paths )
				{
					Path64 made;
					for ( const Point64 &p : path )
					{
						const Point64 q = Weld( p );
						if ( !made.empty() && made.back() == q )
							continue;
						if ( made.size() >= 2 && made[made.size() - 2] == q )
						{
							made.pop_back();
							continue;
						}
						made.push_back( q );
					}
					for ( bool bMore = true; bMore && made.size() >= 3; )
					{
						bMore = false;
						if ( made.front() == made.back() )
							made.pop_back(), bMore = true;
						else if ( made[1] == made.back() )
							made.erase( made.begin() ), made.pop_back(), bMore = true;
						else if ( made.front() == made[made.size() - 2] )
							made.pop_back(), made.pop_back(), bMore = true;
					}
					if ( made.size() >= 3 )
						kept.push_back( std::move( made ) );
				}
				paths.swap( kept );
			}
		};

		inline void Collect( const Paths64 &paths, std::vector<Point64> &points, std::unordered_set<Point64, PointHash> &seen )
		{
			for ( const Path64 &path : paths )
			{
				for ( const Point64 &p : path )
				{
					if ( seen.insert( p ).second )
						points.push_back( p );
				}
			}
		}

		inline void Edges( const Paths64 &paths, EdgeSet &edges )
		{
			for ( const Path64 &path : paths )
			{
				for ( size_t i = 0; i < path.size(); i++ )
					edges.insert( { path[i], path[( i + 1 ) % path.size()] } );
			}
		}

		inline Path64 Disk( const Point64 &middle, double flRadius )
		{
			Path64 path;
			const int nSteps = 32;
			for ( int k = 0; k < nSteps; k++ )
			{
				const double a = 2.0 * Pi * k / nSteps;
				path.push_back( Point64( middle.x + (int64_t)llround( cos( a ) * flRadius * Scale ), middle.y + (int64_t)llround( sin( a ) * flRadius * Scale ) ) );
			}
			return path;
		}
	}


	inline void RoadsOf( const CurveData &data, const curvegeometry::Settings &settings, const CurveData *pBevel, uint32_t nCurve, std::vector<Road> &roads )
	{
		using namespace curvegeometry;
		if ( !settings.bJunctions || !MakesGeometry( settings ) )
			return;
		const std::vector<Section> sections = curvegeometry::detail::MakeSections( settings, pBevel );
		Road shape;
		double flLow, flHigh, flDeck;
		if ( !DeckExtent( settings, pBevel, flLow, flHigh, flDeck ) )
			return;
		double flBottom = DBL_MAX;
		for ( const Section &section : sections )
		{
			for ( const ProfilePoint &q : section.points )
			{
				flBottom = std::min( flBottom, q.y );
				if ( section.material.empty() && q.y >= flDeck - 1e-6 )
					shape.across.push_back( q.x + settings.flOffset );
			}
		}
		shape.nCurve = nCurve;
		shape.flDeckMin = flLow, shape.flDeckMax = flHigh, shape.flDeckY = flDeck;
		shape.flDepth = flDeck - flBottom;
		shape.flCornerRadius = settings.flCornerRadius;
		std::sort( shape.across.begin(), shape.across.end() );
		shape.across.erase( std::unique( shape.across.begin(), shape.across.end() ), shape.across.end() );
		// the other sections wholly to one side of it
		for ( const Section &section : sections )
		{
			if ( section.material.empty() || section.points.empty() )
				continue;
			double flMin = DBL_MAX, flMax = -DBL_MAX, flTop = -DBL_MAX;
			for ( const ProfilePoint &q : section.points )
				flMin = std::min( flMin, q.x + settings.flOffset ), flMax = std::max( flMax, q.x + settings.flOffset ), flTop = std::max( flTop, q.y );
			const int nSide = flMax <= flLow + 1e-6 ? 0 : flMin >= flHigh - 1e-6 ? 1 : -1;
			if ( nSide < 0 )
			{
				if ( flTop < flDeck )
					shape.bUnderside = true, shape.underside = section.material;
				continue;
			}
			Side &side = shape.sides[nSide];
			const double flWidth = nSide == 0 ? flLow - flMin : flMax - flHigh;
			if ( flWidth > side.flWidth )
				side.material = section.material;
			side.flWidth = std::max( side.flWidth, flWidth );
			side.flHeight = std::max( side.flHeight, flTop - flDeck );
		}
		for ( uint32_t s = 0; s < data.splines.size(); s++ )
		{
			const Spline &spline = data.splines[s];
			if ( curveops::IsCyclic( spline ) )
			{
				continue;
			}
			const auto samples = curveops::Evaluate( data, s );
			if ( samples.size() < 2 )
				continue;
			Road road = shape;
			road.nSpline = s;
			curvegeometry::detail::MakeFrames( road.rows, samples, settings, false );
			roads.push_back( std::move( road ) );
		}
	}


	inline void Make( const std::vector<Road> &roads, std::vector<RoadJoins> &joins, curvegeometry::JoinCache *pCache )
	{
		using namespace detail;
		using namespace Clipper2Lib;
		joins.clear();
		joins.resize( roads.size() );

		// each road's spans, in a grid
		std::vector<Span> spans;
		std::vector<uint32_t> firstSpan( roads.size() + 1, 0 );
		for ( uint32_t i = 0; i < roads.size(); i++ )
		{
			firstSpan[i] = (uint32_t)spans.size();
			for ( uint32_t r = 0; r + 1 < roads[i].rows.size(); r++ )
			{
				Span span;
				MakeSpan( roads[i], i, r, span );
				// one that's no size or isn't anywhere makes nothing
				const double flAcross = span.maxs.x - span.mins.x, flAlong = span.maxs.y - span.mins.y;
				if ( !( flAcross >= 0.0 && flAcross < 1e6 && flAlong >= 0.0 && flAlong < 1e6 ) || !( fabs( span.mins.x ) < 1e9 && fabs( span.mins.y ) < 1e9 ) )
					continue;
				spans.push_back( span );
			}
		}
		firstSpan[roads.size()] = (uint32_t)spans.size();
		const double Cell = 2048.0;
		std::unordered_map<uint64_t, std::vector<uint32_t>> grid;
		auto key = []( int x, int y ) { return ( (uint64_t)(uint32_t)x << 32 ) | (uint32_t)y; };
		for ( uint32_t n = 0; n < spans.size(); n++ )
		{
			const Span &span = spans[n];
			for ( int y = (int)floor( span.mins.y / Cell ); y <= (int)floor( span.maxs.y / Cell ); y++ )
			{
				for ( int x = (int)floor( span.mins.x / Cell ); x <= (int)floor( span.maxs.x / Cell ); x++ )
					grid[key( x, y )].push_back( n );
			}
		}

		// where spans of two roads overlap, both are in a join from before it to past it
		struct Overlap
		{
			uint32_t nRoad[2];
			double flFrom[2], flTo[2];
			// too far apart in height there
			bool bOver;
		};
		std::vector<Overlap> overlaps;
		const double Touch = Gap;
		std::vector<P2> polygon;
		for ( uint32_t n = 0; n < spans.size(); n++ )
		{
			const Span &a = spans[n];
			std::vector<uint32_t> near;
			for ( int y = (int)floor( ( a.mins.y - Touch ) / Cell ); y <= (int)floor( ( a.maxs.y + Touch ) / Cell ); y++ )
			{
				for ( int x = (int)floor( ( a.mins.x - Touch ) / Cell ); x <= (int)floor( ( a.maxs.x + Touch ) / Cell ); x++ )
				{
					auto it = grid.find( key( x, y ) );
					if ( it == grid.end() )
						continue;
					for ( uint32_t m : it->second )
					{
						if ( m <= n )
							continue;
						// a road meets itself where it comes back round, not where it bends
						if ( spans[m].nRoad == a.nRoad )
						{
							const Road &road = roads[a.nRoad];
							const double flApart = road.rows[spans[m].nRow].flDistance - road.rows[a.nRow + 1].flDistance;
							if ( flApart < 3.0 * ( FullMax( road ) - FullMin( road ) ) * road.rows[a.nRow].flRadius )
								continue;
						}
						near.push_back( m );
					}
				}
			}
			std::sort( near.begin(), near.end() );
			near.erase( std::unique( near.begin(), near.end() ), near.end() );
			for ( uint32_t m : near )
			{
				const Span &b = spans[m];
				if ( b.mins.x > a.maxs.x + Touch || b.maxs.x < a.mins.x - Touch || b.mins.y > a.maxs.y + Touch || b.maxs.y < a.mins.y - Touch )
					continue;
				polygon.assign( b.corners, b.corners + 4 );
				Clip( polygon, a, Touch );
				if ( polygon.size() < 3 )
					continue;
				const Road &roadA = roads[a.nRoad], &roadB = roads[b.nRoad];
				// one passing over the other
				P2 middle = { 0, 0 };
				for ( const P2 &p : polygon )
					middle = middle + p;
				middle = middle * ( 1.0 / polygon.size() );
				double ta, tb, xa, xb;
				OnSpan( roadA, a.nRow, middle, ta, xa );
				OnSpan( roadB, b.nRow, middle, tb, xb );
				const bool bOver = fabs( HeightOn( roadA, a.nRow, ta, xa ) - HeightOn( roadB, b.nRow, tb, xb ) ) > PassOver;
				// far enough past it for the corner between them
				const P2 da = Flat( roadA.rows[a.nRow + 1].position - roadA.rows[a.nRow].position ), db = Flat( roadB.rows[b.nRow + 1].position - roadB.rows[b.nRow].position );
				const double flLengths = Length( da ) * Length( db );
				const double flAngle = flLengths > 1e-9 ? asin( std::min( 1.0, fabs( Cross( da, db ) ) / flLengths ) ) : 0.0;
				const double flRadius = std::min( roadA.flCornerRadius, roadB.flCornerRadius );
				const double flPast = 16.0 + ( flAngle < Parallel ? 4.0 * flRadius : std::min( flRadius / tan( flAngle * 0.5 ), 4.0 * flRadius ) );
				Overlap overlap;
				overlap.bOver = bOver;
				const Span *both[2] = { &a, &b };
				for ( int k = 0; k < 2; k++ )
				{
					const Road &road = roads[both[k]->nRoad];
					const uint32_t r = both[k]->nRow;
					double flLow = DBL_MAX, flHigh = -DBL_MAX;
					for ( const P2 &p : polygon )
					{
						double t, x;
						OnSpan( road, r, p, t, x );
						t = std::clamp( t, 0.0, 1.0 );
						const double d = road.rows[r].flDistance + ( road.rows[r + 1].flDistance - road.rows[r].flDistance ) * t;
						flLow = std::min( flLow, d ), flHigh = std::max( flHigh, d );
					}
					overlap.nRoad[k] = both[k]->nRoad;
					overlap.flFrom[k] = flLow - flPast;
					overlap.flTo[k] = flHigh + flPast;
				}
				overlaps.push_back( overlap );
			}
		}
		// one passes over the other only where they're apart in height all the way. Two that part on a slope are far
		// apart in height soon after, still side by side: they stay joined from where they were level, on along both
		// and along the roads that carry on from their ends
		{
			const double flCell = 4.0;
			auto cell = []( double x, double y ) { return ( (uint64_t)(uint32_t)(int32_t)floor( x ) << 32 ) | (uint32_t)(int32_t)floor( y ); };
			auto endOf = [&]( uint32_t nRoad, int nEnd ) { return Flat( nEnd ? roads[nRoad].rows.back().position : roads[nRoad].rows.front().position ); };
			std::unordered_map<uint64_t, std::vector<uint32_t>> roadEnds;
			for ( uint32_t i = 0; i < roads.size(); i++ )
			{
				for ( int nEnd = 0; nEnd < 2; nEnd++ )
				{
					const P2 at = endOf( i, nEnd );
					roadEnds[cell( at.x / flCell, at.y / flCell )].push_back( i );
				}
			}
			// each road's own and those that end where it ends
			auto roadsOn = [&]( uint32_t nRoad, std::vector<uint32_t> &list ) {
				list.assign( 1, nRoad );
				for ( int nEnd = 0; nEnd < 2; nEnd++ )
				{
					const P2 at = endOf( nRoad, nEnd );
					for ( int y = -1; y <= 1; y++ )
					{
						for ( int x = -1; x <= 1; x++ )
						{
							auto it = roadEnds.find( cell( at.x / flCell + x, at.y / flCell + y ) );
							if ( it != roadEnds.end() )
								list.insert( list.end(), it->second.begin(), it->second.end() );
						}
					}
				}
				std::sort( list.begin(), list.end() );
				list.erase( std::unique( list.begin(), list.end() ), list.end() );
			};
			auto reaches = [&]( const Overlap &o, int k, int nEnd ) {
				const Road &road = roads[o.nRoad[k]];
				return nEnd ? o.flTo[k] >= road.rows.back().flDistance - 1.0 : o.flFrom[k] <= road.rows.front().flDistance + 1.0;
			};
			// one's range on a road goes on into the other's: on the same road, or from an end of it to the next road's
			auto goesOn = [&]( const Overlap &p, int kp, const Overlap &q, int kq ) {
				if ( p.nRoad[kp] == q.nRoad[kq] )
					return q.flFrom[kq] <= p.flTo[kp] && q.flTo[kq] >= p.flFrom[kp];
				for ( int ep = 0; ep < 2; ep++ )
				{
					for ( int eq = 0; eq < 2; eq++ )
					{
						if ( reaches( p, kp, ep ) && reaches( q, kq, eq ) && Length( endOf( p.nRoad[kp], ep ) - endOf( q.nRoad[kq], eq ) ) < 1.0 )
							return true;
					}
				}
				return false;
			};
			std::vector<std::vector<uint32_t>> over( roads.size() );
			std::vector<char> level( overlaps.size() );
			std::vector<uint32_t> reached;
			for ( uint32_t n = 0; n < overlaps.size(); n++ )
			{
				level[n] = !overlaps[n].bOver;
				if ( level[n] )
				{
					reached.push_back( n );
					continue;
				}
				over[overlaps[n].nRoad[0]].push_back( n );
				if ( overlaps[n].nRoad[1] != overlaps[n].nRoad[0] )
					over[overlaps[n].nRoad[1]].push_back( n );
			}
			std::vector<uint32_t> list;
			while ( !reached.empty() )
			{
				const Overlap from = overlaps[reached.back()];
				reached.pop_back();
				for ( int k = 0; k < 2; k++ )
				{
					roadsOn( from.nRoad[k], list );
					for ( uint32_t nRoad : list )
					{
						for ( uint32_t n : over[nRoad] )
						{
							const Overlap &to = overlaps[n];
							// not onto a bridge: it's over what's beside it, with its own underside
							if ( roads[to.nRoad[0]].bUnderside || roads[to.nRoad[1]].bUnderside )
								continue;
							if ( level[n] || !( ( goesOn( from, 0, to, 0 ) && goesOn( from, 1, to, 1 ) ) || ( goesOn( from, 0, to, 1 ) && goesOn( from, 1, to, 0 ) ) ) )
								continue;
							level[n] = 1;
							reached.push_back( n );
						}
					}
				}
			}
			std::vector<Overlap> kept;
			for ( uint32_t n = 0; n < overlaps.size(); n++ )
			{
				if ( level[n] )
					kept.push_back( overlaps[n] );
			}
			overlaps.swap( kept );
		}

		// each road's stretches: the overlaps' ranges merged, with no short piece left between two or at an end
		const double Short = 128.0;
		std::vector<std::vector<std::pair<double, double>>> ranges( roads.size() );
		for ( const Overlap &overlap : overlaps )
		{
			for ( int k = 0; k < 2; k++ )
				ranges[overlap.nRoad[k]].push_back( { overlap.flFrom[k], overlap.flTo[k] } );
		}
		// a sharp bend too, or one so tight the road's inside edge folds over: swept, it's pinched
		for ( uint32_t i = 0; i < roads.size(); i++ )
		{
			const Road &road = roads[i];
			const double flWide = std::max( fabs( FullMin( road ) ), fabs( FullMax( road ) ) );
			for ( size_t r = 1; r + 1 < road.rows.size(); r++ )
			{
				const P2 in = Flat( road.rows[r].position - road.rows[r - 1].position ), out = Flat( road.rows[r + 1].position - road.rows[r].position );
				const double flIn = Length( in ), flOut = Length( out );
				if ( flIn < 1e-9 || flOut < 1e-9 )
					continue;
				const double flCos = std::clamp( Dot( in, out ) / ( flIn * flOut ), -1.0, 1.0 );
				const double flReach = flWide * road.rows[r].flRadius * std::min( sqrt( ( 1.0 - flCos ) / ( 1.0 + flCos + 1e-12 ) ), 2.0 );
				if ( flCos > 0.7071 && flReach < std::min( flIn, flOut ) )
					continue;
				ranges[i].push_back( { road.rows[r].flDistance - flReach - 16.0, road.rows[r].flDistance + flReach + 16.0 } );
			}
		}
		std::vector<Stretch> stretches;
		std::vector<uint32_t> firstStretch( roads.size() + 1, 0 );
		for ( uint32_t i = 0; i < roads.size(); i++ )
		{
			firstStretch[i] = (uint32_t)stretches.size();
			std::vector<std::pair<double, double>> &list = ranges[i];
			if ( list.empty() )
				continue;
			std::sort( list.begin(), list.end() );
			const double flStart = roads[i].rows.front().flDistance, flEnd = roads[i].rows.back().flDistance;
			// no piece under three widths either: a hairpin's bend goes in with its legs
			const double flGap = std::max( Short, 3.0 * ( FullMax( roads[i] ) - FullMin( roads[i] ) ) * roads[i].rows[0].flRadius );
			Stretch stretch = { i, list[0].first, list[0].second };
			auto finish = [&]() {
				if ( stretch.flFrom < flStart + Short )
					stretch.flFrom = flStart;
				if ( stretch.flTo > flEnd - Short )
					stretch.flTo = flEnd;
				stretches.push_back( stretch );
			};
			for ( size_t k = 1; k < list.size(); k++ )
			{
				if ( list[k].first <= stretch.flTo + flGap )
					stretch.flTo = std::max( stretch.flTo, list[k].second );
				else
				{
					finish();
					stretch = { i, list[k].first, list[k].second };
				}
			}
			finish();
		}
		firstStretch[roads.size()] = (uint32_t)stretches.size();

		// stretches that overlap are one join
		std::vector<uint32_t> parent( stretches.size() );
		for ( uint32_t n = 0; n < parent.size(); n++ )
			parent[n] = n;
		auto root = [&]( uint32_t n ) {
			while ( parent[n] != n )
				n = parent[n] = parent[parent[n]];
			return n;
		};
		auto stretchAt = [&]( uint32_t nRoad, double flFrom, double flTo ) {
			const double flMiddle = ( flFrom + flTo ) * 0.5;
			uint32_t nBest = firstStretch[nRoad];
			for ( uint32_t n = firstStretch[nRoad]; n < firstStretch[nRoad + 1]; n++ )
			{
				if ( stretches[n].flFrom <= flMiddle )
					nBest = n;
			}
			return nBest;
		};
		for ( const Overlap &overlap : overlaps )
		{
			const uint32_t a = root( stretchAt( overlap.nRoad[0], overlap.flFrom[0], overlap.flTo[0] ) );
			const uint32_t b = root( stretchAt( overlap.nRoad[1], overlap.flFrom[1], overlap.flTo[1] ) );
			if ( a != b )
				parent[std::max( a, b )] = std::min( a, b );
		}
		std::vector<std::vector<uint32_t>> members( stretches.size() );
		for ( uint32_t n = 0; n < stretches.size(); n++ )
			members[root( n )].push_back( n );
		for ( const Stretch &stretch : stretches )
			joins[stretch.nRoad].cuts.push_back( { stretch.flFrom, stretch.flTo } );

		std::vector<uint64_t> roadHashes;
		std::unordered_map<uint64_t, std::pair<uint32_t, std::vector<JoinSurface>>> kept;
		for ( const std::vector<uint32_t> &join : members )
		{
			if ( join.empty() )
				continue;

			// as it was made before from the same roads
			uint64_t nSignature = 14695981039346656037ull;
			if ( pCache )
			{
				if ( roadHashes.empty() )
				{
					roadHashes.resize( roads.size() );
					for ( size_t i = 0; i < roads.size(); i++ )
						roadHashes[i] = Hash( roads[i] );
				}
				for ( uint32_t n : join )
				{
					const Stretch &stretch = stretches[n];
					for ( uint64_t nPart : { roadHashes[stretch.nRoad], Bits( stretch.flFrom ), Bits( stretch.flTo ) } )
						nSignature = ( nSignature ^ nPart ) * 1099511628211ull;
				}
				auto it = pCache->joins.find( nSignature );
				if ( it != pCache->joins.end() )
				{
					RoadJoins &owner = joins[stretches[join[it->second.first]].nRoad];
					for ( JoinSurface surface : it->second.second )
					{
						surface.nSpline = roads[stretches[join[it->second.first]].nRoad].nSpline;
						owner.surfaces.push_back( std::move( surface ) );
					}
					kept.insert( *it );
					continue;
				}
			}

			// the stretches' decks and sides, a span at a time
			Paths64 decks;
			std::map<std::string, Paths64> sideStrips;
			std::map<std::string, std::pair<double, double>> sideSizes;
			std::vector<std::pair<Point64, Point64>> cutLines;
			std::vector<Point64> welds;
			std::vector<std::pair<Point64, DVector>> leaning;
			std::vector<DVector> ends;
			std::unordered_map<Point64, P2, PointHash> exact;
			std::unordered_set<Point64, PointHash> deckPoints;
			struct Part
			{
				const Road *pRoad;
				std::vector<Row> rows;
			};
			std::vector<Part> parts;
			double flRadius = DBL_MAX, flDepth = 0.0;
			uint32_t nOwner = stretches[join[0]].nRoad;
			for ( uint32_t n : join )
			{
				const Stretch &stretch = stretches[n];
				const Road &road = roads[stretch.nRoad];
				flRadius = std::min( flRadius, road.flCornerRadius );
				const Road &owner = roads[nOwner];
				const double flWide = ( road.flDeckMax - road.flDeckMin ) * road.rows[0].flRadius, flOwnerWide = ( owner.flDeckMax - owner.flDeckMin ) * owner.rows[0].flRadius;
				if ( flWide > flOwnerWide + 1e-6 )
					nOwner = stretch.nRoad;
				Part part;
				part.pRoad = &road;
				part.rows.push_back( curvegeometry::detail::RowAt( road.rows, stretch.flFrom ) );
				for ( const Row &row : road.rows )
				{
					if ( row.flDistance > stretch.flFrom + 1e-6 && row.flDistance < stretch.flTo - 1e-6 )
						part.rows.push_back( row );
				}
				part.rows.push_back( curvegeometry::detail::RowAt( road.rows, stretch.flTo ) );
				for ( const Row &row : part.rows )
					flDepth = std::max( flDepth, road.flDepth * row.flRadius );
				auto point = [&]( const Row &row, double flAcross ) {
					const P2 p = Flat( RowPoint( road, row, flAcross ) );
					exact[ToInt( p )] = p;
					return p;
				};
				// each span's ends square to it, but for the stretch's own ends, which are as the road's rows are there
				const size_t nSpans = part.rows.size() - 1;
				std::vector<P2> normals( nSpans );
				for ( size_t r = 0; r < nSpans; r++ )
				{
					const Row &a = part.rows[r], &b = part.rows[r + 1];
					const P2 along = Flat( b.position ) - Flat( a.position );
					const double flLength = Length( along );
					P2 normal = flLength > 1e-9 ? P2{ along.y / flLength, -along.x / flLength } : Flat( a.right );
					if ( Dot( normal, Flat( a.right ) + Flat( b.right ) ) < 0.0 )
						normal = normal * -1.0;
					normals[r] = normal;
				}
				auto square = [&]( const Row &row, const P2 &normal, double flAcross ) { return Flat( row.position ) + normal * ( flAcross * row.flRadius ); };
				auto band = [&]( Paths64 &paths, size_t r, double flFrom, double flTo ) {
					const Row &a = part.rows[r], &b = part.rows[r + 1];
					const P2 a0 = r == 0 ? point( a, flFrom ) : square( a, normals[r], flFrom ), a1 = r == 0 ? point( a, flTo ) : square( a, normals[r], flTo );
					const P2 b0 = r + 1 == nSpans ? point( b, flFrom ) : square( b, normals[r], flFrom ), b1 = r + 1 == nSpans ? point( b, flTo ) : square( b, normals[r], flTo );
					const size_t nBefore = paths.size();
					Add( paths, a0, b0, b1, a1 );
					if ( &paths == &decks && paths.size() > nBefore )
						deckPoints.insert( paths.back().begin(), paths.back().end() );
					// round the bend to the next span
					if ( r + 1 == nSpans )
						return;
					P2 middle = normals[r] + normals[r + 1];
					const double flMiddle = Length( middle );
					if ( flMiddle < 1e-6 )
						return;
					// its cosine of half the turn
					const double flHalf = flMiddle * 0.5;
					middle = middle * ( 1.0 / ( flMiddle * std::max( flHalf, 0.5 ) ) );
					const P2 c0 = square( b, normals[r + 1], flFrom ), c1 = square( b, normals[r + 1], flTo );
					const P2 m0 = square( b, middle, flFrom ), m1 = square( b, middle, flTo );
					const size_t nFirst = paths.size();
					Add( paths, b0, b1, m1, m0 );
					Add( paths, m0, m1, c1, c0 );
					if ( &paths == &decks )
					{
						for ( size_t k = nFirst; k < paths.size(); k++ )
						{
							for ( const Point64 &q : paths[k] )
							{
								for ( int64_t y = -2; y <= 2; y++ )
								{
									for ( int64_t x = -2; x <= 2; x++ )
										deckPoints.insert( Point64( q.x + x, q.y + y ) );
								}
							}
						}
					}
				};
				for ( size_t r = 0; r < nSpans; r++ )
				{
					const Row &a = part.rows[r], &b = part.rows[r + 1];
					// the deck a side of the middle at a time, so each bend's wedge is one way round
					const double flSplit = std::clamp( 0.0, road.flDeckMin, road.flDeckMax );
					if ( flSplit > road.flDeckMin )
						band( decks, r, road.flDeckMin, flSplit );
					if ( road.flDeckMax > flSplit )
						band( decks, r, flSplit, road.flDeckMax );
					for ( int k = 0; k < 2; k++ )
					{
						const Side &side = road.sides[k];
						if ( side.flWidth <= 0.0 )
							continue;
						const double flEdge = k == 0 ? road.flDeckMin : road.flDeckMax, flOuter = k == 0 ? FullMin( road ) : FullMax( road );
						band( sideStrips[side.material], r, flEdge, flOuter );
						std::pair<double, double> &size = sideSizes[side.material];
						size.first = std::max( size.first, side.flWidth * std::max( a.flRadius, b.flRadius ) );
						size.second = std::max( size.second, side.flHeight * a.flRadius );
					}
				}
				// its ends that the road carries on from
				for ( int nEnd = 0; nEnd < 2; nEnd++ )
				{
					const Row &row = nEnd ? part.rows.back() : part.rows.front();
					const bool bRoadsEnd = nEnd ? stretch.flTo >= road.rows.back().flDistance - 1e-6 : stretch.flFrom <= road.rows.front().flDistance + 1e-6;
					if ( bRoadsEnd )
						continue;
					cutLines.push_back( { ToInt( point( row, FullMin( road ) ) ), ToInt( point( row, FullMax( road ) ) ) } );
					for ( double flAcross : road.across )
						welds.push_back( ToInt( point( row, flAcross ) ) );
					// what's over and under the deck there leans as the road's rows do
					for ( double flAcross : { FullMin( road ), road.flDeckMin, road.flDeckMax, FullMax( road ) } )
						leaning.push_back( { ToInt( point( row, flAcross ) ), row.up } );
					for ( double flAcross : road.across )
						ends.push_back( RowPoint( road, row, flAcross ) );
					for ( double flAcross : { FullMin( road ), FullMax( road ) } )
						ends.push_back( RowPoint( road, row, flAcross ) );
				}
				parts.push_back( std::move( part ) );
			}

			// the decks as one, the corners where two meet rounded
			Paths64 deck = Merge( decks );
			Paths64 disks;
			for ( const Path64 &path : deck )
			{
				const size_t n = path.size();
				for ( size_t i = 0; i < n; i++ )
				{
					const Point64 &p = path[i];
					if ( deckPoints.count( p ) )
						continue;
					const P2 in = FromInt( p ) - FromInt( path[( i + n - 1 ) % n] ), out = FromInt( path[( i + 1 ) % n] ) - FromInt( p );
					const double flLengths = Length( in ) * Length( out );
					if ( flLengths < 1e-9 || Cross( in, out ) >= 0.0 )
						continue;
					const double flTurn = acos( std::clamp( Dot( in, out ) / flLengths, -1.0, 1.0 ) );
					if ( flTurn < Parallel )
						continue;
					// as far as four radii: the sliver between two that part at a narrow angle is filled that far
					const double flReach = flTurn > Pi - Parallel ? 4.0 * flRadius : std::min( flRadius * tan( flTurn * 0.5 ), 4.0 * flRadius );
					disks.push_back( Disk( p, flReach + 1.0 ) );
				}
			}
			if ( !disks.empty() && flRadius > 1.0 )
			{
				const double flArc = ArcTolerance * Scale;
				const Paths64 closed = InflatePaths( InflatePaths( deck, flRadius * Scale, JoinType::Miter, EndType::Polygon, 4.0 ), -flRadius * Scale,
					JoinType::Round, EndType::Polygon, 2.0, flArc );
				const Paths64 fillets = Intersect( closed, Union( disks, FillRule::NonZero ), FillRule::NonZero );
				deck = Merge( deck, &fillets );
			}
			CloseGaps( deck );
			// without the slivers the rounding leaves along the edges
			deck = Merge( SimplifyPaths( deck, 0.1 * Scale ) );
			FillHoles( deck, 8192.0 );
			DropSmall( deck, 4.0 );

			// what's beside the decks, a material at a time, as wide round the corners as along the roads
			struct SideArea
			{
				std::string material;
				double flHeight;
				Paths64 paths;
			};
			std::vector<SideArea> sides;
			Paths64 taken = deck;
			for ( auto &[material, strips] : sideStrips )
			{
				const std::pair<double, double> &size = sideSizes[material];
				const Paths64 reach = InflatePaths( deck, ( size.first * 1.05 + 2.0 ) * Scale, JoinType::Round, EndType::Polygon, 2.0, ArcTolerance * Scale );
				SideArea area;
				area.material = material;
				area.flHeight = size.second;
				area.paths = Intersect( Union( strips, FillRule::NonZero ), reach, FillRule::NonZero );
				CloseGaps( area.paths );
				area.paths = Difference( area.paths, taken, FillRule::NonZero );
				DropSmall( area.paths, 4.0 );
				if ( area.paths.empty() )
					continue;
				taken = Union( taken, area.paths, FillRule::NonZero );
				sides.push_back( std::move( area ) );
			}

			// everything shares its vertices along shared edges and with the roads' ends
			Welder welder;
			std::unordered_map<Point64, DVector, PointHash> leans;
			for ( const auto &[q, up] : leaning )
				leans[welder.Weld( q )] = up;
			auto over = [&]( const Point64 &q, double flOver ) {
				auto it = leans.find( q );
				return it != leans.end() ? it->second * flOver : DVector( 0, 0, flOver );
			};
			for ( Point64 &p : welds )
				p = welder.Weld( p );
			for ( auto &[c, d] : cutLines )
				c = welder.Weld( c ), d = welder.Weld( d );
			welder.Weld( deck );
			for ( SideArea &area : sides )
				welder.Weld( area.paths );
			std::vector<Point64> points = welds;
			std::unordered_set<Point64, PointHash> seen( welds.begin(), welds.end() );
			Collect( deck, points, seen );
			for ( const SideArea &area : sides )
				Collect( area.paths, points, seen );
			const PointGrid pointGrid( points );
			Conform( deck, pointGrid );
			welder.Weld( deck );
			for ( SideArea &area : sides )
			{
				Conform( area.paths, pointGrid );
				welder.Weld( area.paths );
			}

			// the parts' rows in runs with the box each is in, to leave out those too far from a point to matter to it. A
			// join can go on through a whole town
			struct RowRun
			{
				uint32_t nFirst, nEnd;
				P2 mins, maxs;
				// how far its surface goes from its rows
				double flWide;
				// how far inside it a point can be at most, with room for rounding
				double Most( const P2 &p ) const
				{
					const P2 off = { std::max( { mins.x - p.x, 0.0, p.x - maxs.x } ), std::max( { mins.y - p.y, 0.0, p.y - maxs.y } ) };
					return flWide - Length( off ) + 1.0;
				}
			};
			std::vector<RowRun> runs, wholes;
			std::vector<uint32_t> firstRun;
			for ( const Part &part : parts )
			{
				const double flWide = std::max( fabs( FullMin( *part.pRoad ) ), fabs( FullMax( *part.pRoad ) ) );
				firstRun.push_back( (uint32_t)runs.size() );
				RowRun whole = { 0, 0, { DBL_MAX, DBL_MAX }, { -DBL_MAX, -DBL_MAX }, 0.0 };
				for ( uint32_t r = 0; r + 1 < part.rows.size(); r += 16 )
				{
					RowRun run = { r, std::min( r + 16, (uint32_t)part.rows.size() - 1 ), { DBL_MAX, DBL_MAX }, { -DBL_MAX, -DBL_MAX }, 0.0 };
					for ( uint32_t k = run.nFirst; k <= run.nEnd; k++ )
					{
						const Row &row = part.rows[k];
						run.mins = { std::min( run.mins.x, row.position.x ), std::min( run.mins.y, row.position.y ) };
						run.maxs = { std::max( run.maxs.x, row.position.x ), std::max( run.maxs.y, row.position.y ) };
						run.flWide = std::max( run.flWide, flWide * fabs( row.flRadius ) );
					}
					whole.mins = { std::min( whole.mins.x, run.mins.x ), std::min( whole.mins.y, run.mins.y ) };
					whole.maxs = { std::max( whole.maxs.x, run.maxs.x ), std::max( whole.maxs.y, run.maxs.y ) };
					whole.flWide = std::max( whole.flWide, run.flWide );
					runs.push_back( run );
				}
				wholes.push_back( whole );
			}
			firstRun.push_back( (uint32_t)runs.size() );

			// the height at a point: its roads' own, by how far inside each it is, or by how close outside them all
			auto heightOf = [&]( const P2 &p, bool bNear, bool &bInside ) {
				double flInside = 0.0, flInsideWeight = 0.0, flOutside = 0.0, flOutsideWeight = 0.0;
				for ( size_t n = 0; n < parts.size(); n++ )
				{
					// only those it can be inside of
					if ( bNear && wholes[n].Most( p ) < -2.0 )
						continue;
					const Part &part = parts[n];
					const Road &road = *part.pRoad;
					double flBestDepth = -DBL_MAX, flBestHeight = 0.0;
					auto look = [&]( const RowRun &run ) {
						for ( uint32_t r = run.nFirst; r < run.nEnd; r++ )
						{
							const Row &a = part.rows[r], &b = part.rows[r + 1];
							const P2 pa = Flat( a.position ), pb = Flat( b.position );
							const P2 along = pb - pa;
							const double flLength = Length( along );
							if ( flLength < 1e-9 )
								continue;
							const double t = Dot( p - pa, along ) / ( flLength * flLength ), tc = std::clamp( t, 0.0, 1.0 );
							P2 normal = { along.y / flLength, -along.x / flLength };
							if ( Dot( normal, Flat( a.right ) + Flat( b.right ) ) < 0.0 )
								normal = normal * -1.0;
							const double flScale = a.flRadius + ( b.flRadius - a.flRadius ) * tc;
							if ( flScale < 1e-9 )
								continue;
							// across, or past an end as far from it on that side
							const P2 from = p - ( pa + along * tc );
							const double flOff = Dot( from, normal );
							const double flAcross = ( t < 0.0 || t > 1.0 ? ( flOff < 0.0 ? -Length( from ) : Length( from ) ) : flOff ) / flScale;
							// inside is positive
							const double flIn = std::min( flAcross - FullMin( road ), FullMax( road ) - flAcross ) * flScale;
							if ( flIn <= flBestDepth )
								continue;
							flBestDepth = flIn;
							const double flOn = std::clamp( flAcross, FullMin( road ), FullMax( road ) );
							const double za = a.position.z + ( a.right.z * flOn + a.up.z * road.flDeckY ) * a.flRadius;
							const double zb = b.position.z + ( b.right.z * flOn + b.up.z * road.flDeckY ) * b.flRadius;
							flBestHeight = za + ( zb - za ) * tc;
						}
					};
					// the closest run first, for a depth the others have to reach, then those that can in their order
					const uint32_t nFirst = firstRun[n], nEnd = firstRun[n + 1];
					double flReach = -DBL_MAX;
					if ( nEnd - nFirst > 1 )
					{
						uint32_t nClosest = nFirst;
						double flMost = -DBL_MAX;
						for ( uint32_t k = nFirst; k < nEnd; k++ )
						{
							const double flRun = runs[k].Most( p );
							if ( flRun > flMost )
								flMost = flRun, nClosest = k;
						}
						look( runs[nClosest] );
						flReach = flBestDepth;
						flBestDepth = -DBL_MAX;
					}
					for ( uint32_t k = nFirst; k < nEnd; k++ )
					{
						if ( runs[k].Most( p ) >= flReach )
							look( runs[k] );
					}
					if ( flBestDepth == -DBL_MAX )
						continue;
					if ( flBestDepth >= -2.0 )
					{
						const double w = std::max( flBestDepth, 0.0 ) + 1e-3;
						flInside += flBestHeight * w, flInsideWeight += w;
					}
					else
					{
						const double w = 1.0 / ( flBestDepth * flBestDepth );
						flOutside += flBestHeight * w, flOutsideWeight += w;
					}
				}
				bInside = flInsideWeight > 0.0;
				return bInside ? flInside / flInsideWeight : flOutsideWeight > 0.0 ? flOutside / flOutsideWeight : 0.0;
			};
			auto height = [&]( const P2 &p ) {
				bool bInside = false;
				const double flHeight = heightOf( p, true, bInside );
				return bInside ? flHeight : heightOf( p, false, bInside );
			};
			std::unordered_map<Point64, DVector, PointHash> placed;
			for ( const DVector &end : ends )
				placed.emplace( welder.Weld( ToInt( Flat( end ) ) ), end );
			auto place = [&]( const Point64 &p ) -> const DVector & {
				auto it = placed.find( p );
				if ( it != placed.end() )
					return it->second;
				auto at = exact.find( p );
				const P2 q = at != exact.end() ? at->second : FromInt( p );
				return placed.emplace( p, DVector( q.x, q.y, height( q ) ) ).first->second;
			};

			RoadJoins &made = joins[nOwner];
			const size_t nMadeBefore = made.surfaces.size();
			// kept for the next time when it's all made
			struct Keep
			{
				std::function<void()> done;
				~Keep() { done(); }
			} keep{ [&]() {
				if ( !pCache )
					return;
				uint32_t nMember = 0;
				for ( uint32_t k = 0; k < join.size(); k++ )
				{
					if ( stretches[join[k]].nRoad == nOwner )
					{
						nMember = k;
						break;
					}
				}
				kept[nSignature] = { nMember, std::vector<JoinSurface>( made.surfaces.begin() + nMadeBefore, made.surfaces.end() ) };
			} };
			const uint32_t nSpline = roads[nOwner].nSpline;
			auto onCutLine = [&]( const Point64 &a, const Point64 &b ) {
				for ( const auto &[c, d] : cutLines )
				{
					const double dx = (double)( d.x - c.x ), dy = (double)( d.y - c.y );
					const double flLength = sqrt( dx * dx + dy * dy );
					if ( flLength < 1.0 )
						continue;
					bool bOn = true;
					for ( const Point64 *p : { &a, &b } )
					{
						const double px = (double)( p->x - c.x ), py = (double)( p->y - c.y );
						const double t = ( px * dx + py * dy ) / flLength;
						if ( fabs( px * dy - py * dx ) / flLength > 2.5 || t < -2.5 || t > flLength + 2.5 )
							bOn = false;
					}
					if ( bOn )
						return true;
				}
				return false;
			};
			// a top: the paths triangulated, so much over the roads' height
			auto top = [&]( const Paths64 &paths, const std::string &material, double flOver ) {
				Paths64 triangles;
				if ( Triangulate( paths, triangles, true ) != TriangulateResult::success )
				{
					triangles.clear();
					// a path at a time, the holes left open, when they can't be done together
					for ( const Path64 &path : paths )
					{
						Paths64 some;
						if ( IsPositive( path ) && Triangulate( Paths64{ path }, some, true ) == TriangulateResult::success )
							triangles.insert( triangles.end(), some.begin(), some.end() );
					}
				}
				JoinSurface surface;
				surface.nSpline = nSpline;
				surface.material = material;
				surface.bTop = true;
				std::unordered_map<Point64, uint32_t, PointHash> vertices;
				for ( Path64 &triangle : triangles )
				{
					if ( triangle.size() != 3 )
						continue;
					// none that are flat lines
					double flLongest = 0.0;
					for ( int k = 0; k < 3; k++ )
					{
						const double dx = (double)( triangle[k].x - triangle[( k + 1 ) % 3].x ), dy = (double)( triangle[k].y - triangle[( k + 1 ) % 3].y );
						flLongest = std::max( flLongest, sqrt( dx * dx + dy * dy ) );
					}
					if ( fabs( Area( triangle ) ) * 2.0 < flLongest * 2.0 )
						continue;
					// clockwise seen from above
					if ( IsPositive( triangle ) )
						std::swap( triangle[1], triangle[2] );
					for ( const Point64 &p : triangle )
					{
						auto it = vertices.find( p );
						if ( it == vertices.end() )
						{
							const DVector &q = place( p );
							it = vertices.emplace( p, (uint32_t)surface.vertices.size() ).first;
							surface.vertices.push_back( q + over( p, flOver ) );
							surface.coords.push_back( { q.x, -q.y } );
						}
						surface.triangles.push_back( it->second );
					}
				}
				if ( !surface.triangles.empty() )
					made.surfaces.push_back( std::move( surface ) );
			};
			// walls down from paths' edges: from so much over the roads' height to so much, where wanted
			auto walls = [&]( const Paths64 &paths, const std::string &material, const std::function<bool( const Point64 &, const Point64 &, double &, double & )> &wanted ) {
				JoinSurface surface;
				surface.nSpline = nSpline;
				surface.material = material;
				for ( const Path64 &path : paths )
				{
					double flAlong = 0.0;
					const size_t n = path.size();
					for ( size_t i = 0; i < n; i++ )
					{
						const Point64 &a = path[i], &b = path[( i + 1 ) % n];
						const DVector p = place( a ), q = place( b );
						const double flLength = Length( Flat( q ) - Flat( p ) );
						double flTop, flBottom;
						if ( wanted( a, b, flTop, flBottom ) && flTop - flBottom > 1e-6 )
						{
							const uint32_t nFirst = (uint32_t)surface.vertices.size();
							surface.vertices.push_back( p + over( a, flTop ) );
							surface.vertices.push_back( q + over( b, flTop ) );
							surface.vertices.push_back( q + over( b, flBottom ) );
							surface.vertices.push_back( p + over( a, flBottom ) );
							surface.coords.push_back( { flAlong, -( p.z + flTop ) } );
							surface.coords.push_back( { flAlong + flLength, -( q.z + flTop ) } );
							surface.coords.push_back( { flAlong + flLength, -( q.z + flBottom ) } );
							surface.coords.push_back( { flAlong, -( p.z + flBottom ) } );
							for ( uint32_t k : { 0, 1, 2, 0, 2, 3 } )
								surface.triangles.push_back( nFirst + k );
						}
						flAlong += flLength;
					}
				}
				if ( !surface.triangles.empty() )
					made.surfaces.push_back( std::move( surface ) );
			};

			EdgeSet deckEdges;
			Edges( deck, deckEdges );
			std::vector<EdgeSet> sideEdges( sides.size() );
			for ( size_t s = 0; s < sides.size(); s++ )
				Edges( sides[s].paths, sideEdges[s] );

			const size_t nFirstMade = made.surfaces.size();
			top( deck, std::string(), 0.0 );
			// the deck's skirt where nothing's beside it
			walls( deck, std::string(), [&]( const Point64 &a, const Point64 &b, double &flTop, double &flBottom ) {
				for ( const EdgeSet &edges : sideEdges )
				{
					if ( edges.count( { b, a } ) )
						return false;
				}
				if ( onCutLine( a, b ) )
					return false;
				flTop = 0.0, flBottom = -flDepth;
				return true;
			} );
			for ( size_t s = 0; s < sides.size(); s++ )
			{
				const SideArea &area = sides[s];
				top( area.paths, area.material, area.flHeight );
				walls( area.paths, area.material, [&]( const Point64 &a, const Point64 &b, double &flTop, double &flBottom ) {
					flTop = area.flHeight;
					// down to the deck, or to another side's top when it's lower
					if ( deckEdges.count( { b, a } ) )
					{
						flBottom = 0.0;
						return true;
					}
					for ( size_t o = 0; o < sides.size(); o++ )
					{
						if ( o != s && sideEdges[o].count( { b, a } ) )
						{
							flBottom = sides[o].flHeight;
							return true;
						}
					}
					if ( onCutLine( a, b ) )
						return false;
					flBottom = -flDepth;
					return true;
				} );
			}
			if ( made.surfaces.size() > nFirstMade )
			{
				const DVector ground = made.surfaces[nFirstMade].vertices[0] - DVector( 0, 0, flDepth );
				for ( size_t k = nFirstMade; k < made.surfaces.size(); k++ )
					made.surfaces[k].ground = ground;
			}
			// all of it as one, for the ground: the tops on their own don't quite meet seen from above, where kerbs lean
			{
				Paths64 whole = deck;
				std::unordered_map<Point64, double, PointHash> raised;
				for ( const SideArea &area : sides )
				{
					whole = Union( whole, area.paths, FillRule::NonZero );
					for ( const Path64 &path : area.paths )
					{
						for ( const Point64 &p : path )
						{
							double &flRaised = raised[p];
							flRaised = std::max( flRaised, area.flHeight );
						}
					}
				}
				Paths64 triangles;
				if ( Triangulate( whole, triangles, true ) != TriangulateResult::success )
				{
					triangles.clear();
					for ( const Path64 &path : whole )
					{
						Paths64 some;
						if ( IsPositive( path ) && Triangulate( Paths64{ path }, some, true ) == TriangulateResult::success )
							triangles.insert( triangles.end(), some.begin(), some.end() );
					}
				}
				JoinSurface surface;
				surface.nSpline = nSpline;
				surface.bFootprint = true;
				std::vector<DVector> low;
				for ( Path64 &triangle : triangles )
				{
					if ( triangle.size() != 3 || Area( triangle ) == 0.0 )
						continue;
					if ( IsPositive( triangle ) )
						std::swap( triangle[1], triangle[2] );
					for ( const Point64 &p : triangle )
					{
						auto it = raised.find( p );
						surface.triangles.push_back( (uint32_t)surface.vertices.size() );
						surface.vertices.push_back( place( p ) + DVector( 0, 0, it != raised.end() ? it->second : 0.0 ) );
						low.push_back( place( p ) - DVector( 0, 0, flDepth ) );
					}
				}
				// and from below, where a road in it has an underside
				JoinSurface under;
				bool bUnder = false;
				for ( const Part &part : parts )
				{
					if ( part.pRoad->bUnderside )
						under.material = part.pRoad->underside, bUnder = true;
				}
				if ( bUnder && made.surfaces.size() > nFirstMade )
				{
					under.nSpline = nSpline;
					under.ground = made.surfaces[nFirstMade].ground;
					for ( size_t k = 0; k + 2 < low.size(); k += 3 )
					{
						for ( size_t n : { k, k + 2, k + 1 } )
						{
							under.triangles.push_back( (uint32_t)under.vertices.size() );
							under.vertices.push_back( low[n] );
							under.coords.push_back( { low[n].x, -low[n].y } );
						}
					}
					made.surfaces.push_back( std::move( under ) );
				}
				if ( !surface.triangles.empty() )
					made.surfaces.push_back( std::move( surface ) );
			}
		}
		if ( pCache )
			pCache->joins.swap( kept );
	}
}


namespace curvegeometry
{
	inline std::vector<CurveJoins> JoinsOf( const std::vector<JoinCurve> &curves, JoinCache *pCache )
	{
		std::vector<curvejoins::Road> roads;
		for ( uint32_t c = 0; c < curves.size(); c++ )
			curvejoins::RoadsOf( *curves[c].pData, *curves[c].pSettings, curves[c].pBevel, c, roads );
		std::vector<curvejoins::RoadJoins> made;
		curvejoins::Make( roads, made, pCache );
		std::vector<CurveJoins> joins( curves.size() );
		for ( size_t i = 0; i < roads.size(); i++ )
		{
			CurveJoins &curve = joins[roads[i].nCurve];
			curve.cuts.resize( curves[roads[i].nCurve].pData->splines.size() );
			curve.cuts[roads[i].nSpline] = std::move( made[i].cuts );
			for ( JoinSurface &surface : made[i].surfaces )
				curve.surfaces.push_back( std::move( surface ) );
		}
		return joins;
	}
}

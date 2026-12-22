// Where roads meet at a point they share, they stop at a pad: each one's plain road on to the others', with the
// corners between them filled in and sidewalks along the kerbs that leaves. One without sidewalks joins the side of a bigger one: that
// goes on past, with its kerb down there. Where they only cross, a road's sidewalks stop at the other's deck.
// Included at the end of curvegeometry.h

#ifndef CURVECROSSINGS_H
#define CURVECROSSINGS_H
#pragma once

#include <array>
#include <execution>
#include <functional>
#include <map>

#include "hammer/curvemerges.h"

namespace curvegeometry
{
	namespace detail
	{
		// In order, with those that touch as one
		inline void MergeGaps( std::vector<CurveJoins::Gap> &gaps )
		{
			std::sort( gaps.begin(), gaps.end(), []( const auto &a, const auto &b ) { return a.nSection != b.nSection ? a.nSection < b.nSection : a.d0 < b.d0; } );
			std::vector<CurveJoins::Gap> merged;
			for ( const CurveJoins::Gap &gap : gaps )
			{
				if ( !merged.empty() && merged.back().nSection == gap.nSection && gap.d0 <= merged.back().d1 + 32.0 )
					merged.back().d1 = std::max( merged.back().d1, gap.d1 );
				else
					merged.push_back( gap );
			}
			gaps.swap( merged );
		}

		// The pads of the roads' junctions: what each road loses to them (CurveJoins::cuts) and their surfaces
		// decksAt gives the decks of the roads in a box, the corners of a stretch at a time and whose it is
		using DecksAt = std::function<void( double, double, double, double, const std::function<void( const DVector ( & )[4], uint32_t )> & )>;
		inline void MakePads( const std::vector<JoinCurve> &curves, const DecksAt &decksAt, std::vector<CurveJoins> &made )
		{
			const double PassOver = 64.0;
			struct Road
			{
				uint32_t nCurve, nSpline;
				std::vector<Row> rows;
				double deck0, deck1, deckY;
				// each side's sidewalk: how wide, how high over the deck, how far down its side goes. 0 wide for none
				double wide[2] = {}, high = 0.0, down = 0.0;
				uint32_t nSection[2] = {};
				std::string sideMaterial;
			};
			std::vector<Road> roads;
			struct At
			{
				uint32_t nRoad;
				double d;
				DVector p;
			};
			std::vector<std::vector<At>> nodes;
			{
				std::vector<std::vector<Road>> parts( curves.size() );
				ForEach( curves.size(), 64, [&]( size_t nCurve ) {
					const uint32_t c = (uint32_t)nCurve;
					double x0, x1, y;
					if ( !DeckExtent( *curves[c].pSettings, curves[c].pBevel, x0, x1, y ) )
						return;
					Road road;
					road.nCurve = c;
					road.deck0 = x0, road.deck1 = x1, road.deckY = y;
					const std::vector<Section> sections = MakeSections( *curves[c].pSettings, curves[c].pBevel );
					for ( const Section &section : sections )
					{
						double low = DBL_MAX, high = -DBL_MAX;
						for ( const ProfilePoint &p : section.points )
						{
							low = std::min( low, p.x + curves[c].pSettings->flOffset ), high = std::max( high, p.x + curves[c].pSettings->flOffset );
							road.down = std::min( road.down, p.y - y );
						}
						if ( !section.bClosed || section.material.empty() || ( low < x1 - 1.0 && high > x0 + 1.0 ) )
							continue;
						road.wide[high > x1 + 1.0] = high - low;
						road.nSection[high > x1 + 1.0] = (uint32_t)( &section - sections.data() );
						for ( const ProfilePoint &p : section.points )
							road.high = std::max( road.high, p.y - y );
						road.sideMaterial = section.material;
					}
					for ( uint32_t s = 0; s < curves[c].pData->splines.size(); s++ )
					{
						const Spline &spline = curves[c].pData->splines[s];
						if ( curveops::IsCyclic( spline ) )
							continue;
						const auto samples = curveops::Evaluate( *curves[c].pData, s );
						if ( samples.size() < 2 )
							continue;
						road.nSpline = s;
						road.rows.clear();
						MakeFrames( road.rows, samples, *curves[c].pSettings, false );
						parts[c].push_back( road );
					}
				} );
				std::vector<size_t> firstRow;
				size_t nRows = 0;
				for ( std::vector<Road> &part : parts )
				{
					for ( Road &road : part )
					{
						firstRow.push_back( nRows );
						nRows += road.rows.size();
						roads.push_back( std::move( road ) );
					}
				}
				struct Place
				{
					uint64_t key;
					At at;
				};
				std::vector<Place> places( nRows );
				ForEach( roads.size(), 64, [&]( size_t n ) {
					Place *out = &places[firstRow[n]];
					for ( const Row &row : roads[n].rows )
						*out++ = { ( (uint64_t)(uint32_t)(int32_t)llround( row.position.x ) << 32 ) | (uint32_t)(int32_t)llround( row.position.y ), { (uint32_t)n, row.flDistance, row.position } };
				} );
				std::sort( std::execution::par, places.begin(), places.end(), []( const Place &p, const Place &q ) {
					const At &a = p.at, &b = q.at;
					return p.key != q.key ? p.key < q.key : a.p.z != b.p.z ? a.p.z < b.p.z : a.nRoad != b.nRoad ? a.nRoad < b.nRoad : a.d < b.d;
				} );
				std::vector<At> level;
				for ( size_t first = 0, last; first < places.size(); first = last )
				{
					for ( last = first + 1; last < places.size() && places[last].key == places[first].key; )
						last++;
					// those at one height there
					auto finish = [&] {
						if ( std::any_of( level.begin(), level.end(), [&]( const At &a ) { return a.nRoad != level[0].nRoad; } ) )
							nodes.push_back( level );
						level.clear();
					};
					for ( size_t k = first; k < last; k++ )
					{
						const At &at = places[k].at;
						if ( !level.empty() && at.p.z - level.back().p.z > PassOver )
							finish();
						level.push_back( at );
					}
					if ( !level.empty() )
						finish();
				}
			}
			std::sort( nodes.begin(), nodes.end(), []( const auto &a, const auto &b ) { return a[0].nRoad != b[0].nRoad ? a[0].nRoad < b[0].nRoad : a[0].d < b[0].d; } );

			// a way out of a junction along a road
			struct Arm
			{
				uint32_t nRoad;
				int nWay;
				double d, flLimit, flOut;
				DVector corner[2], outer[2];
			};
			auto half = [&]( const Road &road ) { return ( road.deck1 - road.deck0 ) * 0.5; };
			auto place = [&]( Arm &arm ) {
				const Road &road = roads[arm.nRoad];
				const Row row = RowAt( road.rows, arm.d + arm.nWay * arm.flOut );
				// left then right looking out
				for ( int k = 0; k < 2; k++ )
				{
					const bool bHigh = ( k == 1 ) == ( arm.nWay > 0 );
					const double x = bHigh ? road.deck1 : road.deck0, w = bHigh ? road.wide[1] : -road.wide[0];
					const DVector deck = row.position + row.up * ( road.deckY * row.flRadius );
					arm.corner[k] = deck + row.right * ( x * row.flRadius );
					arm.outer[k] = deck + row.right * ( ( x + w ) * row.flRadius );
				}
			};
			auto wayOut = [&]( const Arm &arm ) {
				const Road &road = roads[arm.nRoad];
				const DVector a = RowAt( road.rows, arm.d ).position, b = RowAt( road.rows, arm.d + arm.nWay * std::min( 300.0, arm.flLimit ) ).position;
				DVector way( b.x - a.x, b.y - a.y, 0 );
				const double l = way.Length();
				return l > 1e-6 ? way * ( 1.0 / l ) : DVector( 1, 0, 0 );
			};

			// how far a junction reaches along each road: past the last place it's in another there with its sidewalks
			const double PadRoom = 96.0, PadEnd = 8.0, LongestReach = 4096.0;
			auto reachOf = [&]( std::vector<Arm> &arms ) {
				struct Way
				{
					uint32_t nArm;
					DVector a, b, right;
					double low, high;
				};
				std::vector<Way> ways;
				for ( uint32_t n = 0; n < arms.size(); n++ )
				{
					const Road &road = roads[arms[n].nRoad];
					const double flTo = std::min( arms[n].flLimit, LongestReach );
					Row last = RowAt( road.rows, arms[n].d );
					for ( double d = 0.0; d < flTo; )
					{
						// to the next row, or the end
						const double at = arms[n].d + arms[n].nWay * d;
						double next = flTo;
						auto it = std::upper_bound( road.rows.begin(), road.rows.end(), at + ( arms[n].nWay > 0 ? 1.0 : -1.0 ), []( double v, const Row &row ) { return v < row.flDistance; } );
						if ( arms[n].nWay < 0 && it != road.rows.begin() )
							next = std::min( next, arms[n].d - ( it - 1 )->flDistance );
						else if ( arms[n].nWay > 0 && it != road.rows.end() )
							next = std::min( next, it->flDistance - arms[n].d );
						next = std::max( next, d + 1.0 );
						const Row row = RowAt( road.rows, arms[n].d + arms[n].nWay * next );
						ways.push_back( { n, last.position, row.position, row.right, road.deck0 - road.wide[0], road.deck1 + road.wide[1] } );
						last = row;
						d = next;
					}
				}
				for ( uint32_t n = 0; n < arms.size(); n++ )
				{
					Arm &arm = arms[n];
					double flLast = 0.0;
					const double flTo = std::min( arm.flLimit, LongestReach );
					for ( double d = 16.0; d < flTo && d - flLast < 384.0; d += 16.0 )
					{
						arm.flOut = d;
						place( arm );
						bool bIn = false;
						for ( int k = 0; !bIn && k <= 6; k++ )
						{
							const DVector p = arm.outer[0] + ( arm.outer[1] - arm.outer[0] ) * ( k / 6.0 );
							for ( const Way &way : ways )
							{
								if ( way.nArm == n || ( arms[way.nArm].nRoad == arm.nRoad && arms[way.nArm].d == arm.d ) )
									continue;
								const DVector to = way.b - way.a;
								const double t = ( ( p.x - way.a.x ) * to.x + ( p.y - way.a.y ) * to.y ) / std::max( to.x * to.x + to.y * to.y, 1e-9 );
								if ( t < 0.0 || t > 1.0 )
									continue;
								const DVector on = p - ( way.a + to * t );
								const double x = on.x * way.right.x + on.y * way.right.y;
								if ( x > way.low && x < way.high )
								{
									bIn = true;
									break;
								}
							}
						}
						if ( bIn )
							flLast = d;
					}
					// or to slope to a wider one that ends there
					double flWidest = 0.0;
					for ( const Arm &other : arms )
						flWidest = std::max( flWidest, half( roads[other.nRoad] ) );
					arm.flOut = std::min( std::max( flLast + PadEnd, std::min( ( flWidest - half( roads[arm.nRoad] ) ) * 2.0, 600.0 ) + 16.0 ), arm.flLimit );
				}
				// and further where they're at different heights there, for their sidewalks to slope from one's to the other's
				std::vector<double> heights;
				for ( const Arm &arm : arms )
					heights.push_back( RowAt( roads[arm.nRoad].rows, arm.d + arm.nWay * arm.flOut ).position.z + roads[arm.nRoad].deckY );
				for ( uint32_t n = 0; n < arms.size(); n++ )
				{
					double flOff = 0.0;
					for ( uint32_t k = 0; k < arms.size(); k++ )
					{
						if ( wayOut( arms[n] ).Dot( wayOut( arms[k] ) ) > -0.9 )
							flOff = std::max( flOff, fabs( heights[n] - heights[k] ) );
					}
					if ( flOff > 2.0 )
						arms[n].flOut = std::min( arms[n].flOut + std::min( flOff * 8.0, 160.0 ), arms[n].flLimit );
				}
			};
			auto armsOf = [&]( const std::vector<At> &node ) {
				std::vector<Arm> arms;
				for ( const At &at : node )
				{
					const Road &road = roads[at.nRoad];
					for ( int nWay : { -1, 1 } )
					{
						const double flLimit = nWay < 0 ? at.d - road.rows.front().flDistance : road.rows.back().flDistance - at.d;
						if ( flLimit > 1.0 )
							arms.push_back( { at.nRoad, nWay, at.d, flLimit, 0.0 } );
					}
				}
				return arms;
			};
			// what a junction gives the curves it's at
			struct Made
			{
				struct Cut
				{
					uint32_t nRoad;
					double d0, d1;
				};
				struct End
				{
					uint32_t nRoad;
					bool bLast;
					CurveJoins::End end;
				};
				struct Gap
				{
					uint32_t nRoad;
					CurveJoins::Gap gap;
				};
				std::vector<Cut> cuts;
				std::vector<Gap> gaps;
				std::vector<End> ends;
				uint32_t nOwner = 0;
				std::vector<JoinSurface> surfaces;
			};

			// clockwise seen from where the way out of it points
			auto face = []( JoinSurface &s, std::initializer_list<DVector> points, const DVector &out, const DVector &from, const DVector &across, const DVector &along ) {
				const uint32_t n = (uint32_t)s.vertices.size(), nCount = (uint32_t)points.size();
				for ( const DVector &p : points )
				{
					s.vertices.push_back( p );
					s.coords.push_back( { ( p - from ).Dot( across ), ( p - from ).Dot( along ) } );
				}
				for ( uint32_t k = 2; k < nCount; k++ )
				{
					const DVector &a = s.vertices[n], &b = s.vertices[n + k - 1], &c = s.vertices[n + k];
					const bool bFront = ( c - a ).Cross( b - a ).Dot( out ) >= 0.0;
					s.triangles.insert( s.triangles.end(), { n, bFront ? n + k - 1 : n + k, bFront ? n + k : n + k - 1 } );
				}
			};

			// one road's end on another's, straight on and as wide: they meet edge to edge with no pad
			auto carriesOn = [&]( const std::vector<At> &node, Made *pMeet ) {
				const std::vector<Arm> arms = armsOf( node );
				if ( node.size() != 2 || arms.size() != 2 || arms[0].nRoad == arms[1].nRoad )
					return false;
				const Road &a = roads[arms[0].nRoad], &b = roads[arms[1].nRoad];
				const bool bSame = arms[0].nWay != arms[1].nWay;
				if ( fabs( a.deck0 - ( bSame ? b.deck0 : -b.deck1 ) ) > 1.0 || fabs( a.deck1 - ( bSame ? b.deck1 : -b.deck0 ) ) > 1.0 || fabs( node[0].p.z + a.deckY - node[1].p.z - b.deckY ) > 1.0 )
					return false;
				DVector ways[2], ups[2];
				for ( int k = 0; k < 2; k++ )
				{
					const auto &rows = roads[arms[k].nRoad].rows;
					const Row &row = arms[k].nWay > 0 ? rows.front() : rows.back();
					const DVector &t = row.tangent;
					ups[k] = row.up;
					ways[k] = Normalized( DVector( t.x, t.y, 0 ) * arms[k].nWay, DVector( 1, 0, 0 ) );
				}
				if ( ways[0].Dot( ways[1] ) > -0.9 )
					return false;
				const DVector through = Normalized( ways[1] - ways[0], ways[1] );
				// both take one frame there, between theirs
				const DVector right = Normalized( through.Cross( DVector( 0, 0, 1 ) ), DVector( 1, 0, 0 ) );
				DVector up = ups[0] + ups[1];
				up = Normalized( up - right * right.Dot( up ), DVector( 0, 0, 1 ) );
				for ( int k = 0; pMeet && k < 2; k++ )
				{
					// the second's deck to the first's edge
					const DVector move = through * ( k ? up.Dot( through ) * ( a.deckY - b.deckY ) : 0.0 );
					pMeet->ends.push_back( { arms[k].nRoad, arms[k].nWay < 0, { up.Cross( right ) * ( k ? arms[k].nWay : -arms[k].nWay ), up, move } } );
				}
				return true;
			};

			// straight on into one of another width, with no sidewalks to bring round: that tapers with no pad
			auto tapers = [&]( const std::vector<At> &node ) {
				const std::vector<Arm> arms = armsOf( node );
				if ( node.size() != 2 || arms.size() != 2 || arms[0].nRoad == arms[1].nRoad )
					return false;
				DVector ways[2];
				for ( int k = 0; k < 2; k++ )
				{
					const Road &road = roads[arms[k].nRoad];
					// a wall is higher than any kerb
					if ( std::max( road.wide[0], road.wide[1] ) > 0.0 && road.high < 24.0 )
						return false;
					const DVector &t = ( arms[k].nWay > 0 ? road.rows.front() : road.rows.back() ).tangent;
					ways[k] = Normalized( DVector( t.x, t.y, 0 ) * arms[k].nWay, DVector( 1, 0, 0 ) );
				}
				return ways[0].Dot( ways[1] ) < -0.96 && fabs( node[0].p.z + roads[node[0].nRoad].deckY - node[1].p.z - roads[node[1].nRoad].deckY ) < 1.0;
			};

			// what a junction is made of from above: convex pieces, anticlockwise
			struct Flat
			{
				std::vector<DVector> p;
				double x0, y0, x1, y1;
				void Bound()
				{
					x0 = y0 = DBL_MAX, x1 = y1 = -DBL_MAX;
					for ( const DVector &v : p )
						x0 = std::min( x0, v.x ), y0 = std::min( y0, v.y ), x1 = std::max( x1, v.x ), y1 = std::max( y1, v.y );
				}
				bool Near( const Flat &o ) const { return x0 < o.x1 && x1 > o.x0 && y0 < o.y1 && y1 > o.y0; }
			};
			auto turn = []( const DVector &o, const DVector &a, const DVector &b ) { return ( a.x - o.x ) * ( b.y - o.y ) - ( a.y - o.y ) * ( b.x - o.x ); };
			auto areaOf = [&]( const std::vector<DVector> &p ) {
				double flArea = 0.0;
				for ( size_t k = 2; k < p.size(); k++ )
					flArea += turn( p[0], p[k - 1], p[k] ) * 0.5;
				return flArea;
			};
			// the part of a piece left of a line, or right of it
			auto sideOf = [&]( const std::vector<DVector> &p, const DVector &a, const DVector &b, double flSign ) {
				std::vector<DVector> kept;
				for ( size_t k = 0; k < p.size(); k++ )
				{
					const DVector &u = p[k], &v = p[( k + 1 ) % p.size()];
					const double du = turn( a, b, u ) * flSign, dv = turn( a, b, v ) * flSign;
					if ( du >= 0.0 )
						kept.push_back( u );
					if ( ( du > 0.0 && dv < 0.0 ) || ( du < 0.0 && dv > 0.0 ) )
						kept.push_back( u + ( v - u ) * ( du / ( du - dv ) ) );
				}
				return kept;
			};
			// a piece in anticlockwise convex ones, whatever its corners are
			auto addFlat = [&]( std::vector<Flat> &to, std::vector<DVector> p ) {
				for ( DVector &v : p )
					v.z = 0.0;
				auto add = [&]( std::vector<DVector> q ) {
					const double flArea = areaOf( q );
					if ( fabs( flArea ) < 1.0 )
						return;
					if ( flArea < 0.0 )
						std::reverse( q.begin(), q.end() );
					Flat flat;
					flat.p = std::move( q );
					flat.Bound();
					to.push_back( std::move( flat ) );
				};
				bool bLeft = false, bRight = false;
				for ( size_t k = 0; k < p.size(); k++ )
				{
					const double flTurn = turn( p[k], p[( k + 1 ) % p.size()], p[( k + 2 ) % p.size()] );
					bLeft = bLeft || flTurn > 1e-6, bRight = bRight || flTurn < -1e-6;
				}
				if ( !( bLeft && bRight ) )
					return add( std::move( p ) );
				for ( size_t k = 2; k < p.size(); k++ )
					add( { p[0], p[k - 1], p[k] } );
			};
			// pieces less another
			auto takeAway = [&]( std::vector<Flat> &pieces, const Flat &other ) {
				for ( size_t n = pieces.size(); n-- > 0; )
				{
					if ( !pieces[n].Near( other ) )
						continue;
					std::vector<DVector> in = pieces[n].p;
					std::vector<Flat> left;
					for ( size_t k = 0; k < other.p.size() && in.size() >= 3; k++ )
					{
						const DVector &a = other.p[k], &b = other.p[( k + 1 ) % other.p.size()];
						std::vector<DVector> out = sideOf( in, a, b, -1.0 );
						if ( out.size() >= 3 && areaOf( out ) > 1.0 )
						{
							Flat flat;
							flat.p = std::move( out );
							flat.Bound();
							left.push_back( std::move( flat ) );
						}
						in = sideOf( in, a, b, 1.0 );
					}
					if ( in.size() < 3 || areaOf( in ) < 1.0 )
						continue;
					pieces.erase( pieces.begin() + n );
					pieces.insert( pieces.end(), left.begin(), left.end() );
				}
			};
			// what's left of a line, from 0 to 1 along it, less what's deeper than flDeep in a piece
			using Parts = std::vector<std::pair<double, double>>;
			auto takeLine = [&]( Parts &parts, const DVector &a, const DVector &b, const Flat &other, double flDeep ) {
				if ( std::max( a.x, b.x ) < other.x0 - 1.0 || std::min( a.x, b.x ) > other.x1 + 1.0 || std::max( a.y, b.y ) < other.y0 - 1.0 || std::min( a.y, b.y ) > other.y1 + 1.0 )
					return;
				double t0 = 0.0, t1 = 1.0;
				for ( size_t k = 0; k < other.p.size(); k++ )
				{
					const DVector &p = other.p[k], &q = other.p[( k + 1 ) % other.p.size()];
					const double flLong = std::max( std::hypot( q.x - p.x, q.y - p.y ), 1e-9 );
					const double da = turn( p, q, a ) / flLong - flDeep, db = turn( p, q, b ) / flLong - flDeep;
					if ( da < 0.0 && db < 0.0 )
						return;
					if ( da < 0.0 )
						t0 = std::max( t0, da / ( da - db ) );
					else if ( db < 0.0 )
						t1 = std::min( t1, da / ( da - db ) );
				}
				if ( t1 - t0 < 1e-6 )
					return;
				Parts left;
				for ( const auto &[from, to] : parts )
				{
					if ( to <= t0 || from >= t1 )
					{
						left.push_back( { from, to } );
						continue;
					}
					if ( from < t0 )
						left.push_back( { from, t0 } );
					if ( to > t1 )
						left.push_back( { t1, to } );
				}
				parts.swap( left );
			};

			// Roads without sidewalks joining the side of a bigger one: it goes on past, and each starts at its edge. One
			// that crosses its sidewalk does where that's down to the road, with a slope up to the rest on both sides. How far
			// that goes along the roads each way from each of the node's points goes into outs
			const double Slope = 72.0, LongestJoin = 6000.0;
			auto joinsSide = [&]( const std::vector<At> &node, std::vector<std::array<double, 2>> *pOuts, Made *pMade ) {
				// the bigger road on each side of the node: one that goes through, or two end to end. Those of two widths
				// have a short piece between them
				struct Leg
				{
					uint32_t nAt = 0;
					int nWay = 0;
				};
				Leg legs[2];
				const std::vector<Arm> arms = armsOf( node );
				auto isWalked = [&]( uint32_t nRoad ) { return roads[nRoad].wide[0] > 0.0 || roads[nRoad].wide[1] > 0.0; };
				auto isThrough = [&]( const At &at ) {
					return std::count_if( arms.begin(), arms.end(), [&]( const Arm &arm ) { return arm.nRoad == at.nRoad && arm.d == at.d; } ) == 2;
				};
				std::vector<uint32_t> walked, big;
				double flMost = 0.0;
				for ( const At &at : node )
					flMost = std::max( flMost, half( roads[at.nRoad] ) );
				for ( uint32_t k = 0; k < node.size(); k++ )
				{
					if ( isWalked( node[k].nRoad ) )
						walked.push_back( k );
					if ( half( roads[node[k].nRoad] ) > flMost - 1.0 )
						big.push_back( k );
				}
				const std::vector<uint32_t> &mains = walked.empty() ? big : walked;
				double flTaper = 0.0;
				if ( mains.size() == node.size() )
					return false;
				if ( mains.size() == 1 && isThrough( node[mains[0]] ) )
					legs[0] = { mains[0], -1 }, legs[1] = { mains[0], 1 };
				else
				{
					// the two widest that go straight on from each other, among those with sidewalks when there are any
					double flWidest = 0.0;
					for ( const Arm &a : arms )
					{
						for ( const Arm &b : arms )
						{
							if ( &b <= &a || a.nRoad == b.nRoad || isWalked( a.nRoad ) != !walked.empty() || isWalked( b.nRoad ) != !walked.empty() || wayOut( a ).Dot( wayOut( b ) ) > -0.94 )
								continue;
							const double flBoth = half( roads[a.nRoad] ) + half( roads[b.nRoad] );
							if ( flBoth <= flWidest )
								continue;
							flWidest = flBoth;
							for ( uint32_t k = 0; k < node.size(); k++ )
							{
								if ( node[k].nRoad == a.nRoad && node[k].d == a.d )
									legs[0] = { k, a.nWay };
								if ( node[k].nRoad == b.nRoad && node[k].d == b.d )
									legs[1] = { k, b.nWay };
							}
						}
					}
					if ( flWidest <= 0.0 || isThrough( node[legs[0].nAt] ) || isThrough( node[legs[1].nAt] ) || ( !walked.empty() && walked.size() != 2 ) )
						return false;
					const double flLeast = std::min( half( roads[node[legs[0].nAt].nRoad] ), half( roads[node[legs[1].nAt].nRoad] ) );
					for ( uint32_t k = 0; walked.empty() && k < node.size(); k++ )
					{
						if ( k != legs[0].nAt && k != legs[1].nAt && half( roads[node[k].nRoad] ) > flLeast - 1.0 )
							return false;
					}
					if ( !carriesOn( { node[legs[0].nAt], node[legs[1].nAt] }, nullptr ) )
						flTaper = 1.0;
				}

				// the bigger road at a distance along it from the node, as it goes from the first of those to the second
				struct Place
				{
					DVector position, along, right, up;
					// its edges and what's beside them, left then right
					double edge[2], wide[2], high, deck;
					uint32_t nRoad, nSection[2];
					double d;
				};
				auto onLeg = [&]( double t ) {
					const Leg &leg = legs[t >= 0.0];
					const Road &road = roads[node[leg.nAt].nRoad];
					const bool bTurned = ( leg.nWay > 0 ) != ( t >= 0.0 );
					Place at;
					at.d = node[leg.nAt].d + leg.nWay * fabs( t );
					const Row row = RowAt( road.rows, at.d );
					at.nRoad = node[leg.nAt].nRoad;
					at.position = row.position, at.up = row.up;
					at.along = Normalized( DVector( row.tangent.x, row.tangent.y, 0 ), DVector( 1, 0, 0 ) ) * ( bTurned ? -1.0 : 1.0 );
					at.right = row.right * ( bTurned ? -1.0 : 1.0 );
					at.high = road.high * row.flRadius, at.deck = road.deckY * row.flRadius;
					const double edges[2] = { -road.deck0 * row.flRadius, road.deck1 * row.flRadius };
					for ( int k = 0; k < 2; k++ )
					{
						const int nSide = bTurned ? 1 - k : k;
						at.edge[k] = edges[nSide], at.wide[k] = road.wide[nSide] * row.flRadius, at.nSection[k] = road.nSection[nSide];
					}
					return at;
				};
				if ( flTaper > 0.0 )
				{
					const Place a = onLeg( -1.0 ), b = onLeg( 1.0 );
					if ( ( a.wide[0] > 0.0 ) != ( b.wide[0] > 0.0 ) || ( a.wide[1] > 0.0 ) != ( b.wide[1] > 0.0 ) )
						return false;
					flTaper = std::max( fabs( a.edge[0] - b.edge[0] ), fabs( a.edge[1] - b.edge[1] ) ) + 32.0;
				}
				auto placeAt = [&]( double t ) {
					Place at = onLeg( t );
					if ( fabs( t ) < flTaper )
					{
						const Place a = onLeg( -flTaper ), b = onLeg( flTaper );
						const double flPart = ( t + flTaper ) / ( flTaper * 2.0 );
						for ( int k = 0; k < 2; k++ )
							at.edge[k] = a.edge[k] + ( b.edge[k] - a.edge[k] ) * flPart, at.wide[k] = a.wide[k] + ( b.wide[k] - a.wide[k] ) * flPart;
					}
					return at;
				};
				double room[2];
				for ( int k = 0; k < 2; k++ )
				{
					const auto &rows = roads[node[legs[k].nAt].nRoad].rows;
					room[k] = ( legs[k].nWay < 0 ? node[legs[k].nAt].d - rows.front().flDistance : rows.back().flDistance - node[legs[k].nAt].d ) - 32.0;
					if ( room[k] < flTaper )
						return false;
				}
				// where a point is along it, and how far to a side of it past its edge
				auto nearTo = [&]( const DVector &p, int nSide, double &t ) {
					t = 0.0;
					Place at = placeAt( 0.0 );
					for ( int n = 0; n < 4; n++ )
					{
						t = std::clamp( t + ( p - at.position ).Dot( at.along ), -room[0], room[1] );
						at = placeAt( t );
					}
					return ( p - at.position ).Dot( at.right ) * ( nSide ? 1.0 : -1.0 ) - at.edge[nSide];
				};

				const Place here = placeAt( 0.0 );
				double reached[2] = { flTaper, flTaper };
				bool bSide[2] = {};
				std::vector<std::array<double, 2>> outs( node.size(), { 0.0, 0.0 } );
				Made made;
				made.nOwner = here.nRoad;
				if ( pMade && legs[0].nAt != legs[1].nAt && flTaper <= 0.0 )
					carriesOn( { node[legs[0].nAt], node[legs[1].nAt] }, &made );
				for ( Arm arm : arms )
				{
					if ( arm.nRoad == node[legs[0].nAt].nRoad || arm.nRoad == node[legs[1].nAt].nRoad )
						continue;
					const Road &road = roads[arm.nRoad];
					const DVector way = wayOut( arm );
					const int nSide = way.Dot( here.right ) > 0.0;
					const double flWalk = here.wide[nSide];
					if ( bSide[nSide] || half( road ) > half( roads[here.nRoad] ) + 1.0 || fabs( onLeg( -1.0 ).wide[nSide] - onLeg( 1.0 ).wide[nSide] ) > 1.0 )
						return false;
					bSide[nSide] = true;
					// out to where both its corners are clear
					double t[2];
					auto clear = [&]( double d ) {
						arm.flOut = d;
						place( arm );
						return std::min( nearTo( arm.corner[0], nSide, t[0] ), nearTo( arm.corner[1], nSide, t[1] ) ) >= flWalk;
					};
					const double flFurthest = std::min( arm.flLimit - 8.0, LongestJoin );
					double d1 = here.edge[nSide] + flWalk, d0 = d1;
					for ( ; d1 < flFurthest && !clear( d1 ); d1 += std::max( 16.0, d1 * 0.1 ) )
						d0 = d1;
					if ( d1 >= flFurthest )
						return false;
					for ( int n = 0; n < 8 && d1 - d0 > 1.0; n++ )
						( clear( ( d0 + d1 ) * 0.5 ) ? d1 : d0 ) = ( d0 + d1 ) * 0.5;
					clear( d1 );
					// one at an angle starts further back than its far corner is
					const bool bSlanted = fabs( way.Dot( here.right ) ) < 0.5;
					if ( bSlanted && flWalk > 0.0 )
						return false;
					if ( flWalk <= 0.0 && !bSlanted && d1 + 64.0 < flFurthest )
						clear( d1 + 64.0 );
					const int nLow = t[1] < t[0];
					double low = t[nLow], high = t[!nLow];
					{
						const Arm at = arm;
						for ( int nEdge = 0; nEdge < 2; nEdge++ )
						{
							double in = 0.0, past = at.flOut, tEdge;
							for ( int n = 0; n < 14; n++ )
							{
								arm.flOut = ( in + past ) * 0.5;
								place( arm );
								( nearTo( arm.corner[nEdge], nSide, tEdge ) >= 0.0 ? past : in ) = arm.flOut;
							}
							low = std::min( low, tEdge ), high = std::max( high, tEdge );
						}
						arm = at;
					}
					const double flSlope = flWalk > 0.0 || !bSlanted ? Slope : 0.0;
					low = std::min( low - flSlope, -flTaper ), high = std::max( high + flSlope, flTaper );
					// one that bends right away is no driveway
					if ( !bSlanted )
					{
						const DVector across = Normalized( DVector( arm.corner[1].x - arm.corner[0].x, arm.corner[1].y - arm.corner[0].y, 0 ), DVector( 1, 0, 0 ) );
						Arm start = arm;
						start.flOut = 0.0;
						place( start );
						const DVector before = Normalized( DVector( start.corner[1].x - start.corner[0].x, start.corner[1].y - start.corner[0].y, 0 ), DVector( 1, 0, 0 ) );
						if ( across.Dot( before ) < 0.985 )
							return false;
					}
					if ( low < -room[0] || high > room[1] || high - low > LongestJoin || ( flWalk > 0.0 && high - low > ( Slope + half( road ) * 2.0 + flWalk ) * 2.0 ) )
						return false;
					reached[0] = std::max( reached[0], -low ), reached[1] = std::max( reached[1], high );
					for ( size_t k = 0; k < node.size(); k++ )
					{
						if ( node[k].nRoad == arm.nRoad && node[k].d == arm.d )
							outs[k][arm.nWay > 0] = arm.flOut;
					}
					if ( !pMade )
						continue;
					made.cuts.push_back( { arm.nRoad, arm.nWay < 0 ? arm.d - arm.flOut : arm.d, arm.nWay < 0 ? arm.d : arm.d + arm.flOut } );
					for ( const auto &[from, to] : { std::make_pair( low, std::min( high, -1e-6 ) ), std::make_pair( std::max( low, 0.0 ), high ) } )
					{
						if ( flWalk <= 0.0 || to <= from )
							continue;
						const Place a = placeAt( from ), b = placeAt( to );
						made.gaps.push_back( { a.nRoad, { a.nSection[nSide], std::min( a.d, b.d ), std::max( a.d, b.d ) } } );
					}

					const double flSign = nSide ? 1.0 : -1.0;
					const DVector out = DVector( here.right.x, here.right.y, 0 ) * flSign, up( 0, 0, 1 );
					auto edgeAt = [&]( double t, double flPast ) {
						const Place at = placeAt( t );
						return at.position + at.up * at.deck + at.right * ( ( at.edge[nSide] + flPast ) * flSign );
					};
					JoinSurface top;
					top.nSpline = roads[here.nRoad].nSpline;
					top.material = flWalk > 0.0 ? roads[here.nRoad].sideMaterial : "";
					top.bTop = true;
					if ( bSlanted )
					{
						// its own road up to where that's in the bigger one
						std::vector<Flat> pieces;
						std::vector<double> stops = { 0.0 };
						for ( double d = 0.0; d < arm.flOut; )
						{
							double next = std::min( arm.flOut, d + 256.0 );
							for ( const Row &r : road.rows )
							{
								const double at = ( r.flDistance - arm.d ) * arm.nWay;
								if ( at > d + 1.0 && at < next - 1.0 )
									next = at;
							}
							stops.push_back( d = next );
						}
						const double flFull = arm.flOut;
						std::vector<std::array<DVector, 2>> edges;
						for ( double d : stops )
						{
							arm.flOut = d;
							place( arm );
							edges.push_back( { arm.corner[0], arm.corner[1] } );
						}
						arm.flOut = flFull;
						place( arm );
						for ( size_t k = 1; k < edges.size(); k++ )
							addFlat( pieces, { edges[k - 1][0], edges[k - 1][1], edges[k][1], edges[k][0] } );
						const int nParts = std::max( 1, (int)ceil( ( high - low + 128.0 ) / 256.0 ) );
						std::vector<Flat> bigger;
						std::vector<std::array<DVector, 2>> across;
						for ( int k = 0; k <= nParts; k++ )
						{
							const Place at = placeAt( std::clamp( low - 64.0 + ( high - low + 128.0 ) * k / nParts, -room[0], room[1] ) );
							const DVector deck = at.position + at.up * at.deck;
							across.push_back( { deck - at.right * at.edge[0], deck + at.right * at.edge[1] } );
						}
						for ( size_t k = 1; k < across.size(); k++ )
							addFlat( bigger, { across[k - 1][0], across[k - 1][1], across[k][1], across[k][0] } );
						for ( const Flat &one : bigger )
							takeAway( pieces, one );
						auto heightOn = [&]( const std::vector<std::array<DVector, 2>> &strip, const DVector &p, double &flAway ) {
							double z = 0.0;
							flAway = DBL_MAX;
							for ( size_t k = 1; k < strip.size(); k++ )
							{
								const DVector a = ( strip[k - 1][0] + strip[k - 1][1] ) * 0.5, b = ( strip[k][0] + strip[k][1] ) * 0.5, to = b - a;
								const double t = std::clamp( ( ( p.x - a.x ) * to.x + ( p.y - a.y ) * to.y ) / std::max( to.x * to.x + to.y * to.y, 1e-9 ), 0.0, 1.0 );
								const DVector on = a + to * t;
								const double flFar = std::max( 0.0, std::hypot( p.x - on.x, p.y - on.y ) - ( strip[k][1] - strip[k][0] ).Length() * 0.5 );
								if ( flFar < flAway )
									flAway = flFar, z = on.z;
							}
							return z;
						};
						auto heightAt = [&]( const DVector &p ) {
							double flMine, flBig;
							const double zMine = heightOn( edges, p, flMine ), zBig = heightOn( across, p, flBig );
							const double t = std::clamp( flBig / std::max( 2.0 * half( road ), 1.0 ), 0.0, 1.0 );
							return zBig + ( zMine - zBig ) * t;
						};
						JoinSurface wall;
						wall.nSpline = roads[here.nRoad].nSpline;
						JoinSurface top = wall;
						top.bTop = true;
						top.ground = ( arm.corner[0] + arm.corner[1] ) * 0.5 + DVector( 0, 0, std::min( roads[here.nRoad].down, road.down ) );
						wall.ground = top.ground;
						for ( const Flat &piece : pieces )
						{
							const uint32_t nFirst = (uint32_t)top.vertices.size(), nCount = (uint32_t)piece.p.size();
							for ( DVector p : piece.p )
							{
								p.z = heightAt( p );
								top.vertices.push_back( p );
								top.coords.push_back( { p.x - here.position.x, p.y - here.position.y } );
							}
							for ( uint32_t k = 2; k < nCount; k++ )
								top.triangles.insert( top.triangles.end(), { nFirst, nFirst + k, nFirst + k - 1 } );
						}
						for ( size_t k = 1; k < edges.size(); k++ )
						{
							for ( int nEdge = 0; nEdge < 2; nEdge++ )
							{
								Parts parts = { { 0.0, 1.0 } };
								const DVector a = edges[k - 1][nEdge], b = edges[k][nEdge];
								for ( const Flat &one : bigger )
									takeLine( parts, a, b, one, 0.0 );
								for ( const auto &[from, to] : parts )
								{
									DVector p = a + ( b - a ) * from, q = a + ( b - a ) * to;
									p.z = heightAt( p ), q.z = heightAt( q );
									const DVector down( 0, 0, std::min( roads[here.nRoad].down, road.down ) );
									face( wall, { p, q, q + down, p + down }, edges[k][nEdge] - edges[k][1 - nEdge], p, here.along, DVector( 0, 0, 1 ) );
								}
							}
						}
						if ( !top.triangles.empty() )
							made.surfaces.push_back( std::move( top ) );
						if ( !wall.triangles.empty() )
							made.surfaces.push_back( std::move( wall ) );
						continue;
					}
					const DVector corner[2] = { arm.corner[nLow], arm.corner[!nLow] };
					const double flDown = std::min( roads[here.nRoad].down, road.down );
					top.ground = ( corner[0] + corner[1] ) * 0.5 + DVector( 0, 0, flDown );
					JoinSurface side = top;
					side.bTop = false;
					if ( flWalk > 0.0 )
						side.material = roads[here.nRoad].sideMaterial;
					// the slopes up to the sidewalk are outside of it
					const double flIn = flWalk > 0.0 ? flSlope : 0.0, flat0 = low + flIn, flat1 = high - flIn;
					const DVector from = edgeAt( flat0, 0.0 );
					// along the bigger road's edge, as it bends
					const int nParts = std::max( 1, (int)ceil( ( flat1 - flat0 ) / 256.0 ) );
					// from its far corner
					const bool bFrom = ( corner[1] - from ).Dot( out ) > ( corner[0] - from ).Dot( out );
					std::vector<DVector> kerb;
					for ( int k = 0; k <= nParts; k++ )
						kerb.push_back( edgeAt( flat0 + ( flat1 - flat0 ) * k / nParts, 0.0 ) );
					for ( int k = 0; k < nParts; k++ )
						face( top, { corner[bFrom], kerb[k], kerb[k + 1] }, up, from, here.along, out );
					face( top, { corner[bFrom], bFrom ? kerb.front() : kerb.back(), corner[!bFrom] }, up, from, here.along, out );
					for ( int k = 0; k < 2; k++ )
					{
						const DVector away = here.along * ( k ? 1.0 : -1.0 ), down( 0, 0, flDown ), kerbEnd = kerb[k ? nParts : 0];
						if ( flWalk <= 0.0 )
						{
							if ( ( kerbEnd - corner[k] ).Length() > 1.0 )
								face( side, { kerbEnd, corner[k], corner[k] + down, kerbEnd + down }, away, from, here.along, up );
							continue;
						}
						const DVector edge = edgeAt( k ? high : low, 0.0 ), outer = edgeAt( k ? high : low, flWalk ), kerbUp = here.up * here.high;
						face( side, { edge + kerbUp, outer + kerbUp, corner[k], kerbEnd }, up, from, here.along, out );
						face( side, { edge + kerbUp, edge, kerbEnd }, out * -1.0, from, here.along, up );
						face( side, { outer + kerbUp, corner[k], corner[k] + down, outer + down }, out, from, here.along, up );
					}
					made.surfaces.push_back( std::move( top ) );
					if ( !side.triangles.empty() )
						made.surfaces.push_back( std::move( side ) );
				}
				for ( int k = 0; k < 2; k++ )
					outs[legs[k].nAt][legs[k].nWay > 0] = reached[k];
				if ( pMade && flTaper > 0.0 )
				{
					const Place ends[2] = { onLeg( -flTaper ), onLeg( flTaper ) };
					for ( const Leg &leg : legs )
					{
						const double d = node[leg.nAt].d, to = d + leg.nWay * flTaper;
						made.cuts.push_back( { node[leg.nAt].nRoad, std::min( d, to ), std::max( d, to ) } );
					}
					auto pointOf = [&]( int nEnd, int nSide, double flPast, double flUp ) {
						const Place &at = ends[nEnd];
						return at.position + at.up * ( at.deck + flUp ) + at.right * ( ( at.edge[nSide] + flPast ) * ( nSide ? 1.0 : -1.0 ) );
					};
					const DVector up( 0, 0, 1 ), down( 0, 0, roads[here.nRoad].down ), from = pointOf( 0, 0, 0.0, 0.0 );
					JoinSurface top;
					top.nSpline = roads[here.nRoad].nSpline;
					top.bTop = true;
					top.ground = here.position + down;
					JoinSurface wall = top, walk = top;
					wall.bTop = false;
					walk.material = roads[here.nRoad].sideMaterial;
					walk.flRaised = here.high;
					face( top, { from, pointOf( 1, 0, 0.0, 0.0 ), pointOf( 1, 1, 0.0, 0.0 ), pointOf( 0, 1, 0.0, 0.0 ) }, up, from, here.along, here.right );
					for ( int nSide = 0; nSide < 2; nSide++ )
					{
						if ( bSide[nSide] )
							continue;
						const DVector out = here.right * ( nSide ? 1.0 : -1.0 ), a = pointOf( 0, nSide, 0.0, 0.0 ), b = pointOf( 1, nSide, 0.0, 0.0 );
						if ( here.wide[nSide] <= 0.0 )
						{
							face( wall, { a, b, b + down, a + down }, out, a, here.along, up );
							continue;
						}
						const DVector a1 = pointOf( 0, nSide, 0.0, ends[0].high ), b1 = pointOf( 1, nSide, 0.0, ends[1].high );
						const DVector a2 = pointOf( 0, nSide, ends[0].wide[nSide], ends[0].high ), b2 = pointOf( 1, nSide, ends[1].wide[nSide], ends[1].high );
						face( walk, { a1, b1, b2, a2 }, up, a1, here.along, out );
						face( walk, { a, b, b1, a1 }, out * -1.0, a, here.along, up );
						face( walk, { a2, b2, b + ( b2 - b1 ) + down, a + ( a2 - a1 ) + down }, out, a2, here.along, up );
					}
					made.surfaces.push_back( std::move( top ) );
					if ( !wall.triangles.empty() )
						made.surfaces.push_back( std::move( wall ) );
					if ( !walk.triangles.empty() )
						made.surfaces.push_back( std::move( walk ) );
				}
				if ( pOuts )
					*pOuts = std::move( outs );
				if ( pMade )
					*pMade = std::move( made );
				return true;
			};

			// junctions whose pads would run into each other along a road are one
			std::vector<uint32_t> parent( nodes.size() );
			auto root = [&]( uint32_t n ) { while ( parent[n] != n ) n = parent[n] = parent[parent[n]]; return n; };
			std::vector<std::vector<std::pair<double, std::pair<uint32_t, std::array<double, 2>>>>> along( roads.size() );
			std::vector<std::vector<std::array<double, 2>>> outs( nodes.size() ), sides( nodes.size() );
			std::vector<char> isSide( nodes.size(), 0 );
			ForEach( nodes.size(), 64, [&]( size_t n ) {
				std::vector<Arm> arms = armsOf( nodes[n] );
				reachOf( arms );
				for ( const At &at : nodes[n] )
				{
					std::array<double, 2> out = { 0.0, 0.0 };
					for ( const Arm &arm : arms )
						if ( arm.nRoad == at.nRoad && arm.d == at.d )
							out[arm.nWay > 0] = arm.flOut;
					outs[n].push_back( out );
				}
				isSide[n] = joinsSide( nodes[n], &sides[n], nullptr );
			} );
			for ( uint32_t n = 0; n < nodes.size(); n++ )
			{
				parent[n] = n;
				for ( size_t k = 0; k < nodes[n].size(); k++ )
					along[nodes[n][k].nRoad].push_back( { nodes[n][k].d, { n, outs[n][k] } } );
			}
			// one with no room for it is a pad
			auto outOf = [&]( uint32_t nRoad, const auto &at, int nWay ) {
				const uint32_t n = at.second.first;
				for ( size_t k = 0; isSide[n] && k < nodes[n].size(); k++ )
				{
					if ( nodes[n][k].nRoad == nRoad && nodes[n][k].d == at.first )
						return sides[n][k][nWay];
				}
				return at.second.second[nWay];
			};
			for ( auto &list : along )
				std::sort( list.begin(), list.end() );
			for ( bool bAgain = true; bAgain; )
			{
				bAgain = false;
				for ( uint32_t r = 0; r < along.size(); r++ )
				{
					const auto &list = along[r];
					for ( size_t k = 1; k < list.size(); k++ )
					{
						const uint32_t a = list[k - 1].second.first, b = list[k].second.first;
						if ( ( !isSide[a] && !isSide[b] ) || list[k].first - list[k - 1].first > outOf( r, list[k - 1], 1 ) + outOf( r, list[k], 0 ) + 40.0 )
							continue;
						isSide[a] = isSide[b] = 0;
						bAgain = true;
					}
				}
			}
			for ( const auto &all : along )
			{
				auto list = all;
				list.erase( std::remove_if( list.begin(), list.end(), [&]( const auto &at ) { return isSide[at.second.first] != 0; } ), list.end() );
				for ( size_t k = 1; k < list.size(); k++ )
				{
					if ( list[k].first - list[k - 1].first > list[k - 1].second.second[1] + list[k].second.second[0] + PadRoom )
						continue;
					const uint32_t a = root( list[k - 1].second.first ), b = root( list[k].second.first );
					if ( a == b )
						continue;
					parent[std::max( a, b )] = std::min( a, b );
				}
			}
			std::map<uint32_t, std::vector<uint32_t>> junctions;
			for ( uint32_t n = 0; n < nodes.size(); n++ )
				junctions[root( n )].push_back( n );

			std::vector<const std::vector<uint32_t> *> all;
			for ( const auto &[nRoot, members] : junctions )
				all.push_back( &members );
			std::vector<Made> results( all.size() );
			ForEach( all.size(), 16, [&]( size_t nJunction ) {
				const std::vector<uint32_t> &members = *all[nJunction];
				Made &result = results[nJunction];
				if ( members.size() == 1 && isSide[members[0]] )
				{
					joinsSide( nodes[members[0]], nullptr, &result );
					return;
				}
				if ( std::all_of( members.begin(), members.end(), [&]( uint32_t n ) { return carriesOn( nodes[n], nullptr ) || tapers( nodes[n] ); } ) )
				{
					for ( uint32_t n : members )
						carriesOn( nodes[n], &result );
					return;
				}
				// the stretches of each road that are in it
				struct Stretch
				{
					uint32_t nRoad;
					double d0, d1;
				};
				std::vector<Stretch> stretches;
				for ( uint32_t n : members )
				{
					for ( size_t k = 0; k < nodes[n].size(); k++ )
					{
						const At &at = nodes[n][k];
						const auto &rows = roads[at.nRoad].rows;
						Stretch s{ at.nRoad, std::max( at.d - outs[n][k][0], rows.front().flDistance ), std::min( at.d + outs[n][k][1], rows.back().flDistance ) };
						if ( s.d0 - rows.front().flDistance < 48.0 )
							s.d0 = rows.front().flDistance;
						if ( rows.back().flDistance - s.d1 < 48.0 )
							s.d1 = rows.back().flDistance;
						stretches.push_back( s );
					}
				}
				std::sort( stretches.begin(), stretches.end(), []( const Stretch &a, const Stretch &b ) { return a.nRoad != b.nRoad ? a.nRoad < b.nRoad : a.d0 < b.d0; } );
				{
					std::vector<Stretch> merged;
					for ( const Stretch &s : stretches )
					{
						if ( !merged.empty() && merged.back().nRoad == s.nRoad && s.d0 <= merged.back().d1 + PadRoom )
							merged.back().d1 = std::max( merged.back().d1, s.d1 );
						else
							merged.push_back( s );
					}
					stretches.swap( merged );
				}
				uint32_t nOwner = stretches[0].nRoad;
				for ( const Stretch &s : stretches )
				{
					if ( half( roads[s.nRoad] ) > half( roads[nOwner] ) + 1.0 )
						nOwner = s.nRoad;
				}

				// their decks, and their kerbs with the sidewalk beside each
				struct Kerb
				{
					DVector a, b, outerA, outerB;
					bool bWalk;
					// the road it's of, how far along that its ends are, and where the stretch ends
					uint32_t nStretch, nFlat;
					double dA, dB;
				};
				struct Line
				{
					uint32_t nRoad;
					DVector a, b;
				};
				std::vector<Flat> decks;
				std::vector<Kerb> kerbs;
				std::vector<Line> lines;
				double flHigh = 0.0, flDown = 0.0;
				for ( uint32_t s = 0; s < stretches.size(); s++ )
				{
					const Road &road = roads[stretches[s].nRoad];
					flHigh = std::max( flHigh, road.high ), flDown = std::min( flDown, road.down );
					if ( stretches[s].d1 - stretches[s].d0 < 1.0 )
						continue;
					result.cuts.push_back( { stretches[s].nRoad, stretches[s].d0, stretches[s].d1 } );
					std::vector<double> stops = { stretches[s].d0 };
					auto stop = [&]( double d ) {
						const int nParts = (int)ceil( ( d - stops.back() ) / 1024.0 );
						for ( const double from = stops.back(); (int)stops.size() && nParts > 0 && stops.back() < d - 1e-6; )
							stops.push_back( std::min( d, stops.back() + ( d - from ) / nParts ) );
					};
					for ( const Row &row : road.rows )
					{
						if ( row.flDistance > stretches[s].d0 + 1.0 && row.flDistance < stretches[s].d1 - 1.0 )
							stop( row.flDistance );
					}
					stop( stretches[s].d1 );
					Row last = RowAt( road.rows, stops[0] );
					auto point = [&]( const Row &row, const DVector &right, double x ) { return row.position + ( right * x + row.up * road.deckY ) * row.flRadius; };
					// across the way it goes, where it turns too sharply for one frame to do for both sides of that
					auto across = [&]( const Row &row, const DVector &way ) {
						if ( fabs( row.right.x * way.x + row.right.y * way.y ) < 0.34 )
							return row.right;
						const DVector right( way.y, -way.x, 0 );
						return right * ( roads[stretches[s].nRoad].rows[0].right.Dot( DVector( roads[stretches[s].nRoad].rows[0].tangent.y, -roads[stretches[s].nRoad].rows[0].tangent.x, 0 ) ) < 0.0 ? -1.0 : 1.0 );
					};
					DVector turned( 0, 0, 0 );
					for ( size_t k = 1; k < stops.size(); k++ )
					{
						const Row row = RowAt( road.rows, stops[k] );
						const DVector way = Normalized( DVector( row.position.x - last.position.x, row.position.y - last.position.y, 0 ), DVector( 1, 0, 0 ) );
						const DVector rightA = k > 1 ? across( last, way ) : last.right, rightB = k + 1 < stops.size() ? across( row, way ) : row.right;
						// round the outside of a sharp turn
						if ( k > 1 && turned.Dot( rightA ) < 0.98 )
						{
							for ( int nSide = 0; nSide < 2; nSide++ )
							{
								const double x = nSide ? road.deck1 : road.deck0, w = nSide ? road.wide[1] : road.wide[0];
								if ( ( rightA - turned ).Dot( way ) * x > 0.0 )
									continue;
								const double flTurn = atan2( turned.x * rightA.y - turned.y * rightA.x, turned.Dot( rightA ) );
								const int nParts = std::max( 1, (int)ceil( fabs( flTurn ) / 0.4 ) );
								const DVector middle = point( last, turned, 0.0 );
								DVector before = turned;
								for ( int part = 1; part <= nParts; part++ )
								{
									const double a = flTurn * part / nParts;
									const DVector after( turned.x * cos( a ) - turned.y * sin( a ), turned.x * sin( a ) + turned.y * cos( a ), 0 );
									const double out = x + ( nSide ? w : -w );
									const uint32_t nFlat = (uint32_t)decks.size();
									addFlat( decks, { middle, middle + before * x, middle + after * x } );
									if ( decks.size() > nFlat )
										kerbs.push_back( { middle + before * x, middle + after * x, middle + before * out, middle + after * out, w > 0.0, ~0u, nFlat, 0.0, 0.0 } );
									before = after;
								}
							}
						}
						turned = rightB;
						const DVector p[4] = { point( last, rightA, road.deck0 ), point( last, rightA, road.deck1 ), point( row, rightB, road.deck1 ), point( row, rightB, road.deck0 ) };
						lines.push_back( { stretches[s].nRoad, point( last, rightA, ( road.deck0 + road.deck1 ) * 0.5 ), point( row, rightB, ( road.deck0 + road.deck1 ) * 0.5 ) } );
						const uint32_t nFlat = (uint32_t)decks.size();
						addFlat( decks, { p[0], p[1], p[2], p[3] } );
						kerbs.push_back( { p[0], p[3], point( last, rightA, road.deck0 - road.wide[0] ), point( row, rightB, road.deck0 - road.wide[0] ), road.wide[0] > 0.0, s, nFlat, stops[k - 1], stops[k] } );
						kerbs.push_back( { p[1], p[2], point( last, rightA, road.deck1 + road.wide[1] ), point( row, rightB, road.deck1 + road.wide[1] ), road.wide[1] > 0.0, s, nFlat, stops[k - 1], stops[k] } );
						last = row;
					}
				}
				if ( decks.empty() )
					return;

				// how high the road is anywhere in it: each road's height, by how near its middle that is, so it's the only one
				// where it leaves the others. Its sidewalks are as high as it is
				auto heightAt = [&]( const DVector &p, bool bWalk = false ) {
					double flSum = 0.0, flZ = 0.0;
					for ( const Line &line : lines )
					{
						const Road &one = roads[line.nRoad];
						const DVector way = line.b - line.a;
						const double flLong2 = std::max( way.x * way.x + way.y * way.y, 1e-9 );
						const double t = std::clamp( ( ( p.x - line.a.x ) * way.x + ( p.y - line.a.y ) * way.y ) / flLong2, 0.0, 1.0 );
						const DVector on = line.a + way * t;
						const double flHalf = half( one ) + ( bWalk ? std::max( one.wide[0], one.wide[1] ) : 0.0 ), flAway = std::hypot( p.x - on.x, p.y - on.y );
						const double flIn = std::max( 0.0, 1.0 - flAway / flHalf ), flOut = 1.0 + std::max( 0.0, flAway - flHalf ) / 16.0;
						const double flWeight = flIn * flIn + 1e-3 / ( flOut * flOut * flOut * flOut );
						flSum += flWeight, flZ += flWeight * on.z;
					}
					return flZ / flSum;
				};
				auto inDecks = [&]( const DVector &p, double flDeep, const std::vector<uint32_t> &but ) {
					for ( uint32_t n = 0; n < decks.size(); n++ )
					{
						if ( p.x < decks[n].x0 || p.x > decks[n].x1 || p.y < decks[n].y0 || p.y > decks[n].y1 || std::find( but.begin(), but.end(), n ) != but.end() )
							continue;
						bool bIn = true;
						for ( size_t k = 0; bIn && k < decks[n].p.size(); k++ )
						{
							const DVector &a = decks[n].p[k], &b = decks[n].p[( k + 1 ) % decks[n].p.size()];
							bIn = turn( a, b, p ) > flDeep * std::hypot( b.x - a.x, b.y - a.y );
						}
						if ( bIn )
							return true;
					}
					return false;
				};

				// where a road ends at a node its end's corners go round to the next road's kerb each way, with a slope to a
				// narrower one's
				for ( uint32_t n : members )
				{
					std::vector<Arm> arms = armsOf( nodes[n] );
					if ( arms.size() < 2 )
						continue;
					for ( uint32_t nWidest = 0; nWidest < arms.size(); nWidest++ )
					{
						Arm widest = arms[nWidest];
						if ( std::any_of( arms.begin(), arms.end(), [&]( const Arm &other ) { return other.nWay != widest.nWay && other.nRoad == widest.nRoad && other.d == widest.d; } ) )
							continue;
						widest.flOut = 0.0;
						place( widest );
						const DVector middle = ( widest.corner[0] + widest.corner[1] ) * 0.5, way = wayOut( widest );
						const double r = half( roads[widest.nRoad] );
						for ( int k = 0; k < 2; k++ )
						{
							// the next road round from its left, or from its right
							const double flSign = k ? -1.0 : 1.0;
							double flNext = 10.0;
							const Arm *pNext = nullptr;
							for ( const Arm &other : arms )
							{
								if ( &other == &arms[nWidest] )
									continue;
								const DVector to = wayOut( other );
								double flAngle = atan2( way.x * to.y - way.y * to.x, way.Dot( to ) ) * flSign;
								if ( flAngle < 0.0 )
									flAngle += Pi * 2.0;
								if ( flAngle < flNext )
									flNext = flAngle, pNext = &other;
							}
							if ( flNext < Pi * 0.8 )
								continue;
							Arm next = *pNext;
							// once for the two of them
							const double flNarrower = r - half( roads[next.nRoad] );
							if ( flNarrower < -0.5 || ( flNarrower < 0.5 && k ) )
								continue;
							next.flOut = std::clamp( flNarrower * 2.0, 0.0, std::min( next.flLimit, 600.0 ) );
							place( next );
							const DVector first = widest.corner[k] - middle;
							const double flTurn = std::max( flNext - Pi, 0.0 ), flWide = ( widest.outer[k] - widest.corner[k] ).Length(), flNextWide = ( next.outer[1 - k] - next.corner[1 - k] ).Length();
							const bool bWalk = flWide > 1.0 && flNextWide > 1.0;
							std::vector<std::pair<DVector, DVector>> round = { { widest.corner[k], widest.outer[k] } };
							const int nParts = (int)ceil( flTurn / 0.4 );
							for ( int part = 1; part <= nParts; part++ )
							{
								const double a = flTurn * part / nParts * flSign;
								const DVector out = DVector( first.x * cos( a ) - first.y * sin( a ), first.x * sin( a ) + first.y * cos( a ), 0 );
								round.push_back( { middle + out, middle + out * ( ( r + flWide ) / r ) } );
							}
							if ( flNarrower > 2.0 )
								round.push_back( { next.corner[1 - k], next.outer[1 - k] } );
							for ( size_t part = 1; part < round.size(); part++ )
							{
								const uint32_t nFlat = (uint32_t)decks.size();
								addFlat( decks, { middle, round[part - 1].first, round[part].first } );
								if ( decks.size() > nFlat )
									kerbs.push_back( { round[part - 1].first, round[part].first, round[part - 1].second, round[part].second, bWalk, ~0u, nFlat, 0.0, 0.0 } );
							}
						}
					}
				}

				// a corner filled in where two kerbs cross
				const uint32_t nRoads = (uint32_t)decks.size(), nKerbs = (uint32_t)kerbs.size();
				for ( uint32_t i = 0; i < nKerbs; i++ )
				{
					for ( uint32_t j = i + 1; j < nKerbs; j++ )
					{
						const Kerb one = kerbs[i], two = kerbs[j];
						if ( one.nFlat == two.nFlat || ( one.nStretch == two.nStretch && one.nStretch != ~0u && ( one.b - one.a ).Dot( two.b - two.a ) > 0.0 ) )
							continue;
						const double a0 = turn( two.a, two.b, one.a ), a1 = turn( two.a, two.b, one.b ), b0 = turn( one.a, one.b, two.a ), b1 = turn( one.a, one.b, two.b );
						if ( ( a0 > 0.0 ) == ( a1 > 0.0 ) || ( b0 > 0.0 ) == ( b1 > 0.0 ) )
							continue;
						const double s = a0 / ( a0 - a1 ), t = b0 / ( b0 - b1 );
						const DVector x = one.a + ( one.b - one.a ) * s;
						if ( inDecks( x, 1.0, {} ) )
							continue;
						// the way along each that isn't in the other
						auto away = [&]( const Kerb &k, double flAt, const Kerb &other, double &flRoom ) {
							const DVector way = Normalized( DVector( k.b.x - k.a.x, k.b.y - k.a.y, 0 ), DVector( 1, 0, 0 ) );
							const bool bOn = !inDecks( x + way * 4.0, 0.25, { k.nFlat } );
							const double d = k.dA + ( k.dB - k.dA ) * flAt;
							flRoom = k.nStretch == ~0u ? ( k.b - k.a ).Length() * ( bOn ? 1.0 - flAt : flAt ) : bOn ? stretches[k.nStretch].d1 - d : d - stretches[k.nStretch].d0;
							return way * ( bOn ? 1.0 : -1.0 );
						};
						double flRoomA, flRoomB;
						const DVector u = away( one, s, two, flRoomA ), v = away( two, t, one, flRoomB );
						const double flHalfSin = ( u - v ).Length() * 0.5;
						if ( flHalfSin > 0.97 || flHalfSin < 0.02 )
							continue;
						const double flFill = std::min( { 68.0 / flHalfSin, 480.0, flRoomA, flRoomB } );
						if ( flFill < 4.0 )
							continue;
						auto outerAt = [&]( const Kerb &k, const DVector &p ) {
							const DVector way = k.b - k.a;
							const double f = ( ( p.x - k.a.x ) * way.x + ( p.y - k.a.y ) * way.y ) / std::max( way.x * way.x + way.y * way.y, 1e-9 );
							const DVector out = k.outerA - k.a + ( k.outerB - k.outerA - k.b + k.a ) * std::clamp( f, 0.0, 1.0 );
							return p + out;
						};
						// on to the pad's end where that's near
						const DVector a = x + u * ( flRoomA - flFill < 180.0 ? flRoomA : flFill ), b = x + v * ( flRoomB - flFill < 180.0 ? flRoomB : flFill );
						const uint32_t nFlat = (uint32_t)decks.size();
						addFlat( decks, { x, a, b } );
						if ( decks.size() == nFlat )
							continue;
						kerbs.push_back( { a, b, one.bWalk ? outerAt( one, a ) : a, two.bWalk ? outerAt( two, b ) : b, one.bWalk || two.bWalk, ~0u, nFlat, 0.0, 0.0 } );
					}
				}

				// the decks with nothing twice
				std::vector<Flat> road, walk;
				for ( uint32_t n = 0; n < decks.size(); n++ )
				{
					std::vector<Flat> pieces = { decks[n] };
					for ( uint32_t k = 0; k < n && !pieces.empty(); k++ )
						takeAway( pieces, decks[k] );
					road.insert( road.end(), pieces.begin(), pieces.end() );
				}

				// a level road that only passes by has its own surface there
				{
					double x0 = DBL_MAX, y0 = DBL_MAX, x1 = -DBL_MAX, y1 = -DBL_MAX;
					for ( const Flat &one : road )
						x0 = std::min( x0, one.x0 ), y0 = std::min( y0, one.y0 ), x1 = std::max( x1, one.x1 ), y1 = std::max( y1, one.y1 );
					struct Deck
					{
						uint32_t nCurve;
						std::array<DVector, 4> p;
					};
					std::vector<Deck> others;
					std::vector<uint32_t> joined;
					for ( const Stretch &s : stretches )
						joined.push_back( roads[s.nRoad].nCurve );
					const std::vector<uint32_t> own = joined;
					decksAt( x0, y0, x1, y1, [&]( const DVector ( &p )[4], uint32_t nCurve ) {
						if ( std::find( own.begin(), own.end(), nCurve ) != own.end() )
							return;
						others.push_back( { nCurve, { p[0], p[1], p[2], p[3] } } );
						// one that goes on from one of these isn't passing by
						for ( const DVector &at : { ( p[0] + p[1] ) * 0.5, ( p[2] + p[3] ) * 0.5 } )
						{
							for ( const Stretch &s : stretches )
							{
								for ( const Row *pRow : { &roads[s.nRoad].rows.front(), &roads[s.nRoad].rows.back() } )
								{
									if ( pRow->flDistance >= s.d0 - 1.0 && pRow->flDistance <= s.d1 + 1.0 && std::hypot( at.x - pRow->position.x, at.y - pRow->position.y ) < 2.0 )
										joined.push_back( nCurve );
								}
							}
						}
					} );
					// nor is one that ends in it
					uint32_t nLast = ~0u;
					for ( const Deck &deck : others )
					{
						if ( deck.nCurve == nLast )
							continue;
						const uint32_t nCurve = nLast = deck.nCurve;
						for ( const Spline &spline : curves[nCurve].pData->splines )
						{
							for ( uint32_t n : { spline.pointFirst, spline.pointFirst + spline.pointCount - 1 } )
							{
								const double *p = curves[nCurve].pData->points[n].position;
								const DVector end( p[0], p[1], 0 );
								for ( const Flat &one : road )
								{
									bool bIn = end.x > one.x0 - 32.0 && end.x < one.x1 + 32.0 && end.y > one.y0 - 32.0 && end.y < one.y1 + 32.0;
									for ( size_t k = 0; bIn && k < one.p.size(); k++ )
									{
										const DVector &u = one.p[k], &v = one.p[( k + 1 ) % one.p.size()];
										bIn = turn( u, v, end ) > -32.0 * std::hypot( v.x - u.x, v.y - u.y );
									}
									if ( bIn )
										joined.push_back( nCurve );
								}
							}
						}
					}
					for ( const Deck &deck : others )
					{
						if ( std::find( joined.begin(), joined.end(), deck.nCurve ) != joined.end() )
							continue;
						const DVector a = ( deck.p[0] + deck.p[1] ) * 0.5, way = ( deck.p[2] + deck.p[3] ) * 0.5 - a;
						const DVector middle( ( x0 + x1 ) * 0.5, ( y0 + y1 ) * 0.5, 0 );
						const double t = std::clamp( ( ( middle.x - a.x ) * way.x + ( middle.y - a.y ) * way.y ) / std::max( way.x * way.x + way.y * way.y, 1e-9 ), 0.0, 1.0 );
						const DVector at = a + way * t;
						if ( fabs( at.z - heightAt( at ) ) > 12.0 )
							continue;
						std::vector<Flat> flats;
						addFlat( flats, { deck.p[0], deck.p[1], deck.p[2], deck.p[3] } );
						for ( const Flat &flat : flats )
							takeAway( road, flat );
					}
				}

				// sidewalks along the kerbs that show
				struct Side
				{
					DVector a, b;
					bool bWalk;
				};
				std::vector<Side> sides;
				std::vector<Flat> laid;
				for ( const Kerb &kerb : kerbs )
				{
					Parts parts = { { 0.0, 1.0 } };
					for ( uint32_t n = 0; n < decks.size(); n++ )
					{
						if ( n != kerb.nFlat )
							takeLine( parts, kerb.a, kerb.b, decks[n], n >= nRoads ? -0.5 : 0.5 );
					}
					for ( const auto &[from, to] : parts )
					{
						const DVector a = kerb.a + ( kerb.b - kerb.a ) * from, b = kerb.a + ( kerb.b - kerb.a ) * to;
						if ( std::hypot( b.x - a.x, b.y - a.y ) < 1.0 )
							continue;
						if ( !kerb.bWalk )
						{
							sides.push_back( { a, b, false } );
							continue;
						}
						const DVector outA = kerb.outerA + ( kerb.outerB - kerb.outerA ) * from, outB = kerb.outerA + ( kerb.outerB - kerb.outerA ) * to;
						addFlat( laid, { a, b, outB, outA } );
					}
				}
				// nor over a road that only passes by, or one of these further along
				std::vector<Flat> passing;
				if ( !laid.empty() )
				{
					Flat box = laid[0];
					for ( const Flat &one : laid )
						box.x0 = std::min( box.x0, one.x0 ), box.y0 = std::min( box.y0, one.y0 ), box.x1 = std::max( box.x1, one.x1 ), box.y1 = std::max( box.y1, one.y1 );
					decksAt( box.x0, box.y0, box.x1, box.y1, [&]( const DVector ( &p )[4], uint32_t ) {
						// as high as this where it's nearest
						const DVector a = ( p[0] + p[1] ) * 0.5, way = ( p[2] + p[3] ) * 0.5 - a;
						const double t = std::clamp( ( ( ( box.x0 + box.x1 ) * 0.5 - a.x ) * way.x + ( ( box.y0 + box.y1 ) * 0.5 - a.y ) * way.y ) / std::max( way.x * way.x + way.y * way.y, 1e-9 ), 0.0, 1.0 );
						const DVector at = a + way * t;
						if ( fabs( at.z - heightAt( at ) ) <= PassOver )
							addFlat( passing, { p[0], p[1], p[2], p[3] } );
					} );
				}
				for ( size_t n = 0; n < laid.size(); n++ )
				{
					std::vector<Flat> pieces = { laid[n] };
					for ( size_t k = 0; k < decks.size() && !pieces.empty(); k++ )
						takeAway( pieces, decks[k] );
					for ( size_t k = 0; k < passing.size() && !pieces.empty(); k++ )
						takeAway( pieces, passing[k] );
					for ( size_t k = 0; k < n && !pieces.empty(); k++ )
						takeAway( pieces, laid[k] );
					walk.insert( walk.end(), pieces.begin(), pieces.end() );
				}
				// a side down from each edge of them with no more sidewalk past it, but where the road goes on
				std::vector<std::pair<DVector, DVector>> goesOn;
				for ( const Stretch &s : stretches )
				{
					const Road &one = roads[s.nRoad];
					for ( double d : { s.d0, s.d1 } )
					{
						if ( d <= one.rows.front().flDistance + 1.0 || d >= one.rows.back().flDistance - 1.0 )
							continue;
						const Row row = RowAt( one.rows, d );
						goesOn.push_back( { row.position + row.right * ( ( one.deck0 - one.wide[0] ) * row.flRadius ), row.position + row.right * ( ( one.deck1 + one.wide[1] ) * row.flRadius ) } );
					}
				}
				auto isEnd = [&]( const DVector &p, const DVector &q ) {
					return std::any_of( goesOn.begin(), goesOn.end(), [&]( const auto &end ) {
						const DVector way( end.second.x - end.first.x, end.second.y - end.first.y, 0 );
						const double flLong = std::max( way.Length(), 1e-6 );
						auto on = [&]( const DVector &v ) {
							const double t = ( ( v.x - end.first.x ) * way.x + ( v.y - end.first.y ) * way.y ) / flLong;
							return t > -1.0 && t < flLong + 1.0 && fabs( turn( end.first, end.second, v ) ) / flLong < 0.5;
						};
						return on( p ) && on( q );
					} );
				};
				for ( const Flat &piece : walk )
				{
					for ( size_t k = 0; k < piece.p.size(); k++ )
					{
						const DVector &a = piece.p[k], &b = piece.p[( k + 1 ) % piece.p.size()];
						const double flLong = std::hypot( b.x - a.x, b.y - a.y );
						if ( flLong < 1.0 || isEnd( a, b ) )
							continue;
						const DVector out( ( b.y - a.y ) / flLong, ( a.x - b.x ) / flLong, 0 );
						Parts parts = { { 0.0, 1.0 } };
						for ( const Flat &other : walk )
						{
							if ( &other != &piece )
								takeLine( parts, a + out * 0.5, b + out * 0.5, other, 0.0 );
						}
						for ( const auto &[from, to] : parts )
							sides.push_back( { a + ( b - a ) * to, a + ( b - a ) * from, true } );
					}
				}

				// into surfaces, a square of the map at a time
				struct Square
				{
					JoinSurface top, wall, walk, kerb;
				};
				std::map<std::pair<int64_t, int64_t>, Square> squares;
				std::string walkMaterial;
				for ( const Stretch &s : stretches )
				{
					if ( walkMaterial.empty() )
						walkMaterial = roads[s.nRoad].sideMaterial;
				}
				auto squareAt = [&]( const DVector &p ) -> Square & {
					const auto [it, bNew] = squares.insert( { { (int64_t)floor( p.x / 2048.0 ), (int64_t)floor( p.y / 2048.0 ) }, {} } );
					if ( bNew )
					{
						const DVector ground( p.x, p.y, heightAt( p ) + flDown );
						for ( JoinSurface *s : { &it->second.top, &it->second.wall, &it->second.walk, &it->second.kerb } )
							s->nSpline = roads[nOwner].nSpline, s->ground = ground;
						it->second.top.bTop = it->second.walk.bTop = true;
						it->second.walk.flRaised = flHigh;
						it->second.walk.material = it->second.kerb.material = walkMaterial;
					}
					return it->second;
				};
				auto lay = [&]( const std::vector<Flat> &pieces, double flUp, bool bWalk ) {
					// the middles of long edges that aren't straight up or down along them
					std::vector<DVector> middles;
					for ( const Flat &piece : pieces )
					{
						for ( size_t k = 0; k < piece.p.size(); k++ )
						{
							const DVector &a = piece.p[k], &b = piece.p[( k + 1 ) % piece.p.size()], at = ( a + b ) * 0.5;
							if ( std::hypot( b.x - a.x, b.y - a.y ) > 256.0 && fabs( heightAt( at, bWalk ) - ( heightAt( a, bWalk ) + heightAt( b, bWalk ) ) * 0.5 ) > 1.5 )
								middles.push_back( at );
						}
					}
					for ( const Flat &piece : pieces )
					{
						DVector middle( 0, 0, 0 );
						for ( const DVector &p : piece.p )
							middle = middle + p * ( 1.0 / piece.p.size() );
						// the others' corners along its edges are its own too where it isn't flat, or there'd be cracks
						std::vector<DVector> around;
						for ( size_t k = 0; k < piece.p.size(); k++ )
						{
							const DVector &a = piece.p[k], &b = piece.p[( k + 1 ) % piece.p.size()];
							const double flLong = std::hypot( b.x - a.x, b.y - a.y );
							if ( flLong < 0.05 )
								continue;
							around.push_back( a );
							std::vector<double> between;
							auto along = [&]( const DVector &p ) {
								const double t = ( ( p.x - a.x ) * ( b.x - a.x ) + ( p.y - a.y ) * ( b.y - a.y ) ) / flLong;
								if ( t > 0.05 && t < flLong - 0.05 && fabs( turn( a, b, p ) ) / flLong < 0.1 )
									between.push_back( t );
							};
							for ( const Flat &other : pieces )
							{
								if ( &other == &piece || other.x0 > piece.x1 + 1.0 || other.x1 < piece.x0 - 1.0 || other.y0 > piece.y1 + 1.0 || other.y1 < piece.y0 - 1.0 )
									continue;
								for ( const DVector &p : other.p )
									along( p );
							}
							for ( const DVector &p : middles )
								along( p );
							std::sort( between.begin(), between.end() );
							double flLast = 0.0;
							const double zA = heightAt( a, bWalk ), zB = heightAt( b, bWalk );
							for ( double t : between )
							{
								if ( t - flLast > 0.05 && fabs( heightAt( a + ( b - a ) * ( t / flLong ), bWalk ) - zA - ( zB - zA ) * ( t / flLong ) ) > 0.02 )
									around.push_back( a + ( b - a ) * ( t / flLong ) ), flLast = t;
							}
						}
						if ( around.size() < 3 )
							continue;
						Square &square = squareAt( middle );
						JoinSurface &s = bWalk ? square.walk : square.top;
						const uint32_t nFirst = (uint32_t)s.vertices.size();
						// from one of its corners, or its middle where those between them leave it none
						bool bFan = around.size() > piece.p.size();
						for ( size_t k = 0; bFan && k < around.size(); k++ )
						{
							bool bAll = true;
							for ( size_t j = 1; bAll && j + 1 < around.size(); j++ )
								bAll = turn( around[k], around[( k + j ) % around.size()], around[( k + j + 1 ) % around.size()] ) > 4.0;
							if ( !bAll )
								continue;
							std::rotate( around.begin(), around.begin() + k, around.end() );
							bFan = false;
						}
						if ( bFan )
							around.push_back( middle );
						for ( DVector p : around )
						{
							p.z = heightAt( p, bWalk ) + flUp;
							s.vertices.push_back( p );
							s.coords.push_back( { p.x - floor( middle.x / 2048.0 ) * 2048.0, p.y - floor( middle.y / 2048.0 ) * 2048.0 } );
						}
						const uint32_t nCount = (uint32_t)around.size() - bFan;
						for ( uint32_t k = bFan ? 0 : 1; k + ( bFan ? 0 : 1 ) < nCount; k++ )
							s.triangles.insert( s.triangles.end(), { nFirst + ( bFan ? nCount : 0 ), nFirst + ( k + 1 ) % nCount, nFirst + k } );
					}
				};
				lay( road, 0.0, false );
				lay( walk, flHigh, true );
				for ( const Side &side : sides )
				{
					Square &square = squareAt( ( side.a + side.b ) * 0.5 );
					JoinSurface &s = side.bWalk ? square.kerb : square.wall;
					DVector a = side.a, b = side.b;
					a.z = heightAt( a, side.bWalk ), b.z = heightAt( b, side.bWalk );
					const DVector up( 0, 0, side.bWalk ? flHigh : 0.0 ), down( 0, 0, flDown );
					DVector out( a.y - b.y, b.x - a.x, 0 );
					if ( !side.bWalk )
					{
						// away from the road
						const DVector to = Normalized( out, DVector( 1, 0, 0 ) );
						if ( inDecks( ( a + b ) * 0.5 + to * 2.0, 0.0, {} ) )
							out = out * -1.0;
					}
					face( s, { a + up, b + up, b + down, a + down }, out, a, Normalized( DVector( b.x - a.x, b.y - a.y, 0 ), DVector( 1, 0, 0 ) ), DVector( 0, 0, 1 ) );
				}
				result.nOwner = nOwner;
				for ( auto &[at, square] : squares )
				{
					for ( JoinSurface *s : { &square.top, &square.wall, &square.walk, &square.kerb } )
					{
						if ( !s->triangles.empty() )
							result.surfaces.push_back( std::move( *s ) );
					}
				}
			} );
			for ( Made &result : results )
			{
				for ( const auto &[nRoad, bLast, end] : result.ends )
				{
					auto &ends = made[roads[nRoad].nCurve].ends;
					ends.resize( std::max( ends.size(), (size_t)roads[nRoad].nSpline + 1 ) );
					ends[roads[nRoad].nSpline][bLast] = end;
				}
				for ( const auto &[nRoad, d0, d1] : result.cuts )
				{
					auto &cuts = made[roads[nRoad].nCurve].cuts;
					cuts.resize( std::max( cuts.size(), (size_t)roads[nRoad].nSpline + 1 ) );
					if ( d1 - d0 > 1e-3 )
						cuts[roads[nRoad].nSpline].push_back( { d0, d1 } );
				}
				for ( const auto &[nRoad, gap] : result.gaps )
				{
					auto &gaps = made[roads[nRoad].nCurve].gaps;
					gaps.resize( std::max( gaps.size(), (size_t)roads[nRoad].nSpline + 1 ) );
					gaps[roads[nRoad].nSpline].push_back( gap );
					MergeGaps( gaps[roads[nRoad].nSpline] );
				}
				for ( JoinSurface &surface : result.surfaces )
					made[roads[result.nOwner].nCurve].surfaces.push_back( std::move( surface ) );
			}
			for ( CurveJoins &curve : made )
				std::stable_sort( curve.surfaces.begin(), curve.surfaces.end(), []( const JoinSurface &a, const JoinSurface &b ) { return a.nSpline < b.nSpline; } );
		}
	}

	inline std::vector<CurveJoins> CrossingsOf( const std::vector<JoinCurve> &curves )
	{
		// roads further apart in height than this pass over each other
		const double PassOver = 64.0;
		const double Cell = 2048.0;
		struct Side
		{
			uint32_t nSection;
			double x0, x1;
		};
		struct Span
		{
			uint32_t nCurve, nSpline;
			PathPoint a, b;
		};
		std::vector<CurveJoins> made( curves.size() );
		std::vector<std::vector<Side>> sides( curves.size() );
		// each deck across, and how wide the road is with its sidewalks
		std::vector<std::pair<double, double>> decks( curves.size() ), wholes( curves.size() );
		std::vector<double> deckHeights( curves.size(), 0.0 );
		// a curve's are one after another, from firstSpan[c]
		std::vector<Span> spans;
		std::vector<size_t> firstSpan( curves.size() + 1, 0 );
		auto key = []( int64_t x, int64_t y ) { return ( (uint64_t)(uint32_t)x << 32 ) | (uint32_t)y; };
		auto cellsOf = [&]( const Span &span, double x0, double x1, auto fn ) {
			double lowX = DBL_MAX, lowY = DBL_MAX, highX = -DBL_MAX, highY = -DBL_MAX;
			for ( const PathPoint *p : { &span.a, &span.b } )
			{
				for ( double x : { x0, x1 } )
				{
					const DVector at = p->position + p->right * ( x * p->flRadius );
					lowX = std::min( lowX, at.x ), lowY = std::min( lowY, at.y ), highX = std::max( highX, at.x ), highY = std::max( highY, at.y );
				}
			}
			for ( int64_t y = (int64_t)floor( lowY / Cell ); y <= (int64_t)floor( highY / Cell ); y++ )
			{
				for ( int64_t x = (int64_t)floor( lowX / Cell ); x <= (int64_t)floor( highX / Cell ); x++ )
					fn( key( x, y ) );
			}
		};
		std::vector<std::vector<Span>> parts( curves.size() );
		detail::ForEach( curves.size(), 64, [&]( size_t nCurve ) {
			const uint32_t c = (uint32_t)nCurve;
			const JoinCurve &curve = curves[c];
			made[c].gaps.resize( curve.pData->splines.size() );
			double flDeck;
			if ( !DeckExtent( *curve.pSettings, curve.pBevel, decks[c].first, decks[c].second, flDeck ) )
				return;
			wholes[c] = decks[c];
			deckHeights[c] = flDeck;
			const std::vector<Section> sections = detail::MakeSections( *curve.pSettings, curve.pBevel );
			for ( uint32_t n = 0; n < sections.size(); n++ )
			{
				if ( !sections[n].bClosed || sections[n].material.empty() )
					continue;
				double x0 = DBL_MAX, x1 = -DBL_MAX;
				for ( const ProfilePoint &p : sections[n].points )
					x0 = std::min( x0, p.x + curve.pSettings->flOffset ), x1 = std::max( x1, p.x + curve.pSettings->flOffset );
				if ( x0 < decks[c].second - 1.0 && x1 > decks[c].first + 1.0 )
					continue;
				sides[c].push_back( { n, x0, x1 } );
				wholes[c].first = std::min( wholes[c].first, x0 ), wholes[c].second = std::max( wholes[c].second, x1 );
			}
			for ( uint32_t s = 0; s < curve.pData->splines.size(); s++ )
			{
				if ( curveops::IsCyclic( curve.pData->splines[s] ) )
					continue;
				const std::vector<PathPoint> path = Path( *curve.pData, *curve.pSettings, s );
				for ( size_t i = 1; i < path.size(); i++ )
					parts[c].push_back( { c, s, path[i - 1], path[i] } );
			}
		} );
		for ( size_t c = 0; c < curves.size(); c++ )
			firstSpan[c + 1] = firstSpan[c] + parts[c].size();
		spans.resize( firstSpan.back() );
		// each cell's spans, by cell
		std::vector<std::vector<std::pair<uint64_t, uint32_t>>> cells( curves.size() );
		detail::ForEach( curves.size(), 64, [&]( size_t c ) {
			std::copy( parts[c].begin(), parts[c].end(), spans.begin() + firstSpan[c] );
			for ( size_t n = firstSpan[c]; n < firstSpan[c + 1]; n++ )
				cellsOf( spans[n], wholes[c].first, wholes[c].second, [&]( uint64_t nCell ) { cells[c].push_back( { nCell, (uint32_t)n } ); } );
			std::vector<Span>().swap( parts[c] );
		} );
		std::vector<std::pair<uint64_t, uint32_t>> grid;
		for ( auto &part : cells )
		{
			grid.insert( grid.end(), part.begin(), part.end() );
			std::vector<std::pair<uint64_t, uint32_t>>().swap( part );
		}
		std::sort( std::execution::par, grid.begin(), grid.end() );

		// the curves at each point, and those each has one in common with
		std::vector<std::pair<uint64_t, uint32_t>> points( spans.size() * 2 );
		std::vector<std::vector<uint32_t>> meets( curves.size() );
		{
			detail::ForEach( spans.size(), 4096, [&]( size_t n ) {
				points[n * 2] = { key( llround( spans[n].a.position.x ), llround( spans[n].a.position.y ) ), spans[n].nCurve };
				points[n * 2 + 1] = { key( llround( spans[n].b.position.x ), llround( spans[n].b.position.y ) ), spans[n].nCurve };
			} );
			std::sort( std::execution::par, points.begin(), points.end() );
			points.erase( std::unique( points.begin(), points.end() ), points.end() );
			for ( size_t first = 0, last; first < points.size(); first = last )
			{
				for ( last = first + 1; last < points.size() && points[last].first == points[first].first; )
					last++;
				for ( size_t a = first; a < last; a++ )
				{
					for ( size_t b = first; b < last; b++ )
					{
						if ( a != b )
							meets[points[a].second].push_back( points[b].second );
					}
				}
			}
			detail::ForEach( curves.size(), 256, [&]( size_t c ) { std::sort( meets[c].begin(), meets[c].end() ); } );
		}

		// roads that go on from each other's ends: round a bend there one's sidewalk is over the other's deck
		struct End
		{
			uint64_t nPlace;
			uint32_t nCurve, nSpline;
			double d, z;
			DVector way;
		};
		struct GoesOn
		{
			uint32_t nSpline, nOther, nOtherSpline;
			double d, dOther;
		};
		const double Bend = 768.0;
		std::vector<std::vector<GoesOn>> goesOn( curves.size() );
		{
			std::vector<End> ends;
			for ( size_t n = 0; n < spans.size(); n++ )
			{
				const Span &span = spans[n];
				const bool bFirst = !n || spans[n - 1].nCurve != span.nCurve || spans[n - 1].nSpline != span.nSpline;
				const bool bLast = n + 1 == spans.size() || spans[n + 1].nCurve != span.nCurve || spans[n + 1].nSpline != span.nSpline;
				for ( int k = 0; k < 2; k++ )
				{
					if ( !( k ? bLast : bFirst ) )
						continue;
					const PathPoint &p = k ? span.b : span.a, &q = k ? span.a : span.b;
					const DVector way( q.position.x - p.position.x, q.position.y - p.position.y, 0 );
					ends.push_back( { key( llround( p.position.x ), llround( p.position.y ) ), span.nCurve, span.nSpline, p.flDistance, p.position.z, way * ( 1.0 / std::max( way.Length(), 1e-6 ) ) } );
				}
			}
			std::sort( ends.begin(), ends.end(), []( const End &a, const End &b ) { return a.nPlace != b.nPlace ? a.nPlace < b.nPlace : a.nCurve != b.nCurve ? a.nCurve < b.nCurve : a.nSpline != b.nSpline ? a.nSpline < b.nSpline : a.d < b.d; } );
			for ( size_t first = 0, last; first < ends.size(); first = last )
			{
				for ( last = first + 1; last < ends.size() && ends[last].nPlace == ends[first].nPlace; )
					last++;
				const auto here = std::lower_bound( points.begin(), points.end(), std::make_pair( ends[first].nPlace, 0u ) );
				if ( std::count_if( here, std::min( here + 3, points.end() ), [&]( const auto &one ) { return one.first == ends[first].nPlace; } ) > 2 )
					continue;
				for ( size_t a = first; a < last; a++ )
				{
					for ( size_t b = first; b < last; b++ )
					{
						if ( ends[a].nCurve != ends[b].nCurve && fabs( ends[a].z - ends[b].z ) <= PassOver && ends[a].way.Dot( ends[b].way ) < -0.3 )
							goesOn[ends[a].nCurve].push_back( { ends[a].nSpline, ends[b].nCurve, ends[b].nSpline, ends[a].d, ends[b].d } );
					}
				}
			}
		}

		struct Local
		{
			double along, across, z;
		};
		detail::ForEach( curves.size(), 16, [&]( size_t nCurve ) {
			if ( sides[nCurve].empty() )
				return;
			std::vector<uint32_t> near;
			std::vector<Local> polygon, clipped;
			for ( size_t n = firstSpan[nCurve]; n < firstSpan[nCurve + 1]; n++ )
			{
				const Span &span = spans[n];
				const double dx = span.b.position.x - span.a.position.x, dy = span.b.position.y - span.a.position.y;
				const double flLength = sqrt( dx * dx + dy * dy );
				if ( flLength < 1e-6 )
					continue;
				// across is to the curve's right
				const double ux = dx / flLength, uy = dy / flLength;
				const double flSign = span.a.right.x * uy - span.a.right.y * ux < 0.0 ? -1.0 : 1.0;
				near.clear();
				cellsOf( span, wholes[span.nCurve].first, wholes[span.nCurve].second, [&]( uint64_t nCell ) {
					for ( auto it = std::lower_bound( grid.begin(), grid.end(), std::make_pair( nCell, 0u ) ); it != grid.end() && it->first == nCell; ++it )
						near.push_back( it->second );
				} );
				std::sort( near.begin(), near.end() );
				near.erase( std::unique( near.begin(), near.end() ), near.end() );
				for ( uint32_t m : near )
				{
					const Span &other = spans[m];
					// one that comes back beside itself is another road there
					const bool bItself = other.nCurve == span.nCurve;
					const DVector itsWay = other.b.position - other.a.position;
					const bool bBack = itsWay.x * ux + itsWay.y * uy < -0.5 * std::hypot( itsWay.x, itsWay.y );
					if ( bItself && !bBack && other.nSpline == span.nSpline && std::max( other.a.flDistance - span.b.flDistance, span.a.flDistance - other.b.flDistance ) < Bend )
						continue;
					auto awayFrom = []( const Span &s, double d ) { return std::max( 0.0, std::max( s.a.flDistance - d, d - s.b.flDistance ) ); };
					if ( std::any_of( goesOn[nCurve].begin(), goesOn[nCurve].end(), [&]( const GoesOn &on ) {
						return on.nOther == other.nCurve && on.nSpline == span.nSpline && on.nOtherSpline == other.nSpline && awayFrom( span, on.d ) < Bend && awayFrom( other, on.dOther ) < Bend; } ) )
						continue;
					// two sidewalks on one spot: the first road's stays, or both where they meet
					const bool bMeet = bItself || std::binary_search( meets[nCurve].begin(), meets[nCurve].end(), other.nCurve );
					const auto &extent = other.nCurve < span.nCurve && !bMeet ? wholes[other.nCurve] : decks[other.nCurve];
					for ( const Side &side : sides[span.nCurve] )
					{
						polygon.clear();
						for ( const auto &[p, x] : { std::make_pair( &other.a, extent.first ), std::make_pair( &other.a, extent.second ),
								  std::make_pair( &other.b, extent.second ), std::make_pair( &other.b, extent.first ) } )
						{
							const DVector at = p->position + p->right * ( x * p->flRadius );
							const double ex = at.x - span.a.position.x, ey = at.y - span.a.position.y;
							polygon.push_back( { ex * ux + ey * uy, ( ex * uy - ey * ux ) * flSign, at.z } );
						}
						// what of it is over the sidewalk
						const double bounds[4][3] = { { 0, 1, 0.0 }, { 0, -1, -flLength }, { 1, 1, side.x0 * span.a.flRadius + 1.0 }, { 1, -1, -side.x1 * span.a.flRadius + 1.0 } };
						for ( const auto &bound : bounds )
						{
							clipped.clear();
							auto inside = [&]( const Local &p ) { return ( bound[0] ? p.across : p.along ) * bound[1] - bound[2]; };
							for ( size_t k = 0; k < polygon.size(); k++ )
							{
								const Local &p = polygon[k], &q = polygon[( k + 1 ) % polygon.size()];
								const double a = inside( p ), b = inside( q );
								if ( a >= 0.0 )
									clipped.push_back( p );
								if ( ( a >= 0.0 ) != ( b >= 0.0 ) )
								{
									const double t = a / ( a - b );
									clipped.push_back( { p.along + ( q.along - p.along ) * t, p.across + ( q.across - p.across ) * t, p.z + ( q.z - p.z ) * t } );
								}
							}
							polygon.swap( clipped );
							if ( polygon.size() < 3 )
								break;
						}
						if ( polygon.size() < 3 )
							continue;
						double flLow = DBL_MAX, flHigh = -DBL_MAX, flZ = 0.0;
						for ( const Local &p : polygon )
							flLow = std::min( flLow, p.along ), flHigh = std::max( flHigh, p.along ), flZ += p.z / polygon.size();
						const double t = ( flLow + flHigh ) * 0.5 / flLength;
						if ( fabs( span.a.position.z + ( span.b.position.z - span.a.position.z ) * t - flZ ) > PassOver )
							continue;
						const double flSpan = span.b.flDistance - span.a.flDistance;
						made[span.nCurve].gaps[span.nSpline].push_back(
							{ side.nSection, span.a.flDistance + flSpan * flLow / flLength, span.a.flDistance + flSpan * flHigh / flLength } );
					}
				}
			}
			for ( std::vector<CurveJoins::Gap> &gaps : made[nCurve].gaps )
				detail::MergeGaps( gaps );
		} );
		detail::MakePads( curves, [&]( double x0, double y0, double x1, double y1, const std::function<void( const DVector ( & )[4], uint32_t )> &fn ) {
			std::vector<uint32_t> near;
			for ( int64_t y = (int64_t)floor( y0 / Cell ); y <= (int64_t)floor( y1 / Cell ); y++ )
			{
				for ( int64_t x = (int64_t)floor( x0 / Cell ); x <= (int64_t)floor( x1 / Cell ); x++ )
				{
					const uint64_t nCell = key( x, y );
					for ( auto it = std::lower_bound( grid.begin(), grid.end(), std::make_pair( nCell, 0u ) ); it != grid.end() && it->first == nCell; ++it )
						near.push_back( it->second );
				}
			}
			std::sort( near.begin(), near.end() );
			near.erase( std::unique( near.begin(), near.end() ), near.end() );
			for ( uint32_t n : near )
			{
				const Span &span = spans[n];
				const auto &deck = decks[span.nCurve];
				auto at = [&]( const PathPoint &point, double x ) {
					return point.position + point.right * ( x * point.flRadius ) + DVector( 0, 0, deckHeights[span.nCurve] * point.flRadius );
				};
				const DVector p[4] = { at( span.a, deck.first ), at( span.a, deck.second ), at( span.b, deck.second ), at( span.b, deck.first ) };
				fn( p, span.nCurve );
			}
		}, made );
		detail::GiveWay( curves, made );
		return made;
	}
}

#endif // CURVECROSSINGS_H

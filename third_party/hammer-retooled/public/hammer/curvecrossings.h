// Where roads meet at a point they share, they stop at a pad: one flat piece of road as wide as they need, with
// sidewalks from one road's to the next's round it. Where they only cross, a road's sidewalks stop at the other's deck.
// Included at the end of curvegeometry.h

#ifndef CURVECROSSINGS_H
#define CURVECROSSINGS_H
#pragma once

#include <array>
#include <execution>
#include <map>

namespace curvegeometry
{
	namespace detail
	{
		// The pads of the roads' junctions: what each road loses to them (CurveJoins::cuts) and their surfaces
		inline void MakePads( const std::vector<JoinCurve> &curves, std::vector<CurveJoins> &made )
		{
			const double PassOver = 64.0;
			struct Road
			{
				uint32_t nCurve, nSpline;
				std::vector<Row> rows;
				double deck0, deck1, deckY;
				// each side's sidewalk: how wide, how high over the deck, how far down its side goes. 0 wide for none
				double wide[2] = {}, high = 0.0, down = 0.0;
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
					for ( const Section &section : MakeSections( *curves[c].pSettings, curves[c].pBevel ) )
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

			// how far a junction reaches along each road, to clear the others' sides
			auto reachOf = [&]( std::vector<Arm> &arms ) {
				for ( Arm &arm : arms )
				{
					const DVector way = wayOut( arm );
					double flReach = 0.0;
					for ( const Arm &other : arms )
					{
						if ( &other == &arm )
							continue;
						const DVector to = wayOut( other );
						const double flCos = way.x * to.x + way.y * to.y, flSin = fabs( way.x * to.y - way.y * to.x );
						const double wi = half( roads[arm.nRoad] ), wj = half( roads[other.nRoad] );
						if ( flCos < -0.94 )
							flReach = std::max( flReach, fabs( wi - wj ) + 16.0 );
						else
							flReach = std::max( flReach, std::min( ( wj + wi * std::max( flCos, 0.0 ) ) / std::max( flSin, 0.2 ), 3.0 * ( wi + wj ) ) + 96.0 );
					}
					arm.flOut = std::min( flReach, arm.flLimit );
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
			// junctions whose pads would run into each other along a road are one, unless that's too big for one
			std::vector<uint32_t> parent( nodes.size() );
			std::vector<std::array<double, 4>> box( nodes.size() );
			auto root = [&]( uint32_t n ) { while ( parent[n] != n ) n = parent[n] = parent[parent[n]]; return n; };
			std::vector<std::vector<std::pair<double, std::pair<uint32_t, std::array<double, 2>>>>> along( roads.size() );
			std::vector<std::vector<std::array<double, 2>>> outs( nodes.size() );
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
			} );
			for ( uint32_t n = 0; n < nodes.size(); n++ )
			{
				parent[n] = n;
				box[n] = { nodes[n][0].p.x, nodes[n][0].p.y, nodes[n][0].p.x, nodes[n][0].p.y };
				for ( size_t k = 0; k < nodes[n].size(); k++ )
					along[nodes[n][k].nRoad].push_back( { nodes[n][k].d, { n, outs[n][k] } } );
			}
			const double Biggest = 2600.0;
			for ( auto &list : along )
			{
				std::sort( list.begin(), list.end() );
				for ( size_t k = 1; k < list.size(); k++ )
				{
					if ( list[k].first - list[k - 1].first > list[k - 1].second.second[1] + list[k].second.second[0] + 64.0 )
						continue;
					const uint32_t a = root( list[k - 1].second.first ), b = root( list[k].second.first );
					if ( a == b )
						continue;
					const std::array<double, 4> both = { std::min( box[a][0], box[b][0] ), std::min( box[a][1], box[b][1] ), std::max( box[a][2], box[b][2] ), std::max( box[a][3], box[b][3] ) };
					if ( both[2] - both[0] > Biggest || both[3] - both[1] > Biggest )
						continue;
					parent[std::max( a, b )] = std::min( a, b );
					box[std::min( a, b )] = both;
				}
			}
			std::map<uint32_t, std::vector<uint32_t>> junctions;
			for ( uint32_t n = 0; n < nodes.size(); n++ )
				junctions[root( n )].push_back( n );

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
				std::vector<Cut> cuts;
				std::vector<End> ends;
				uint32_t nOwner = 0;
				std::vector<JoinSurface> surfaces;
			};

			// one road's end on another's, straight on and as wide: they meet edge to edge with no pad
			auto carriesOn = [&]( const std::vector<At> &node, Made *pMeet ) {
				const std::vector<Arm> arms = armsOf( node );
				if ( node.size() != 2 || arms.size() != 2 || arms[0].nRoad == arms[1].nRoad )
					return false;
				const Road &a = roads[arms[0].nRoad], &b = roads[arms[1].nRoad];
				const bool bSame = arms[0].nWay != arms[1].nWay;
				if ( fabs( a.deck0 - ( bSame ? b.deck0 : -b.deck1 ) ) > 1.0 || fabs( a.deck1 - ( bSame ? b.deck1 : -b.deck0 ) ) > 1.0 || fabs( a.deckY - b.deckY ) > 1.0 )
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
					pMeet->ends.push_back( { arms[k].nRoad, arms[k].nWay < 0, { up.Cross( right ) * ( k ? arms[k].nWay : -arms[k].nWay ), up } } );
				return true;
			};

			std::vector<const std::vector<uint32_t> *> all;
			for ( const auto &[nRoot, members] : junctions )
				all.push_back( &members );
			std::vector<Made> results( all.size() );
			ForEach( all.size(), 16, [&]( size_t nJunction ) {
				const std::vector<uint32_t> &members = *all[nJunction];
				Made &result = results[nJunction];
				if ( std::all_of( members.begin(), members.end(), [&]( uint32_t n ) { return carriesOn( nodes[n], nullptr ); } ) )
				{
					for ( uint32_t n : members )
						carriesOn( nodes[n], &result );
					return;
				}
				// each road from the first of its points here to the last: its ways out go from those
				std::vector<std::pair<uint32_t, std::pair<double, double>>> spans;
				std::vector<At> ats;
				for ( uint32_t n : members )
					ats.insert( ats.end(), nodes[n].begin(), nodes[n].end() );
				std::sort( ats.begin(), ats.end(), []( const At &a, const At &b ) { return a.nRoad != b.nRoad ? a.nRoad < b.nRoad : a.d < b.d; } );
				for ( const At &at : ats )
				{
					// a road that comes back round has a stretch for each time it's here
					if ( spans.empty() || spans.back().first != at.nRoad || at.d - spans.back().second.second > Biggest * 0.6 )
						spans.push_back( { at.nRoad, { at.d, at.d } } );
					spans.back().second.second = at.d;
				}
				std::vector<Arm> arms;
				for ( const auto &[nRoad, span] : spans )
				{
					const auto &rows = roads[nRoad].rows;
					// up to half way to its next junction
					double low = rows.front().flDistance, high = rows.back().flDistance;
					for ( const auto &other : along[nRoad] )
					{
						if ( other.first >= span.first && other.first <= span.second )
							continue;
						if ( other.first < span.first )
							low = std::max( low, ( other.first + span.first ) * 0.5 );
						if ( other.first > span.second )
							high = std::min( high, ( other.first + span.second ) * 0.5 );
					}
					if ( span.first - low > 1.0 )
						arms.push_back( { nRoad, -1, span.first, span.first - low, 0.0 } );
					if ( high - span.second > 1.0 )
						arms.push_back( { nRoad, 1, span.second, high - span.second, 0.0 } );
				}
				if ( arms.size() < 2 )
					return;
				reachOf( arms );

				// the outline round all the ways out's corners, each way out going on to where it leaves that
				struct Corner
				{
					DVector p;
					uint32_t nArm;
					int k;
				};
				std::vector<Corner> hull;
				auto cross = []( const DVector &o, const DVector &a, const DVector &b ) { return ( a.x - o.x ) * ( b.y - o.y ) - ( a.y - o.y ) * ( b.x - o.x ); };
				for ( int nPass = 0; nPass < 12; nPass++ )
				{
					std::vector<Corner> corners;
					for ( uint32_t a = 0; a < arms.size(); a++ )
					{
						place( arms[a] );
						for ( int k = 0; k < 2; k++ )
							corners.push_back( { arms[a].corner[k], a, k } );
					}
					std::sort( corners.begin(), corners.end(), []( const Corner &a, const Corner &b ) { return a.p.x != b.p.x ? a.p.x < b.p.x : a.p.y < b.p.y; } );
					hull.clear();
					for ( int nHalf = 0; nHalf < 2; nHalf++ )
					{
						const size_t nStart = hull.size();
						for ( const Corner &corner : corners )
						{
							while ( hull.size() >= nStart + 2 && cross( hull[hull.size() - 2].p, hull.back().p, corner.p ) <= 0.0 )
								hull.pop_back();
							hull.push_back( corner );
						}
						hull.pop_back();
						std::reverse( corners.begin(), corners.end() );
					}
					bool bMoved = false;
					for ( uint32_t a = 0; a < arms.size(); a++ )
					{
						const int nOn = (int)std::count_if( hull.begin(), hull.end(), [&]( const Corner &c ) { return c.nArm == a; } );
						const double flMost = std::min( arms[a].flLimit, 5.0 * half( roads[arms[a].nRoad] ) + 400.0 );
						if ( nOn < 2 && arms[a].flOut < flMost - 1.0 )
							arms[a].flOut = std::min( arms[a].flOut + 64.0, flMost ), bMoved = true;
					}
					if ( !bMoved )
						break;
				}
				if ( hull.size() < 3 )
					return;

				for ( const auto &[nRoad, span] : spans )
				{
					double d0 = span.first, d1 = span.second;
					for ( const Arm &arm : arms )
					{
						if ( arm.nRoad == nRoad && arm.d == ( arm.nWay < 0 ? span.first : span.second ) )
							( arm.nWay < 0 ? d0 : d1 ) = arm.d + arm.nWay * arm.flOut;
					}
					result.cuts.push_back( { nRoad, d0, d1 } );
				}

				// the widest road's, in its plain material
				uint32_t nOwner = arms[0].nRoad;
				for ( const Arm &arm : arms )
				{
					if ( half( roads[arm.nRoad] ) > half( roads[nOwner] ) + 1.0 )
						nOwner = arm.nRoad;
				}
				const Road &owner = roads[nOwner];
				DVector middle( 0, 0, 0 );
				for ( const Corner &corner : hull )
					middle = middle + corner.p * ( 1.0 / hull.size() );
				auto surface = [&]( const std::string &material, bool bTop ) {
					JoinSurface s;
					s.nSpline = owner.nSpline;
					s.material = material;
					s.bTop = bTop;
					s.ground = middle + DVector( 0, 0, owner.down );
					return s;
				};
				auto quad = []( JoinSurface &s, const DVector ( &p )[4], double flWide, double flLong ) {
					const uint32_t n = (uint32_t)s.vertices.size();
					s.vertices.insert( s.vertices.end(), p, p + 4 );
					s.coords.insert( s.coords.end(), { { 0.0, 0.0 }, { flWide, 0.0 }, { flWide, flLong }, { 0.0, flLong } } );
					s.triangles.insert( s.triangles.end(), { n, n + 1, n + 2, n, n + 2, n + 3 } );
				};
				JoinSurface top = surface( "", true ), wall = surface( "", false );
				top.vertices.push_back( middle );
				for ( const Corner &corner : hull )
					top.vertices.push_back( corner.p );
				for ( const DVector &p : top.vertices )
					top.coords.push_back( { p.x - middle.x, p.y - middle.y } );
				std::map<std::string, JoinSurface> walks;
				for ( uint32_t k = 0; k < hull.size(); k++ )
				{
					const uint32_t next = ( k + 1 ) % (uint32_t)hull.size();
					const Corner &a = hull[k], &b = hull[next];
					top.triangles.insert( top.triangles.end(), { 0, next + 1, k + 1 } );
					// a road goes on from here
					if ( a.nArm == b.nArm && a.k != b.k )
						continue;
					const Arm &one = arms[a.nArm], &two = arms[b.nArm];
					// or two side by side
					const DVector side = b.p - a.p, wayA = wayOut( one ), wayB = wayOut( two );
					const double flSide = std::max( side.Length(), 1e-6 );
					if ( ( side.y * wayA.x - side.x * wayA.y ) / flSide > 0.8 && ( side.y * wayB.x - side.x * wayB.y ) / flSide > 0.8 )
						continue;
					const Road &ra = roads[one.nRoad], &rb = roads[two.nRoad];
					const double flLong = ( b.p - a.p ).Length();
					const double flDown = std::min( ra.down, rb.down );
					const DVector down( 0, 0, flDown );
					const bool bA = ( one.outer[a.k] - a.p ).Length() > 1.0, bB = ( two.outer[b.k] - b.p ).Length() > 1.0;
					if ( !bA || !bB )
					{
						const DVector face[4] = { a.p, b.p, b.p + down, a.p + down };
						quad( wall, face, flLong, -flDown );
						continue;
					}
					// a sidewalk between theirs
					const std::string &material = ra.sideMaterial;
					auto it = walks.find( material );
					if ( it == walks.end() )
						it = walks.insert( { material, surface( material, true ) } ).first;
					const DVector up( 0, 0, ra.high ), upB( 0, 0, rb.high );
					const DVector oa = one.outer[a.k], ob = two.outer[b.k];
					const double flWide = ( oa - a.p ).Length();
					const DVector flat[4] = { a.p + up, b.p + upB, ob + upB, oa + up };
					const DVector kerb[4] = { a.p, b.p, b.p + upB, a.p + up };
					const DVector out[4] = { oa + up, ob + upB, ob + down, oa + down };
					JoinSurface &walk = it->second;
					const size_t nFirst = walk.triangles.size();
					quad( walk, flat, flLong, flWide );
					quad( walk, kerb, flLong, ra.high );
					quad( walk, out, flLong, ra.high - flDown );
					// the kerb faces the road, the rest away
					std::swap( walk.triangles[nFirst + 7], walk.triangles[nFirst + 8] );
					std::swap( walk.triangles[nFirst + 10], walk.triangles[nFirst + 11] );
				}
				result.nOwner = nOwner;
				result.surfaces.push_back( std::move( top ) );
				if ( !wall.triangles.empty() )
					result.surfaces.push_back( std::move( wall ) );
				for ( auto &[material, walk] : walks )
					result.surfaces.push_back( std::move( walk ) );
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
					if ( other.nCurve == span.nCurve )
						continue;
					// two sidewalks on one spot: the first road's stays
					const auto &extent = other.nCurve < span.nCurve ? wholes[other.nCurve] : decks[other.nCurve];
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
			// in order, with those that touch as one
			for ( std::vector<CurveJoins::Gap> &gaps : made[nCurve].gaps )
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
		} );
		detail::MakePads( curves, made );
		return made;
	}
}

#endif // CURVECROSSINGS_H

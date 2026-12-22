// Where roads meet at a point they share, they stop at a pad: one flat piece of road as wide as they need, with
// sidewalks from one road's to the next's round it. One without sidewalks joins the side of a bigger one: that
// goes on past, with its kerb down there. Where they only cross, a road's sidewalks stop at the other's deck.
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

			// how far a junction reaches along each road, to clear the others' sides and sidewalks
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
						const double flCos = way.x * to.x + way.y * to.y, flSin = std::max( fabs( way.x * to.y - way.y * to.x ), 0.2 );
						const Road &mine = roads[arm.nRoad], &theirs = roads[other.nRoad];
						const double flWalk = std::max( mine.wide[0], mine.wide[1] ), flTheirs = std::max( theirs.wide[0], theirs.wide[1] );
						const double wi = half( roads[arm.nRoad] ), wj = half( roads[other.nRoad] );
						if ( flCos < -0.94 )
							flReach = std::max( flReach, fabs( wi - wj ) + 16.0 );
						else
						{
							const double flAlong = std::max( flCos, 0.0 ), flMost = 3.0 * ( wi + wj );
							flReach = std::max( flReach, std::min( ( wj + wi * flAlong ) / flSin, flMost ) + 96.0 );
							if ( flWalk > 0.0 )
								flReach = std::max( flReach, std::min( ( wj + flTheirs + ( wi + flWalk ) * flAlong ) / flSin, flMost + flWalk + flTheirs ) + 4.0 );
						}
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
					if ( flWalk <= 0.0 && !bSlanted && d1 + 64.0 < flFurthest )
						clear( d1 + 64.0 );
					const int nLow = t[1] < t[0];
					double low = t[nLow], high = t[!nLow];
					{
						const Arm at = arm;
						const int nFar = nearTo( at.corner[1], nSide, t[1] ) > nearTo( at.corner[0], nSide, t[0] );
						double in = 0.0, past = at.flOut, tEdge;
						for ( int n = 0; n < 14; n++ )
						{
							arm.flOut = ( in + past ) * 0.5;
							place( arm );
							( nearTo( arm.corner[nFar], nSide, tEdge ) >= 0.0 ? past : in ) = arm.flOut;
						}
						low = std::min( low, tEdge ), high = std::max( high, tEdge );
						arm = at;
					}
					const double flSlope = flWalk > 0.0 || !bSlanted ? Slope : 0.0;
					low = std::min( low - flSlope, -flTaper ), high = std::max( high + flSlope, flTaper );
					if ( low < -room[0] || high > room[1] || high - low > LongestJoin )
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
					top.material = flWalk > 0.0 && !bSlanted ? roads[here.nRoad].sideMaterial : "";
					top.bTop = true;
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

			// junctions whose pads would run into each other along a road are one, unless that's too big for one
			std::vector<uint32_t> parent( nodes.size() );
			std::vector<std::array<double, 4>> box( nodes.size() );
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
				box[n] = { nodes[n][0].p.x, nodes[n][0].p.y, nodes[n][0].p.x, nodes[n][0].p.y };
				for ( size_t k = 0; k < nodes[n].size(); k++ )
					along[nodes[n][k].nRoad].push_back( { nodes[n][k].d, { n, outs[n][k] } } );
			}
			const double Biggest = 2600.0;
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
				std::vector<Corner> hull, outline;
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
					// with those that are as good as on it, as two carriageways' between them are
					outline.clear();
					for ( size_t h = 0; h < hull.size(); h++ )
					{
						const DVector from = hull[h].p, to = hull[( h + 1 ) % hull.size()].p - from;
						const double flLong = std::max( std::hypot( to.x, to.y ), 1e-6 );
						std::vector<std::pair<double, Corner>> between;
						for ( const Corner &corner : corners )
						{
							if ( std::any_of( hull.begin(), hull.end(), [&]( const Corner &on ) { return on.nArm == corner.nArm && on.k == corner.k; } ) )
								continue;
							const DVector at = corner.p - from;
							const double t = ( at.x * to.x + at.y * to.y ) / flLong;
							if ( t > 0.0 && t < flLong && fabs( at.x * to.y - at.y * to.x ) / flLong < 64.0 )
								between.push_back( { t, corner } );
						}
						std::sort( between.begin(), between.end(), []( const auto &a, const auto &b ) { return a.first < b.first; } );
						outline.push_back( hull[h] );
						for ( const auto &[t, corner] : between )
							outline.push_back( corner );
					}
					bool bMoved = false;
					for ( uint32_t a = 0; a < arms.size(); a++ )
					{
						const int nOn = (int)std::count_if( outline.begin(), outline.end(), [&]( const Corner &c ) { return c.nArm == a; } );
						const double flMost = std::min( arms[a].flLimit, 5.0 * half( roads[arms[a].nRoad] ) + 400.0 );
						if ( nOn < 2 && arms[a].flOut < flMost - 1.0 )
							arms[a].flOut = std::min( arms[a].flOut + 64.0, flMost ), bMoved = true;
					}
					if ( !bMoved )
						break;
				}
				if ( hull.size() < 3 )
					return;
				hull = outline;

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
				// where a road that isn't at the outline with both its corners goes out over it
				std::vector<std::pair<DVector, DVector>> leaves;
				for ( uint32_t a = 0; a < arms.size(); a++ )
				{
					if ( std::count_if( hull.begin(), hull.end(), [&]( const Corner &c ) { return c.nArm == a; } ) == 2 )
						continue;
					Arm at = arms[a];
					const auto &rows = roads[at.nRoad].rows;
					const double flEnd = at.nWay < 0 ? at.d - rows.front().flDistance : rows.back().flDistance - at.d;
					DVector last[3];
					for ( double d = at.flOut * 0.5; d < std::min( flEnd, at.flOut + 1536.0 ); d += 96.0 )
					{
						const bool bFirst = d == at.flOut * 0.5;
						Arm there = at;
						there.flOut = d;
						place( there );
						const DVector now[3] = { there.corner[0] * 0.9 + there.corner[1] * 0.1, ( there.corner[0] + there.corner[1] ) * 0.5, there.corner[0] * 0.1 + there.corner[1] * 0.9 };
						for ( int k = 0; k < 3; k++ )
						{
							if ( !bFirst )
								leaves.push_back( { last[k], now[k] } );
							last[k] = now[k];
						}
					}
				}
				auto isCrossed = [&]( const DVector &a, const DVector &b ) {
					return std::any_of( leaves.begin(), leaves.end(), [&]( const auto &way ) {
						return ( cross( a, b, way.first ) > 0.0 ) != ( cross( a, b, way.second ) > 0.0 ) && ( cross( way.first, way.second, a ) > 0.0 ) != ( cross( way.first, way.second, b ) > 0.0 );
					} );
				};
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
					if ( isCrossed( a.p, b.p ) )
						continue;
					auto isWhole = [&]( uint32_t nArm ) { return std::count_if( hull.begin(), hull.end(), [&]( const Corner &c ) { return c.nArm == nArm; } ) == 2; };
					if ( ( !bA && !bB ) || ( bA != bB && ( !isWhole( a.nArm ) || !isWhole( b.nArm ) ) ) )
					{
						const DVector sides[4] = { a.p, b.p, b.p + down, a.p + down };
						quad( wall, sides, flLong, -flDown );
						continue;
					}
					// a sidewalk between theirs
					const std::string &material = bA ? ra.sideMaterial : rb.sideMaterial;
					auto it = walks.find( material );
					if ( it == walks.end() )
					{
						it = walks.insert( { material, surface( material, true ) } ).first;
						it->second.flRaised = std::max( ra.high, rb.high );
					}
					// that slopes down to nothing where one has none
					if ( !bA || !bB )
					{
						const Corner &walked = bA ? a : b, &bare = bA ? b : a;
						const DVector high( 0, 0, bA ? ra.high : rb.high ), outer = ( bA ? one : two ).outer[walked.k];
						const DVector to = side * ( 1.0 / flSide ), out( to.y, -to.x, 0 ), up( 0, 0, 1 );
						face( it->second, { walked.p + high, outer + high, bare.p }, up, walked.p, to, out );
						face( it->second, { walked.p + high, walked.p, bare.p }, out * -1.0, walked.p, to, up );
						face( it->second, { outer + high, bare.p, bare.p + down, outer + down }, out, walked.p, to, up );
						continue;
					}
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

		// the curves each has a point in common with
		std::vector<std::vector<uint32_t>> meets( curves.size() );
		{
			std::vector<std::pair<uint64_t, uint32_t>> points( spans.size() * 2 );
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
					auto awayFrom = []( const Span &s, double d ) { return std::max( 0.0, std::max( s.a.flDistance - d, d - s.b.flDistance ) ); };
					if ( std::any_of( goesOn[nCurve].begin(), goesOn[nCurve].end(), [&]( const GoesOn &on ) {
						return on.nOther == other.nCurve && on.nSpline == span.nSpline && on.nOtherSpline == other.nSpline && awayFrom( span, on.d ) < Bend && awayFrom( other, on.dOther ) < Bend; } ) )
						continue;
					// two sidewalks on one spot: the first road's stays, or both where they meet
					const bool bMeet = std::binary_search( meets[nCurve].begin(), meets[nCurve].end(), other.nCurve );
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
		detail::MakePads( curves, made );
		return made;
	}
}

#endif // CURVECROSSINGS_H

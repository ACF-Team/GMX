// Where roads run into each other side by side, as a ramp leaves a freeway: the narrower gives way, its lanes painted up
// to the other's edge. Roads whose ends lie across one another's meet edge to edge, and what's left of the wider one's end
// tapers off along the narrower.
// Included by curvecrossings.h

#ifndef CURVEMERGES_H
#define CURVEMERGES_H
#pragma once

#include <array>
#include <map>

namespace curvegeometry
{
	namespace detail
	{
		inline void MergeGaps( std::vector<CurveJoins::Gap> &gaps );

		inline void GiveWay( const std::vector<JoinCurve> &curves, std::vector<CurveJoins> &made )
		{
			// roads no further apart in height than this are on each other, and going the same way when their ways' product is over that
			const double Level = 24.0, Beside = 0.9;
			// what two have to overlap by, and how far the one that gives way goes on under the other
			const double Overlap = 3.0, Under = 1.0;
			// shorter stretches aren't made of a cross-section with gaps
			const double Stub = 33.0;
			// how long a taper is for its width, and at most
			const double TaperSlope = 12.0, TaperLongest = 6000.0;
			const double Cell = 2048.0;

			// two neighbouring points of a cross-section on the deck, or down a side of it
			struct Strip
			{
				uint32_t nSection;
				double x0, x1, y0, y1, u0, u1;
				bool bTop;
			};
			struct Profile
			{
				std::vector<Strip> strips;
				std::vector<std::string> materials;
				double x0, x1, deckY, down;
				// the sidewalk or wall beside each side, and a bridge's underside
				struct Side
				{
					uint32_t nSection = ~0u;
					std::vector<ProfilePoint> points;
				};
				Side sides[2];
				uint32_t nUnder = ~0u;
				double underY = 0.0;
			};
			struct Road
			{
				uint32_t nCurve, nSpline;
				std::vector<Row> rows;
				Profile profile;
				uint32_t nFirst = 0;
			};
			struct Point
			{
				DVector p;
				double u, v;
			};
			using Piece = std::vector<Point>;
			using Quad = std::array<DVector, 4>;

			std::vector<Road> roads;
			{
				std::vector<std::vector<Road>> parts( curves.size() );
				ForEach( curves.size(), 64, [&]( size_t c ) {
					const Settings &settings = *curves[c].pSettings;
					Profile profile;
					if ( !DeckExtent( settings, curves[c].pBevel, profile.x0, profile.x1, profile.deckY ) )
						return;
					profile.down = 0.0;
					const std::vector<Section> sections = MakeSections( settings, curves[c].pBevel );
					for ( uint32_t n = 0; n < sections.size(); n++ )
					{
						const auto &points = sections[n].points;
						profile.materials.push_back( sections[n].material );
						if ( sections[n].bClosed )
						{
							double low = DBL_MAX, high = -DBL_MAX;
							for ( const ProfilePoint &p : points )
								low = std::min( low, p.x + settings.flOffset ), high = std::max( high, p.x + settings.flOffset );
							if ( !sections[n].material.empty() && ( low >= profile.x1 - 1.0 || high <= profile.x0 + 1.0 ) )
								profile.sides[low >= profile.x1 - 1.0] = { n, points };
							continue;
						}
						for ( size_t k = 1; k < points.size(); k++ )
						{
							if ( !sections[n].material.empty() && fabs( points[k].y - points[k - 1].y ) < 1e-6 && points[k].y < profile.deckY - 8.0 && fabs( points[k].x - points[k - 1].x ) > profile.x1 - profile.x0 - 1.0 )
								profile.nUnder = n, profile.underY = points[k].y;
						}
						// the deck's have their points at its height, others are left be
						std::vector<Strip> strips;
						bool bDeck = false;
						double u = 0.0;
						for ( size_t k = 1; k < points.size(); k++ )
						{
							const ProfilePoint &p = points[k - 1], &q = points[k];
							const double flWide = sqrt( ( q.x - p.x ) * ( q.x - p.x ) + ( q.y - p.y ) * ( q.y - p.y ) );
							const bool bTop = fabs( p.y - profile.deckY ) < 1e-6 && fabs( q.y - profile.deckY ) < 1e-6;
							strips.push_back( { n, p.x + settings.flOffset, q.x + settings.flOffset, p.y, q.y, u, u + flWide, bTop } );
							bDeck = bDeck || ( bTop && std::max( p.x, q.x ) + settings.flOffset > profile.x0 + 1e-3 && std::min( p.x, q.x ) + settings.flOffset < profile.x1 - 1e-3 );
							u += flWide;
						}
						if ( bDeck )
						{
							profile.strips.insert( profile.strips.end(), strips.begin(), strips.end() );
							for ( const Strip &strip : strips )
								profile.down = std::min( { profile.down, strip.y0 - profile.deckY, strip.y1 - profile.deckY } );
						}
					}
					for ( uint32_t s = 0; s < curves[c].pData->splines.size(); s++ )
					{
						const Spline &spline = curves[c].pData->splines[s];
						if ( curveops::IsCyclic( spline ) )
							continue;
						const auto samples = curveops::Evaluate( *curves[c].pData, s );
						if ( samples.size() < 2 )
							continue;
						Road road;
						road.nCurve = (uint32_t)c, road.nSpline = s;
						road.profile = profile;
						MakeFrames( road.rows, samples, settings, false );
						for ( int k = 0; k < 2 && s < made[c].ends.size(); k++ )
						{
							const CurveJoins::End &end = made[c].ends[s][k];
							if ( end.up.Length() == 0.0 )
								continue;
							TurnEnd( k ? road.rows.back() : road.rows.front(), end, k == 1 );
						}
						parts[c].push_back( std::move( road ) );
					}
				} );
				for ( std::vector<Road> &part : parts )
				{
					for ( Road &road : part )
						roads.push_back( std::move( road ) );
				}
			}
			auto cutsOf = [&]( const Road &road ) -> const std::vector<std::pair<double, double>> * {
				const auto &cuts = made[road.nCurve].cuts;
				return road.nSpline < cuts.size() && !cuts[road.nSpline].empty() ? &cuts[road.nSpline] : nullptr;
			};
			// what the junctions leave of a stretch
			using Parts = std::vector<std::pair<double, double>>;
			auto leftOf = [&]( const Road &road, double from, double to ) {
				Parts parts = { { from, to } };
				const auto *pCuts = cutsOf( road );
				for ( size_t n = 0; pCuts && n < pCuts->size(); n++ )
				{
					Parts left;
					for ( const auto &[d0, d1] : parts )
					{
						if ( std::min( d1, ( *pCuts )[n].first ) - d0 > 1e-3 )
							left.push_back( { d0, std::min( d1, ( *pCuts )[n].first ) } );
						if ( d1 - std::max( d0, ( *pCuts )[n].second ) > 1e-3 )
							left.push_back( { std::max( d0, ( *pCuts )[n].second ), d1 } );
					}
					parts.swap( left );
				}
				return parts;
			};
			auto halfOf = []( const Road &road ) { return ( road.profile.x1 - road.profile.x0 ) * 0.5; };
			auto pointAt = []( const Road &road, const Row &row, double x, double y ) { return row.position + ( row.right * x + row.up * y ) * row.flRadius; };
			auto turn = []( const DVector &o, const DVector &a, const DVector &b ) { return ( a.x - o.x ) * ( b.y - o.y ) - ( a.y - o.y ) * ( b.x - o.x ); };
			auto keyOf = [&]( double x, double y ) { return ( (uint64_t)(uint32_t)(int32_t)floor( x / Cell ) << 32 ) | (uint32_t)(int32_t)floor( y / Cell ); };

			// ends that lie across each other: they get one frame
			struct End
			{
				uint32_t nRoad;
				bool bLast;
				// out of the road, level
				DVector at, way;
			};
			struct Meeting
			{
				uint32_t nWide;
				std::vector<uint32_t> others;
				DVector through;
			};
			std::vector<End> ends;
			std::vector<Meeting> meetings;
			{
				std::vector<std::pair<uint64_t, uint32_t>> places;
				for ( uint32_t r = 0; r < roads.size(); r++ )
				{
					for ( int k = 0; k < 2; k++ )
					{
						const Road &road = roads[r];
						const Row &row = k ? road.rows.back() : road.rows.front();
						if ( road.nSpline < made[road.nCurve].ends.size() && made[road.nCurve].ends[road.nSpline][k].up.Length() > 0.0 )
							continue;
						const auto *pCuts = cutsOf( road );
						if ( pCuts && std::any_of( pCuts->begin(), pCuts->end(), [&]( const auto &cut ) { return cut.first <= row.flDistance + 1.0 && cut.second >= row.flDistance - 1.0; } ) )
							continue;
						const DVector way = Normalized( DVector( row.tangent.x, row.tangent.y, 0 ) * ( k ? 1.0 : -1.0 ), DVector( 1, 0, 0 ) );
						places.push_back( { keyOf( row.position.x, row.position.y ), (uint32_t)ends.size() } );
						ends.push_back( { r, k == 1, row.position + DVector( 0, 0, road.profile.deckY * row.flRadius ), way } );
					}
				}
				std::sort( places.begin(), places.end() );
				std::vector<std::vector<uint32_t>> across( ends.size() );
				ForEach( ends.size(), 256, [&]( size_t n ) {
					const End &end = ends[n];
					for ( int dy = -1; dy <= 1; dy++ )
					{
						for ( int dx = -1; dx <= 1; dx++ )
						{
							const uint64_t key = keyOf( end.at.x + dx * Cell, end.at.y + dy * Cell );
							for ( auto it = std::lower_bound( places.begin(), places.end(), std::make_pair( key, 0u ) ); it != places.end() && it->first == key; ++it )
							{
								const End &other = ends[it->second];
								const DVector to = other.at - end.at;
								if ( other.nRoad == end.nRoad || end.way.Dot( other.way ) > -0.95 || fabs( to.z ) > 8.0 || fabs( to.x * end.way.x + to.y * end.way.y ) > 8.0 )
									continue;
								if ( fabs( to.x * end.way.y - to.y * end.way.x ) < halfOf( roads[end.nRoad] ) + halfOf( roads[other.nRoad] ) - 8.0 )
									across[n].push_back( it->second );
							}
						}
					}
					std::sort( across[n].begin(), across[n].end() );
				} );
				auto wider = [&]( uint32_t a, uint32_t b ) {
					const double flMore = halfOf( roads[ends[a].nRoad] ) - halfOf( roads[ends[b].nRoad] );
					return fabs( flMore ) > 1.0 ? flMore > 0.0 : a < b;
				};
				for ( uint32_t n = 0; n < ends.size(); n++ )
				{
					if ( across[n].empty() || std::any_of( across[n].begin(), across[n].end(), [&]( uint32_t other ) { return wider( other, n ); } ) )
						continue;
					Meeting meeting = { n, across[n], ends[n].way };
					for ( uint32_t other : across[n] )
						meeting.through = meeting.through - ends[other].way * ( 1.0 / across[n].size() );
					meeting.through = Normalized( meeting.through, ends[n].way );
					// the decks' edges on one line, whatever slopes they come at. pLine is a point of it
					auto straighten = [&]( uint32_t nEnd, const DVector &way, const DVector *pLine ) {
						Road &road = roads[ends[nEnd].nRoad];
						Row &row = ends[nEnd].bLast ? road.rows.back() : road.rows.front();
						const DVector along = way * ( ends[nEnd].bLast ? 1.0 : -1.0 );
						const double flLevel = std::hypot( row.tangent.x, row.tangent.y );
						const DVector tangent = Normalized( DVector( along.x * flLevel, along.y * flLevel, row.tangent.z ), row.tangent );
						CurveJoins::End end = { tangent, Normalized( DVector( 0, 0, 1 ) - tangent * tangent.z, DVector( 0, 0, 1 ) ) };
						const DVector deck = row.position + end.up * ( road.profile.deckY * row.flRadius );
						if ( pLine )
							end.move = way * ( ( pLine->x - deck.x ) * way.x + ( pLine->y - deck.y ) * way.y );
						TurnEnd( row, end, ends[nEnd].bLast );
						auto &into = made[road.nCurve].ends;
						into.resize( std::max( into.size(), (size_t)road.nSpline + 1 ) );
						into[road.nSpline][ends[nEnd].bLast] = end;
						return deck;
					};
					const DVector line = straighten( n, meeting.through, nullptr );
					for ( uint32_t other : across[n] )
						straighten( other, meeting.through * -1.0, &line );
					meetings.push_back( std::move( meeting ) );
				}
			}

			// every road's rows by the squares they're in
			std::vector<uint32_t> spanRoad;
			for ( uint32_t r = 0; r < roads.size(); r++ )
			{
				roads[r].nFirst = (uint32_t)spanRoad.size();
				spanRoad.insert( spanRoad.end(), roads[r].rows.size() - 1, r );
			}
			auto deckQuad = [&]( const Road &road, const Row &a, const Row &b, double flIn ) {
				const Profile &p = road.profile;
				return Quad{ pointAt( road, a, p.x0 + flIn, p.deckY ), pointAt( road, a, p.x1 - flIn, p.deckY ), pointAt( road, b, p.x1 - flIn, p.deckY ), pointAt( road, b, p.x0 + flIn, p.deckY ) };
			};
			std::vector<std::pair<uint64_t, uint32_t>> grid;
			{
				std::vector<std::vector<std::pair<uint64_t, uint32_t>>> parts( roads.size() );
				ForEach( roads.size(), 64, [&]( size_t r ) {
					const Road &road = roads[r];
					for ( uint32_t k = 0; k + 1 < road.rows.size(); k++ )
					{
						const Quad q = deckQuad( road, road.rows[k], road.rows[k + 1], 0.0 );
						const int64_t x0 = (int64_t)floor( std::min( { q[0].x, q[1].x, q[2].x, q[3].x } ) / Cell ), x1 = (int64_t)floor( std::max( { q[0].x, q[1].x, q[2].x, q[3].x } ) / Cell );
						const int64_t y0 = (int64_t)floor( std::min( { q[0].y, q[1].y, q[2].y, q[3].y } ) / Cell ), y1 = (int64_t)floor( std::max( { q[0].y, q[1].y, q[2].y, q[3].y } ) / Cell );
						for ( int64_t y = y0; y <= y1; y++ )
						{
							for ( int64_t x = x0; x <= x1; x++ )
								parts[r].push_back( { ( (uint64_t)(uint32_t)x << 32 ) | (uint32_t)y, road.nFirst + k } );
						}
					}
				} );
				for ( auto &part : parts )
				{
					grid.insert( grid.end(), part.begin(), part.end() );
					std::vector<std::pair<uint64_t, uint32_t>>().swap( part );
				}
				std::sort( std::execution::par, grid.begin(), grid.end() );
			}

			auto areaOf = [&]( const Piece &piece ) {
				double flArea = 0.0;
				for ( size_t k = 2; k < piece.size(); k++ )
					flArea += turn( piece[0].p, piece[k - 1].p, piece[k].p ) * 0.5;
				return fabs( flArea );
			};
			// a piece's part to one side of a line
			auto sideOf = [&]( const Piece &piece, const DVector &a, const DVector &b, double flSign ) {
				Piece kept;
				for ( size_t k = 0; k < piece.size(); k++ )
				{
					const Point &u = piece[k], &v = piece[( k + 1 ) % piece.size()];
					const double du = turn( a, b, u.p ) * flSign, dv = turn( a, b, v.p ) * flSign;
					if ( du >= 0.0 )
						kept.push_back( u );
					if ( ( du > 0.0 && dv < 0.0 ) || ( du < 0.0 && dv > 0.0 ) )
					{
						const double t = du / ( du - dv );
						kept.push_back( { u.p + ( v.p - u.p ) * t, u.u + ( v.u - u.u ) * t, u.v + ( v.v - u.v ) * t } );
					}
				}
				return kept;
			};
			auto anticlockwise = [&]( Quad q ) {
				if ( turn( q[0], q[1], q[2] ) + turn( q[0], q[2], q[3] ) < 0.0 )
					std::reverse( q.begin(), q.end() );
				return q;
			};
			// pieces less a quad. How much that takes
			auto takeAway = [&]( std::vector<Piece> &pieces, const Quad &q ) {
				double flTaken = 0.0;
				std::vector<Piece> left;
				for ( Piece &piece : pieces )
				{
					Piece in = piece;
					std::vector<Piece> out;
					for ( int k = 0; k < 4 && in.size() >= 3; k++ )
					{
						if ( std::hypot( q[( k + 1 ) % 4].x - q[k].x, q[( k + 1 ) % 4].y - q[k].y ) < 1e-6 )
							continue;
						Piece past = sideOf( in, q[k], q[( k + 1 ) % 4], -1.0 );
						if ( past.size() >= 3 && areaOf( past ) > 0.5 )
							out.push_back( std::move( past ) );
						in = sideOf( in, q[k], q[( k + 1 ) % 4], 1.0 );
					}
					const double flIn = in.size() >= 3 ? areaOf( in ) : 0.0;
					if ( flIn < 0.5 )
					{
						left.push_back( std::move( piece ) );
						continue;
					}
					flTaken += flIn;
					left.insert( left.end(), out.begin(), out.end() );
				}
				pieces.swap( left );
				return flTaken;
			};
			// what's left of a line from 0 to 1 along it, less a quad
			auto takeLine = [&]( std::vector<std::pair<double, double>> &parts, const DVector &a, const DVector &b, const Quad &q ) {
				double t0 = 0.0, t1 = 1.0;
				for ( int k = 0; k < 4; k++ )
				{
					const double da = turn( q[k], q[( k + 1 ) % 4], a ), db = turn( q[k], q[( k + 1 ) % 4], b );
					if ( da < 0.0 && db < 0.0 )
						return;
					if ( da < 0.0 )
						t0 = std::max( t0, da / ( da - db ) );
					else if ( db < 0.0 )
						t1 = std::min( t1, da / ( da - db ) );
				}
				if ( t1 - t0 < 1e-6 )
					return;
				std::vector<std::pair<double, double>> left;
				for ( const auto &[from, to] : parts )
				{
					if ( std::min( to, t0 ) - from > 1e-6 )
						left.push_back( { from, std::min( to, t0 ) } );
					if ( to - std::max( from, t1 ) > 1e-6 )
						left.push_back( { std::max( from, t1 ), to } );
				}
				parts.swap( left );
			};

			// another road's deck beside a stretch
			struct Other
			{
				// drawn in a little at its sides, and whole
				Quad in, whole;
				DVector a, b;
			};
			auto wins = [&]( uint32_t a, uint32_t b ) {
				const double flMore = halfOf( roads[a] ) - halfOf( roads[b] );
				return fabs( flMore ) > 1.0 ? flMore > 0.0 : a < b;
			};
			auto beside = [&]( uint32_t nRoad, const Quad &q, const DVector &way, bool bAll, std::vector<Other> &found ) {
				found.clear();
				const double x0 = std::min( { q[0].x, q[1].x, q[2].x, q[3].x } ), x1 = std::max( { q[0].x, q[1].x, q[2].x, q[3].x } );
				const double y0 = std::min( { q[0].y, q[1].y, q[2].y, q[3].y } ), y1 = std::max( { q[0].y, q[1].y, q[2].y, q[3].y } );
				std::vector<uint32_t> near;
				for ( int64_t y = (int64_t)floor( y0 / Cell ); y <= (int64_t)floor( y1 / Cell ); y++ )
				{
					for ( int64_t x = (int64_t)floor( x0 / Cell ); x <= (int64_t)floor( x1 / Cell ); x++ )
					{
						const uint64_t key = ( (uint64_t)(uint32_t)x << 32 ) | (uint32_t)y;
						for ( auto it = std::lower_bound( grid.begin(), grid.end(), std::make_pair( key, 0u ) ); it != grid.end() && it->first == key; ++it )
						{
							if ( spanRoad[it->second] != nRoad && ( bAll || wins( spanRoad[it->second], nRoad ) ) )
								near.push_back( it->second );
						}
					}
				}
				std::sort( near.begin(), near.end() );
				near.erase( std::unique( near.begin(), near.end() ), near.end() );
				const DVector middle = ( q[0] + q[1] + q[2] + q[3] ) * 0.25;
				for ( uint32_t n : near )
				{
					const Road &road = roads[spanRoad[n]];
					const uint32_t k = n - road.nFirst;
					const Row &a = road.rows[k], &b = road.rows[k + 1];
					const DVector along = Normalized( DVector( b.position.x - a.position.x, b.position.y - a.position.y, 0 ), DVector( 1, 0, 0 ) );
					if ( fabs( along.Dot( way ) ) < Beside )
						continue;
					for ( const auto &[d0, d1] : leftOf( road, a.flDistance, b.flDistance ) )
					{
						const Row from = RowAt( road.rows, d0 ), to = RowAt( road.rows, d1 );
						Other other;
						other.whole = deckQuad( road, from, to, 0.0 );
						if ( std::max( { other.whole[0].x, other.whole[1].x, other.whole[2].x, other.whole[3].x } ) < x0 || std::min( { other.whole[0].x, other.whole[1].x, other.whole[2].x, other.whole[3].x } ) > x1 ||
							 std::max( { other.whole[0].y, other.whole[1].y, other.whole[2].y, other.whole[3].y } ) < y0 || std::min( { other.whole[0].y, other.whole[1].y, other.whole[2].y, other.whole[3].y } ) > y1 )
							continue;
						other.a = ( other.whole[0] + other.whole[1] ) * 0.5, other.b = ( other.whole[2] + other.whole[3] ) * 0.5;
						const DVector span = other.b - other.a;
						const double t = std::clamp( ( ( middle.x - other.a.x ) * span.x + ( middle.y - other.a.y ) * span.y ) / std::max( span.x * span.x + span.y * span.y, 1e-9 ), 0.0, 1.0 );
						if ( fabs( other.a.z + span.z * t - middle.z ) > Level )
							continue;
						other.in = anticlockwise( deckQuad( road, from, to, Under ) );
						other.whole = anticlockwise( other.whole );
						found.push_back( other );
					}
				}
			};
			// as high as the road it's cut off at
			auto settle = [&]( DVector &p, const std::vector<Other> &others ) {
				for ( const Other &other : others )
				{
					bool bIn = true;
					for ( int k = 0; bIn && k < 4; k++ )
					{
						const DVector &a = other.whole[k], &b = other.whole[( k + 1 ) % 4];
						bIn = turn( a, b, p ) >= -0.05 * std::hypot( b.x - a.x, b.y - a.y );
					}
					if ( !bIn )
						continue;
					const DVector span = other.b - other.a;
					p.z = other.a.z + span.z * std::clamp( ( ( p.x - other.a.x ) * span.x + ( p.y - other.a.y ) * span.y ) / std::max( span.x * span.x + span.y * span.y, 1e-9 ), 0.0, 1.0 );
					return;
				}
			};

			// a road's surfaces, by material and the square of the map they're in
			using Laid = std::map<std::tuple<std::string, bool, int64_t, int64_t>, JoinSurface>;
			auto surfaceOf = [&]( Laid &laid, const Road &road, const std::string &material, bool bTop, const DVector &p ) -> JoinSurface & {
				const auto [it, bNew] = laid.insert( { { material, bTop, (int64_t)floor( p.x / Cell ), (int64_t)floor( p.y / Cell ) }, {} } );
				if ( bNew )
				{
					it->second.nSpline = road.nSpline;
					it->second.material = material;
					it->second.bTop = bTop;
					it->second.ground = p + DVector( 0, 0, road.profile.down );
				}
				return it->second;
			};
			auto layPiece = [&]( JoinSurface &s, const Piece &piece ) {
				const uint32_t nFirst = (uint32_t)s.vertices.size();
				for ( const Point &point : piece )
				{
					s.vertices.push_back( point.p );
					s.coords.push_back( { point.u, point.v } );
				}
				for ( uint32_t k = 2; k < piece.size(); k++ )
				{
					if ( fabs( turn( piece[0].p, piece[k - 1].p, piece[k].p ) ) > 1e-3 )
						s.triangles.insert( s.triangles.end(), { nFirst, nFirst + k - 1, nFirst + k } );
				}
			};
			auto layWall = [&]( JoinSurface &s, const std::array<Point, 4> &p ) {
				const uint32_t nFirst = (uint32_t)s.vertices.size();
				for ( const Point &point : p )
				{
					s.vertices.push_back( point.p );
					s.coords.push_back( { point.u, point.v } );
				}
				s.triangles.insert( s.triangles.end(), { nFirst, nFirst + 1, nFirst + 2, nFirst, nFirst + 2, nFirst + 3 } );
			};

			struct Given
			{
				std::vector<CurveJoins::Gap> gaps;
				Laid laid;
			};
			std::vector<Given> given( roads.size() );
			ForEach( roads.size(), 16, [&]( size_t r ) {
				const Road &road = roads[r];
				if ( road.profile.strips.empty() )
					return;
				// what the junctions leave of it, row to row
				struct Span
				{
					Row a, b;
					std::vector<Other> others;
				};
				std::vector<Span> spans;
				bool bAny = false;
				for ( size_t k = 0; k + 1 < road.rows.size(); k++ )
				{
					for ( const auto &[d0, d1] : leftOf( road, road.rows[k].flDistance, road.rows[k + 1].flDistance ) )
					{
						Span span = { RowAt( road.rows, d0 ), RowAt( road.rows, d1 ), {} };
						const Quad q = deckQuad( road, span.a, span.b, 0.0 );
						const DVector way = Normalized( DVector( span.b.position.x - span.a.position.x, span.b.position.y - span.a.position.y, 0 ), DVector( 1, 0, 0 ) );
						beside( (uint32_t)r, q, way, false, span.others );
						span.others.erase( std::remove_if( span.others.begin(), span.others.end(), [&]( const Other &other ) {
							std::vector<Piece> whole = { { { q[0], 0, 0 }, { q[1], 0, 0 }, { q[2], 0, 0 }, { q[3], 0, 0 } } };
							const double flBoth = std::min( d1 - d0, std::hypot( other.b.x - other.a.x, other.b.y - other.a.y ) );
							return takeAway( whole, other.in ) < Overlap * std::max( flBoth * 0.25, 1.0 );
						} ), span.others.end() );
						bAny = bAny || !span.others.empty();
						spans.push_back( std::move( span ) );
					}
				}
				if ( !bAny )
					return;
				auto cornersOf = [&]( const Strip &strip, const Span &span ) {
					return std::array<Point, 4>{ Point{ pointAt( road, span.a, strip.x0, strip.y0 ), strip.u0 * span.a.flRadius, span.a.flDistance },
						Point{ pointAt( road, span.a, strip.x1, strip.y1 ), strip.u1 * span.a.flRadius, span.a.flDistance },
						Point{ pointAt( road, span.b, strip.x1, strip.y1 ), strip.u1 * span.b.flRadius, span.b.flDistance },
						Point{ pointAt( road, span.b, strip.x0, strip.y0 ), strip.u0 * span.b.flRadius, span.b.flDistance } };
				};
				for ( size_t first = 0, last; first < road.profile.strips.size(); first = last )
				{
					const uint32_t nSection = road.profile.strips[first].nSection;
					for ( last = first + 1; last < road.profile.strips.size() && road.profile.strips[last].nSection == nSection; )
						last++;
					std::vector<char> gives( spans.size(), 0 );
					for ( size_t n = 0; n < spans.size(); n++ )
					{
						for ( size_t k = first; k < last && !gives[n]; k++ )
						{
							const Strip &strip = road.profile.strips[k];
							const auto p = cornersOf( strip, spans[n] );
							for ( const Other &other : spans[n].others )
							{
								if ( strip.bTop )
								{
									std::vector<Piece> whole = { { p[0], p[1], p[2], p[3] } };
									gives[n] = gives[n] || takeAway( whole, other.in ) > 0.0;
									continue;
								}
								std::vector<std::pair<double, double>> parts = { { 0.0, 1.0 } };
								takeLine( parts, p[0].p, p[3].p, other.in );
								gives[n] = gives[n] || parts.size() != 1 || parts[0] != std::make_pair( 0.0, 1.0 );
							}
						}
					}
					if ( std::none_of( gives.begin(), gives.end(), []( char b ) { return b; } ) )
						continue;
					for ( size_t from = 0, to; from < spans.size(); from = to )
					{
						for ( to = from + 1; to < spans.size() && gives[to] == gives[from] && fabs( spans[to].a.flDistance - spans[to - 1].b.flDistance ) < 1e-3; )
							to++;
						if ( !gives[from] && spans[to - 1].b.flDistance - spans[from].a.flDistance < Stub )
							std::fill( gives.begin() + from, gives.begin() + to, 2 );
					}
					for ( size_t n = 0; n < spans.size(); n++ )
					{
						if ( !gives[n] )
							continue;
						const Span &span = spans[n];
						given[r].gaps.push_back( { nSection, span.a.flDistance, span.b.flDistance } );
						for ( size_t k = first; k < last; k++ )
						{
							const Strip &strip = road.profile.strips[k];
							const auto p = cornersOf( strip, span );
							const std::string &material = road.profile.materials[nSection];
							if ( strip.bTop )
							{
								std::vector<Piece> pieces = { { p[0], p[1], p[2] }, { p[0], p[2], p[3] } };
								for ( const Other &other : span.others )
									takeAway( pieces, other.in );
								for ( Piece &piece : pieces )
								{
									for ( Point &point : piece )
										settle( point.p, span.others );
									layPiece( surfaceOf( given[r].laid, road, material, true, piece[0].p ), piece );
								}
								continue;
							}
							std::vector<std::pair<double, double>> parts = { { 0.0, 1.0 } };
							for ( const Other &other : span.others )
								takeLine( parts, p[0].p, p[3].p, other.in );
							for ( const auto &[t0, t1] : parts )
							{
								auto between = []( const Point &u, const Point &v, double t ) { return Point{ u.p + ( v.p - u.p ) * t, u.u + ( v.u - u.u ) * t, u.v + ( v.v - u.v ) * t }; };
								layWall( surfaceOf( given[r].laid, road, material, false, p[0].p ), { between( p[0], p[3], t0 ), between( p[1], p[2], t0 ), between( p[1], p[2], t1 ), between( p[0], p[3], t1 ) } );
							}
						}
					}
				}
			} );

			// the tapers
			for ( const Meeting &meeting : meetings )
			{
				const Road &wide = roads[ends[meeting.nWide].nRoad];
				const Row &end = ends[meeting.nWide].bLast ? wide.rows.back() : wide.rows.front();
				std::vector<std::pair<double, double>> bare = { { wide.profile.x0, wide.profile.x1 } };
				struct Cover
				{
					uint32_t nEnd;
					double x0, x1;
				};
				std::vector<Cover> covers;
				for ( uint32_t other : meeting.others )
				{
					const Road &road = roads[ends[other].nRoad];
					const Row &row = ends[other].bLast ? road.rows.back() : road.rows.front();
					auto across = [&]( double x ) { return ( pointAt( road, row, x, 0.0 ) - end.position ).Dot( end.right ); };
					const double a = across( road.profile.x0 ), b = across( road.profile.x1 );
					covers.push_back( { other, std::min( a, b ), std::max( a, b ) } );
					std::vector<std::pair<double, double>> left;
					for ( const auto &[x0, x1] : bare )
					{
						if ( std::min( x1, covers.back().x0 ) - x0 > 2.0 )
							left.push_back( { x0, std::min( x1, covers.back().x0 ) } );
						if ( x1 - std::max( x0, covers.back().x1 ) > 2.0 )
							left.push_back( { std::max( x0, covers.back().x1 ), x1 } );
					}
					bare.swap( left );
				}
				for ( const auto &[x0, x1] : bare )
				{
					// along the wider of those it's beside
					const Cover *pBeside = nullptr;
					for ( const Cover &cover : covers )
					{
						if ( ( fabs( cover.x1 - x0 ) < 1.0 || fabs( cover.x0 - x1 ) < 1.0 ) && ( !pBeside || cover.x1 - cover.x0 > pBeside->x1 - pBeside->x0 ) )
							pBeside = &cover;
					}
					if ( !pBeside )
						continue;
					const uint32_t nRoad = ends[pBeside->nEnd].nRoad;
					const Road &road = roads[nRoad];
					const bool bLast = ends[pBeside->nEnd].bLast, bPast = fabs( pBeside->x1 - x0 ) < 1.0;
					const Row &start = bLast ? road.rows.back() : road.rows.front();
					// which of its own sides that is
					const bool bHigh = ( start.right.Dot( end.right ) > 0.0 ) == bPast;
					const double flWide = x1 - x0, flWhole = road.rows.back().flDistance - road.rows.front().flDistance, flLong = std::min( { flWide * TaperSlope, flWhole * 0.9, TaperLongest } );
					std::vector<double> stops = { 0.0 };
					for ( size_t k = 1; k + 1 < road.rows.size(); k++ )
					{
						const double d = bLast ? road.rows.back().flDistance - road.rows[road.rows.size() - 1 - k].flDistance : road.rows[k].flDistance - road.rows.front().flDistance;
						if ( d > stops.back() + 1.0 && d < flLong - 1.0 )
							stops.push_back( d );
					}
					stops.push_back( flLong );
					// not between two roads
					const bool bOutside = fabs( x0 - wide.profile.x0 ) < 1.0 || fabs( x1 - wide.profile.x1 ) < 1.0;
					const auto side = bOutside ? road.profile.sides[bHigh] : Profile::Side();
					auto rowAt = [&]( double d ) { return RowAt( road.rows, bLast ? road.rows.back().flDistance - d : road.rows.front().flDistance + d ); };
					if ( side.nSection != ~0u )
					{
						const double d0 = bLast ? road.rows.back().flDistance - flLong : road.rows.front().flDistance;
						given[nRoad].gaps.push_back( { side.nSection, d0, d0 + flLong } );
						for ( size_t k = 1; k < stops.size(); k++ )
						{
							// in the road's own order, as it's swept
							const double dA = bLast ? stops[k] : stops[k - 1], dB = bLast ? stops[k - 1] : stops[k];
							const Row a = rowAt( dA ), b = rowAt( dB );
							// but not over another road
							auto outside = [&]( const Row &row, double d ) {
								const double flOut = flWide * ( 1.0 - d / flLong ) + 4.0;
								return pointAt( road, row, bHigh ? road.profile.x1 + flOut : road.profile.x0 - flOut, road.profile.deckY );
							};
							const DVector lineA = outside( a, dA ), lineB = outside( b, dB );
							std::vector<Other> others;
							beside( nRoad, { lineA, lineA, lineB, lineB }, meeting.through, true, others );
							std::vector<std::pair<double, double>> parts = { { 0.0, 1.0 } };
							for ( const Other &other : others )
								takeLine( parts, lineA, lineB, other.whole );
							double u = 0.0;
							for ( size_t c = 0; c < side.points.size(); c++ )
							{
								const ProfilePoint &p = side.points[c], &q = side.points[( c + 1 ) % side.points.size()];
								const double flSide = sqrt( ( q.x - p.x ) * ( q.x - p.x ) + ( q.y - p.y ) * ( q.y - p.y ) );
								auto at = [&]( const Row &row, double d, const ProfilePoint &point, double flAcross ) {
									const double flOut = flWide * ( 1.0 - d / flLong ) * ( bHigh ? 1.0 : -1.0 );
									return Point{ pointAt( road, row, point.x + curves[road.nCurve].pSettings->flOffset + flOut, point.y ), flAcross * row.flRadius, row.flDistance };
								};
								for ( const auto &[t0, t1] : parts )
								{
									auto between = []( const Point &m, const Point &n, double t ) { return Point{ m.p + ( n.p - m.p ) * t, m.u + ( n.u - m.u ) * t, m.v + ( n.v - m.v ) * t }; };
									const Point pA = at( a, dA, p, u ), qA = at( a, dA, q, u + flSide ), qB = at( b, dB, q, u + flSide ), pB = at( b, dB, p, u );
									layWall( surfaceOf( given[nRoad].laid, road, road.profile.materials[side.nSection], false, a.position ), { between( pA, pB, t0 ), between( qA, qB, t0 ), between( qA, qB, t1 ), between( pA, pB, t1 ) } );
								}
								u += flSide;
							}
						}
					}
					for ( size_t k = 1; k < stops.size(); k++ )
					{
						auto edge = [&]( double d, bool bOut ) {
							const Row row = RowAt( road.rows, bLast ? road.rows.back().flDistance - d : road.rows.front().flDistance + d );
							const double flOut = bOut ? flWide * ( 1.0 - d / flLong ) : -Under * 0.5;
							const DVector p = pointAt( road, row, bHigh ? road.profile.x1 + flOut : road.profile.x0 - flOut, road.profile.deckY );
							return Point{ p, p.x - floor( start.position.x / Cell ) * Cell, p.y - floor( start.position.y / Cell ) * Cell };
						};
						const Point a = edge( stops[k - 1], false ), b = edge( stops[k - 1], true ), c = edge( stops[k], true ), d = edge( stops[k], false );
						const Quad q = { a.p, b.p, c.p, d.p };
						std::vector<Other> others;
						beside( nRoad, q, meeting.through, true, others );
						Piece whole = { a, b, c, d };
						// clockwise from above
						const bool bTurned = turn( a.p, b.p, c.p ) + turn( a.p, c.p, d.p ) > 0.0;
						if ( bTurned )
							std::reverse( whole.begin(), whole.end() );
						std::vector<Piece> pieces = { std::move( whole ) };
						for ( const Other &other : others )
							takeAway( pieces, other.in );
						for ( Piece &piece : pieces )
						{
							for ( Point &point : piece )
								settle( point.p, others );
							layPiece( surfaceOf( given[nRoad].laid, road, "", true, piece[0].p ), piece );
						}
						if ( road.profile.nUnder != ~0u )
						{
							// seen from below
							const DVector under( 0, 0, road.profile.underY - road.profile.deckY );
							std::array<Point, 4> face = { a, b, c, d };
							for ( Point &point : face )
								point.p = point.p + under;
							if ( !bTurned )
								std::reverse( face.begin(), face.end() );
							layWall( surfaceOf( given[nRoad].laid, road, road.profile.materials[road.profile.nUnder], false, a.p ), face );
						}
						std::vector<std::pair<double, double>> parts = { { 0.0, 1.0 } };
						for ( const Other &other : others )
							takeLine( parts, b.p, c.p, other.in );
						if ( side.nSection != ~0u )
							parts.clear();
						const DVector down( 0, 0, road.profile.down );
						for ( const auto &[t0, t1] : parts )
						{
							const DVector p = b.p + ( c.p - b.p ) * t0, r = b.p + ( c.p - b.p ) * t1;
							const double flSpan = ( r - p ).Length();
							std::array<Point, 4> wall = { Point{ p, 0, 0 }, Point{ p + down, -road.profile.down, 0 }, Point{ r + down, -road.profile.down, flSpan }, Point{ r, 0, flSpan } };
							// out from the road
							const DVector out = b.p - a.p, face = ( wall[2].p - wall[0].p ).Cross( wall[1].p - wall[0].p );
							if ( face.Dot( out ) < 0.0 )
								std::swap( wall[1], wall[3] );
							layWall( surfaceOf( given[nRoad].laid, road, "", false, p ), wall );
						}
					}
				}
			}

			for ( size_t r = 0; r < roads.size(); r++ )
			{
				CurveJoins &into = made[roads[r].nCurve];
				if ( !given[r].gaps.empty() )
				{
					into.gaps.resize( std::max( into.gaps.size(), (size_t)roads[r].nSpline + 1 ) );
					auto &gaps = into.gaps[roads[r].nSpline];
					gaps.insert( gaps.end(), given[r].gaps.begin(), given[r].gaps.end() );
					MergeGaps( gaps );
				}
				for ( auto &[key, surface] : given[r].laid )
				{
					if ( !surface.triangles.empty() )
						into.surfaces.push_back( std::move( surface ) );
				}
			}
			for ( CurveJoins &curve : made )
				std::stable_sort( curve.surfaces.begin(), curve.surfaces.end(), []( const JoinSurface &a, const JoinSurface &b ) { return a.nSpline < b.nSpline; } );
		}
	}
}

#endif // CURVEMERGES_H

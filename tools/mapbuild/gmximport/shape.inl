	// a draped road's points are no further apart than this
	const double DrapeMetres = 30.0;
	// What the road rules can set for all roads, before their first rule (ShapeValue)
	// roads' height over the ground, in units
	double RoadLift = 4.0;
	// how far along a road its heights are smoothed (a Gaussian's sigma), as roads are graded rather than following every
	// bump in the ground
	double RoadSmoothMetres = 40.0;
	// roads running side by side closer than this are at one height
	double BesideMetres = 8.0;
	// the room a bridge leaves over a road it crosses, deck to deck less the bridge's own thickness
	double ClearanceMetres = 5.5;
	// how steeply roads climb to a bridge lifted for that
	double RampGrade = 0.06;
	// how far apart a divided road's carriageways can be
	double DividedMetres = 40.0;
	// what's left between two
	double MedianMetres = 0.6;
	// no road goes under bridges for longer than this
	double UnderpassMetres = 250.0;
	// a smooth road turns no more than this from one point to the next, and not at all at a corner sharper than that. Its
	// points are no nearer than so many metres
	double SmoothDegrees = 3.0, CornerDegrees = 45.0, SmoothMetres = 4.0;


	// Runs fn( i ) for i in [0, n) on every core
	template <typename Fn>
	void ParallelFor( size_t n, Fn fn )
	{
		const size_t nThreads = std::max<size_t>( 1, std::min<size_t>( std::thread::hardware_concurrency(), n / 64 + 1 ) );
		std::vector<std::thread> threads;
		for ( size_t t = 0; t < nThreads; t++ )
		{
			threads.emplace_back( [&, t]() {
				for ( size_t i = t; i < n; i += nThreads )
					fn( i );
			} );
		}
		for ( std::thread &thread : threads )
			thread.join();
	}

	// ParallelFor for a few big ones, a thread takes the next as it's done with one
	template <class Fn>
	void ParallelEach( size_t n, Fn fn )
	{
		std::atomic<size_t> nNext{ 0 };
		std::vector<std::thread> threads;
		for ( size_t t = 0; t < std::max<size_t>( 1, std::min<size_t>( std::thread::hardware_concurrency(), n ) ); t++ )
		{
			threads.emplace_back( [&] {
				for ( size_t i; ( i = nNext++ ) < n; )
					fn( i );
			} );
		}
		for ( std::thread &thread : threads )
			thread.join();
	}

	// Roads running side by side at one height: each point's is averaged with the road's beside it there, less so
	// past half of BesideMetres apart. Carriageways draped across a slope are at different heights where they touch
	// otherwise. With bKeepShared, points that roads share stay as they are
	void LevelBeside( std::vector<Road> &roads, const georef::Place &place, bool bKeepShared )
	{
		std::unordered_map<uint64_t, int> shared;
		auto spot = []( const DVector &p ) { return ( (uint64_t)(uint32_t)(int32_t)llround( p.x * 4.0 ) << 32 ) | (uint32_t)(int32_t)llround( p.y * 4.0 ); };
		if ( bKeepShared )
		{
			for ( const Road &road : roads )
			{
				for ( const DVector &point : road.points )
					shared[spot( point )]++;
			}
		}
		const double flReach = georef::Units( place, BesideMetres ), flCell = 4096.0;
		auto cell = []( double x, double y ) { return ( (uint64_t)(uint32_t)(int32_t)floor( x ) << 32 ) | (uint32_t)(int32_t)floor( y ); };
		std::vector<double> half( roads.size() );
		double flWidest = 0.0;
		std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint32_t>>> grid;
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			half[r] = georef::Units( place, roads[r].rule.flWidth ) * 0.5;
			if ( roads[r].bBridge )
				continue;
			flWidest = std::max( flWidest, half[r] );
			for ( uint32_t k = 0; k + 1 < roads[r].points.size(); k++ )
			{
				const DVector &a = roads[r].points[k], &b = roads[r].points[k + 1];
				for ( double x = floor( std::min( a.x, b.x ) / flCell ); x <= floor( std::max( a.x, b.x ) / flCell ); x++ )
				{
					for ( double y = floor( std::min( a.y, b.y ) / flCell ); y <= floor( std::max( a.y, b.y ) / flCell ); y++ )
						grid[cell( x, y )].push_back( { r, k } );
				}
			}
		}
		std::vector<std::vector<double>> levelled( roads.size() );
		ParallelFor( roads.size(), [&]( size_t nRoad ) {
			const uint32_t r = (uint32_t)nRoad;
			const Road &road = roads[r];
			levelled[r].resize( road.points.size() );
			for ( uint32_t k = 0; k < road.points.size(); k++ )
			{
				const DVector &at = road.points[k];
				levelled[r][k] = at.z;
				if ( road.bBridge || ( bKeepShared && ( k == 0 || k + 1 == road.points.size() || shared.at( spot( at ) ) > 1 ) ) )
					continue;
				DVector along = road.points[std::min<size_t>( k + 1, road.points.size() - 1 )] - road.points[k ? k - 1 : 0];
				along.z = 0;
				if ( along.Length() < 1e-9 )
					continue;
				along = along * ( 1.0 / along.Length() );
				// the nearest road alongside, by the gap between the two's decks
				const double flFar = half[r] + flWidest + flReach;
				double flGap = flReach, flBeside = 0.0;
				for ( double x = floor( ( at.x - flFar ) / flCell ); x <= floor( ( at.x + flFar ) / flCell ); x++ )
				{
					for ( double y = floor( ( at.y - flFar ) / flCell ); y <= floor( ( at.y + flFar ) / flCell ); y++ )
					{
						auto found = grid.find( cell( x, y ) );
						if ( found == grid.end() )
							continue;
						for ( const auto &[nOther, nPoint] : found->second )
						{
							if ( nOther == r )
								continue;
							const Road &other = roads[nOther];
							const DVector &a = other.points[nPoint], &b = other.points[nPoint + 1];
							DVector span = b - a;
							span.z = 0;
							const double flLength = span.Length();
							if ( flLength < 1e-9 || fabs( span.Dot( along ) ) < 0.5 * flLength )
								continue;
							const double t = ( ( at.x - a.x ) * span.x + ( at.y - a.y ) * span.y ) / ( flLength * flLength );
							if ( t < 0.0 || t > 1.0 )
								continue;
							const double dx = a.x + span.x * t - at.x, dy = a.y + span.y * t - at.y;
							const double flApart = sqrt( dx * dx + dy * dy ), flBetween = flApart - half[r] - half[nOther];
							// not the road it carries on as, or one it has only just parted from
							if ( flApart < flReach * 0.125 )
								continue;
							if ( flBetween < flGap )
							{
								flGap = flBetween;
								// over the ground both, whatever their profiles' heights
								flBeside = a.z + ( b.z - a.z ) * t - other.flMiddle + road.flMiddle;
							}
						}
					}
				}
				if ( flGap < flReach )
					levelled[r][k] = at.z + ( flBeside - at.z ) * 0.5 * std::clamp( 2.0 - 2.0 * flGap / flReach, 0.0, 1.0 );
			}
		} );
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			for ( uint32_t k = 0; k < roads[r].points.size(); k++ )
				roads[r].points[k].z = levelled[r][k];
		}
	}

	// Where two roads' decks overlap along their way at about one height (a ramp and the road it leaves), the narrower
	// goes a little under the wider. Points that roads share stay as they are
	void TuckUnder( std::vector<Road> &roads, const georef::Place &place )
	{
		// how far under, and the difference in height it still moves whole
		const double flUnder = 4.0, flWhole = 24.0;
		const double flCell = 4096.0, flParted = georef::Units( place, BesideMetres ) * 0.125;
		auto cell = []( double x, double y ) { return ( (uint64_t)(uint32_t)(int32_t)floor( x ) << 32 ) | (uint32_t)(int32_t)floor( y ); };
		auto spot = []( const DVector &p ) { return ( (uint64_t)(uint32_t)(int32_t)llround( p.x * 4.0 ) << 32 ) | (uint32_t)(int32_t)llround( p.y * 4.0 ); };
		std::unordered_map<uint64_t, int> shared;
		std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint32_t>>> grid;
		std::vector<double> half( roads.size() );
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			half[r] = georef::Units( place, roads[r].rule.flWidth ) * 0.5;
			for ( uint32_t k = 0; k < roads[r].points.size(); k++ )
			{
				const DVector &a = roads[r].points[k];
				shared[spot( a )]++;
				if ( k + 1 == roads[r].points.size() )
					continue;
				// in every cell its deck reaches
				const DVector &b = roads[r].points[k + 1];
				for ( double x = floor( ( std::min( a.x, b.x ) - half[r] ) / flCell ); x <= floor( ( std::max( a.x, b.x ) + half[r] ) / flCell ); x++ )
				{
					for ( double y = floor( ( std::min( a.y, b.y ) - half[r] ) / flCell ); y <= floor( ( std::max( a.y, b.y ) + half[r] ) / flCell ); y++ )
						grid[cell( x, y )].push_back( { r, k } );
				}
			}
		}
		std::vector<std::vector<double>> tucked( roads.size() );
		ParallelFor( roads.size(), [&]( size_t nRoad ) {
			const uint32_t r = (uint32_t)nRoad;
			const Road &road = roads[r];
			tucked[r].resize( road.points.size() );
			for ( uint32_t k = 0; k < road.points.size(); k++ )
			{
				const DVector &at = road.points[k];
				tucked[r][k] = at.z;
				if ( shared.at( spot( at ) ) > 1 )
					continue;
				DVector along = road.points[std::min<size_t>( k + 1, road.points.size() - 1 )] - road.points[k ? k - 1 : 0];
				along.z = 0;
				if ( along.Length() < 1e-9 )
					continue;
				along = along * ( 1.0 / along.Length() );
				const DVector across( along.y, -along.x, 0 );
				double flWidest = 0.0;
				uint32_t nWidest = 0;
				for ( double x = floor( ( at.x - half[r] ) / flCell ); x <= floor( ( at.x + half[r] ) / flCell ); x++ )
				{
					for ( double y = floor( ( at.y - half[r] ) / flCell ); y <= floor( ( at.y + half[r] ) / flCell ); y++ )
					{
						auto found = grid.find( cell( x, y ) );
						if ( found == grid.end() )
							continue;
						for ( const auto &[nOther, nPoint] : found->second )
						{
							// the widest there, the first of two as wide
							const double flHalf = half[nOther];
							if ( nOther == r || flHalf < half[r] || ( flHalf == half[r] && nOther > r ) || flHalf < flWidest || ( flHalf == flWidest && nOther > nWidest ) )
								continue;
							const DVector &a = roads[nOther].points[nPoint], &b = roads[nOther].points[nPoint + 1];
							DVector span = b - a;
							span.z = 0;
							const double flLength = span.Length();
							if ( flLength < 1e-9 || fabs( span.Dot( along ) ) < 0.8 * flLength )
								continue;
							const double t = ( ( at.x - a.x ) * span.x + ( at.y - a.y ) * span.y ) / ( flLength * flLength );
							if ( t < 0.0 || t > 1.0 )
								continue;
							const double flApart = fabs( ( a.x + span.x * t - at.x ) * across.x + ( a.y + span.y * t - at.y ) * across.y );
							if ( flApart < flParted || flApart > half[r] + flHalf )
								continue;
							const double flOff = a.z + ( b.z - a.z ) * t - roads[nOther].flMiddle + road.flMiddle - flUnder - at.z;
							const double flMove = std::clamp( 2.0 - fabs( flOff ) / flWhole, 0.0, 1.0 );
							if ( flMove <= 0.0 )
								continue;
							flWidest = flHalf, nWidest = nOther;
							tucked[r][k] = at.z + flOff * flMove;
						}
					}
				}
			}
		} );
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			for ( uint32_t k = 0; k < roads[r].points.size(); k++ )
				roads[r].points[k].z = tucked[r][k];
		}
	}

	// Bridges lifted to clear the roads they cross, the lowest layer's first: a bridge over a road or over a bridge on a
	// lower layer, and of two on one layer the higher one. The lift
	// is level over the road under it and falls away at RampGrade along the bridge and on along every road that meets
	// it, so they still meet
	void LiftBridges( std::vector<Road> &roads, const georef::Place &place )
	{
		const double flCell = 4096.0;
		auto cell = []( double x, double y ) { return ( (uint64_t)(uint32_t)(int32_t)floor( x ) << 32 ) | (uint32_t)(int32_t)floor( y ); };
		auto spot = []( const DVector &p ) { return ( (uint64_t)(uint32_t)(int32_t)llround( p.x * 4.0 ) << 32 ) | (uint32_t)(int32_t)llround( p.y * 4.0 ); };
		auto layer = []( const Road &road ) {
			const std::string &text = roadrules::TagOf( road.tags, "layer" );
			return text.empty() ? ( road.bBridge ? 1.0 : 0.0 ) : atof( text.c_str() );
		};
		std::vector<std::vector<double>> along( roads.size() ), lift( roads.size() );
		std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint32_t>>> grid, shared;
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			const std::vector<DVector> &points = roads[r].points;
			along[r].assign( points.size(), 0.0 );
			lift[r].assign( points.size(), 0.0 );
			for ( uint32_t k = 0; k < points.size(); k++ )
			{
				shared[spot( points[k] )].push_back( { r, k } );
				if ( !k )
					continue;
				const DVector &a = points[k - 1], &b = points[k];
				along[r][k] = along[r][k - 1] + sqrt( ( b.x - a.x ) * ( b.x - a.x ) + ( b.y - a.y ) * ( b.y - a.y ) );
				for ( double x = floor( std::min( a.x, b.x ) / flCell ); x <= floor( std::max( a.x, b.x ) / flCell ); x++ )
				{
					for ( double y = floor( std::min( a.y, b.y ) / flCell ); y <= floor( std::max( a.y, b.y ) / flCell ); y++ )
						grid[cell( x, y )].push_back( { r, k - 1 } );
				}
			}
		}
		// a lift so high at a point so far along a road, level so far either way
		struct Lift
		{
			uint32_t nRoad;
			double flAt, flLevel, flHigh;
		};
		std::vector<Lift> lifts;
		struct Crossing
		{
			double flLayer;
			uint32_t nBridge, nPoint;
			double t;
			uint32_t nOther, nOtherPoint;
			double s;
		};
		std::vector<Crossing> crossings;
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			const Road &bridge = roads[r];
			if ( !bridge.bBridge )
				continue;
			for ( uint32_t k = 0; k + 1 < bridge.points.size(); k++ )
			{
				const DVector &a = bridge.points[k], &b = bridge.points[k + 1];
				for ( double x = floor( std::min( a.x, b.x ) / flCell ); x <= floor( std::max( a.x, b.x ) / flCell ); x++ )
				{
					for ( double y = floor( std::min( a.y, b.y ) / flCell ); y <= floor( std::max( a.y, b.y ) / flCell ); y++ )
					{
						auto found = grid.find( cell( x, y ) );
						if ( found == grid.end() )
							continue;
						for ( const auto &[nOther, nPoint] : found->second )
						{
							const Road &other = roads[nOther];
							if ( nOther == r || ( other.bBridge && layer( other ) > layer( bridge ) ) )
								continue;
							const DVector &c = other.points[nPoint], &d = other.points[nPoint + 1];
							const double rx = b.x - a.x, ry = b.y - a.y, sx = d.x - c.x, sy = d.y - c.y;
							const double flDenom = rx * sy - ry * sx;
							if ( fabs( flDenom ) < 1e-9 )
								continue;
							const double t = ( ( c.x - a.x ) * sy - ( c.y - a.y ) * sx ) / flDenom, s = ( ( c.x - a.x ) * ry - ( c.y - a.y ) * rx ) / flDenom;
							if ( t < 0.0 || t > 1.0 || s < 0.0 || s > 1.0 )
								continue;
							// where they share a point they meet: that's no crossing
							const DVector at = a + ( b - a ) * t;
							bool bMeet = false;
							for ( const DVector *pPoint : { &a, &b } )
							{
								for ( const DVector *pOther : { &c, &d } )
									bMeet = bMeet || ( spot( *pPoint ) == spot( *pOther ) && fabs( pPoint->x - at.x ) + fabs( pPoint->y - at.y ) < 64.0 );
							}
							if ( bMeet )
								continue;
							if ( other.bBridge && layer( other ) == layer( bridge ) )
							{
								const double flOver = a.z + ( b.z - a.z ) * t - bridge.flMiddle, flUnder = c.z + ( d.z - c.z ) * s - other.flMiddle;
								if ( flOver < flUnder || ( flOver == flUnder && r < nOther ) )
									continue;
							}
							crossings.push_back( { layer( bridge ), r, k, t, nOther, nPoint, s } );
						}
					}
				}
			}
		}
		// each along its road, and on from every point other roads share
		auto spread = [&] {
			while ( !lifts.empty() )
			{
				const Lift from = lifts.back();
				lifts.pop_back();
				for ( uint32_t k = 0; k < roads[from.nRoad].points.size(); k++ )
				{
					const double flHigh = from.flHigh - RampGrade * std::max( fabs( along[from.nRoad][k] - from.flAt ) - from.flLevel, 0.0 );
					if ( flHigh <= lift[from.nRoad][k] + 0.5 )
						continue;
					lift[from.nRoad][k] = flHigh;
					for ( const auto &[nOther, nPoint] : shared[spot( roads[from.nRoad].points[k] )] )
					{
						if ( nOther != from.nRoad && flHigh > lift[nOther][nPoint] + 0.5 )
							lifts.push_back( { nOther, along[nOther][nPoint], 0.0, flHigh } );
					}
				}
			}
		};
		std::stable_sort( crossings.begin(), crossings.end(), []( const Crossing &a, const Crossing &b ) { return a.flLayer < b.flLayer; } );
		auto height = [&]( uint32_t r, uint32_t k, double t ) {
			const double a = roads[r].points[k].z + lift[r][k], b = roads[r].points[k + 1].z + lift[r][k + 1];
			return a + ( b - a ) * t - roads[r].flMiddle;
		};
		// twice: a lift can carry along to a road under a bridge that's already clear
		for ( int nPass = 0; nPass < 2; nPass++ )
		{
			for ( const Crossing &c : crossings )
			{
				const double flClear = georef::Units( place, ClearanceMetres + roads[c.nBridge].rule.pSizes->flSlab );
				const double flShort = height( c.nOther, c.nOtherPoint, c.s ) + flClear - height( c.nBridge, c.nPoint, c.t );
				if ( flShort <= 0.5 )
					continue;
				const std::vector<double> &at = along[c.nBridge];
				const double flLift = lift[c.nBridge][c.nPoint] + ( lift[c.nBridge][c.nPoint + 1] - lift[c.nBridge][c.nPoint] ) * c.t;
				lifts.push_back( { c.nBridge, at[c.nPoint] + ( at[c.nPoint + 1] - at[c.nPoint] ) * c.t,
					georef::Units( place, roads[c.nOther].rule.flWidth ) * 0.5 + georef::Units( place, DrapeMetres ) * 0.5, flLift + flShort } );
				spread();
			}
		}
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			for ( uint32_t k = 0; k < roads[r].points.size(); k++ )
				roads[r].points[k].z += lift[r][k];
		}
	}

	// Draped roads' heights smoothed along each road. Points roads share and roads' ends get one height for their tops, the roads'
	// smoothed heights there averaged, and each road bends to meet them; bridges then run straight between their ends
	void SmoothRoads( std::vector<Road> &roads, const georef::Place &place )
	{
		const double flSigma = georef::Units( place, RoadSmoothMetres );
		std::vector<std::vector<double>> smoothed( roads.size() );
		ParallelFor( roads.size(), [&]( size_t r ) {
			const Road &road = roads[r];
			const size_t n = road.points.size();
			std::vector<double> along( n, 0.0 );
			for ( size_t k = 1; k < n; k++ )
			{
				DVector step = road.points[k] - road.points[k - 1];
				step.z = 0;
				along[k] = along[k - 1] + step.Length();
			}
			std::vector<double> &out = smoothed[r];
			out.resize( n );
			size_t nFirst = 0;
			for ( size_t k = 0; k < n; k++ )
			{
				if ( road.bBridge )
				{
					out[k] = road.points[k].z;
					continue;
				}
				while ( along[k] - along[nFirst] > 3.0 * flSigma )
					nFirst++;
				double flSum = 0.0, flWeights = 0.0;
				for ( size_t j = nFirst; j < n && along[j] - along[k] <= 3.0 * flSigma; j++ )
				{
					const double d = ( along[j] - along[k] ) / flSigma;
					const double w = exp( -0.5 * d * d );
					flSum += road.points[j].z * w;
					flWeights += w;
				}
				out[k] = flSum / flWeights;
			}
		} );

		// the heights where roads meet: from the roads, bridges only where nothing else is there
		struct Pin
		{
			double flSum = 0.0, flBridgeSum = 0.0;
			int nCount = 0, nBridges = 0, nRoads = 0;
			double Height() const { return nCount ? flSum / nCount : flBridgeSum / std::max( nBridges, 1 ); }
		};
		auto key = []( const DVector &p ) {
			return ( uint64_t( uint32_t( int32_t( std::lround( p.x ) ) ) ) << 32 ) | uint32_t( int32_t( std::lround( p.y ) ) );
		};
		std::unordered_map<uint64_t, Pin> pins;
		for ( size_t r = 0; r < roads.size(); r++ )
		{
			for ( size_t k = 0; k < roads[r].points.size(); k++ )
				pins[key( roads[r].points[k] )].nRoads++;
		}
		auto pinned = [&]( const Road &road, size_t k ) { return k == 0 || k + 1 == road.points.size() || pins[key( road.points[k] )].nRoads > 1; };
		for ( size_t r = 0; r < roads.size(); r++ )
		{
			for ( size_t k = 0; k < roads[r].points.size(); k++ )
			{
				if ( !pinned( roads[r], k ) )
					continue;
				Pin &pin = pins[key( roads[r].points[k] )];
				if ( roads[r].bBridge )
					pin.flBridgeSum += smoothed[r][k] - roads[r].flMiddle, pin.nBridges++;
				else
					pin.flSum += smoothed[r][k] - roads[r].flMiddle, pin.nCount++;
			}
		}

		for ( size_t r = 0; r < roads.size(); r++ )
		{
			Road &road = roads[r];
			const size_t n = road.points.size();
			std::vector<double> along( n, 0.0 );
			for ( size_t k = 1; k < n; k++ )
			{
				DVector step = road.points[k] - road.points[k - 1];
				step.z = 0;
				along[k] = along[k - 1] + step.Length();
			}
			if ( road.bBridge )
			{
				const double z0 = pins[key( road.points.front() )].Height() + road.flMiddle, z1 = pins[key( road.points.back() )].Height() + road.flMiddle;
				for ( size_t k = 0; k < n; k++ )
					road.points[k].z = z0 + ( z1 - z0 ) * ( along.back() > 0.0 ? along[k] / along.back() : 0.0 );
				continue;
			}
			// the smoothed heights moved to meet the pins, the move blended along between them
			size_t nLast = 0;
			double flLastMove = pins[key( road.points[0] )].Height() + road.flMiddle - smoothed[r][0];
			for ( size_t k = 1; k < n; k++ )
			{
				if ( !pinned( road, k ) )
					continue;
				const double flMove = pins[key( road.points[k] )].Height() + road.flMiddle - smoothed[r][k];
				for ( size_t j = nLast; j <= k; j++ )
				{
					const double t = along[k] > along[nLast] ? ( along[j] - along[nLast] ) / ( along[k] - along[nLast] ) : 1.0;
					road.points[j].z = smoothed[r][j] + flLastMove + ( flMove - flLastMove ) * t;
				}
				nLast = k;
				flLastMove = flMove;
			}
		}
	}

	bool IsOneWay( const osm::Way &way )
	{
		const std::string &oneway = way.Tag( "oneway" );
		return oneway == "yes" || oneway == "true" || oneway == "1" || oneway == "-1";
	}

	// What a divided road's carriageway has beside it: the side the other is on, and how far off its middle is
	struct Divided
	{
		std::string side;
		double flApart;
	};

	// The carriageways of divided roads: one-way ways with another of the same kind and name (or ref) running the
	// other way within so far of their middle. Each with the side the other is on, looking the way it's drawn
	std::unordered_map<int64_t, Divided> DividedWays( const osm::Data &data, const georef::Place &place )
	{
		const double flReach = georef::Units( place, DividedMetres );
		struct Line
		{
			const osm::Way *pWay;
			std::vector<DVector> points;
		};
		std::unordered_map<std::string, std::vector<Line>> alike;
		for ( const osm::Way &way : data.ways )
		{
			const std::string &kind = way.Tag( "highway" );
			const std::string &name = way.Tag( "name" ).empty() ? way.Tag( "ref" ) : way.Tag( "name" );
			if ( kind.empty() || name.empty() || !IsOneWay( way ) )
				continue;
			Line line;
			line.pWay = &way;
			for ( int64_t id : way.nodes )
			{
				const osm::Node *pNode = data.FindNode( id );
				if ( !pNode )
					continue;
				double x, y;
				georef::ToMap( place, pNode->flLatitude, pNode->flLongitude, x, y );
				line.points.push_back( DVector( x, y, 0 ) );
			}
			if ( line.points.size() >= 2 )
				alike[kind + "|" + name].push_back( std::move( line ) );
		}
		std::unordered_map<int64_t, Divided> divided;
		for ( const auto &[key, lines] : alike )
		{
			for ( const Line &line : lines )
			{
				// its middle, and the way it goes there
				double flLength = 0.0;
				for ( size_t k = 1; k < line.points.size(); k++ )
					flLength += ( line.points[k] - line.points[k - 1] ).Length();
				DVector middle = line.points[0], along( 1, 0, 0 );
				double flAt = 0.0;
				for ( size_t k = 1; k < line.points.size(); k++ )
				{
					const double flSpan = ( line.points[k] - line.points[k - 1] ).Length();
					if ( flSpan > 1e-6 && flAt + flSpan >= flLength * 0.5 )
					{
						along = ( line.points[k] - line.points[k - 1] ) * ( 1.0 / flSpan );
						middle = line.points[k - 1] + along * ( flLength * 0.5 - flAt );
						break;
					}
					flAt += flSpan;
				}
				double flNearest = flReach;
				for ( const Line &other : lines )
				{
					if ( &other == &line )
						continue;
					for ( size_t k = 1; k < other.points.size(); k++ )
					{
						const DVector span = other.points[k] - other.points[k - 1];
						const double flSpan = span.Length();
						if ( flSpan < 1e-6 || span.Dot( along ) / flSpan > -0.5 )
							continue;
						const double t = std::clamp( ( middle - other.points[k - 1] ).Dot( span ) / ( flSpan * flSpan ), 0.0, 1.0 );
						const DVector to = other.points[k - 1] + span * t - middle;
						if ( to.Length() < flNearest )
						{
							flNearest = to.Length();
							divided[line.pWay->id] = { along.x * to.y - along.y * to.x > 0.0 ? "left" : "right", flNearest };
						}
					}
				}
			}
		}
		return divided;
	}

	bool IsUnderground( const osm::Way &way )
	{
		return way.Tag( "tunnel" ) == "yes" || ( !way.Tag( "layer" ).empty() && way.Tag( "layer" )[0] == '-' );
	}

	// The ways tagged as underground that are on it: short ones under nothing but bridges, or with nothing over them
	std::unordered_set<int64_t> Underpasses( const osm::Data &data, const georef::Place &place )
	{
		const double flLongest = georef::Units( place, UnderpassMetres ), flCell = 4096.0;
		struct Under
		{
			const osm::Way *pWay;
			std::vector<DVector> points;
			bool bCrossed = false, bBlocked = false;
		};
		auto points = [&]( const osm::Way &way ) {
			std::vector<DVector> out;
			for ( int64_t id : way.nodes )
			{
				double x, y;
				if ( const osm::Node *pNode = data.FindNode( id ) )
				{
					georef::ToMap( place, pNode->flLatitude, pNode->flLongitude, x, y );
					out.push_back( DVector( x, y, 0 ) );
				}
			}
			return out;
		};
		auto cells = [&]( const DVector &a, const DVector &b, auto fn ) {
			for ( int64_t y = (int64_t)floor( std::min( a.y, b.y ) / flCell ); y <= (int64_t)floor( std::max( a.y, b.y ) / flCell ); y++ )
			{
				for ( int64_t x = (int64_t)floor( std::min( a.x, b.x ) / flCell ); x <= (int64_t)floor( std::max( a.x, b.x ) / flCell ); x++ )
					fn( ( (uint64_t)(uint32_t)x << 32 ) | (uint32_t)y );
			}
		};
		std::vector<Under> under;
		std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint32_t>>> grid;
		for ( const osm::Way &way : data.ways )
		{
			if ( way.Tag( "highway" ).empty() || !IsUnderground( way ) )
				continue;
			Under one = { &way, points( way ) };
			double flLength = 0.0;
			for ( size_t k = 1; k < one.points.size(); k++ )
				flLength += ( one.points[k] - one.points[k - 1] ).Length();
			if ( one.points.size() < 2 || flLength > flLongest )
				continue;
			for ( uint32_t k = 0; k + 1 < one.points.size(); k++ )
				cells( one.points[k], one.points[k + 1], [&]( uint64_t cell ) { grid[cell].push_back( { (uint32_t)under.size(), k } ); } );
			under.push_back( std::move( one ) );
		}
		for ( const osm::Way &way : data.ways )
		{
			if ( under.empty() || ( way.Tag( "highway" ).empty() && way.Tag( "railway" ).empty() ) )
				continue;
			const std::vector<DVector> over = points( way );
			const bool bBridge = !way.Tag( "bridge" ).empty() && way.Tag( "bridge" ) != "no";
			for ( size_t i = 0; i + 1 < over.size(); i++ )
			{
				const DVector &a = over[i], &b = over[i + 1];
				cells( a, b, [&]( uint64_t cell ) {
					const auto found = grid.find( cell );
					if ( found == grid.end() )
						return;
					for ( const auto &[nUnder, k] : found->second )
					{
						Under &one = under[nUnder];
						const DVector &c = one.points[k], &d = one.points[k + 1];
						if ( one.pWay == &way )
							continue;
						const double flCross = ( b.x - a.x ) * ( d.y - c.y ) - ( b.y - a.y ) * ( d.x - c.x );
						if ( fabs( flCross ) < 1e-9 )
							continue;
						const double t = ( ( c.x - a.x ) * ( d.y - c.y ) - ( c.y - a.y ) * ( d.x - c.x ) ) / flCross, u = ( ( c.x - a.x ) * ( b.y - a.y ) - ( c.y - a.y ) * ( b.x - a.x ) ) / flCross;
						if ( t < 0.0 || t > 1.0 || u < 0.0 || u > 1.0 )
							continue;
						// the road it goes on as
						if ( std::any_of( way.nodes.begin(), way.nodes.end(), [&]( int64_t id ) { return id == one.pWay->nodes.front() || id == one.pWay->nodes.back(); } ) )
							continue;
						one.bCrossed = true;
						one.bBlocked = one.bBlocked || !bBridge;
					}
				} );
			}
		}
		std::unordered_set<int64_t> on;
		for ( const Under &one : under )
		{
			if ( !one.bBlocked && ( one.bCrossed || one.pWay->Tag( "tunnel" ) != "yes" ) )
				on.insert( one.pWay->id );
		}
		return on;
	}

	// What the rules make of a way that's a road, nRule -1 for other ways. Buildings and tunnels aren't roads
	roadrules::Road RoadOf( const roadrules::Rules &rules, const osm::Way &way, const std::unordered_set<int64_t> &underpasses )
	{
		if ( way.nodes.size() < 2 || !way.Tag( "building" ).empty() || ( IsUnderground( way ) && !underpasses.count( way.id ) ) )
			return roadrules::Road();
		return roadrules::Evaluate( rules, way.tags );
	}
	// A way that's a road
	struct Candidate
	{
		const osm::Way *pWay;
		std::vector<std::pair<std::string, std::string>> tags;
		roadrules::Road rule;
		bool bBridge;
		bool bDirected;
		bool bNamed;
		// no wider than leaves room for the other carriageway, 0 for as wide as it is
		double flMost;
		std::string side, key;
	};

	// Where a street has one lane more one way, for turning at a junction, the rest of the block between that junction
	// and the next gets a turning lane in its middle, for the rules that say so: its lanes and kerbs run on straight. A
	// way that goes past the block is cut in two there, the new ones go in pieces
	void RunTurnLanes( std::vector<Candidate> &candidates, const roadrules::Rules &rules, std::deque<osm::Way> &pieces )
	{
		auto isStreet = []( const Candidate &c ) { return c.bNamed || c.rule.nLanesForward + c.rule.nLanesBackward > 0 || c.rule.nSides != roadrules::SidesNone; };
		// how many ways out along streets a node has, and the streets that end there
		std::unordered_map<int64_t, int> arms;
		std::unordered_map<int64_t, std::vector<uint32_t>> ends;
		for ( uint32_t i = 0; i < candidates.size(); i++ )
		{
			if ( !isStreet( candidates[i] ) )
				continue;
			const std::vector<int64_t> &nodes = candidates[i].pWay->nodes;
			for ( size_t k = 0; k < nodes.size(); k++ )
				arms[nodes[k]] += k && k + 1 < nodes.size() ? 2 : 1;
			ends[nodes.front()].push_back( i );
			ends[nodes.back()].push_back( i );
		}
		const uint32_t nCount = (uint32_t)candidates.size();
		for ( uint32_t i = 0; i < nCount; i++ )
		{
			const roadrules::Road turning = candidates[i].rule;
			if ( rules[turning.nRule].nTurnLanes != roadrules::TurnLanesWholeBlock || turning.bTurnLane || !turning.nLanesForward || !turning.nLanesBackward ||
				 abs( turning.nLanesForward - turning.nLanesBackward ) != 1 )
				continue;
			const int nEach = std::min( turning.nLanesForward, turning.nLanesBackward );
			for ( int nEnd = 0; nEnd < 2; nEnd++ )
			{
				uint32_t at = i;
				int64_t node = nEnd ? candidates[i].pWay->nodes.back() : candidates[i].pWay->nodes.front();
				while ( arms[node] == 2 )
				{
					const std::vector<uint32_t> &here = ends[node];
					if ( here.size() != 2 || here[0] == here[1] )
						break;
					const uint32_t next = here[0] == at ? here[1] : here[0];
					const Candidate &from = candidates[next];
					if ( from.rule.nRule != turning.nRule || from.rule.bTurnLane || from.rule.nLanesForward != nEach || from.rule.nLanesBackward != nEach ||
						 from.pWay->Tag( "name" ) != candidates[i].pWay->Tag( "name" ) )
						break;
					// up to the next junction
					std::vector<int64_t> nodes = from.pWay->nodes;
					const bool bBack = nodes.front() != node;
					if ( bBack )
						std::reverse( nodes.begin(), nodes.end() );
					size_t nLast = 1;
					while ( nLast + 1 < nodes.size() && arms[nodes[nLast]] <= 2 )
						nLast++;
					if ( nLast + 1 < nodes.size() )
					{
						Candidate rest = from;
						std::vector<int64_t> on( nodes.begin() + nLast, nodes.end() );
						nodes.resize( nLast + 1 );
						if ( bBack )
						{
							std::reverse( on.begin(), on.end() );
							std::reverse( nodes.begin(), nodes.end() );
						}
						const int64_t nFar = bBack ? on.front() : on.back();
						const osm::Way &whole = *from.pWay;
						pieces.push_back( whole );
						pieces.back().nodes = std::move( on );
						rest.pWay = &pieces.back();
						pieces.push_back( whole );
						pieces.back().nodes = nodes;
						candidates[next].pWay = &pieces.back();
						const uint32_t nRest = (uint32_t)candidates.size();
						std::replace( ends[nFar].begin(), ends[nFar].end(), next, nRest );
						const int64_t nCut = bBack ? nodes.front() : nodes.back();
						ends[nCut].push_back( next );
						ends[nCut].push_back( nRest );
						candidates.push_back( std::move( rest ) );
					}
					Candidate &made = candidates[next];
					made.rule.bTurnLane = true;
					made.rule.flWidth = turning.flWidth;
					node = made.pWay->nodes.front() == node ? made.pWay->nodes.back() : made.pWay->nodes.front();
					at = next;
				}
			}
		}
	}

	// Ways joined into roads: those with the same rule, name, width, lanes, bridge and sidewalks, end to end where only two of them meet. A divided road's carriageways get a divided tag,
	// and ways with a side to them (one-way, a sidewalk on one side, or more lanes one way) are joined only the way they're drawn
	std::vector<Road> JoinRoads( const osm::Data &data, const roadrules::Rules &rules, const std::unordered_map<int64_t, Divided> &divided, const georef::Place &place )
	{
		std::vector<Candidate> candidates;
		const std::unordered_set<int64_t> underpasses = Underpasses( data, place );
		for ( const osm::Way &way : data.ways )
		{
			Candidate c;
			osm::Way tagged = way;
			auto side = divided.find( way.id );
			if ( side != divided.end() )
				tagged.tags.push_back( { "divided", side->second.side } );
			c.rule = RoadOf( rules, tagged, underpasses );
			if ( c.rule.nRule < 0 )
				continue;
			c.pWay = &way;
			c.tags = std::move( tagged.tags );
			const std::string &bridge = way.Tag( "bridge" );
			c.bBridge = !bridge.empty() && bridge != "no";
			c.side = side != divided.end() ? side->second.side : "";
			c.flMost = side != divided.end() ? georef::Metres( place, side->second.flApart ) - MedianMetres : 0.0;
			c.bNamed = !way.Tag( "name" ).empty();
			candidates.push_back( std::move( c ) );
		}
		std::deque<osm::Way> pieces;
		RunTurnLanes( candidates, rules, pieces );
		for ( Candidate &c : candidates )
		{
			c.bDirected = IsOneWay( *c.pWay ) || !c.side.empty() || c.rule.nSides == roadrules::SidesLeft || c.rule.nSides == roadrules::SidesRight ||
						  c.rule.nLanesForward != c.rule.nLanesBackward;
			c.key = std::to_string( c.rule.nRule ) + "|" + c.pWay->Tag( "name" ) + "|" + std::to_string( (int)std::lround( c.rule.flWidth * 10 ) ) + "|" + std::to_string( c.rule.nLanesForward ) +
					( c.rule.bTurnLane ? "+t+" : "+" ) + std::to_string( c.rule.nLanesBackward ) + "|" + ( c.bBridge ? "b" : "" ) + std::to_string( c.rule.nSides ) + ( c.bDirected ? "d" : "" ) + c.side + "|" +
					c.pWay->Tag( "layer" );
		}

		std::unordered_map<std::string, std::vector<uint32_t>> alike;
		for ( uint32_t i = 0; i < candidates.size(); i++ )
			alike[candidates[i].key].push_back( i );

		std::vector<Road> roads;
		std::vector<bool> used( candidates.size(), false );
		for ( auto &[key, members] : alike )
		{
			// each end node's ways in the group
			std::unordered_map<int64_t, std::vector<uint32_t>> ends;
			for ( uint32_t i : members )
			{
				ends[candidates[i].pWay->nodes.front()].push_back( i );
				ends[candidates[i].pWay->nodes.back()].push_back( i );
			}
			// the way it leaves an end node, east and north
			auto away = [&]( const osm::Way &way, int64_t node ) {
				const osm::Node *pEnd = data.FindNode( node ), *pNext = data.FindNode( way.nodes.front() == node ? way.nodes[1] : way.nodes[way.nodes.size() - 2] );
				if ( !pEnd || !pNext )
					return DVector( 0, 0, 0 );
				return DVector( ( pNext->flLongitude - pEnd->flLongitude ) * cos( pEnd->flLatitude * georef::Pi / 180.0 ), pNext->flLatitude - pEnd->flLatitude, 0 );
			};
			auto next = [&]( int64_t node, uint32_t from ) -> int {
				auto it = ends.find( node );
				if ( it == ends.end() || it->second.size() != 2 )
					return -1;
				const uint32_t other = it->second[0] == from ? it->second[1] : it->second[0];
				if ( other == from || used[other] )
					return -1;
				// one end to the other's start
				const osm::Way &a = *candidates[from].pWay, &b = *candidates[other].pWay;
				if ( candidates[from].bDirected && !( ( a.nodes.back() == node && b.nodes.front() == node ) || ( a.nodes.front() == node && b.nodes.back() == node ) ) )
					return -1;
				// unnamed ones only where they carry straight on
				if ( !candidates[from].bNamed )
				{
					const DVector out = away( a, node ), on = away( b, node );
					if ( out.Dot( on ) > -0.7 * out.Length() * on.Length() )
						return -1;
				}
				return (int)other;
			};
			// starting from ways that end a chain first, so open chains aren't started in their middle
			std::vector<uint32_t> order = members;
			std::stable_partition( order.begin(), order.end(), [&]( uint32_t i ) {
				const osm::Way &w = *candidates[i].pWay;
				return ends[w.nodes.front()].size() != 2 || ends[w.nodes.back()].size() != 2;
			} );
			for ( uint32_t start : order )
			{
				if ( used[start] )
					continue;
				used[start] = true;
				std::vector<int64_t> nodes = candidates[start].pWay->nodes;
				std::vector<int64_t> ways = { candidates[start].pWay->id };
				double flMost = candidates[start].flMost;
				// forwards, then backwards
				for ( int nDir = 0; nDir < 2; nDir++ )
				{
					uint32_t at = start;
					for ( ;; )
					{
						const int64_t end = nDir == 0 ? nodes.back() : nodes.front();
						const int other = next( end, at );
						if ( other < 0 )
							break;
						used[other] = true;
						ways.push_back( candidates[other].pWay->id );
						if ( candidates[other].flMost > 0.0 )
							flMost = flMost > 0.0 ? std::min( flMost, candidates[other].flMost ) : candidates[other].flMost;
						std::vector<int64_t> more = candidates[other].pWay->nodes;
						if ( nDir == 0 )
						{
							if ( more.front() != end )
								std::reverse( more.begin(), more.end() );
							nodes.insert( nodes.end(), more.begin() + 1, more.end() );
						}
						else
						{
							if ( more.back() != end )
								std::reverse( more.begin(), more.end() );
							nodes.insert( nodes.begin(), more.begin(), more.end() - 1 );
						}
						at = (uint32_t)other;
					}
				}
				Road road;
				std::sort( ways.begin(), ways.end() );
				road.ways = std::move( ways );
				road.tags = candidates[start].tags;
				road.nodes = std::move( nodes );
				road.rule = candidates[start].rule;
				road.bBridge = candidates[start].bBridge;
				if ( flMost > 0.0 && flMost < road.rule.flWidth )
					roadrules::NarrowTo( road.rule, road.tags, std::max( flMost, 3.0 ) );
				roads.push_back( std::move( road ) );
			}
		}
		// the same order each import
		std::sort( roads.begin(), roads.end(), []( const Road &a, const Road &b ) { return a.nodes < b.nodes; } );
		return roads;
	}

	// The points of the smooth roads, by node: the way each goes through, level. None at a corner
	class SmoothWays
	{
	public:
		SmoothWays( const std::vector<Road> &roads, const osm::Data &data, const georef::Place &place )
		{
			auto at = [&]( int64_t id, DVector &p ) {
				const osm::Node *pNode = data.FindNode( id );
				if ( !pNode )
					return false;
				p = DVector( 0, 0, 0 );
				georef::ToMap( place, pNode->flLatitude, pNode->flLongitude, p.x, p.y );
				return true;
			};
			for ( const Road &road : roads )
			{
				if ( !road.rule.bSmooth )
					continue;
				DVector a, b;
				for ( size_t k = 0; k + 1 < road.nodes.size(); k++ )
				{
					if ( !at( road.nodes[k], a ) || !at( road.nodes[k + 1], b ) || ( b - a ).Length() < 1.0 )
						continue;
					const DVector way = ( b - a ) * ( 1.0 / ( b - a ).Length() );
					m_Out[road.nodes[k]].push_back( way );
					m_Out[road.nodes[k + 1]].push_back( way * -1.0 );
				}
			}
		}

		// Through a node along a road coming to it one way and leaving another, 0 long for its end
		DVector Through( int64_t node, const DVector &in, const DVector &out ) const
		{
			const double flCorner = cos( CornerDegrees * georef::Pi / 180.0 );
			DVector from = in, to = out;
			for ( DVector *pMissing : { &from, &to } )
			{
				if ( pMissing->Length() > 0.5 )
					continue;
				// the straightest of the others there
				const DVector has = pMissing == &from ? to : from;
				double flBest = flCorner;
				const auto others = m_Out.find( node );
				if ( others == m_Out.end() )
					return has;
				for ( const DVector &other : others->second )
				{
					const DVector way = pMissing == &from ? other * -1.0 : other;
					if ( way.Dot( has ) > flBest && way.Dot( has ) < 1.0 - 1e-9 )
						flBest = way.Dot( has ), *pMissing = way;
				}
				if ( pMissing->Length() < 0.5 )
					return has;
			}
			if ( from.Dot( to ) < flCorner )
				return DVector( 0, 0, 0 );
			const DVector through = from + to;
			return through * ( 1.0 / through.Length() );
		}

	private:
		std::unordered_map<int64_t, std::vector<DVector>> m_Out;
	};

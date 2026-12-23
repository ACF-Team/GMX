// Pillars under bridges. Included in gmximport.cpp's namespace

	// The road rules can set these too (ShapeValue)
	// a bridge lower than this over the ground stands on it
	double PillarLeastMetres = 3.0;
	// left between a pillar and the edge of a road it's beside
	double PillarClearMetres = 1.0;
	// how far one's moved along to miss a road, and how far at a time
	double PillarMoveMetres = 14.0, PillarMoveStepMetres = 2.0;
	// what a pillar goes into the ground
	double PillarFootMetres = 2.0;
	// decks wider than these have two and three side by side
	double PillarTwoMetres = 9.0, PillarThreeMetres = 24.0;

	// A key of the road rules that's for all roads
	bool ShapeValue( const char *pszKey, const char *pszValue )
	{
		return values::Set( { { "lift", &RoadLift, 0.0, 256.0 }, { "smoothing", &RoadSmoothMetres, 0.1, 1000.0 }, { "level", &BesideMetres, 0.1, 100.0 },
								{ "clearance", &ClearanceMetres, 0.0, 100.0 }, { "rampgrade", &RampGrade, 0.005, 1.0 }, { "divided", &DividedMetres, 0.0, 200.0 },
								{ "median", &MedianMetres, 0.0, 50.0 }, { "underpass", &UnderpassMetres, 0.0, 5000.0 }, { "smoothdegrees", &SmoothDegrees, 0.5, 90.0 },
								{ "sharpdegrees", &CornerDegrees, 1.0, 180.0 }, { "smoothstep", &SmoothMetres, 0.5, 100.0 }, { "mergeleast", &MergeLeastMetres, 5.0, 1000.0 },
								{ "mergeback", &MergeShiftMetres, 5.0, 2000.0 }, { "mergefollow", &MergeFollowMetres, 5.0, 5000.0 }, { "mergeslope", &MergeSlope, 1.0, 200.0 },
								{ "mergesoft", &MergeSoftMetres, 0.0, 50.0 }, { "mergeapart", &MergeLevelMetres, 0.0, 50.0 }, { "mergegrade", &MergeGrade, 0.001, 1.0 },
								{ "pillarleast", &PillarLeastMetres, 0.0, 100.0 }, { "pillarclear", &PillarClearMetres, 0.0, 50.0 }, { "pillarmove", &PillarMoveMetres, 0.0, 100.0 },
								{ "pillarfoot", &PillarFootMetres, 0.0, 50.0 }, { "pillarstwo", &PillarTwoMetres, 0.0, 1000.0 }, { "pillarsthree", &PillarThreeMetres, 0.0, 1000.0 } },
			pszKey, pszValue );
	}

	// put( road, from, to, bCap ) for each box: the pillars from under the deck down, and the beam across on top of them
	template <typename Fn>
	void PutPillars( const std::vector<Road> &roads, const std::vector<std::array<double, 4>> &boxes, const std::vector<uint32_t> &mine, const std::vector<Ground> &grounds,
		const georef::Place &place, Fn put )
	{
		const double flCell = 2048.0;
		std::array<double, 4> all = { DBL_MAX, DBL_MAX, -DBL_MAX, -DBL_MAX };
		std::vector<uint32_t> bridges;
		double flWidest = 0.0;
		for ( uint32_t r : mine )
		{
			if ( !roads[r].bBridge || roads[r].rule.flPillars <= 0.0 )
				continue;
			bridges.push_back( r );
			flWidest = std::max( flWidest, georef::Units( place, roads[r].rule.pSizes->flPillar ) );
			all = { std::min( all[0], boxes[r][0] ), std::min( all[1], boxes[r][1] ), std::max( all[2], boxes[r][2] ), std::max( all[3], boxes[r][3] ) };
		}
		if ( bridges.empty() )
			return;
		std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint32_t>>> grid;
		auto cells = [&]( double x0, double y0, double x1, double y1, auto fn ) {
			for ( int64_t y = (int64_t)floor( y0 / flCell ); y <= (int64_t)floor( y1 / flCell ); y++ )
			{
				for ( int64_t x = (int64_t)floor( x0 / flCell ); x <= (int64_t)floor( x1 / flCell ); x++ )
					fn( ( (uint64_t)(uint32_t)x << 32 ) | (uint32_t)y );
			}
		};
		for ( uint32_t r = 0; r < roads.size(); r++ )
		{
			if ( boxes[r][2] < all[0] - flCell || boxes[r][0] > all[2] + flCell || boxes[r][3] < all[1] - flCell || boxes[r][1] > all[3] + flCell )
				continue;
			const double flOut = georef::Units( place, roads[r].rule.flWidth * 0.5 + PillarClearMetres ) + flWidest;
			for ( uint32_t k = 0; k + 1 < roads[r].points.size(); k++ )
			{
				const DVector &a = roads[r].points[k], &b = roads[r].points[k + 1];
				cells( std::min( a.x, b.x ) - flOut, std::min( a.y, b.y ) - flOut, std::max( a.x, b.x ) + flOut, std::max( a.y, b.y ) + flOut, [&]( uint64_t cell ) { grid[cell].push_back( { r, k } ); } );
			}
		}
		// whether a road goes by there under this height
		auto blocked = [&]( double x, double y, double z, uint32_t nSelf ) {
			const double flPillar = georef::Units( place, roads[nSelf].rule.pSizes->flPillar );
			bool bBlocked = false;
			cells( x, y, x, y, [&]( uint64_t cell ) {
				const auto found = grid.find( cell );
				if ( found == grid.end() )
					return;
				for ( const auto &[r, k] : found->second )
				{
					if ( r == nSelf || bBlocked )
						continue;
					const DVector &a = roads[r].points[k], &b = roads[r].points[k + 1];
					const double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
					const double t = l > 0.0 ? std::clamp( ( ( x - a.x ) * dx + ( y - a.y ) * dy ) / l, 0.0, 1.0 ) : 0.0;
					bBlocked = std::hypot( x - a.x - dx * t, y - a.y - dy * t ) < georef::Units( place, roads[r].rule.flWidth * 0.5 + PillarClearMetres ) + flPillar * 0.5 &&
							   a.z + ( b.z - a.z ) * t - roads[r].flMiddle < z;
				}
			} );
			return bBlocked;
		};
		for ( uint32_t r : bridges )
		{
			const Road &road = roads[r];
			const double flSlab = georef::Units( place, road.rule.pSizes->flSlab ), flCap = georef::Units( place, road.rule.pSizes->flPillarCap );
			std::vector<double> at = { 0.0 };
			for ( size_t k = 1; k < road.points.size(); k++ )
				at.push_back( at.back() + std::hypot( road.points[k].x - road.points[k - 1].x, road.points[k].y - road.points[k - 1].y ) );
			const int nBents = (int)floor( at.back() / georef::Units( place, road.rule.flPillars ) + 0.5 );
			const int nBeside = road.rule.flWidth > PillarThreeMetres ? 3 : road.rule.flWidth > PillarTwoMetres ? 2 : 1;
			const double flWide = georef::Units( place, road.rule.flWidth ), flApart = nBeside > 1 ? flWide * 0.7 / ( nBeside - 1 ) : 0.0;
			for ( int n = 0; n < nBents; n++ )
			{
				const double flAt = at.back() * ( n + 0.5 ) / nBents;
				bool bPut = false;
				for ( int i = 0; !bPut && i <= (int)( PillarMoveMetres / PillarMoveStepMetres ) * 2; i++ )
				{
					const double s = flAt + georef::Units( place, PillarMoveStepMetres ) * ( ( i + 1 ) / 2 ) * ( i & 1 ? 1.0 : -1.0 );
					if ( s <= 0.0 || s >= at.back() )
						continue;
					const size_t k = std::clamp<size_t>( std::upper_bound( at.begin(), at.end(), s ) - at.begin(), 1, at.size() - 1 );
					const DVector &a = road.points[k - 1], &b = road.points[k];
					const double flSpan = at[k] - at[k - 1];
					if ( flSpan < 1.0 )
						continue;
					DVector middle = a + ( b - a ) * ( ( s - at[k - 1] ) / flSpan );
					middle.z -= road.flMiddle + flSlab;
					const DVector right( ( b.y - a.y ) / flSpan, -( b.x - a.x ) / flSpan, 0 );
					std::vector<std::pair<DVector, DVector>> pillars;
					bool bClear = true, bHigh = false;
					for ( int j = 0; j < nBeside && bClear; j++ )
					{
						const DVector top = middle + right * ( ( j - ( nBeside - 1 ) * 0.5 ) * flApart );
						double flGround = top.z;
						for ( const Ground &ground : grounds )
						{
							if ( ground.Height( top.x, top.y, flGround ) )
								break;
						}
						bHigh = bHigh || top.z - flGround > georef::Units( place, PillarLeastMetres );
						bClear = !blocked( top.x, top.y, top.z - flCap, r );
						pillars.push_back( { top - DVector( 0, 0, flCap * 0.5 ), DVector( top.x, top.y, std::min( flGround, top.z ) - georef::Units( place, PillarFootMetres ) ) } );
					}
					if ( !bClear )
						continue;
					bPut = true;
					if ( !bHigh )
						continue;
					const DVector cap = middle - DVector( 0, 0, flCap * 0.5 );
					put( road, cap - right * ( flWide * 0.46 ), cap + right * ( flWide * 0.46 ), true );
					for ( const auto &[top, foot] : pillars )
						put( road, foot, top, false );
				}
			}
		}
	}

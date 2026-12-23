// Ramps and lanes lined up where one-way roads split and join. Included in gmximport.cpp's namespace

	// The road rules can set these too (ShapeValue)
	// how much road there has to be past a split to line it up
	double MergeLeastMetres = 25.0;
	// a road moved over for another's lanes is back on its own line after this
	double MergeShiftMetres = 150.0;
	// how far a ramp's followed along the road it leaves
	double MergeFollowMetres = 700.0;
	// how far roads go along for each metre they move over, and how gently a ramp turns off
	double MergeSlope = 15.0, MergeSoftMetres = 4.0;
	// a point this often along both there
	double MergeStepMetres = 10.0;
	// the ground between two decks before a ramp can be at another height, and how fast it gets there
	double MergeLevelMetres = 1.0, MergeGrade = 0.03;

	// Where a smooth one-way road splits in two its lanes go on into theirs: the road's own keep to one side and a
	// ramp's leave from the other, side by side until it's clear. The same where two join, the other way round. A lane that
	// comes or goes does on the right. The roads' ends then lie across each other's, not on one point
	class MergeLines
	{
	public:
		MergeLines( std::vector<Road> &roads, const georef::Place &place ) : m_Roads( roads ), m_Place( place ) {}

		// How many splits and lane changes it lined up
		size_t Line()
		{
			FindNodes();
			// a wider road than the one it runs into takes over from it, which ends there and starts again
			std::map<uint32_t, std::set<uint32_t>> cuts( m_Cuts.begin(), m_Cuts.end() );
			for ( const auto &[r, at] : cuts )
			{
				for ( auto k = at.rbegin(); k != at.rend(); ++k )
				{
					Road rest = m_Roads[r];
					rest.points.erase( rest.points.begin(), rest.points.begin() + *k );
					m_Roads[r].points.resize( *k + 1 );
					m_Roads.push_back( std::move( rest ) );
				}
			}
			if ( !cuts.empty() )
				FindNodes();
			// closer points along those first, which moves none
			std::vector<uint32_t> close;
			for ( const Split &split : m_Splits )
			{
				for ( const Arm &arm : { split.main, split.ramp } )
				{
					for ( const Spot &spot : Walk( arm, Units( MergeFollowMetres ) ) )
					{
						if ( close.empty() || close.back() != spot.nRoad )
							close.push_back( spot.nRoad );
					}
				}
			}
			std::sort( close.begin(), close.end() );
			close.erase( std::unique( close.begin(), close.end() ), close.end() );
			for ( uint32_t r : close )
				Fill( m_Roads[r] );
			FindNodes();
			std::vector<std::vector<Spot>> mains, ramps, besides;
			for ( const Split &split : m_Splits )
			{
				mains.push_back( Walk( split.main, Units( MergeShiftMetres ), true ) );
				besides.push_back( split.ramp.nWay ? Walk( split.main, Units( MergeFollowMetres ), true ) : std::vector<Spot>() );
				ramps.push_back( split.ramp.nWay ? Walk( split.ramp, Units( MergeFollowMetres ) ) : std::vector<Spot>() );
			}
			// where they only go on from each other they still do after
			std::vector<std::vector<std::pair<uint32_t, uint32_t>>> together;
			for ( const auto &[key, node] : m_Nodes )
			{
				if ( node.points.size() > 1 && !node.bOther && !m_At.count( key ) )
					together.push_back( node.points );
			}
			std::vector<std::vector<DVector>> moved;
			for ( const Road &road : m_Roads )
				moved.push_back( road.rule.bSmooth ? road.points : std::vector<DVector>() );
			for ( size_t n = 0; n < m_Splits.size(); n++ )
			{
				const double flTo = m_Splits[n].flMain;
				for ( size_t i = 0; i < mains[n].size() && fabs( flTo ) > 0.0; i++ )
				{
					const Spot &spot = mains[n][i];
					const double t = std::clamp( spot.d / std::max( mains[n].back().d, 1.0 ), 0.0, 1.0 );
					moved[spot.nRoad][spot.nPoint] = moved[spot.nRoad][spot.nPoint] + RightOf( spot ) * ( flTo * ( 1.0 - t * t * ( 3.0 - 2.0 * t ) ) );
				}
			}
			for ( size_t r = 0; r < m_Roads.size(); r++ )
			{
				if ( !moved[r].empty() )
					m_Roads[r].points.swap( moved[r] );
			}
			for ( size_t n = 0; n < m_Splits.size(); n++ )
			{
				if ( m_Splits[n].ramp.nWay )
					Follow( m_Splits[n], ramps[n], besides[n] );
			}
			for ( const auto &points : together )
			{
				DVector middle( 0, 0, 0 );
				for ( const auto &[r, k] : points )
					middle = middle + ( m_Roads[r].points[k] - DVector( 0, 0, m_Roads[r].flMiddle ) ) * ( 1.0 / points.size() );
				for ( const auto &[r, k] : points )
					m_Roads[r].points[k] = middle + DVector( 0, 0, m_Roads[r].flMiddle );
			}
			return m_Splits.size();
		}

	private:
		// a way out of a node along a road: up its points or down them
		struct Arm
		{
			uint32_t nRoad = 0, nPoint = 0;
			int nWay = 0;
		};
		struct Spot
		{
			uint32_t nRoad, nPoint;
			int nWay;
			double d;
		};
		struct Split
		{
			Arm single, main, ramp;
			// how far the main one moves to its right looking out of the node, which side of it the ramp's on, and how far its middle is
			double flMain, flSide, flApart;
		};
		struct Node
		{
			std::vector<std::pair<uint32_t, uint32_t>> points;
			bool bOther = false;
		};

		double Units( double flMetres ) const { return georef::Units( m_Place, flMetres ); }
		static uint64_t KeyOf( const DVector &p ) { return ( (uint64_t)(uint32_t)(int32_t)llround( p.x ) << 32 ) | (uint32_t)(int32_t)llround( p.y ); }
		static int FlowOf( const Road &road ) { return !roadrules::IsOneWay( road.tags ) ? 0 : roadrules::TagOf( road.tags, "oneway" ) == "-1" ? -1 : 1; }
		static int LanesOf( const Road &road ) { return road.rule.nLanesForward + road.rule.nLanesBackward; }
		static bool IsLined( const Road &road ) { return road.rule.bSmooth && FlowOf( road ) && LanesOf( road ) > 0 && road.points.size() >= 2; }
		double WideOf( const Road &road ) const { return Units( road.rule.flWidth ); }

		std::vector<Arm> ArmsOf( const Node &node ) const
		{
			std::vector<Arm> arms;
			for ( const auto &[r, k] : node.points )
			{
				if ( k > 0 )
					arms.push_back( { r, k, -1 } );
				if ( k + 1 < m_Roads[r].points.size() )
					arms.push_back( { r, k, 1 } );
			}
			return arms;
		}

		// The points from a node on, through where its road goes on as another with nothing else there. A main road goes on
		// through its splits too
		std::vector<Spot> Walk( Arm arm, double flMost, bool bMain = false ) const
		{
			std::vector<Spot> spots;
			double d = 0.0;
			while ( arm.nWay )
			{
				const std::vector<DVector> &points = m_Roads[arm.nRoad].points;
				for ( int64_t k = arm.nPoint; k >= 0 && k < (int64_t)points.size(); k += arm.nWay )
				{
					if ( k != arm.nPoint )
						d += std::hypot( points[k].x - points[k - arm.nWay].x, points[k].y - points[k - arm.nWay].y );
					if ( d > flMost )
						return spots;
					spots.push_back( { arm.nRoad, (uint32_t)k, arm.nWay, d } );
					if ( k == arm.nPoint )
						continue;
					const auto found = m_Nodes.find( KeyOf( points[k] ) );
					if ( found == m_Nodes.end() || ( found->second.points.size() == 1 && !found->second.bOther ) )
						continue;
					const bool bEnd = k == 0 || k + 1 == (int64_t)points.size();
					if ( bMain && !found->second.bOther && m_At.count( found->first ) )
					{
						if ( bEnd )
							break;
						continue;
					}
					const std::vector<Arm> arms = ArmsOf( found->second );
					if ( found->second.bOther || !bEnd || arms.size() != 2 || arms[0].nRoad == arms[1].nRoad || m_Changes.count( found->first ) || spots.size() > 100000 )
						return spots;
					break;
				}
				const uint64_t key = KeyOf( arm.nWay > 0 ? points.back() : points.front() );
				const auto split = bMain ? m_At.find( key ) : m_At.end();
				if ( split != m_At.end() && spots.size() < 100000 )
				{
					const Split &at = m_Splits[split->second];
					if ( at.single.nRoad != arm.nRoad && at.main.nRoad != arm.nRoad )
						return spots;
					arm = at.single.nRoad == arm.nRoad ? at.main : at.single;
					continue;
				}
				const auto found = m_Nodes.find( key );
				if ( found == m_Nodes.end() || found->second.points.size() != 2 )
					return spots;
				const std::vector<Arm> arms = ArmsOf( found->second );
				if ( arms.size() != 2 || arms[0].nRoad == arms[1].nRoad )
					return spots;
				arm = arms[arms[0].nRoad == arm.nRoad ? 1 : 0];
			}
			return spots;
		}

		// The way a walk goes at a spot, turned right
		DVector RightOf( const Spot &spot ) const
		{
			const std::vector<DVector> &points = m_Roads[spot.nRoad].points;
			const DVector &a = points[spot.nPoint ? spot.nPoint - 1 : 0], &b = points[std::min<size_t>( spot.nPoint + 1, points.size() - 1 )];
			const DVector way = ( b - a ) * (double)spot.nWay;
			const double l = std::max( std::hypot( way.x, way.y ), 1e-9 );
			return DVector( way.y / l, -way.x / l, 0 );
		}

		// Which way an arm goes, over its first stretch
		DVector WayOf( const Arm &arm, double flOver ) const
		{
			const std::vector<DVector> &points = m_Roads[arm.nRoad].points;
			const DVector &from = points[arm.nPoint];
			DVector to = from;
			for ( int64_t k = (int64_t)arm.nPoint + arm.nWay; k >= 0 && k < (int64_t)points.size(); k += arm.nWay )
			{
				to = points[k];
				if ( std::hypot( to.x - from.x, to.y - from.y ) >= flOver )
					break;
			}
			const double l = std::max( std::hypot( to.x - from.x, to.y - from.y ), 1e-9 );
			return DVector( ( to.x - from.x ) / l, ( to.y - from.y ) / l, 0 );
		}

		// How far to the right of a line of spots a point is, looking along it, and where along
		struct Beside
		{
			double flRight = 0.0, flTop = 0.0, d = 0.0;
			uint32_t nRoad = 0;
			DVector on, right;
		};
		Beside BesideOf( const std::vector<Spot> &line, const DVector &p ) const
		{
			Beside best;
			double flNearest = DBL_MAX;
			for ( size_t i = 1; i < line.size(); i++ )
			{
				const DVector &a = m_Roads[line[i - 1].nRoad].points[line[i - 1].nPoint], &b = m_Roads[line[i].nRoad].points[line[i].nPoint];
				const double dx = b.x - a.x, dy = b.y - a.y, l = std::hypot( dx, dy );
				if ( l < 1e-3 )
					continue;
				const double t = std::clamp( ( ( p.x - a.x ) * dx + ( p.y - a.y ) * dy ) / ( l * l ), 0.0, 1.0 );
				const DVector on = a + ( b - a ) * t;
				const double flAway = std::hypot( p.x - on.x, p.y - on.y );
				if ( flAway >= flNearest )
					continue;
				flNearest = flAway;
				best.nRoad = line[i].nRoad;
				best.on = on, best.right = DVector( dy / l, -dx / l, 0 );
				best.flRight = ( p.x - on.x ) * best.right.x + ( p.y - on.y ) * best.right.y;
				const double zA = a.z - m_Roads[line[i - 1].nRoad].flMiddle, zB = b.z - m_Roads[line[i].nRoad].flMiddle;
				best.flTop = zA + ( zB - zA ) * t;
				best.d = line[i - 1].d + ( line[i].d - line[i - 1].d ) * t;
			}
			return best;
		}

		void FindNodes()
		{
			m_Nodes.clear(), m_Changes.clear(), m_Splits.clear(), m_At.clear(), m_Cuts.clear();
			for ( uint32_t r = 0; r < m_Roads.size(); r++ )
			{
				for ( uint32_t k = 0; IsLined( m_Roads[r] ) && k < m_Roads[r].points.size(); k++ )
					m_Nodes[KeyOf( m_Roads[r].points[k] )].points.push_back( { r, k } );
			}
			for ( const Road &road : m_Roads )
			{
				for ( size_t k = 0; !IsLined( road ) && k < road.points.size(); k++ )
				{
					const auto found = m_Nodes.find( KeyOf( road.points[k] ) );
					if ( found != m_Nodes.end() )
						found->second.bOther = true;
				}
			}
			// in the same order each time
			std::vector<uint64_t> keys;
			for ( const auto &[key, node] : m_Nodes )
			{
				if ( node.points.size() > 1 && !node.bOther )
					keys.push_back( key );
			}
			std::sort( keys.begin(), keys.end() );
			for ( uint64_t key : keys )
			{
				const std::vector<Arm> arms = ArmsOf( m_Nodes[key] );
				if ( arms.size() == 2 && arms[0].nRoad != arms[1].nRoad && LanesOf( m_Roads[arms[0].nRoad] ) != LanesOf( m_Roads[arms[1].nRoad] ) )
					m_Changes.insert( key );
			}
			for ( uint64_t key : keys )
			{
				Split split;
				if ( Splits( ArmsOf( m_Nodes[key] ), split ) )
				{
					m_At[key] = m_Splits.size();
					m_Splits.push_back( split );
				}
			}
		}

		bool Splits( std::vector<Arm> arms, Split &split )
		{
			auto isOut = [&]( const Arm &arm ) { return FlowOf( m_Roads[arm.nRoad] ) == arm.nWay; };
			const double flLeast = Units( MergeLeastMetres );
			const int nOut = (int)std::count_if( arms.begin(), arms.end(), isOut );
			if ( arms.size() == 2 && nOut == 1 && arms[0].nRoad != arms[1].nRoad )
			{
				split.single = isOut( arms[0] ) ? arms[1] : arms[0], split.main = isOut( arms[0] ) ? arms[0] : arms[1];
				const Road &from = m_Roads[split.single.nRoad], &to = m_Roads[split.main.nRoad];
				const int nLess = LanesOf( from ) - LanesOf( to );
				if ( !nLess || WayOf( split.single, flLeast ).Dot( WayOf( split.main, flLeast ) ) > -0.9 || Walk( split.main, flLeast * 2.0 ).back().d < flLeast )
					return false;
				split.flMain = nLess * -0.5 * Units( from.rule.pSizes->flLane );
				split.flSide = split.flApart = 0.0;
				return true;
			}
			if ( arms.size() != 3 || ( nOut != 1 && nOut != 2 ) )
				return false;
			const auto single = std::find_if( arms.begin(), arms.end(), [&]( const Arm &arm ) { return isOut( arm ) == ( nOut == 1 ); } );
			split.single = *single;
			arms.erase( single );
			const Road &one = m_Roads[split.single.nRoad];
			// the one that's the same road, or like it, or bigger, or straighter
			auto score = [&]( const Arm &arm ) {
				const Road &road = m_Roads[arm.nRoad];
				return std::make_tuple( arm.nRoad == split.single.nRoad, road.rule.nRule == one.rule.nRule, LanesOf( road ), -WayOf( arm, flLeast ).Dot( WayOf( split.single, flLeast ) ) );
			};
			if ( score( arms[1] ) > score( arms[0] ) )
				std::swap( arms[0], arms[1] );
			split.main = arms[0], split.ramp = arms[1];
			const Road &main = m_Roads[split.main.nRoad], &ramp = m_Roads[split.ramp.nRoad];
			if ( split.main.nRoad == split.single.nRoad && LanesOf( ramp ) > LanesOf( main ) && ramp.rule.nRule == main.rule.nRule )
				m_Cuts[split.main.nRoad].insert( split.main.nPoint );
			const DVector back = WayOf( split.single, flLeast );
			if ( split.ramp.nRoad == split.main.nRoad || split.ramp.nRoad == split.single.nRoad || back.Dot( WayOf( split.main, flLeast ) ) > -0.8 || back.Dot( WayOf( split.ramp, flLeast ) ) > -0.7 )
				return false;
			const std::vector<Spot> mainWalk = Walk( split.main, Units( MergeFollowMetres ) ), rampWalk = Walk( split.ramp, Units( MergeFollowMetres ) );
			if ( mainWalk.back().d < flLeast || rampWalk.back().d < flLeast )
				return false;
			// where they've come apart
			for ( const Spot &spot : rampWalk )
			{
				const double flRight = BesideOf( mainWalk, m_Roads[spot.nRoad].points[spot.nPoint] ).flRight;
				if ( fabs( flRight ) > Units( 1.0 ) )
				{
					split.flSide = flRight > 0.0 ? 1.0 : -1.0;
					if ( fabs( flRight ) > Units( 4.0 ) )
						break;
				}
			}
			if ( split.flSide == 0.0 )
				return false;
			const double l = Units( one.rule.pSizes->flLane );
			const int nOne = LanesOf( one ), nMain = LanesOf( main ), nRamp = LanesOf( ramp );
			split.flMain = split.main.nRoad == split.single.nRoad ? 0.0 : split.flSide * ( nMain - nOne ) * 0.5 * l;
			// the ramp's outside lane goes on from the outside one there is
			const double flOutside = std::max( nOne * 0.5, nMain - nOne * 0.5 );
			split.flApart = std::max( ( flOutside - nRamp * 0.5 ) * l - split.flMain * split.flSide, Units( 0.15 ) );
			return true;
		}

		// Points close together near a split, on the same line
		void Fill( Road &road ) const
		{
			std::vector<DVector> points;
			const double flStep = Units( MergeStepMetres );
			for ( size_t k = 0; k < road.points.size(); k++ )
			{
				points.push_back( road.points[k] );
				if ( k + 1 == road.points.size() )
					break;
				const DVector span = road.points[k + 1] - road.points[k];
				const int nParts = (int)ceil( std::hypot( span.x, span.y ) / flStep - 0.2 );
				for ( int i = 1; i < nParts; i++ )
					points.push_back( road.points[k] + span * ( (double)i / nParts ) );
			}
			road.points.swap( points );
		}

		// A ramp kept beside the main road until its own line's further off
		void Follow( const Split &split, std::vector<Spot> ramp, const std::vector<Spot> &main )
		{
			struct Move
			{
				Beside beside;
				double flPush = 0.0, d = 0.0;
				bool bBeside = false;
			};
			// until it's well off or turned away: it can come back under the road it left
			for ( size_t i = 1; i < ramp.size(); i++ )
			{
				const Beside beside = BesideOf( main, m_Roads[ramp[i].nRoad].points[ramp[i].nPoint] );
				const double d = beside.flRight * split.flSide, flAlong = beside.right.Dot( RightOf( ramp[i] ) );
				if ( ramp[i].d < Units( 80.0 ) || ( d < split.flApart + Units( 25.0 ) && d > Units( -6.0 ) && flAlong > 0.6 ) )
					continue;
				ramp.resize( i + 1 );
				break;
			}
			std::vector<Move> moves( ramp.size() );
			const double flEnd = ramp.back().d, l = Units( m_Roads[split.single.nRoad].rule.pSizes->flLane );
			double flApart = split.flApart;
			for ( size_t i = 0; i < ramp.size(); i++ )
			{
				Move &move = moves[i];
				move.beside = BesideOf( main, m_Roads[ramp[i].nRoad].points[ramp[i].nPoint] );
				move.d = move.beside.flRight * split.flSide;
				// past the end of what it's beside there's nothing to keep off
				move.bBeside = move.beside.d < main.back().d - 1.0;
				if ( !move.bBeside )
					continue;
				// with a lane more or less it's that much further off
				const double flTo = split.flApart + ( LanesOf( m_Roads[move.beside.nRoad] ) - LanesOf( m_Roads[split.main.nRoad] ) ) * 0.5 * l;
				const double flMost = i ? ( ramp[i].d - ramp[i - 1].d ) / MergeSlope : 0.0;
				flApart += std::clamp( flTo - flApart, -flMost, flMost );
				const double flSoft = Units( MergeSoftMetres ) * std::min( ramp[i].d / Units( 40.0 ), 1.0 );
				move.flPush = 0.5 * ( flApart - move.d + sqrt( ( move.d - flApart ) * ( move.d - flApart ) + flSoft * flSoft ) );
				if ( move.flPush < 1.0 )
					move.flPush = 0.0;
			}
			// back on its own line for the junction it ends at
			const double flLast = moves.back().flPush, flFade = std::min( flLast * MergeSlope, flEnd * 0.9 );
			for ( size_t i = 0; i < ramp.size() && flLast > 0.0; i++ )
			{
				const double t = std::clamp( ( flEnd - ramp[i].d ) / std::max( flFade, 1.0 ), 0.0, 1.0 );
				moves[i].flPush *= t * t * ( 3.0 - 2.0 * t );
			}
			// evened out along it but for its ends
			for ( int nPass = 0; nPass < 8; nPass++ )
			{
				double flBefore = moves[0].flPush;
				for ( size_t i = 1; i + 1 < moves.size(); i++ )
				{
					const double flWas = moves[i].flPush;
					moves[i].flPush = ( flBefore + flWas * 2.0 + moves[i + 1].flPush ) * 0.25;
					flBefore = flWas;
				}
			}
			const double flLevel = Units( MergeLevelMetres );
			double flOff = 0.0, flOffFrom = 0.0;
			bool bClear = false;
			for ( size_t i = 0; i < ramp.size(); i++ )
			{
				const Move &move = moves[i];
				const Road &road = m_Roads[ramp[i].nRoad];
				DVector &p = m_Roads[ramp[i].nRoad].points[ramp[i].nPoint];
				p = p + move.beside.right * ( split.flSide * move.flPush );
				// as high as what it's beside, and from there back to its own height
				double f = 1.0;
				if ( flLast > 0.0 )
					f = std::clamp( ( flEnd - ramp[i].d ) / std::max( flFade, 1.0 ), 0.0, 1.0 );
				if ( move.bBeside && !bClear && move.d + move.flPush - ( WideOf( road ) + WideOf( m_Roads[move.beside.nRoad] ) ) * 0.5 < flLevel )
				{
					flOff = ( move.beside.flTop + road.flMiddle - p.z ) * f, flOffFrom = ramp[i].d;
					p.z += flOff;
					continue;
				}
				bClear = true;
				const double flLeft = std::max( 0.0, fabs( flOff ) - ( ramp[i].d - flOffFrom ) * MergeGrade ) * f;
				p.z += flOff < 0.0 ? -flLeft : flLeft;
			}
		}

		std::vector<Road> &m_Roads;
		georef::Place m_Place;
		std::unordered_map<uint64_t, Node> m_Nodes;
		// where only the number of lanes changes
		std::unordered_set<uint64_t> m_Changes;
		std::vector<Split> m_Splits;
		// points of roads to end them at
		std::map<uint32_t, std::set<uint32_t>> m_Cuts;
		// which of them is at a node
		std::unordered_map<uint64_t, size_t> m_At;
	};

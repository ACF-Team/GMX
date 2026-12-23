// Street lamps, as foliage: where OpenStreetMap has them, and spaced along the roads in towns where it doesn't. Included by
// gmximport.cpp

	// A row of the lamp rules, for the road a lamp is beside. First match wins. Besides the road's tags and its places, there's
	// "setting", town within reach of a building or wild
	struct LampRule
	{
		std::string name;
		std::vector<roadrules::Condition> conditions;
		// gmx_foliages' names, a road has one of them. Empty makes none
		std::vector<std::string> kinds;
		// metres from one to the next along it, 0 for only the mapped ones
		double flSpacing = 50.0;
		enum
		{
			SideRight,
			SideAlternate,
			SideBoth,
		};
		int nSides = SideAlternate;
	};

	// How far from a road's edge lamps stand, how far from everything else, and how far lamps put by rule are from mapped
	// ones, in metres
	double LampOffMetres = 0.6, LampClearMetres = 0.35, LampApartMetres = 45.0;

	// Keys of the "lamprules" chunk: "offset", "clear" and "apart" for all of them, "rule" starts one, then "condition"
	// "tag|op|value", "foliage" "a, b", "spacing" and "sides" "right", "alternate" or "both"
	std::vector<LampRule> LoadLampRules( const Chunk &chunk )
	{
		std::vector<LampRule> rules;
		for ( const Chunk::Item &item : chunk.items )
		{
			if ( item.key == "rule" )
			{
				rules.push_back( {} );
				rules.back().name = item.value;
				continue;
			}
			if ( rules.empty() )
			{
				if ( !values::Set( { { "offset", &LampOffMetres, 0.0, 100.0 }, { "clear", &LampClearMetres, 0.0, 100.0 }, { "apart", &LampApartMetres, 1.0, 1000.0 } }, item.key.c_str(), item.value.c_str() ) )
					NoSuchKey( "lamp rules", item );
				continue;
			}
			LampRule &rule = rules.back();
			if ( item.key == "condition" )
				roadrules::ReadCondition( item.value.c_str(), rule.conditions );
			else if ( item.key == "foliage" )
			{
				rule.kinds.clear();
				for ( const char *p = item.value.c_str(); *( p += strspn( p, ", " ) ); p += strcspn( p, "," ) )
					rule.kinds.push_back( std::string( p, strcspn( p, "," ) ) );
			}
			else if ( item.key == "spacing" )
				rule.flSpacing = atof( item.value.c_str() );
			else if ( item.key == "sides" )
				rule.nSides = item.value == "right" ? LampRule::SideRight : item.value == "both" ? LampRule::SideBoth : LampRule::SideAlternate;
			else
				NoSuchKey( "lamp rules", item );
		}
		return rules;
	}

	// A region's lamps as mesh objects with foliage, one for each square of it. own: the roads that are the region's.
	// mapped: OpenStreetMap's lamps in it and a little past it
	std::vector<hammermesh::Mesh> LampMeshes( const std::vector<Road> &roads, const std::vector<uint32_t> &own, const std::vector<std::pair<double, double>> &mapped, double flLeft, double flBottom,
		double flRegion, const std::vector<LampRule> &rules, const std::vector<std::string> &kinds, const Places &places, const Beside &beside, const std::vector<Ground> &grounds,
		const georef::Place &place, std::vector<std::atomic<size_t>> &counts )
	{
		const double flSquare = 65536.0, flUnit = georef::Units( place, 1.0 );
		// on a sidewalk's outer half, off every other road, and none by rule this near a mapped one
		const double flOff = LampOffMetres * flUnit, flClear = LampClearMetres * flUnit, flApart = LampApartMetres * flUnit;
		std::map<std::pair<int, int>, hammermesh::Mesh> squares;
		std::unordered_map<uint64_t, std::vector<std::pair<double, double>>> placed;
		auto cell = [&]( double x, double y, int dx, int dy ) { return (uint64_t)(uint32_t)( (int)floor( x / flApart ) + dx ) << 32 | (uint32_t)( (int)floor( y / flApart ) + dy ); };
		auto near = [&]( double x, double y, double flReach ) {
			for ( int dy = -1; dy <= 1; dy++ )
			{
				for ( int dx = -1; dx <= 1; dx++ )
				{
					const auto found = placed.find( cell( x, y, dx, dy ) );
					if ( found == placed.end() )
						continue;
					for ( const auto &[ox, oy] : found->second )
					{
						if ( ( ox - x ) * ( ox - x ) + ( oy - y ) * ( oy - y ) < flReach * flReach )
							return true;
					}
				}
			}
			return false;
		};
		auto ruleOf = [&]( const Road &road, double x, double y ) -> const LampRule * {
			osm::Tags tags = road.tags;
			places.AddTags( x, y, tags );
			double ox, oy;
			tags.push_back( { "setting", beside.House( x, y, ox, oy ) < DBL_MAX ? "town" : "wild" } );
			for ( const LampRule &rule : rules )
			{
				if ( roadrules::Matches( rule.conditions, tags ) )
					return rule.kinds.empty() ? nullptr : &rule;
			}
			return nullptr;
		};
		// facing: towards the road
		auto put = [&]( const LampRule &rule, const Road &road, double x, double y, double z, double facingX, double facingY ) {
			hammermesh::Mesh &mesh = squares[{ (int)floor( y / flSquare ), (int)floor( x / flSquare ) }];
			if ( !mesh.hasFoliage )
			{
				mesh.hasFoliage = true;
				mesh.collision = hammermesh::CollisionNone;
				mesh.foliage.kinds = kinds;
				mesh.foliage.origin[0] = floor( x / flSquare ) * flSquare, mesh.foliage.origin[1] = floor( y / flSquare ) * flSquare, mesh.foliage.origin[2] = floor( z );
			}
			const uint32_t seed = (uint32_t)( (uint64_t)road.ways[0] * 0x9E3779B97F4A7C15ull >> 40 );
			hammermesh::FoliagePoint point;
			point.position[0] = (float)( x - mesh.foliage.origin[0] ), point.position[1] = (float)( y - mesh.foliage.origin[1] ), point.position[2] = (float)( z - mesh.foliage.origin[2] );
			// as high as its model
			point.height = 0.0f;
			point.kind = (uint16_t)( std::find( kinds.begin(), kinds.end(), rule.kinds[seed % rule.kinds.size()] ) - kinds.begin() );
			point.turn = (uint16_t)(int)llround( atan2( facingY, facingX ) / ( 2.0 * georef::Pi ) * 65536.0 );
			mesh.foliage.points.push_back( point );
			placed[cell( x, y, 0, 0 )].push_back( { x, y } );
			counts[&rule - rules.data()]++;
		};
		auto inside = [&]( double x, double y ) { return x >= flLeft && y >= flBottom && x < flLeft + flRegion && y < flBottom + flRegion; };
		auto groundAt = [&]( double x, double y, double z ) {
			for ( const Ground &ground : grounds )
			{
				double flGround;
				if ( ground.Height( x, y, flGround ) )
					return std::clamp( flGround, z - 1.5 * flUnit, z + 0.3 * flUnit );
			}
			return z;
		};
		// a road's top at the place nearest to one, and whether a sidewalk's on that side
		auto roadTop = [&]( const Road &road, double x, double y, bool &bSidewalk ) {
			double best = DBL_MAX, z = 0.0;
			for ( size_t i = 0; i + 1 < road.points.size(); i++ )
			{
				const DVector &a = road.points[i], &b = road.points[i + 1];
				const double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
				const double t = l > 0.0 ? std::clamp( ( ( x - a.x ) * dx + ( y - a.y ) * dy ) / l, 0.0, 1.0 ) : 0.0;
				const double ox = x - a.x - dx * t, oy = y - a.y - dy * t;
				if ( ox * ox + oy * oy >= best )
					continue;
				best = ox * ox + oy * oy;
				z = a.z + ( b.z - a.z ) * t;
				const bool bRight = dx * oy - dy * ox < 0.0;
				const int nSides = road.rule.nSides;
				bSidewalk = nSides == roadrules::SidesBoth || nSides == ( bRight ? roadrules::SidesRight : roadrules::SidesLeft );
			}
			return z - road.flMiddle;
		};

		for ( const auto &[mx, my] : mapped )
		{
			double x = mx, y = my, outX = 0.0, outY = 0.0;
			uint32_t seed = 0, r = 0;
			double flRoad = beside.Road( x, y, outX, outY, seed, &r );
			if ( flRoad == DBL_MAX || r >= roads.size() )
				continue;
			if ( flRoad < flOff )
			{
				// drawn a little into the road. One in the middle of it stands on what divides it
				if ( flRoad < -2.5 * flUnit )
					continue;
				x += outX * ( flOff - flRoad ), y += outY * ( flOff - flRoad );
				double ox, oy;
				uint32_t other;
				if ( beside.Road( x, y, ox, oy, other ) < flClear )
					continue;
			}
			if ( near( x, y, 2.0 * flUnit ) )
				continue;
			const LampRule *pRule = ruleOf( roads[r], x, y );
			if ( !pRule )
				continue;
			bool bSidewalk = false;
			double z = roadTop( roads[r], x, y, bSidewalk );
			const bool bOn = bSidewalk && flRoad < 2.0 * flUnit;
			z = bOn ? z + roadrules::KerbHeight( roads[r].rule, place ) : groundAt( x, y, z );
			if ( inside( x, y ) )
				put( *pRule, roads[r], x, y, z, -outX, -outY );
			else
				placed[cell( x, y, 0, 0 )].push_back( { x, y } );
		}

		for ( uint32_t r : own )
		{
			const Road &road = roads[r];
			if ( road.bBridge || road.points.size() < 2 )
				continue;
			std::vector<double> at( 1, 0.0 );
			for ( size_t i = 0; i + 1 < road.points.size(); i++ )
			{
				const DVector &a = road.points[i], &b = road.points[i + 1];
				at.push_back( at.back() + sqrt( ( b.x - a.x ) * ( b.x - a.x ) + ( b.y - a.y ) * ( b.y - a.y ) ) );
			}
			const DVector &middle = road.points[road.points.size() / 2];
			// its places are its middle's, what's beside it is each lamp's
			osm::Tags tags = road.tags;
			places.AddTags( middle.x, middle.y, tags );
			tags.push_back( { "setting", "town" } );
			const LampRule *pRule = nullptr;
			for ( const LampRule &rule : rules )
			{
				if ( roadrules::Matches( rule.conditions, tags ) )
				{
					pRule = &rule;
					break;
				}
			}
			if ( !pRule || pRule->kinds.empty() || pRule->flSpacing <= 0.0 )
				continue;
			const double flSpacing = pRule->flSpacing * flUnit, flHalf = road.rule.flWidth * 0.5 * flUnit;
			const int n = (int)floor( at.back() / flSpacing + 0.5 );
			size_t i = 0;
			for ( int k = 0; k < n; k++ )
			{
				const double s = ( k + 0.5 ) * at.back() / n;
				while ( i + 2 < at.size() && at[i + 1] < s )
					i++;
				const DVector &a = road.points[i], &b = road.points[i + 1];
				const double l = std::max( at[i + 1] - at[i], 1e-6 ), t = std::clamp( ( s - at[i] ) / l, 0.0, 1.0 );
				const double dx = ( b.x - a.x ) / l, dy = ( b.y - a.y ) / l;
				for ( int nSide : { 1, -1 } )
				{
					if ( nSide < 0 ? pRule->nSides == LampRule::SideRight : false )
						continue;
					if ( pRule->nSides == LampRule::SideAlternate && nSide != ( k & 1 ? 1 : -1 ) )
						continue;
					const double outX = dy * nSide, outY = -dx * nSide;
					const double x = a.x + ( b.x - a.x ) * t + outX * ( flHalf + flOff ), y = a.y + ( b.y - a.y ) * t + outY * ( flHalf + flOff );
					double ox, oy;
					uint32_t other;
					const double flHouse = beside.House( x, y, ox, oy );
					if ( flHouse == DBL_MAX || flHouse < flClear || beside.Road( x, y, ox, oy, other ) < flClear )
						continue;
					if ( near( x, y, pRule->nSides == LampRule::SideBoth ? flSpacing * 0.3 : std::min( flSpacing * 0.6, flApart ) ) )
						continue;
					const int nSides = road.rule.nSides;
					const bool bSidewalk = nSides == roadrules::SidesBoth || nSides == ( nSide > 0 ? roadrules::SidesRight : roadrules::SidesLeft );
					const double z = a.z + ( b.z - a.z ) * t - road.flMiddle;
					if ( inside( x, y ) )
						put( *pRule, road, x, y, bSidewalk ? z + roadrules::KerbHeight( road.rule, place ) : groundAt( x, y, z ), -outX, -outY );
				}
			}
		}
		std::vector<hammermesh::Mesh> meshes;
		for ( auto &[key, mesh] : squares )
			meshes.push_back( std::move( mesh ) );
		return meshes;
	}

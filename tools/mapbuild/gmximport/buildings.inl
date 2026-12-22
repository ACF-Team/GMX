// Buildings from OpenStreetMap: each way tagged building is a face of a mesh object, its outline on the ground, with a
// height, a style and a roof. Included by gmximport.cpp

	// A row of the building rules: what a matching building is made as. First match wins
	struct BuildingRule
	{
		std::string name;
		std::vector<roadrules::Condition> conditions;
		// gmx_building_styles' names, one of them a building. Empty makes none
		std::vector<std::string> styles;
		// storeys without a height or levels tag, one of them a building
		std::vector<int> storeys = { 1 };
		double flStorey = 3.0;
		// what it covers, in square metres
		double flLeast = 0.0, flMost = 1e30;
	};

	// Keys of the "buildingrules" chunk: "rule" starts one, then "condition" "tag|op|value", "style" "a, b", "storeys" "1, 2",
	// "storeyheight" and "area" "least most"
	std::vector<BuildingRule> LoadBuildingRules( const Chunk &chunk )
	{
		std::vector<BuildingRule> rules;
		for ( const Chunk::Item &item : chunk.items )
		{
			if ( item.key == "rule" )
			{
				rules.push_back( {} );
				rules.back().name = item.value;
				continue;
			}
			if ( rules.empty() )
				continue;
			BuildingRule &rule = rules.back();
			if ( item.key == "condition" )
			{
				roadrules::Rules one( 1 );
				roadrules::LoadKey( one, "condition", item.value.c_str() );
				rule.conditions.insert( rule.conditions.end(), one[0].conditions.begin(), one[0].conditions.end() );
			}
			else if ( item.key == "style" )
			{
				rule.styles.clear();
				for ( const char *p = item.value.c_str(); *( p += strspn( p, ", " ) ); p += strcspn( p, "," ) )
					rule.styles.push_back( std::string( p, strcspn( p, "," ) ) );
			}
			else if ( item.key == "storeyheight" )
				rule.flStorey = std::max( atof( item.value.c_str() ), 1.0 );
			else if ( item.key == "area" )
				sscanf( item.value.c_str(), "%lf %lf", &rule.flLeast, &rule.flMost );
			else if ( item.key == "storeys" )
			{
				rule.storeys.clear();
				for ( const char *p = item.value.c_str(); *p; )
				{
					char *pEnd;
					const long n = strtol( p, &pEnd, 10 );
					if ( pEnd == p )
						break;
					rule.storeys.push_back( std::max( (int)n, 1 ) );
					p = pEnd + strspn( pEnd, ", " );
				}
				if ( rule.storeys.empty() )
					rule.storeys = { 1 };
			}
		}
		return rules;
	}

	// Named places on the map: areas by their outlines, and spots, each building's the nearest within reach. What a
	// building is in counts as tags of it: "city" "Springfield"
	struct Places
	{
		struct Area
		{
			std::string key, name;
			std::vector<std::pair<double, double>> outline;
			double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
		};
		struct Spot
		{
			std::string key, name;
			double x = 0.0, y = 0.0, flReach = 0.0;
		};
		std::vector<Area> areas;
		std::vector<Spot> spots;

		void AddTags( double x, double y, osm::Tags &tags ) const
		{
			for ( const Area &area : areas )
			{
				if ( x < area.x0 || y < area.y0 || x > area.x1 || y > area.y1 || !roadrules::TagOf( tags, area.key.c_str() ).empty() )
					continue;
				bool bIn = false;
				for ( size_t i = 0, k = area.outline.size() - 1; i < area.outline.size(); k = i++ )
				{
					const auto &[ax, ay] = area.outline[i];
					const auto &[bx, by] = area.outline[k];
					if ( ( ay > y ) != ( by > y ) && x < ( bx - ax ) * ( y - ay ) / ( by - ay ) + ax )
						bIn = !bIn;
				}
				if ( bIn )
					tags.push_back( { area.key, area.name } );
			}
			std::map<std::string, std::pair<double, const Spot *>> nearest;
			for ( const Spot &spot : spots )
			{
				const double d = ( spot.x - x ) * ( spot.x - x ) + ( spot.y - y ) * ( spot.y - y );
				if ( d > spot.flReach * spot.flReach )
					continue;
				auto &best = nearest[spot.key];
				if ( !best.second || d < best.first )
					best = { d, &spot };
			}
			for ( const auto &[key, best] : nearest )
			{
				if ( roadrules::TagOf( tags, key.c_str() ).empty() )
					tags.push_back( { key, best.second->name } );
			}
		}
	};

	// "area" { "key" "city" "name" "Springfield" "outline" "lat lon, lat lon, ..." } and
	// "spot" { "key" "district" "name" "Old Town" "at" "lat lon" "reach" "metres" }
	void LoadPlaces( const Chunk &chunk, const georef::Place &place, Places &out )
	{
		for ( const Chunk::Item &item : chunk.items )
		{
			if ( !item.pChunk )
				continue;
			const std::string &key = item.pChunk->Value( "key" ), &name = item.pChunk->Value( "name" );
			if ( item.pChunk->name == "spot" )
			{
				Places::Spot spot{ key, name };
				double lat = 0.0, lon = 0.0;
				if ( sscanf( item.pChunk->Value( "at" ).c_str(), "%lf %lf", &lat, &lon ) != 2 )
					continue;
				georef::ToMap( place, lat, lon, spot.x, spot.y );
				spot.flReach = georef::Units( place, atof( item.pChunk->Value( "reach" ).c_str() ) );
				out.spots.push_back( std::move( spot ) );
			}
			else if ( item.pChunk->name == "area" )
			{
				Places::Area area{ key, name };
				const std::string &outline = item.pChunk->Value( "outline" );
				for ( const char *p = outline.c_str(); *p; )
				{
					char *pEnd;
					const double lat = strtod( p, &pEnd );
					if ( pEnd == p )
						break;
					const double lon = strtod( pEnd, &pEnd );
					double x, y;
					georef::ToMap( place, lat, lon, x, y );
					area.outline.push_back( { x, y } );
					area.x0 = std::min( area.x0, x ), area.x1 = std::max( area.x1, x );
					area.y0 = std::min( area.y0, y ), area.y1 = std::max( area.y1, y );
					p = pEnd + strspn( pEnd, ", " );
				}
				if ( area.outline.size() >= 3 )
					out.areas.push_back( std::move( area ) );
			}
		}
	}

	// The buildings in one region of the map
	struct RegionBuildings
	{
		std::vector<std::vector<DVector>> outlines;
		std::vector<hammermesh::BuildingFace> faces;
	};

	// An outline without points that say nothing: doubled ones and those along a straight side
	void Tidy( std::vector<DVector> &points, double flNear )
	{
		for ( bool bChanged = true; bChanged && points.size() > 3; )
		{
			bChanged = false;
			for ( size_t i = 0; i < points.size() && points.size() > 3; i++ )
			{
				const DVector &a = points[( i + points.size() - 1 ) % points.size()], &b = points[i], &c = points[( i + 1 ) % points.size()];
				const double dx = c.x - a.x, dy = c.y - a.y, length = sqrt( dx * dx + dy * dy );
				const double off = length > 1e-6 ? fabs( ( b.x - a.x ) * dy - ( b.y - a.y ) * dx ) / length : 0.0;
				const bool bBetween = ( b.x - a.x ) * dx + ( b.y - a.y ) * dy > 0.0 && ( b.x - c.x ) * dx + ( b.y - c.y ) * dy < 0.0;
				if ( ( off < flNear && bBetween ) || fabs( b.x - a.x ) + fabs( b.y - a.y ) < flNear )
				{
					points.erase( points.begin() + (ptrdiff_t)i );
					bChanged = true;
					i--;
				}
			}
		}
	}

	// A file's buildings, by the region the middle of each is in
	void ReadBuildings( const std::string &path, const std::vector<BuildingRule> &rules, const std::vector<std::string> &styles, const Places &places, const georef::Place &place,
		const std::vector<Ground> &grounds, double flRegion, std::map<std::pair<int, int>, RegionBuildings> &out, std::string &error )
	{
		osm::Data data;
		if ( !osm::Read( path.c_str(), data, error ) )
			return;
		std::sort( data.nodes.begin(), data.nodes.end(), []( const osm::Node &a, const osm::Node &b ) { return a.id < b.id; } );
		const double flUnit = georef::Units( place, 1.0 );
		std::vector<DVector> points;
		for ( const osm::Way &way : data.ways )
		{
			if ( way.nodes.size() < 4 || way.nodes.front() != way.nodes.back() || way.Tag( "building" ).empty() || way.Tag( "building" ) == "no" )
				continue;
			points.clear();
			for ( size_t n = 0; n + 1 < way.nodes.size(); n++ )
			{
				const osm::Node *pNode = data.FindNode( way.nodes[n] );
				if ( !pNode )
					continue;
				DVector p( 0, 0, 0 );
				georef::ToMap( place, pNode->flLatitude, pNode->flLongitude, p.x, p.y );
				points.push_back( p );
			}
			Tidy( points, 6.0 );
			double area = 0.0, x = 0.0, y = 0.0;
			for ( size_t i = 0; i < points.size(); i++ )
			{
				const DVector &a = points[i], &b = points[( i + 1 ) % points.size()];
				area += ( a.x - points[0].x ) * ( b.y - points[0].y ) - ( b.x - points[0].x ) * ( a.y - points[0].y );
				x += a.x / points.size(), y += a.y / points.size();
			}
			area = fabs( area ) * 0.5 / ( flUnit * flUnit );
			if ( points.size() < 3 || points.size() > 250 || area < 4.0 )
				continue;
			osm::Tags tags = way.tags;
			places.AddTags( x, y, tags );
			const BuildingRule *pRule = nullptr;
			for ( const BuildingRule &rule : rules )
			{
				if ( area >= rule.flLeast && area < rule.flMost && roadrules::Matches( rule.conditions, tags ) )
				{
					pRule = &rule;
					break;
				}
			}
			if ( !pRule || pRule->styles.empty() )
				continue;
			hammermesh::BuildingFace face{};
			face.seed = (uint32_t)( (uint64_t)way.id * 0x9E3779B97F4A7C15ull >> 32 );
			face.style = (uint16_t)( std::find( styles.begin(), styles.end(), pRule->styles[( face.seed >> 16 ) % pRule->styles.size()] ) - styles.begin() );
			const std::string &roof = way.Tag( "roof:shape" );
			face.roof = roof == "flat" ? hammermesh::RoofFlat : roof == "gabled" || roof == "gambrel" ? hammermesh::RoofGabled :
				roof == "hipped" || roof == "half-hipped" || roof == "pyramidal" ? hammermesh::RoofHipped : hammermesh::RoofFromStyle;
			const double flTagged = roadrules::Number( way.Tag( "height" ) ), flLevels = roadrules::Number( way.Tag( "building:levels" ) );
			double flHeight = pRule->flStorey * pRule->storeys[( face.seed >> 8 ) % pRule->storeys.size()];
			if ( flTagged >= 2.0 && flTagged < 400.0 )
				flHeight = flTagged;
			else if ( flLevels >= 1.0 && flLevels < 120.0 )
				flHeight = flLevels * pRule->flStorey;
			face.height = (float)( flHeight * flUnit );
			for ( DVector &p : points )
			{
				for ( const Ground &ground : grounds )
				{
					if ( ground.Height( p.x, p.y, p.z ) )
						break;
				}
			}
			RegionBuildings &region = out[{ (int)floor( y / flRegion ), (int)floor( x / flRegion ) }];
			region.outlines.push_back( points );
			region.faces.push_back( face );
		}
	}

	// A region's buildings as mesh objects, one for each square of it
	std::vector<hammermesh::Mesh> BuildingMeshes( const RegionBuildings &region, const std::vector<std::string> &styles )
	{
		const double flSquare = 65536.0;
		std::map<std::pair<int, int>, std::vector<uint32_t>> squares;
		for ( uint32_t b = 0; b < region.outlines.size(); b++ )
			squares[{ (int)floor( region.outlines[b][0].y / flSquare ), (int)floor( region.outlines[b][0].x / flSquare ) }].push_back( b );
		std::vector<hammermesh::Mesh> meshes;
		for ( const auto &[key, members] : squares )
		{
			hammermesh::Mesh mesh;
			mesh.data.materials = { "tools/toolsnodraw" };
			mesh.hasBuildings = true;
			mesh.buildings.styles = styles;
			for ( uint32_t b : members )
			{
				const std::vector<DVector> &outline = region.outlines[b];
				mesh.data.faceFirst.push_back( mesh.data.CornerCount() );
				mesh.data.faceSize.push_back( (uint32_t)outline.size() );
				for ( const DVector &p : outline )
				{
					mesh.data.cornerVerts.push_back( mesh.data.VertexCount() );
					mesh.data.positions.push_back( { p.x, p.y, p.z } );
				}
				mesh.buildings.faces.push_back( region.faces[b] );
			}
			hammermesh::RebuildEdges( mesh.data );
			meshes.push_back( std::move( mesh ) );
		}
		return meshes;
	}

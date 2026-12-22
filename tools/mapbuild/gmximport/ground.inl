// What the ground is made of in towns: painted amounts of the heightmaps' materials, shared out anew by rules. Included by
// gmximport.cpp

	// A row of the ground rules, for a place on the ground. First match wins. Its tags are its places, "setting", town
	// within reach of a building or wild, and "ground", the material there's most of
	struct GroundRule
	{
		std::string name;
		std::vector<roadrules::Condition> conditions;
		// materials, and each's share of what there is of all of them together. The same again gives the same
		std::vector<std::pair<std::string, double>> mix;
	};

	// Keys of the "groundrules" chunk: "rule" starts one, then "condition" "tag|op|value" and "mix" "material share, ..."
	std::vector<GroundRule> LoadGroundRules( const Chunk &chunk )
	{
		std::vector<GroundRule> rules;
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
			GroundRule &rule = rules.back();
			if ( item.key == "condition" )
			{
				roadrules::Rules one( 1 );
				roadrules::LoadKey( one, "condition", item.value.c_str() );
				rule.conditions.insert( rule.conditions.end(), one[0].conditions.begin(), one[0].conditions.end() );
			}
			else if ( item.key == "mix" )
			{
				double flAll = 0.0;
				for ( const char *p = item.value.c_str(); *( p += strspn( p, ", " ) ); p += strcspn( p, "," ) )
				{
					char szName[256];
					double flShare = 0.0;
					if ( sscanf( p, "%255[^ ,] %lf", szName, &flShare ) == 2 && flShare >= 0.0 )
						rule.mix.push_back( { szName, flShare } ), flAll += flShare;
				}
				for ( auto &[material, flShare] : rule.mix )
					flShare /= std::max( flAll, 1e-9 );
			}
		}
		return rules;
	}

	// The rules on every upright heightmap's baked amounts. houses: buildings' middles. How many points each rule had
	std::vector<size_t> MixGround( const Chunk &world, std::vector<hammermesh::Heightmap> &heightmaps, const std::vector<GroundRule> &rules, const Places &places,
		const std::vector<std::pair<double, double>> &houses, double flTown )
	{
		std::vector<std::atomic<size_t>> counts( rules.size() );
		for ( const Chunk::Item &item : world.items )
		{
			if ( !item.pChunk || item.pChunk->name != "heightmap" )
				continue;
			const Chunk &chunk = *item.pChunk;
			const auto found = std::find_if( heightmaps.begin(), heightmaps.end(), [&]( const hammermesh::Heightmap &h ) { return h.id == atoi( chunk.Value( "id" ).c_str() ); } );
			double origin[3] = {}, angles[3] = {}, size[2] = {};
			sscanf( chunk.Value( "origin" ).c_str(), "%lf %lf %lf", &origin[0], &origin[1], &origin[2] );
			sscanf( chunk.Value( "angles" ).c_str(), "%lf %lf %lf", &angles[0], &angles[1], &angles[2] );
			sscanf( chunk.Value( "size" ).c_str(), "%lf %lf", &size[0], &size[1] );
			if ( found == heightmaps.end() || angles[0] || angles[1] || angles[2] || found->grid.pointsX < 2 || found->grid.pointsY < 2 )
				continue;
			hammermesh::Heightmap &map = *found;
			std::vector<std::string> materials;
			for ( int s = 0; s < 64; s++ )
			{
				const std::string name = chunk.Value( ( s ? "material" + std::to_string( s ) : std::string( "material" ) ).c_str() );
				if ( name.empty() )
					break;
				materials.push_back( name );
			}
			const double stepX = size[0] / ( map.grid.pointsX - 1 ), stepY = size[1] / ( map.grid.pointsY - 1 );
			const double x0 = origin[0] - size[0] * 0.5, y0 = origin[1] - size[1] * 0.5;
			// a rule's materials as slots, empty where the heightmap lacks one
			std::vector<std::vector<std::pair<size_t, double>>> mixes( rules.size() );
			for ( size_t r = 0; r < rules.size(); r++ )
			{
				for ( const auto &[material, flShare] : rules[r].mix )
				{
					const auto at = std::find( materials.begin(), materials.end(), material );
					if ( at == materials.end() )
					{
						mixes[r].clear();
						break;
					}
					mixes[r].push_back( { (size_t)( at - materials.begin() ), flShare } );
				}
			}
			std::vector<uint8_t> town( (size_t)map.grid.pointsX * map.grid.pointsY, 0 );
			const int nReachX = std::max( 1, (int)lround( flTown / stepX ) ), nReachY = std::max( 1, (int)lround( flTown / stepY ) );
			for ( const auto &[hx, hy] : houses )
			{
				const int i = (int)lround( ( hx - x0 ) / stepX ), j = (int)lround( ( hy - y0 ) / stepY );
				for ( int y = std::max( 0, j - nReachY ); y <= std::min( (int)map.grid.pointsY - 1, j + nReachY ); y++ )
				{
					for ( int x = std::max( 0, i - nReachX ); x <= std::min( (int)map.grid.pointsX - 1, i + nReachX ); x++ )
						town[(size_t)y * map.grid.pointsX + x] = 1;
				}
			}
			// by tile, its amounts of each slot: the first's are what the others leave
			const uint32_t nAcross = hammermesh::TilesAcross( map.grid.pointsX, map.grid.tilePoints ), nDown = hammermesh::TilesAcross( map.grid.pointsY, map.grid.tilePoints );
			std::vector<std::vector<hammermesh::HeightTile *>> tiles( (size_t)nAcross * nDown, std::vector<hammermesh::HeightTile *>( materials.size(), nullptr ) );
			for ( hammermesh::HeightTile &tile : map.baked )
			{
				if ( tile.channel > hammermesh::ChannelMaterial && tile.channel < hammermesh::ChannelMaterial + materials.size() && tile.x < nAcross && tile.y < nDown )
					tiles[(size_t)tile.y * nAcross + tile.x][tile.channel - hammermesh::ChannelMaterial] = &tile;
			}
			std::vector<std::vector<hammermesh::HeightTile>> added( tiles.size() );
			ParallelEach( tiles.size(), [&]( size_t t ) {
				const uint32_t tx = (uint32_t)( t % nAcross ), ty = (uint32_t)( t / nAcross );
				uint32_t w, h;
				hammermesh::TileSize( map.grid, tx, ty, w, h );
				std::vector<std::vector<float>> amounts( materials.size() );
				for ( size_t s = 1; s < materials.size(); s++ )
				{
					amounts[s].assign( (size_t)w * h, 0.0f );
					if ( tiles[t][s] && tiles[t][s]->values.size() == amounts[s].size() )
						amounts[s] = tiles[t][s]->values;
				}
				bool bChanged = false;
				const uint32_t Square = 8;
				for ( uint32_t sy = 0; sy < h; sy += Square )
				{
					for ( uint32_t sx = 0; sx < w; sx += Square )
					{
						const uint32_t gx = tx * map.grid.tilePoints + sx, gy = ty * map.grid.tilePoints + sy;
						osm::Tags where;
						places.AddTags( x0 + ( gx + Square * 0.5 ) * stepX, y0 + ( gy + Square * 0.5 ) * stepY, where );
						// the rule for each material that can be most, in town and out
						std::vector<int> picked( materials.size() * 2, -2 );
						for ( uint32_t y = sy; y < std::min( sy + Square, h ); y++ )
						{
							for ( uint32_t x = sx; x < std::min( sx + Square, w ); x++ )
							{
								const size_t at = (size_t)y * w + x;
								double flRest = 1.0;
								size_t most = 0;
								for ( size_t s = 1; s < materials.size(); s++ )
									flRest -= amounts[s][at];
								double flMost = flRest;
								for ( size_t s = 1; s < materials.size(); s++ )
								{
									if ( amounts[s][at] > flMost )
										flMost = amounts[s][at], most = s;
								}
								const bool bTown = town[( (size_t)ty * map.grid.tilePoints + y ) * map.grid.pointsX + (size_t)tx * map.grid.tilePoints + x] != 0;
								int &nRule = picked[most * 2 + bTown];
								if ( nRule == -2 )
								{
									osm::Tags tags = where;
									tags.push_back( { "setting", bTown ? "town" : "wild" } );
									tags.push_back( { "ground", materials[most] } );
									nRule = -1;
									for ( size_t r = 0; r < rules.size() && nRule < 0; r++ )
									{
										if ( roadrules::Matches( rules[r].conditions, tags ) )
											nRule = (int)r;
									}
								}
								if ( nRule < 0 || mixes[nRule].empty() )
									continue;
								double flAll = 0.0;
								for ( const auto &[slot, flShare] : mixes[nRule] )
									flAll += slot ? amounts[slot][at] : std::max( flRest, 0.0 );
								for ( const auto &[slot, flShare] : mixes[nRule] )
								{
									if ( slot )
										amounts[slot][at] = (float)( flAll * flShare );
								}
								counts[nRule]++;
								bChanged = true;
							}
						}
					}
				}
				if ( !bChanged )
					return;
				for ( size_t s = 1; s < materials.size(); s++ )
				{
					if ( tiles[t][s] )
						tiles[t][s]->values = std::move( amounts[s] );
					else if ( std::any_of( amounts[s].begin(), amounts[s].end(), []( float v ) { return v > 0.0f; } ) )
						added[t].push_back( { tx, ty, (uint16_t)( hammermesh::ChannelMaterial + s ), std::move( amounts[s] ) } );
				}
			} );
			for ( std::vector<hammermesh::HeightTile> &part : added )
				std::move( part.begin(), part.end(), std::back_inserter( map.baked ) );
		}
		return { counts.begin(), counts.end() };
	}

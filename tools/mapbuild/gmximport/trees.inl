// Trees from maps of the canopy's height, a GeoTIFF of whole metres in Web Mercator: each top in it is a tree, of the kind
// its rule gives it. They go in mesh objects with foliage, a point each. Included by gmximport.cpp

	// A row of the tree rules. First match wins. Besides its places, a tree has the tags "setting" street, town or wild,
	// "crown" narrow or broad, "height" in metres and "ele", the ground's
	struct TreeRule
	{
		std::string name;
		std::vector<roadrules::Condition> conditions;
		// gmx_foliages' names, one of them a tree. Empty makes none
		std::vector<std::string> kinds;
		// how high it can be, in metres
		double flLeast = 0.0, flMost = 100.0;
		// one of so many is kept
		double flKeep = 1.0;
	};

	// How far a trunk is from a road's and a wall's edge, how far it moves to be, and how near a road it's a street's, in metres
	double TreeClearMetres = 0.7, TreeMoveMetres = 3.5, TreeStreetMetres = 5.0;

	// Keys of the "treerules" chunk: "clear", "move" and "street" for all of them, "rule" starts one, then "condition"
	// "tag|op|value", "foliage" "a, b", "height" "least most" and "keep"
	std::vector<TreeRule> LoadTreeRules( const Chunk &chunk )
	{
		std::vector<TreeRule> rules;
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
				if ( !values::Set( { { "clear", &TreeClearMetres, 0.0, 100.0 }, { "move", &TreeMoveMetres, 0.0, 100.0 }, { "street", &TreeStreetMetres, 0.0, 100.0 } }, item.key.c_str(), item.value.c_str() ) )
					NoSuchKey( "tree rules", item );
				continue;
			}
			TreeRule &rule = rules.back();
			if ( item.key == "condition" )
				roadrules::ReadCondition( item.value.c_str(), rule.conditions );
			else if ( item.key == "foliage" )
			{
				rule.kinds.clear();
				for ( const char *p = item.value.c_str(); *( p += strspn( p, ", " ) ); p += strcspn( p, "," ) )
					rule.kinds.push_back( std::string( p, strcspn( p, "," ) ) );
			}
			else if ( item.key == "height" )
				sscanf( item.value.c_str(), "%lf %lf", &rule.flLeast, &rule.flMost );
			else if ( item.key == "keep" )
				rule.flKeep = atof( item.value.c_str() );
			else
				NoSuchKey( "tree rules", item );
		}
		return rules;
	}

	// The top of a tree
	struct TreeTop
	{
		// from its region's corner
		float x, y;
		uint8_t nHeight;
		// under half as wide as it's high
		bool bNarrow;
	};
	typedef std::map<std::pair<int, int>, std::vector<TreeTop>> TreeTops;

	// A canopy map's file: a TIFF of a byte a pixel in strips
	struct Canopy
	{
		FILE *fp = nullptr;
		uint32_t nWidth = 0, nHeight = 0, nRowsPerStrip = 1, nPredictor = 1, nCompression = 1;
		std::vector<uint64_t> offsets, sizes;
		// Web Mercator, in metres
		double x0 = 0, y0 = 0, stepX = 0, stepY = 0;

		bool Open( const std::string &path, std::string &error )
		{
			fp = fopen( path.c_str(), "rb" );
			auto fail = [&]( const char *pszWhy ) {
				error = path + " " + pszWhy;
				return false;
			};
			if ( !fp )
				return fail( "can't be read" );
			auto at = [&]( uint64_t nAt, void *pOut, size_t nSize ) { return _fseeki64( fp, (int64_t)nAt, SEEK_SET ) == 0 && fread( pOut, 1, nSize, fp ) == nSize; };
			uint16_t magic[2];
			if ( !at( 0, magic, 4 ) || magic[0] != 0x4949 || ( magic[1] != 42 && magic[1] != 43 ) )
				return fail( "isn't a little endian TIFF" );
			const bool bBig = magic[1] == 43;
			uint64_t nIfd = 0, nEntries = 0;
			if ( !at( bBig ? 8 : 4, &nIfd, bBig ? 8 : 4 ) || !at( nIfd, &nEntries, bBig ? 8 : 2 ) )
				return fail( "is cut short" );
			uint32_t nBits = 0, nSamples = 1;
			for ( uint64_t e = 0; e < nEntries; e++ )
			{
				uint8_t entry[20] = {};
				const size_t nEntry = bBig ? 20 : 12;
				if ( !at( nIfd + ( bBig ? 8 : 2 ) + e * nEntry, entry, nEntry ) )
					return fail( "is cut short" );
				uint16_t nTag, nType;
				memcpy( &nTag, entry, 2 ), memcpy( &nType, entry + 2, 2 );
				uint64_t nCount = 0;
				memcpy( &nCount, entry + 4, bBig ? 8 : 4 );
				const size_t nOne = nType == 3 ? 2 : nType == 4 ? 4 : nType == 12 || nType == 16 ? 8 : 1;
				const uint8_t *pInline = entry + ( bBig ? 12 : 8 );
				std::vector<uint8_t> bytes( (size_t)std::min<uint64_t>( nCount, 1u << 27 ) * nOne + 8 );
				if ( nCount * nOne <= ( bBig ? 8u : 4u ) )
					memcpy( bytes.data(), pInline, (size_t)nCount * nOne );
				else
				{
					uint64_t nWhere = 0;
					memcpy( &nWhere, pInline, bBig ? 8 : 4 );
					if ( !at( nWhere, bytes.data(), bytes.size() - 8 ) )
						return fail( "is cut short" );
				}
				auto whole = [&]( size_t i ) {
					uint64_t v = 0;
					memcpy( &v, &bytes[i * nOne], nOne );
					return v;
				};
				auto real = [&]( size_t i ) {
					double v = 0;
					memcpy( &v, &bytes[i * 8], 8 );
					return v;
				};
				switch ( nTag )
				{
				case 256: nWidth = (uint32_t)whole( 0 ); break;
				case 257: nHeight = (uint32_t)whole( 0 ); break;
				case 258: nBits = (uint32_t)whole( 0 ); break;
				case 259: nCompression = (uint32_t)whole( 0 ); break;
				case 277: nSamples = (uint32_t)whole( 0 ); break;
				case 278: nRowsPerStrip = (uint32_t)whole( 0 ); break;
				case 317: nPredictor = (uint32_t)whole( 0 ); break;
				case 273:
				case 279:
				{
					std::vector<uint64_t> &into = nTag == 273 ? offsets : sizes;
					for ( uint64_t i = 0; i < nCount; i++ )
						into.push_back( whole( (size_t)i ) );
					break;
				}
				case 33550:
					if ( nCount >= 2 )
						stepX = real( 0 ), stepY = real( 1 );
					break;
				case 33922:
					if ( nCount >= 5 )
						x0 = real( 3 ) - real( 0 ), y0 = real( 4 ) + real( 1 );
					break;
				}
			}
			if ( nBits != 8 || nSamples != 1 || ( nCompression != 1 && nCompression != 8 && nCompression != 32946 ) || !nWidth || !nHeight || !nRowsPerStrip )
				return fail( "isn't one channel of bytes, in the clear or deflated" );
			if ( offsets.size() != sizes.size() || offsets.size() < ( nHeight + nRowsPerStrip - 1 ) / nRowsPerStrip )
				return fail( "isn't in strips" );
			if ( !stepX || !stepY )
				return fail( "doesn't say where it is" );
			return true;
		}

		// A strip's rows. Any thread
		bool Strip( uint32_t nStrip, std::vector<uint8_t> &packed, uint8_t *pOut )
		{
			const uint32_t nRows = std::min( nRowsPerStrip, nHeight - nStrip * nRowsPerStrip );
			const size_t nSize = (size_t)nRows * nWidth;
			packed.resize( (size_t)sizes[nStrip] );
			{
				static std::mutex s_Mutex;
				std::lock_guard<std::mutex> lock( s_Mutex );
				if ( _fseeki64( fp, (int64_t)offsets[nStrip], SEEK_SET ) || fread( packed.data(), 1, packed.size(), fp ) != packed.size() )
					return false;
			}
			if ( nCompression == 1 )
				memcpy( pOut, packed.data(), std::min( nSize, packed.size() ) );
			else if ( tinfl_decompress_mem_to_mem( pOut, nSize, packed.data(), packed.size(), TINFL_FLAG_PARSE_ZLIB_HEADER ) != nSize )
				return false;
			for ( uint32_t r = 0; r < nRows && nPredictor == 2; r++ )
			{
				uint8_t *pRow = pOut + (size_t)r * nWidth;
				for ( uint32_t i = 1; i < nWidth; i++ )
					pRow[i] = (uint8_t)( pRow[i] + pRow[i - 1] );
			}
			return true;
		}
	};

	// The trees in a canopy map of nLeast metres and up, by region
	void FindTrees( const std::string &path, const georef::Place &place, int nLeast, double flRegion, TreeTops &out, std::string &error )
	{
		Canopy canopy;
		if ( !canopy.Open( path, error ) )
			return;
		const uint32_t nBlock = 512, nBeside = 16, nWidth = canopy.nWidth;
		const uint32_t nBlocks = ( canopy.nHeight + nBlock - 1 ) / nBlock;
		std::vector<TreeTops> found( nBlocks );
		std::atomic<bool> bFailed{ false };
		ParallelEach( nBlocks, [&]( size_t b ) {
			const int first = std::max( (int)( b * nBlock ) - (int)nBeside, 0 ), last = (int)std::min<uint32_t>( (uint32_t)( b + 1 ) * nBlock + nBeside, canopy.nHeight );
			const int s0 = first / (int)canopy.nRowsPerStrip, s1 = ( last - 1 ) / (int)canopy.nRowsPerStrip;
			std::vector<uint8_t> packed, rows( (size_t)( s1 - s0 + 1 ) * canopy.nRowsPerStrip * nWidth );
			for ( int s = s0; s <= s1; s++ )
			{
				if ( !canopy.Strip( (uint32_t)s, packed, rows.data() + (size_t)( s - s0 ) * canopy.nRowsPerStrip * nWidth ) )
				{
					bFailed = true;
					return;
				}
			}
			const int top = s0 * (int)canopy.nRowsPerStrip, nRows = last - top;
			// its neighbours weighed in, 16 times as high, so a crown has one top
			std::vector<uint16_t> soft( (size_t)nRows * nWidth );
			for ( int r = 1; r + 1 < nRows; r++ )
			{
				const uint8_t *p = &rows[(size_t)r * nWidth];
				uint16_t *q = &soft[(size_t)r * nWidth];
				for ( uint32_t i = 1; i + 1 < nWidth; i++ )
				{
					q[i] = (uint16_t)( p[i] * 4 + ( p[i - 1] + p[i + 1] + p[(ptrdiff_t)i - nWidth] + p[i + nWidth] ) * 2 + p[(ptrdiff_t)i - nWidth - 1] + p[(ptrdiff_t)i - nWidth + 1] +
						p[i + nWidth - 1] + p[i + nWidth + 1] );
				}
			}
			for ( int y = std::max( (int)( b * nBlock ), 4 ); y < (int)std::min<uint32_t>( (uint32_t)( b + 1 ) * nBlock, canopy.nHeight - 4 ); y++ )
			{
				const uint16_t *q = &soft[(size_t)( y - top ) * nWidth];
				for ( uint32_t i = 4; i + 4 < nWidth; i++ )
				{
					const int v = q[i];
					if ( v < nLeast * 16 || v < q[i - 1] || v <= q[i + 1] )
						continue;
					// a high tree's crown is wider
					const int nReach = v >= 14 * 16 ? 4 : v >= 7 * 16 ? 3 : 2;
					bool bTop = true;
					for ( int dy = -nReach; dy <= nReach && bTop; dy++ )
					{
						for ( int dx = -nReach; dx <= nReach; dx++ )
						{
							const int o = q[(ptrdiff_t)dy * nWidth + (ptrdiff_t)i + dx];
							if ( o > v || ( o == v && ( dy < 0 || ( dy == 0 && dx < 0 ) ) ) )
							{
								bTop = false;
								break;
							}
						}
					}
					if ( !bTop )
						continue;
					int nWide = 0;
					for ( int dy = -4; dy <= 4; dy++ )
					{
						for ( int dx = -4; dx <= 4; dx++ )
							nWide += q[(ptrdiff_t)dy * nWidth + (ptrdiff_t)i + dx] * 2 > v;
					}
					const uint8_t nHigh = std::max( rows[(size_t)( y - top ) * nWidth + i], (uint8_t)( v / 16 ) );
					const double flX = canopy.x0 + ( i + 0.5 ) * canopy.stepX, flY = canopy.y0 - ( y + 0.5 ) * canopy.stepY;
					const double lat = ( 2.0 * atan( exp( flY / 6378137.0 ) ) - georef::Pi / 2 ) * 180.0 / georef::Pi, lon = flX / 6378137.0 * 180.0 / georef::Pi;
					double x, yy;
					georef::ToMap( place, lat, lon, x, yy );
					const int rx = (int)floor( x / flRegion ), ry = (int)floor( yy / flRegion );
					// half as wide as high covers this many of the 81
					const bool bNarrow = nHigh >= 9 && nWide <= 30;
					found[b][{ ry, rx }].push_back( { (float)( x - rx * flRegion ), (float)( yy - ry * flRegion ), nHigh, bNarrow } );
				}
			}
		} );
		fclose( canopy.fp );
		if ( bFailed )
			error = path + " can't be read";
		for ( TreeTops &part : found )
		{
			for ( auto &[key, tops] : part )
			{
				std::vector<TreeTop> &into = out[key];
				into.insert( into.end(), tops.begin(), tops.end() );
			}
		}
	}

	// What stands where in a region, for its trees to keep clear of
	struct Beside
	{
		static constexpr double Cell = 1024.0;
		struct Segment
		{
			double x0, y0, x1, y1, flHalf;
			uint32_t seed, road;
		};
		std::vector<Segment> segments;
		std::unordered_map<uint64_t, std::vector<uint32_t>> roads, houses;
		std::vector<std::vector<std::pair<double, double>>> outlines;

		static uint64_t Key( double x, double y )
		{
			return (uint64_t)(uint32_t)(int)floor( x / Cell ) << 32 | (uint32_t)(int)floor( y / Cell );
		}
		static void Mark( std::unordered_map<uint64_t, std::vector<uint32_t>> &in, double x0, double y0, double x1, double y1, uint32_t i )
		{
			for ( double y = floor( y0 / Cell ) * Cell; y <= y1; y += Cell )
			{
				for ( double x = floor( x0 / Cell ) * Cell; x <= x1; x += Cell )
					in[Key( x, y )].push_back( i );
			}
		}
		void AddRoad( const std::vector<DVector> &points, double flHalf, double flReach, uint32_t seed, uint32_t road )
		{
			for ( size_t i = 0; i + 1 < points.size(); i++ )
			{
				const DVector &a = points[i], &b = points[i + 1];
				segments.push_back( { a.x, a.y, b.x, b.y, flHalf, seed, road } );
				const double r = flHalf + flReach;
				Mark( roads, std::min( a.x, b.x ) - r, std::min( a.y, b.y ) - r, std::max( a.x, b.x ) + r, std::max( a.y, b.y ) + r, (uint32_t)segments.size() - 1 );
			}
		}
		void AddHouse( std::vector<std::pair<double, double>> outline, double flReach )
		{
			double x0 = DBL_MAX, y0 = DBL_MAX, x1 = -DBL_MAX, y1 = -DBL_MAX;
			for ( const auto &[x, y] : outline )
				x0 = std::min( x0, x ), y0 = std::min( y0, y ), x1 = std::max( x1, x ), y1 = std::max( y1, y );
			outlines.push_back( std::move( outline ) );
			Mark( houses, x0 - flReach, y0 - flReach, x1 + flReach, y1 + flReach, (uint32_t)outlines.size() - 1 );
		}

		// How far a place is from the nearest road's edge, negative on it, and the way out
		double Road( double x, double y, double &outX, double &outY, uint32_t &seed, uint32_t *pRoad = nullptr ) const
		{
			double best = DBL_MAX;
			const auto found = roads.find( Key( x, y ) );
			if ( found == roads.end() )
				return best;
			for ( uint32_t i : found->second )
			{
				const Segment &s = segments[i];
				const double dx = s.x1 - s.x0, dy = s.y1 - s.y0, l = dx * dx + dy * dy;
				const double t = l > 0.0 ? std::clamp( ( ( x - s.x0 ) * dx + ( y - s.y0 ) * dy ) / l, 0.0, 1.0 ) : 0.0;
				const double ox = x - s.x0 - dx * t, oy = y - s.y0 - dy * t, d = sqrt( ox * ox + oy * oy );
				if ( d - s.flHalf < best )
				{
					best = d - s.flHalf;
					outX = d > 1e-6 ? ox / d : 1.0, outY = d > 1e-6 ? oy / d : 0.0;
					seed = s.seed;
					if ( pRoad )
						*pRoad = s.road;
				}
			}
			return best;
		}
		// The same for the nearest building's walls
		double House( double x, double y, double &outX, double &outY ) const
		{
			double best = DBL_MAX;
			const auto found = houses.find( Key( x, y ) );
			if ( found == houses.end() )
				return best;
			for ( uint32_t i : found->second )
			{
				const auto &outline = outlines[i];
				bool bIn = false;
				double nearest = DBL_MAX, nx = 1.0, ny = 0.0;
				for ( size_t k = 0, j = outline.size() - 1; k < outline.size(); j = k++ )
				{
					const auto &[ax, ay] = outline[k];
					const auto &[bx, by] = outline[j];
					if ( ( ay > y ) != ( by > y ) && x < ( bx - ax ) * ( y - ay ) / ( by - ay ) + ax )
						bIn = !bIn;
					const double dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
					const double t = l > 0.0 ? std::clamp( ( ( x - ax ) * dx + ( y - ay ) * dy ) / l, 0.0, 1.0 ) : 0.0;
					const double ox = x - ax - dx * t, oy = y - ay - dy * t, d = sqrt( ox * ox + oy * oy );
					if ( d < nearest )
						nearest = d, nx = d > 1e-6 ? ox / d : 1.0, ny = d > 1e-6 ? oy / d : 0.0;
				}
				const double d = bIn ? -nearest : nearest;
				if ( d < best )
					best = d, outX = bIn ? -nx : nx, outY = bIn ? -ny : ny;
			}
			return best;
		}
	};

	// A region's trees as mesh objects with foliage, one for each square of it. counts: how many each rule made
	std::vector<hammermesh::Mesh> TreeMeshes( const std::vector<TreeTop> &tops, double flLeft, double flBottom, const std::vector<TreeRule> &rules, const std::vector<std::string> &kinds,
		const Places &places, const Beside &beside, const std::vector<Ground> &grounds, const georef::Place &place, std::vector<std::atomic<size_t>> &counts )
	{
		const double flSquare = 65536.0, flUnit = georef::Units( place, 1.0 );
		// a trunk's this far off a road's and a wall's edge, and moves this far to be
		const double flClear = TreeClearMetres * flUnit, flMove = TreeMoveMetres * flUnit, flStreet = TreeStreetMetres * flUnit;
		std::map<std::pair<int, int>, hammermesh::Mesh> squares;
		// what a tree in each block of it is in
		std::unordered_map<uint64_t, osm::Tags> blocks;
		for ( const TreeTop &top : tops )
		{
			double x = flLeft + top.x, y = flBottom + top.y, outX = 0.0, outY = 0.0;
			uint32_t street = 0;
			double flRoad = beside.Road( x, y, outX, outY, street );
			if ( flRoad < flClear )
			{
				// a crown over the road's edge has its trunk beside it
				if ( flRoad < -flMove )
					continue;
				x += outX * ( flClear * 1.3 - flRoad ), y += outY * ( flClear * 1.3 - flRoad );
				uint32_t other;
				flRoad = beside.Road( x, y, outX, outY, other );
				if ( flRoad < flClear )
					continue;
			}
			double flHouse = beside.House( x, y, outX, outY );
			if ( flHouse < flClear )
			{
				if ( flHouse < -flMove )
					continue;
				x += outX * ( flClear * 1.3 - flHouse ), y += outY * ( flClear * 1.3 - flHouse );
				uint32_t other;
				double ox, oy;
				if ( beside.House( x, y, ox, oy ) < flClear || ( flRoad = beside.Road( x, y, ox, oy, other ) ) < flClear )
					continue;
			}
			double z = 0.0;
			bool bGround = false;
			for ( const Ground &ground : grounds )
				bGround = bGround || ground.Height( x, y, z );
			if ( !bGround )
				continue;

			const uint64_t block = Beside::Key( x / 8.0, y / 8.0 );
			auto known = blocks.find( block );
			if ( known == blocks.end() )
			{
				known = blocks.emplace( block, osm::Tags() ).first;
				places.AddTags( x, y, known->second );
			}
			osm::Tags tags = known->second;
			const bool bStreet = flRoad < flStreet;
			tags.push_back( { "setting", bStreet ? "street" : flRoad < DBL_MAX || flHouse < DBL_MAX ? "town" : "wild" } );
			tags.push_back( { "crown", top.bNarrow ? "narrow" : "broad" } );
			tags.push_back( { "height", std::to_string( (int)top.nHeight ) } );
			tags.push_back( { "ele", std::to_string( std::max( (int)georef::Metres( place, z ), 0 ) ) } );
			const TreeRule *pRule = nullptr;
			for ( const TreeRule &rule : rules )
			{
				if ( roadrules::Matches( rule.conditions, tags ) )
				{
					pRule = &rule;
					break;
				}
			}
			if ( !pRule || pRule->kinds.empty() )
				continue;
			const uint32_t seed = (uint32_t)( ( (uint64_t)(int64_t)( x * 4.0 ) * 0x9E3779B97F4A7C15ull ^ (uint64_t)(int64_t)( y * 4.0 ) * 0xC2B2AE3D27D4EB4Full ) >> 32 );
			if ( ( seed >> 8 & 1023 ) >= pRule->flKeep * 1024.0 )
				continue;
			// a street has mostly one kind along it
			const uint32_t pick = bStreet && ( seed & 7 ) ? street : seed >> 16;
			hammermesh::Mesh &mesh = squares[{ (int)floor( y / flSquare ), (int)floor( x / flSquare ) }];
			if ( !mesh.hasFoliage )
			{
				mesh.hasFoliage = true;
				mesh.collision = hammermesh::CollisionNone;
				mesh.foliage.kinds = kinds;
				mesh.foliage.origin[0] = floor( x / flSquare ) * flSquare, mesh.foliage.origin[1] = floor( y / flSquare ) * flSquare, mesh.foliage.origin[2] = floor( z );
			}
			hammermesh::FoliagePoint point;
			point.position[0] = (float)( x - mesh.foliage.origin[0] ), point.position[1] = (float)( y - mesh.foliage.origin[1] ), point.position[2] = (float)( z - mesh.foliage.origin[2] );
			point.height = (float)( std::clamp<double>( top.nHeight + ( seed & 255 ) / 255.0 - 0.5, pRule->flLeast, pRule->flMost ) * flUnit );
			point.kind = (uint16_t)( std::find( kinds.begin(), kinds.end(), pRule->kinds[pick % pRule->kinds.size()] ) - kinds.begin() );
			point.turn = (uint16_t)( seed * 40503u >> 16 );
			mesh.foliage.points.push_back( point );
			counts[pRule - rules.data()]++;
		}
		std::vector<hammermesh::Mesh> meshes;
		for ( auto &[key, mesh] : squares )
			meshes.push_back( std::move( mesh ) );
		return meshes;
	}

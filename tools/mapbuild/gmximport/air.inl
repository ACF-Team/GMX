// Earth's air over a map that has none of its own: a gmx_atmosphere at sea level with the standard atmosphere's layers
// (world/atmosphere.h), and a gmx_space for the stars. It's the mapper's from then on: later imports leave it alone

	bool HasEntity( const Chunk &map, const char *pszClass )
	{
		return std::any_of( map.items.begin(), map.items.end(), [&]( const Chunk::Item &item ) {
			return item.pChunk && item.pChunk->name == "entity" && item.pChunk->Value( "classname" ) == pszClass;
		} );
	}

	// nextID: gives the next free id. (x, y) is the map's middle. The sea is at 0, where the real one is, or at gmx_map's
	void PutAir( const Chunk &map, Text &text, const georef::Place &place, double x, double y, const std::function<int()> &nextID )
	{
		double flSea = 0.0;
		for ( const Chunk::Item &item : map.items )
		{
			if ( item.pChunk && item.pChunk->name == "entity" && item.pChunk->Value( "classname" ) == "gmx_map" && !item.pChunk->Value( "sea_material" ).empty() )
				flSea = atof( item.pChunk->Value( "sea_height" ).c_str() );
		}
		int nPut = 0;
		auto put = [&]( const char *pszClass, const char *pszName, const std::vector<std::pair<const char *, std::string>> &keys ) {
			text.Begin( "entity" );
			text.Key( "id", std::to_string( nextID() ) );
			text.Key( "classname", pszClass );
			if ( pszName )
				text.Key( "targetname", pszName );
			for ( const auto &[key, value] : keys )
				text.Key( key, value );
			// one over another, to pick them by
			text.Key( "origin", Number( std::round( x ) ) + " " + Number( std::round( y ) ) + " " + Number( flSea + ( nPut ? 64.0 * nPut : 0.0 ) ) );
			text.Begin( "editor" );
			text.Key( "color", "120 170 255" );
			text.Key( "visgroupshown", "1" );
			text.Key( "visgroupautoshown", "1" );
			text.End();
			text.End();
			nPut++;
		};
		if ( !HasEntity( map, "gmx_atmosphere" ) )
		{
			const gmx::world::Atmosphere air = gmx::world::EarthAtmosphere( georef::Units( place, 1.0 ) );
			auto units = []( double fl ) { return Number( std::round( fl ) ); };
			auto share = []( double fl ) {
				char sz[32];
				snprintf( sz, sizeof( sz ), "%.6g", fl );
				return std::string( sz );
			};
			// the stratosphere has the ozone
			put( "gmx_atmosphere", "atmosphere", { { "shape", "0" }, { "karmanline", units( air.top ) }, { "density", share( air.density ) }, { "physical", "1" }, { "ozone", "0" } } );
			const char *Names[] = { "troposphere", "stratosphere", "mesosphere", "thermosphere" };
			for ( size_t i = 0; i < air.layers.size(); i++ )
			{
				const gmx::world::AirLayer &layer = air.layers[i];
				const bool bOzone = layer.makeup.taken.y > 0.0;
				put( "gmx_atmosphere_layer", Names[i], { { "parentname", "atmosphere" }, { "low", units( layer.low ) }, { "high", units( layer.high ) }, { "blend", units( layer.blend ) },
															 { "share", share( *layer.share ) }, { "falloff", units( *layer.falloff ) }, { "ozone", bOzone ? "1" : "0" } } );
			}
			printf( "           Earth's atmosphere, up to %.0f\n", air.top );
		}
		if ( !HasEntity( map, "gmx_space" ) )
			put( "gmx_space", nullptr, { { "stars", "1" } } );
	}

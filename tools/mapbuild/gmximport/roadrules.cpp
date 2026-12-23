// Road import rules (rules.h)

#include "rules.h"
#include "values.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <unordered_map>

namespace roadrules
{
	const char *const g_OpNames[OpCount] = { "is", "is not", "at least", "at most", "has" };
	const char *const g_WidthNames[WidthCount] = { "From Tag", "Fixed" };
	const char *const g_TurnLaneNames[TurnLanesCount] = { "From Tag", "Whole Block" };
	const char *const g_SidewalkNames[SidewalksCount] = { "From Tag or Both", "From Tag or None", "Both", "None" };
	static const char *const s_LightingNames[] = { "Auto", "Baked", "From Ground" };

	namespace
	{
		// road widths that share a generated profile
		const double ProfileStepMetres = 0.5;
		// beside a marked road's edge lines: plain road at least this wide
		const double MarginMetres = 0.05;

		std::vector<std::string> Split( const std::string &text, char cBetween )
		{
			std::vector<std::string> parts;
			size_t nStart = 0;
			for ( ;; )
			{
				const size_t nEnd = text.find( cBetween, nStart );
				std::string part = text.substr( nStart, nEnd == std::string::npos ? std::string::npos : nEnd - nStart );
				while ( !part.empty() && part.front() == ' ' )
					part.erase( part.begin() );
				while ( !part.empty() && part.back() == ' ' )
					part.pop_back();
				parts.push_back( part );
				if ( nEnd == std::string::npos )
					break;
				nStart = nEnd + 1;
			}
			return parts;
		}

		bool Holds( const Condition &condition, const Tags &tags )
		{
			const std::string &value = TagOf( tags, condition.tag.c_str() );
			switch ( condition.nOp )
			{
			case OpIs:
			case OpIsNot:
			{
				bool bIs = false;
				if ( !value.empty() )
				{
					for ( const std::string &one : Split( condition.value, ',' ) )
						bIs = bIs || one == value;
				}
				return bIs == ( condition.nOp == OpIs );
			}
			case OpAtLeast:
				return Number( value ) >= 0 && Number( value ) >= Number( condition.value );
			case OpAtMost:
				return Number( value ) >= 0 && Number( value ) <= Number( condition.value );
			case OpHas:
				return !value.empty();
			}
			return false;
		}

		// Which sides a way has sidewalks on, from its sidewalk tags: one mapped as a way of its own (separate) is still
		// a sidewalk. Without any, both or none as the rule says, but
		// one of a divided road's carriageways (its divided tag: the side the other is on) only on its outer side
		int SidesOf( const Tags &tags, bool bWithout )
		{
			// -1 while the tags don't say
			int nLeft = -1, nRight = -1;
			auto has = []( const std::string &value ) { return value == "no" || value == "none" ? 0 : value.empty() ? -1 : 1; };
			const std::string &both = TagOf( tags, "sidewalk" );
			if ( both == "left" )
				nLeft = 1, nRight = 0;
			else if ( both == "right" )
				nLeft = 0, nRight = 1;
			else if ( !both.empty() )
				nLeft = nRight = has( both );
			if ( has( TagOf( tags, "sidewalk:both" ) ) >= 0 )
				nLeft = nRight = has( TagOf( tags, "sidewalk:both" ) );
			if ( has( TagOf( tags, "sidewalk:left" ) ) >= 0 )
				nLeft = has( TagOf( tags, "sidewalk:left" ) );
			if ( has( TagOf( tags, "sidewalk:right" ) ) >= 0 )
				nRight = has( TagOf( tags, "sidewalk:right" ) );
			// a side they don't say has one as the rule says
			const std::string &divided = TagOf( tags, "divided" );
			if ( nLeft < 0 )
				nLeft = bWithout && divided != "left";
			if ( nRight < 0 )
				nRight = bWithout && divided != "right";
			return nLeft > 0 ? ( nRight > 0 ? SidesBoth : SidesLeft ) : nRight > 0 ? SidesRight : SidesNone;
		}

		// Metres, from those or feet and inches: "9", "9 m", "30'6\"", "30 ft". Below zero without one
		double LengthOf( const std::string &text )
		{
			const double v = Number( text );
			const size_t nFeet = text.find( '\'' );
			if ( v < 0 || ( nFeet == std::string::npos && text.find( "ft" ) == std::string::npos ) )
				return v;
			const double flInches = nFeet == std::string::npos ? 0.0 : Number( text.substr( nFeet + 1 ) );
			return ( v * 12.0 + std::max( flInches, 0.0 ) ) * georef::UnitMetres;
		}

		int Steps( double flWidthMetres )
		{
			return std::max( (int)std::lround( flWidthMetres / ProfileStepMetres ), 1 );
		}

		std::string GeneratedKey( double flWidthMetres, int nSides, bool bBridge, int nForward, int nBackward, bool bTurn )
		{
			static const char *const s_Sides[] = { "", " sidewalks", " sidewalk left", " sidewalk right" };
			char szKey[96];
			snprintf( szKey, sizeof( szKey ), "road %g%s%s", Steps( flWidthMetres ) * ProfileStepMetres, s_Sides[std::clamp( nSides, 0, 3 )], bBridge ? " bridge" : "" );
			if ( nForward + nBackward > 0 )
			{
				char szLanes[32];
				snprintf( szLanes, sizeof( szLanes ), " lanes %d+%s%d", nForward, bTurn ? "turn+" : "", nBackward );
				strncat( szKey, szLanes, sizeof( szKey ) - strlen( szKey ) - 1 );
			}
			return szKey;
		}

		// How many marked lanes a road has each way, from its lanes tags or what its width holds. None on one too
		// narrow for a lane and its edge lines
		void LanesOf( const Sizes &sizes, const Tags &tags, double flWidthMetres, int &nForward, int &nBackward, bool &bTurn )
		{
			nForward = nBackward = 0;
			bTurn = false;
			const double flRoom = Steps( flWidthMetres ) * ProfileStepMetres - ( sizes.flEdge + MarginMetres ) * 2.0;
			const int nMost = (int)std::floor( flRoom / sizes.flLane + 1e-6 );
			const std::string &oneway = TagOf( tags, "oneway" );
			const bool bOneWay = IsOneWay( tags ) || !TagOf( tags, "divided" ).empty();
			const bool bTagged = Number( TagOf( tags, "lanes" ) ) >= 1;
			// a two-way road without the tag has as many one way as the other
			int nLanes = bTagged ? (int)Number( TagOf( tags, "lanes" ) ) : bOneWay ? nMost : nMost & ~1;
			nLanes = std::min( nLanes, nMost );
			if ( nLanes < 1 )
				return;
			if ( bOneWay )
			{
				( oneway == "-1" ? nBackward : nForward ) = nLanes;
				return;
			}
			if ( nLanes < 2 )
				return;
			const double flBackward = Number( TagOf( tags, "lanes:backward" ) ), flForward = Number( TagOf( tags, "lanes:forward" ) );
			// an odd one out is for turning, unless the tags say whose it is
			bTurn = nLanes >= 3 && ( Number( TagOf( tags, "lanes:both_ways" ) ) >= 1 || ( nLanes % 2 && flBackward < 0 && flForward < 0 ) );
			nLanes -= bTurn;
			nBackward = flBackward >= 1 ? std::min( (int)flBackward, nLanes - 1 ) : flForward >= 1 ? std::max( nLanes - (int)flForward, 1 ) : nLanes / 2;
			nForward = nLanes - nBackward;
		}

		// The generated profile: the deck in the road's own material, with a skirt down each side that has no sidewalk
		// and a sidewalk block (kerb, top, skirt) in the sidewalk material on each that has. A bridge's has a slab's
		// sides and underside below those, in the bridge material
		hammermesh::CurveData GeneratedShape( const Sizes &sizes, double flWidthMetres, int nSides, bool bBridge, const georef::Place &place, int nForward = 0, int nBackward = 0,
			bool bTurn = false, const LaneMaterials *pLanes = nullptr, bool bWalls = false )
		{
			hammermesh::CurveData curve;
			auto add = [&]( const std::vector<std::pair<double, double>> & points, uint32_t nFlags, uint32_t nMaterial ) {
				const uint32_t nFirst = (uint32_t)curve.points.size();
				for ( const auto &[x, y] : points )
				{
					hammermesh::CurvePoint point = {};
					point.position[0] = x;
					point.position[1] = y;
					point.position[2] = -2048.0;
					point.radius = 1.0f;
					curve.points.push_back( point );
				}
				curve.splines.push_back( { nFirst, (uint32_t)points.size(), hammermesh::PolySpline, nFlags, nMaterial, 12 } );
			};
			const double w = georef::Units( place, Steps( flWidthMetres ) * ProfileStepMetres ) * 0.5, d = -georef::Units( place, sizes.flSkirt );
			const double k = georef::Units( place, sizes.flKerb ), o = w + georef::Units( place, sizes.flSidewalk );
			// the sweep mirrors it across: the curve's left is drawn on the right
			const bool bLow = nSides != SidesLeft && nSides != SidesNone, bHigh = nSides != SidesRight && nSides != SidesNone;
			if ( bBridge )
			{
				curve.materials = { "", sizes.sidewalkMaterial, sizes.bridgeMaterial };
				const double t = -georef::Units( place, sizes.flSlab ), flWall = bWalls ? georef::Units( place, sizes.flWall ) : 0.0;
				const double x0 = ( bLow ? -o : -w ) - flWall, x1 = ( bHigh ? o : w ) + flWall;
				add( { { x1, d }, { x1, t }, { x0, t }, { x0, d } }, 0, 2 );
			}
			if ( nSides != SidesNone && curve.materials.empty() )
				curve.materials = { "", sizes.sidewalkMaterial };
			// the deck in strips across, low side first. An empty material is the road's own
			struct Strip
			{
				double x0, x1;
				uint32_t nMaterial;
			};
			std::vector<Strip> strips;
			if ( pLanes && nForward + nBackward > 0 )
			{
				auto material = [&]( const std::string &name ) {
					if ( curve.materials.empty() )
						curve.materials.push_back( "" );
					const auto it = std::find( curve.materials.begin(), curve.materials.end(), name );
					if ( it != curve.materials.end() )
						return (uint32_t)( it - curve.materials.begin() );
					curve.materials.push_back( name );
					return (uint32_t)curve.materials.size() - 1;
				};
				// lanes going the curve's way are on its right, the low side here. Each has its line on the side
				// its driver's left is: yellow on the one nearest the oncoming lanes, or a one-way road's leftmost,
				// dashes on the rest. A solid white line runs along the right of the outermost each way. The
				// outsides stay in the road's own material: its deck is known by that
				const double l = georef::Units( place, sizes.flLane ), e = georef::Units( place, sizes.flEdge );
				double x = -( nForward + nBackward + bTurn ) * l * 0.5;
				if ( nForward > 0 )
				{
					strips.push_back( { -w, x - e, 0 } );
					strips.push_back( { x - e, x, material( pLanes->edge[1] ) } );
				}
				else
					strips.push_back( { -w, x, 0 } );
				for ( int i = nForward - 1; i >= 0; i--, x += l )
					strips.push_back( { x, x + l, material( i == 0 ? pLanes->yellow[1] : pLanes->dash[1] ) } );
				if ( bTurn )
				{
					strips.push_back( { x, x + l, material( pLanes->turn ) } );
					x += l;
				}
				for ( int i = 0; i < nBackward; i++, x += l )
					strips.push_back( { x, x + l, material( i == 0 ? pLanes->yellow[0] : pLanes->dash[0] ) } );
				if ( nBackward > 0 )
				{
					strips.push_back( { x, x + e, material( pLanes->edge[0] ) } );
					x += e;
				}
				strips.push_back( { x, w, 0 } );
			}
			else
				strips.push_back( { -w, w, 0 } );
			for ( size_t i = 0; i < strips.size(); i++ )
			{
				std::vector<std::pair<double, double>> deck;
				if ( i == 0 && !bLow )
					deck.push_back( { -w, d } );
				deck.push_back( { strips[i].x0, 0.0 } );
				deck.push_back( { strips[i].x1, 0.0 } );
				if ( i + 1 == strips.size() && !bHigh )
					deck.push_back( { w, d } );
				add( deck, 0, strips[i].nMaterial );
			}
			if ( bBridge && bWalls )
			{
				// past a sidewalk it's open below: closed sections are sidewalks to the junctions, and without those it's one to them
				const double h = georef::Units( place, sizes.flWallHeight ), t = georef::Units( place, sizes.flWall );
				if ( nSides == SidesNone )
				{
					add( { { -w - t, d }, { -w - t, h }, { -w, h }, { -w, d } }, hammermesh::SplineCyclic, 2 );
					add( { { w, d }, { w, h }, { w + t, h }, { w + t, d } }, hammermesh::SplineCyclic, 2 );
				}
				else
				{
					const double x0 = bLow ? -o : -w, x1 = bHigh ? o : w;
					add( { { x0 - t, d }, { x0 - t, h }, { x0, h }, { x0, 0.0 } }, 0, 2 );
					add( { { x1, 0.0 }, { x1, h }, { x1 + t, h }, { x1 + t, d } }, 0, 2 );
				}
			}
			if ( nSides == SidesNone )
				return curve;
			// clockwise as drawn
			if ( bLow )
				add( { { -o, d }, { -o, k }, { -w, k }, { -w, d } }, hammermesh::SplineCyclic, 1 );
			if ( bHigh )
				add( { { w, d }, { w, k }, { o, k }, { o, d } }, hammermesh::SplineCyclic, 1 );
			return curve;
		}

		bool IsBridge( const Tags &tags )
		{
			const std::string &bridge = TagOf( tags, "bridge" );
			return !bridge.empty() && bridge != "no";
		}
	}


	bool IsOneWay( const Tags &tags )
	{
		const std::string &oneway = TagOf( tags, "oneway" );
		return oneway == "yes" || oneway == "true" || oneway == "1" || oneway == "-1";
	}


	bool Matches( const std::vector<Condition> &conditions, const Tags &tags )
	{
		for ( const Condition &condition : conditions )
		{
			if ( !Holds( condition, tags ) )
				return false;
		}
		return true;
	}


	void LanesPart( const Road &road, const georef::Place &place, double &flForward, double &flBackward )
	{
		const double l = georef::Units( place, road.pSizes->flLane ), flMiddle = ( road.nLanesBackward - road.nLanesForward ) * l * 0.5;
		flForward = flMiddle + ( road.bTurnLane ? l * 0.5 : 0.0 );
		flBackward = flMiddle - ( road.bTurnLane ? l * 0.5 : 0.0 );
	}


	double KerbHeight( const Road &road, const georef::Place &place )
	{
		return georef::Units( place, road.pSizes->flKerb );
	}


	double Number( const std::string &text )
	{
		if ( text.empty() )
			return -1.0;
		std::string s = text;
		std::replace( s.begin(), s.end(), ',', '.' );
		char *pEnd = nullptr;
		const double v = strtod( s.c_str(), &pEnd );
		return pEnd != s.c_str() ? v : -1.0;
	}


	const std::string &TagOf( const Tags &tags, const char *pszKey )
	{
		static const std::string s_Empty;
		for ( const auto &tag : tags )
		{
			if ( tag.first == pszKey )
				return tag.second;
		}
		return s_Empty;
	}


	Road Evaluate( const Rules &rules, const Tags &tags )
	{
		Road road;
		for ( size_t i = 0; i < rules.size() && road.nRule < 0; i++ )
		{
			const Rule &rule = rules[i];
			// areas are drawn in an editor
			if ( !rule.area.empty() )
				continue;
			bool bHolds = true;
			for ( const Condition &condition : rule.conditions )
				bHolds = bHolds && Holds( condition, tags );
			if ( bHolds )
				road.nRule = (int)i;
		}
		if ( road.nRule < 0 )
			return road;
		const Rule &rule = rules[road.nRule];
		road.pSizes = &rule.sizes;
		road.profile = rule.profile;
		road.flWidth = rule.flWidth;
		if ( rule.nWidth == WidthFromTag )
		{
			// as wide as its lanes and what's beside them, or half the two-way width as a divided road's carriageway
			if ( LengthOf( TagOf( tags, "width" ) ) > 0 )
				road.flWidth = LengthOf( TagOf( tags, "width" ) );
			else if ( Number( TagOf( tags, "lanes" ) ) >= 1 )
				road.flWidth = Number( TagOf( tags, "lanes" ) ) * rule.sizes.flLane + rule.sizes.flBesideLanes;
			else if ( !TagOf( tags, "divided" ).empty() )
				road.flWidth = std::max( rule.flWidth * 0.5, rule.sizes.flLane + rule.sizes.flBesideLanes );
		}
		road.nSides = rule.nSidewalks == SidewalksBoth ? SidesBoth :
			rule.nSidewalks == SidewalksNone ? SidesNone : SidesOf( tags, rule.nSidewalks == SidewalksFromTagOrBoth );
		road.material = rule.material;
		road.nLighting = rule.nLighting;
		road.bBridge = IsBridge( tags );
		road.lanes = rule.lanes;
		road.flTextureScale = rule.flTextureScale;
		road.bSmooth = rule.bSmooth;
		road.bBridgeWalls = rule.bBridgeWalls;
		road.flPillars = rule.flPillars;
		// the map's lane textures are on its road material
		if ( rule.bMarkings && ( rule.material.empty() || !rule.lanes.empty() ) )
			LanesOf( rule.sizes, tags, road.flWidth, road.nLanesForward, road.nLanesBackward, road.bTurnLane );
		return road;
	}


	int Choice( const char *pszValue, const char *const *pNames, int nCount )
	{
		for ( int i = 0; i < nCount; i++ )
		{
			if ( !_stricmp( pszValue, pNames[i] ) )
				return i;
		}
		return std::clamp( atoi( pszValue ), 0, nCount - 1 );
	}


	bool ReadCondition( const char *pszValue, std::vector<Condition> &conditions )
	{
		const std::string text = pszValue;
		const size_t nFirst = text.find( '|' ), nSecond = nFirst == std::string::npos ? nFirst : text.find( '|', nFirst + 1 );
		if ( nSecond == std::string::npos )
			return false;
		Condition condition;
		condition.tag = text.substr( 0, nFirst );
		const std::string op = text.substr( nFirst + 1, nSecond - nFirst - 1 );
		for ( int i = 0; i < OpCount; i++ )
		{
			if ( op == g_OpNames[i] )
				condition.nOp = i;
		}
		condition.value = text.substr( nSecond + 1 );
		conditions.push_back( std::move( condition ) );
		return true;
	}


	static bool LoadSize( Sizes &sizes, const char *pszKey, const char *pszValue )
	{
		if ( strchr( pszKey, '.' ) )
		{
			std::erase_if( sizes.recipeValues, [&]( const auto &value ) { return value.first == pszKey; } );
			sizes.recipeValues.push_back( { pszKey, pszValue } );
			return true;
		}
		if ( !_stricmp( pszKey, "sidewalkmaterial" ) )
			return sizes.sidewalkMaterial = pszValue, true;
		if ( !_stricmp( pszKey, "bridgematerial" ) )
			return sizes.bridgeMaterial = pszValue, true;
		return values::Set( { { "lanewidth", &sizes.flLane, 1.0, 20.0 }, { "besidelanes", &sizes.flBesideLanes, 0.0, 50.0 }, { "edgewidth", &sizes.flEdge, 0.0, 10.0 },
								{ "sidewalkwidth", &sizes.flSidewalk, 0.1, 50.0 }, { "curbheight", &sizes.flKerb, 0.0, 1.0 }, { "sidedepth", &sizes.flSkirt, 0.1, 100.0 },
								{ "bridgethickness", &sizes.flSlab, 0.1, 20.0 }, { "bridgewallwidth", &sizes.flWall, 0.05, 10.0 }, { "bridgewallheight", &sizes.flWallHeight, 0.05, 20.0 },
								{ "pillarwidth", &sizes.flPillar, 0.1, 20.0 }, { "pillarbeam", &sizes.flPillarCap, 0.1, 20.0 } },
			pszKey, pszValue );
	}


	double RecipeValue( const std::string &value, const georef::Place &place )
	{
		const double v = atof( value.c_str() );
		return !value.empty() && value.back() == 'm' ? georef::Units( place, v ) : v;
	}


	bool LoadKey( Rules &rules, Sizes &usual, const char *pszKey, const char *pszValue )
	{
		if ( !_stricmp( pszKey, "rule" ) )
		{
			rules.push_back( Rule() );
			rules.back().name = pszValue;
			rules.back().sizes = usual;
			return true;
		}
		if ( rules.empty() )
			return LoadSize( usual, pszKey, pszValue );
		Rule &rule = rules.back();
		if ( !_stricmp( pszKey, "condition" ) )
			return ReadCondition( pszValue, rule.conditions );
		if ( !_stricmp( pszKey, "area" ) )
			rule.area = pszValue;
		else if ( !_stricmp( pszKey, "profile" ) )
			rule.profile = pszValue;
		else if ( !_stricmp( pszKey, "width" ) )
			rule.flWidth = std::max( atof( pszValue ), ProfileStepMetres );
		else if ( !_stricmp( pszKey, "widthfrom" ) )
			rule.nWidth = Choice( pszValue, g_WidthNames, WidthCount );
		else if ( !_stricmp( pszKey, "sidewalks" ) )
			rule.nSidewalks = Choice( pszValue, g_SidewalkNames, SidewalksCount );
		else if ( !_stricmp( pszKey, "material" ) )
			rule.material = pszValue;
		else if ( !_stricmp( pszKey, "lighting" ) )
			rule.nLighting = Choice( pszValue, s_LightingNames, 3 );
		else if ( !_stricmp( pszKey, "markings" ) )
			rule.bMarkings = atoi( pszValue ) != 0;
		else if ( !_stricmp( pszKey, "turnlanes" ) )
			rule.nTurnLanes = Choice( pszValue, g_TurnLaneNames, TurnLanesCount );
		else if ( !_stricmp( pszKey, "lanes" ) )
			rule.lanes = pszValue;
		else if ( !_stricmp( pszKey, "texturescale" ) )
			rule.flTextureScale = std::max( atof( pszValue ), 0.0 );
		else if ( !_stricmp( pszKey, "smooth" ) )
			rule.bSmooth = atoi( pszValue ) != 0;
		else if ( !_stricmp( pszKey, "bridgewalls" ) )
			rule.bBridgeWalls = atoi( pszValue ) != 0;
		else if ( !_stricmp( pszKey, "bridgepillars" ) )
			rule.flPillars = std::max( atof( pszValue ), 0.0 );
		else
			return LoadSize( rule.sizes, pszKey, pszValue );
		return true;
	}


	void NarrowTo( Road &road, const Tags &tags, double flWidthMetres )
	{
		road.flWidth = flWidthMetres;
		if ( road.nLanesForward + road.nLanesBackward > 0 )
			LanesOf( *road.pSizes, tags, road.flWidth, road.nLanesForward, road.nLanesBackward, road.bTurnLane );
	}


	std::string ProfileKey( const Road &road )
	{
		std::string key = GeneratedKey( road.flWidth, road.nSides, road.bBridge, road.nLanesForward, road.nLanesBackward, road.bTurnLane );
		if ( road.bBridge && road.bBridgeWalls )
			key += " walls";
		if ( road.nLanesForward + road.nLanesBackward > 0 && !road.lanes.empty() )
			key += " " + road.lanes;
		const Sizes &sizes = *road.pSizes, &usual = Usual();
		for ( const auto &[pszName, pValue] : { std::make_pair( "lane", &Sizes::flLane ), std::make_pair( "edge", &Sizes::flEdge ), std::make_pair( "sidewalk", &Sizes::flSidewalk ),
				  std::make_pair( "kerb", &Sizes::flKerb ), std::make_pair( "skirt", &Sizes::flSkirt ), std::make_pair( "slab", &Sizes::flSlab ), std::make_pair( "wall", &Sizes::flWall ),
				  std::make_pair( "wallheight", &Sizes::flWallHeight ) } )
		{
			char szValue[64];
			snprintf( szValue, sizeof( szValue ), " %s %g", pszName, sizes.*pValue );
			if ( sizes.*pValue != usual.*pValue )
				key += szValue;
		}
		for ( const auto pMaterial : { &Sizes::sidewalkMaterial, &Sizes::bridgeMaterial } )
		{
			if ( sizes.*pMaterial != usual.*pMaterial )
				key += " " + sizes.*pMaterial;
		}
		return key;
	}


	hammermesh::CurveData ProfileShape( const Road &road, const georef::Place &place, const LaneMaterials &lanes )
	{
		const bool bLanes = !lanes.dash[0].empty();
		return GeneratedShape( *road.pSizes, road.flWidth, road.nSides, road.bBridge, place, bLanes ? road.nLanesForward : 0, bLanes ? road.nLanesBackward : 0, bLanes && road.bTurnLane, bLanes ? &lanes : nullptr, road.bBridgeWalls );
	}


	double MiddleOf( const hammermesh::CurveData &data )
	{
		double flLow = DBL_MAX, flHigh = -DBL_MAX;
		for ( const hammermesh::CurvePoint &point : data.points )
			flLow = std::min( flLow, point.position[1] ), flHigh = std::max( flHigh, point.position[1] );
		return flLow <= flHigh ? ( flLow + flHigh ) * 0.5 : 0.0;
	}
}

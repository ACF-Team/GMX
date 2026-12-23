#include "vbsp.h"
#include "gmxc_buildings.h"
#include "gmxc_sweeps.h"
#include "hammer/curvegeometry.h"
#include "recipe/embedded.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>

namespace
{
	using gmxlists::Kind;

	/// A pitched roof rises this far at most, as the recipe has it
	constexpr float MostRoof = 260.0f;

	struct Point
	{
		float x, y;
	};

	/// Heights in the world's, its outline from its cell's corner, anticlockwise from above
	struct Building
	{
		std::vector<Point> outline;
		/// The lowest ground at its walls, its floor and the top of its walls
		float ground, floor, eave;
		std::uint32_t style;
		GmxcRoof roof;
		std::uint32_t seed;
	};

	struct State
	{
		std::vector<const GmxcBuildingStyle *> styles;
		/// By y, then x
		std::map<std::pair<int, int>, std::vector<Building>> cells;
		std::size_t count = 0;
	};

	State &Buildings()
	{
		static State s_State;
		return s_State;
	}

	/// The smallest rectangle around the outline: its middle, the way its long side goes and half its sides
	void Rectangle( const std::vector<Point> &outline, Point &middle, Point &along, float &halfLong, float &halfShort )
	{
		float best = 1e30f;
		const std::size_t n = outline.size();
		for ( std::size_t i = 0; i < n; i++ )
		{
			const Point &p = outline[i], &q = outline[( i + 1 ) % n];
			float dx = q.x - p.x, dy = q.y - p.y, length = std::sqrt( dx * dx + dy * dy );
			if ( length < 1.0f )
				continue;
			dx /= length, dy /= length;
			float low[2] = { 1e30f, 1e30f }, high[2] = { -1e30f, -1e30f };
			for ( const Point &r : outline )
			{
				const float at[2] = { r.x * dx + r.y * dy, r.y * dx - r.x * dy };
				for ( int k = 0; k < 2; k++ )
					low[k] = std::min( low[k], at[k] ), high[k] = std::max( high[k], at[k] );
			}
			const float wide = high[0] - low[0], deep = high[1] - low[1];
			if ( wide * deep >= best )
				continue;
			best = wide * deep;
			const float s = ( low[0] + high[0] ) * 0.5f, t = ( low[1] + high[1] ) * 0.5f;
			middle = { s * dx - t * dy, s * dy + t * dx };
			along = wide >= deep ? Point{ dx, dy } : Point{ -dy, dx };
			halfLong = std::max( wide, deep ) * 0.5f;
			halfShort = std::min( wide, deep ) * 0.5f;
		}
	}

	/// The recipe's lists, and the styles there are in them
	gmxrecipes::Recipe BuildingRecipe( const std::vector<const GmxcBuildingStyle *> &styles )
	{
		auto real = []( const char *name ) { return gmxlists::Column{ name, Kind::Float }; };
		auto material = []( const char *name ) { return gmxlists::Column{ name, Kind::Material }; };
		auto height = []( const char *name ) { return gmxlists::Column{ name, Kind::Number, 1.0f / 16.0f }; };
		auto whole = []( const char *name ) { return gmxlists::Column{ name }; };
		gmxrecipes::Recipe recipe;
		recipe.name = "building";
		recipe.text.assign( gmx::recipe::embedded::building, gmx::recipe::embedded::buildingSize );
		recipe.shared = {
			{ "styles", { material( "wall" ), material( "shop" ), material( "roofflat" ), material( "roofpitched" ), material( "flat" ), real( "storeyheight" ),
							real( "baywidth" ), real( "parapet" ), real( "overhang" ), real( "pitch" ), real( "roofscale" ), real( "wallu" ), real( "wallv" ),
							real( "shopu" ), real( "shopv" ), whole( "walltiles" ), whole( "shoptiles" ), { "tintfirst", Kind::Row, 1.0f, 1 }, whole( "tintcount" ),
							whole( "wallcolour" ), whole( "flatcolour" ), whole( "pitchedcolour" ) } },
			{ "tints", { whole( "colour" ) } },
		};
		recipe.lists = {
			{ "corners", { whole( "x" ), whole( "y" ) } },
			{ "buildings", { whole( "count" ), { "style", Kind::SharedRow, 1.0f, 0 }, height( "ground" ), height( "floor" ), height( "eave" ), whole( "roof" ),
							   whole( "seed" ) } },
			{ "boxes", { whole( "x" ), whole( "y" ), whole( "bottom" ), whole( "height" ), whole( "halflong" ), whole( "halfshort" ), whole( "turn" ), whole( "rise" ),
						   whole( "wall" ), whole( "roof" ) } },
		};
		recipe.sharedRows.resize( recipe.shared.size() );
		auto index = []( std::uint32_t material ) { return material == gmxmap::NoIndex ? -1.0 : (double)material; };
		// one there for those without any
		recipe.sharedRows[1].Add( { (double)0xFFFFFFFFu } );
		for ( const GmxcBuildingStyle *s : styles )
		{
			recipe.sharedRows[0].Add( { index( s->wall ), index( s->ground ), index( s->roofFlat ), index( s->roofPitched ), index( s->flat ), s->storeyHeight, s->bayWidth,
				s->parapet, s->overhang, s->pitch, s->roofScale, s->wallTexels[0], s->wallTexels[1], s->groundTexels[0], s->groundTexels[1],
				(double)std::max( s->wallTiles, 1 ), (double)std::max( s->groundTiles, 1 ), s->tints.empty() ? 0.0 : (double)recipe.sharedRows[1].count,
				(double)s->tints.size(), (double)s->wallColour, (double)s->flatColour, (double)s->pitchedColour } );
			for ( std::uint32_t tint : s->tints )
				recipe.sharedRows[1].Add( { (double)tint } );
		}
		return recipe;
	}

	/// One as a box for far off
	struct Far
	{
		double x, y;
		float bottom, height, halfLong, halfShort, rise;
		int turn;
		std::uint32_t wall, roof, pick;
	};

	Far FarOf( const Building &building, const GmxcBuildingStyle &style, const std::pair<int, int> &cell )
	{
		Point middle{}, along{ 1, 0 };
		Far far{};
		Rectangle( building.outline, middle, along, far.halfLong, far.halfShort );
		// as much ground as the outline covers
		double area = 0.0;
		for ( std::size_t p = 0; p < building.outline.size(); p++ )
		{
			const Point &a = building.outline[p], &b = building.outline[( p + 1 ) % building.outline.size()];
			area += ( (double)a.x * b.y - (double)b.x * a.y ) * 0.5;
		}
		const double share = sqrt( std::clamp( area / std::max( 4.0 * far.halfLong * far.halfShort, 1.0 ), 0.1, 1.0 ) );
		far.halfLong = (float)( far.halfLong * share );
		far.halfShort = (float)( far.halfShort * share );
		far.x = cell.second * gmxmap::SweepCellSize + middle.x;
		far.y = cell.first * gmxmap::SweepCellSize + middle.y;
		far.bottom = building.ground;
		far.height = building.eave - building.ground;
		double angle = atan2( along.y, along.x );
		if ( angle < 0.0 )
			angle += M_PI;
		far.turn = (int)llround( angle * 256.0 / M_PI ) & 255;
		const bool pitched = building.roof != GmxcRoofFlat;
		far.rise = pitched ? std::min( far.halfShort * style.pitch, MostRoof ) : 0.0f;
		const std::uint32_t tint = style.tints.empty() ? 0xFFFFFFFFu : style.tints[building.seed % style.tints.size()];
		far.wall = 0xFF000000u;
		for ( int shift = 0; shift < 24; shift += 8 )
			far.wall |= ( ( ( style.wallColour >> shift ) & 255u ) * ( ( tint >> shift ) & 255u ) / 255u ) << shift;
		far.roof = pitched ? style.pitchedColour : style.flatColour;
		far.pick = building.seed * 0x9E3779B1u;
		far.pick ^= far.pick >> 15;
		return far;
	}

	/// Squares of them as boxes, a level at a time, the small ones a quarter as many and twice as wide each level up
	std::size_t WriteFar( gmxrecipes::Writer &writer, std::uint32_t number, const gmxrecipes::Recipe &recipe, const std::vector<Far> &all )
	{
		std::size_t boxes = 0;
		for ( std::uint32_t level = gmxmap::RecipeFarLevel; level < 24; level++ )
		{
			const int up = (int)level - gmxmap::RecipeFarLevel;
			const double size = gmxmap::SweepCellSize * (double)( 1u << level );
			// wide or tall ones stay as they are
			const float times = (float)( 1u << up ), wide = 700.0f * times, tall = 1500.0f * times;
			const std::uint32_t every = 1u << std::min( 2 * up, 30 );
			std::map<std::pair<int, int>, std::vector<const Far *>> in;
			for ( const Far &far : all )
			{
				if ( far.halfLong < wide && far.height < tall && far.pick % every )
					continue;
				in[{ (int)floor( far.y / size ), (int)floor( far.x / size ) }].push_back( &far );
			}
			std::vector<std::pair<const std::pair<int, int>, std::vector<const Far *>> *> list;
			for ( auto &entry : in )
				list.push_back( &entry );
			std::vector<gmxmap::RecipeCell> cells( list.size() );
			std::vector<std::vector<std::uint8_t>> packed( list.size() );
			std::vector<std::size_t> full( list.size() );
			curvegeometry::detail::ForEach( list.size(), 1, [&]( std::size_t n ) {
				auto &[key, members] = *list[n];
				// in rows of small squares, so each is near the one before it
				const double small = size / 256.0;
				std::sort( members.begin(), members.end(), [small]( const Far *a, const Far *b ) {
					return std::tuple( floor( a->y / small ), floor( a->x / small ), a->x, a->y, a->pick ) < std::tuple( floor( b->y / small ), floor( b->x / small ), b->x, b->y, b->pick );
				} );
				gmxmap::RecipeCell &cell = cells[n];
				cell.index[0] = key.second, cell.index[1] = key.first;
				cell.level = level;
				cell.recipe = number;
				double low = 1e300, high = -1e300;
				for ( const Far *far : members )
					low = std::min( low, (double)far->bottom ), high = std::max( high, (double)far->bottom + far->height + far->rise );
				cell.base = floor( ( low + high ) * 0.5 );
				std::vector<gmxlists::Rows> rows( recipe.lists.size() );
				double reach = 0.0;
				for ( const Far *far : members )
				{
					const float by = far->halfLong < wide && far->height < tall ? std::max( std::min( times, wide / std::max( far->halfLong, 1.0f ) ), 1.0f ) : 1.0f;
					rows[2].Add( { floor( far->x - key.second * size ), floor( far->y - key.first * size ), floor( far->bottom - cell.base ), (double)std::max( lround( far->height ), 1L ),
						(double)std::max( lround( far->halfLong * by ), 1L ), (double)std::max( lround( far->halfShort * by ), 1L ), (double)far->turn, floor( far->rise ), (double)far->wall,
						(double)far->roof } );
					reach = std::max( reach, (double)far->halfLong * by + far->halfShort * by );
				}
				cell.boundsMin[0] = cell.boundsMin[1] = (float)-reach;
				cell.boundsMax[0] = cell.boundsMax[1] = (float)( size + reach );
				cell.boundsMin[2] = (float)( low - cell.base - 1.0 ), cell.boundsMax[2] = (float)( high - cell.base + 1.0 );
				const std::vector<std::uint8_t> block = gmxlists::Pack( recipe.lists, rows );
				full[n] = block.size();
				packed[n] = writer.Compress( block );
			} );
			for ( std::size_t n = 0; n < list.size(); n++ )
			{
				writer.AddCell( cells[n], packed[n], full[n] );
				boxes += list[n]->second.size();
			}
			if ( list.size() <= 1 )
				break;
		}
		return boxes;
	}
}

void GmxcAddBuildings( const hammermesh::Mesh &mesh, const std::function<const GmxcBuildingStyle *( const std::string &name )> &style )
{
	State &state = Buildings();
	const hammermesh::MeshData &data = mesh.data;
	std::vector<const GmxcBuildingStyle *> styles;
	for ( const std::string &name : mesh.buildings.styles )
		styles.push_back( style( name ) );
	for ( std::uint32_t f = 0; f < data.FaceCount(); f++ )
	{
		const hammermesh::BuildingFace &face = mesh.buildings.faces[f];
		const std::uint32_t first = data.FaceStart( f ), count = data.FaceSize( f );
		if ( face.style >= styles.size() || !styles[face.style] || count < 3 || count > 4096 )
			continue;
		auto at = [&]( std::uint32_t c ) { return data.positions[data.cornerVerts[first + c]]; };
		double low[3] = { 1e300, 1e300, 1e300 }, high[3] = { -1e300, -1e300, -1e300 }, area = 0.0;
		for ( std::uint32_t c = 0; c < count; c++ )
		{
			const hammermesh::Double3 p = at( c ), q = at( ( c + 1 ) % count );
			low[0] = std::min( low[0], p.x ), low[1] = std::min( low[1], p.y ), low[2] = std::min( low[2], p.z );
			high[0] = std::max( high[0], p.x ), high[1] = std::max( high[1], p.y ), high[2] = std::max( high[2], p.z );
			area += p.x * q.y - q.x * p.y;
		}
		const std::pair<int, int> key( (int)floor( ( low[1] + high[1] ) * 0.5 / gmxmap::SweepCellSize ), (int)floor( ( low[0] + high[0] ) * 0.5 / gmxmap::SweepCellSize ) );
		const double x0 = key.second * gmxmap::SweepCellSize, y0 = key.first * gmxmap::SweepCellSize;
		// a recipe has nothing this far off its square
		if ( std::max( { x0 - low[0], y0 - low[1], high[0] - x0, high[1] - y0 } ) > 500000.0 )
			continue;
		const GmxcBuildingStyle &has = *styles[face.style];
		auto known = std::find( state.styles.begin(), state.styles.end(), &has );
		if ( known == state.styles.end() )
			known = state.styles.insert( known, &has );
		Building building{};
		building.ground = (float)( low[2] - 16.0 );
		building.floor = (float)high[2];
		building.eave = (float)( high[2] + std::max( face.height, 16.0f ) );
		building.style = (std::uint32_t)( known - state.styles.begin() );
		building.roof = face.roof == hammermesh::RoofFlat ? GmxcRoofFlat : face.roof == hammermesh::RoofGabled ? GmxcRoofGabled : face.roof == hammermesh::RoofHipped ? GmxcRoofHipped : has.roof;
		building.seed = face.seed;
		for ( std::uint32_t c = 0; c < count; c++ )
		{
			const hammermesh::Double3 p = at( area > 0.0 ? c : count - 1 - c );
			building.outline.push_back( { (float)llround( p.x - x0 ), (float)llround( p.y - y0 ) } );
		}
		if ( building.roof != GmxcRoofFlat )
		{
			// the walls end where the roof starts, but not lower than half the building
			Point middle{}, along{ 1, 0 };
			float halfLong = 0.0f, halfShort = 0.0f;
			Rectangle( building.outline, middle, along, halfLong, halfShort );
			const float rise = std::min( halfShort * has.pitch, MostRoof );
			building.eave = building.floor + std::max( building.eave - building.floor - rise, ( building.eave - building.floor ) * 0.55f );
		}
		const double over = has.overhang + 8.0;
		const double top = building.eave + std::max( has.parapet, building.roof == GmxcRoofFlat ? 0.0f : MostRoof );
		GmxcReachSweepCell( key.second, key.first, DVector( low[0] - over, low[1] - over, building.ground - over ), DVector( high[0] + over, high[1] + over, top ) );
		state.cells[key].push_back( std::move( building ) );
		state.count++;
	}
}

void GmxcWriteBuildings( gmxrecipes::Writer &writer, const gmxsweep::Data &sweeps )
{
	State &state = Buildings();
	if ( !state.count )
		return;
	const gmxrecipes::Recipe recipe = BuildingRecipe( state.styles );
	const std::uint32_t number = writer.Add( recipe );
	std::map<std::pair<int, int>, const gmxmap::SweepCell *> cellOf;
	for ( const gmxmap::SweepCell &cell : sweeps.cells )
		cellOf[{ cell.index[1], cell.index[0] }] = &cell;
	std::vector<const std::pair<const std::pair<int, int>, std::vector<Building>> *> list;
	for ( const auto &entry : state.cells )
		list.push_back( &entry );
	std::vector<gmxmap::RecipeCell> cells( list.size() );
	std::vector<std::vector<std::uint8_t>> packed( list.size() );
	std::vector<std::size_t> full( list.size() );
	std::vector<std::vector<Far>> made( list.size() );
	curvegeometry::detail::ForEach( list.size(), 1, [&]( std::size_t n ) {
		const auto &[key, buildings] = *list[n];
		const gmxmap::SweepCell &in = *cellOf.at( key );
		gmxmap::RecipeCell &cell = cells[n];
		cell.index[0] = key.second, cell.index[1] = key.first;
		cell.recipe = number;
		cell.base = in.base;
		std::copy( std::begin( in.boundsMin ), std::end( in.boundsMin ), cell.boundsMin );
		std::copy( std::begin( in.boundsMax ), std::end( in.boundsMax ), cell.boundsMax );
		std::vector<gmxlists::Rows> rows( recipe.lists.size() );
		for ( const Building &building : buildings )
		{
			for ( const Point &p : building.outline )
				rows[0].Add( { p.x, p.y } );
			rows[1].Add( { (double)building.outline.size(), (double)building.style, building.ground - in.base, building.floor - in.base, building.eave - in.base, (double)building.roof,
				(double)building.seed } );
			made[n].push_back( FarOf( building, *state.styles[building.style], key ) );
		}
		const std::vector<std::uint8_t> block = gmxlists::Pack( recipe.lists, rows );
		full[n] = block.size();
		packed[n] = writer.Compress( block );
	} );
	std::vector<Far> all;
	for ( std::size_t n = 0; n < list.size(); n++ )
	{
		writer.AddCell( cells[n], packed[n], full[n] );
		all.insert( all.end(), made[n].begin(), made[n].end() );
		std::vector<Far>().swap( made[n] );
	}
	const std::size_t boxes = WriteFar( writer, number, recipe, all );
	Msg( "gmxbsp: %zu buildings in %zu styles, %zu boxes for far off\n", state.count, state.styles.size(), boxes );
	state = State();
}

// gmxc: curves with a liquid's material (gmxc_liquids.h)

#include "gmxc_liquids.h"

#include "gmxc_heightmaps.h"

#include "gmx/liquid/area.h"
#include "gmx/liquid/river.h"
#include "hammer/curvegeometry.h"
#include "recipe/builtin.h"
#include "recipe/sandbox.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace
{
	using gmx::liquid::Area;
	using gmx::liquid::RiverRow;

	struct Body
	{
		GmxcLiquidMaterial material;
		double height = 0.0, depth = 0.0;
		double flow = 0.0, blend = 1024.0;
		std::vector<Area::Ring> rings;
	};

	struct River
	{
		std::size_t body;
		std::vector<RiverRow> rows;
		/// liquid.depth
		double depth;
	};

	std::vector<River> &Rivers()
	{
		static std::vector<River> rivers;
		return rivers;
	}

	std::vector<Body> &Bodies()
	{
		static std::vector<Body> bodies;
		return bodies;
	}

	double SettingOf( const curvegeometry::Settings &settings, const std::string &name )
	{
		for ( const auto &setting : gmx::recipe::LiquidSettings() )
		{
			if ( setting.name != name )
				continue;
			for ( const auto &[key, value] : settings.recipeValues )
			{
				if ( key == "liquid." + name )
					return std::clamp( value, setting.least, setting.most );
			}
			return setting.usual;
		}
		return 0.0;
	}

	/// A curve's corners from above, and its lowest and highest
	Area::Ring RingOf( const hammermesh::CurveData &data, std::uint32_t spline, double &low, double &high )
	{
		Area::Ring ring;
		low = 1e300, high = -1e300;
		for ( const curveops::Sample &sample : curveops::Evaluate( data, spline ) )
		{
			// as the map has them
			const std::array<double, 2> corner = { std::round( sample.position.x * 16.0 ) / 16.0, std::round( sample.position.y * 16.0 ) / 16.0 };
			low = std::min( low, sample.position.z ), high = std::max( high, sample.position.z );
			if ( ring.empty() || ring.back() != corner )
				ring.push_back( corner );
		}
		if ( ring.size() > 1 && ring.front() == ring.back() )
			ring.pop_back();
		return ring;
	}
}

void GmxcTakeLiquids( GmxcObjects &objects, const std::function<bool( const std::string &, GmxcLiquidMaterial & )> &material )
{
	int taken = 0;
	for ( hammermesh::Curve &curve : objects.curves )
	{
		curvegeometry::Settings settings;
		for ( const auto &[key, value] : curve.settings )
			curvegeometry::ReadKey( settings, key.c_str(), value.c_str() );
		// one that makes geometry is that, whatever it's of
		if ( !curve.baked.Empty() || curvegeometry::MakesGeometry( settings ) )
			continue;
		// an object's rings at the same height are one body, islands and all. So are its rivers
		std::vector<Body> own;
		const std::size_t firstBody = Bodies().size();
		std::vector<hammermesh::Spline> left;
		for ( std::uint32_t s = 0; s < curve.data.splines.size(); s++ )
		{
			const hammermesh::Spline &spline = curve.data.splines[s];
			GmxcLiquidMaterial look;
			if ( spline.material >= curve.data.materials.size() || !material( curve.data.materials[spline.material], look ) )
			{
				left.push_back( spline );
				continue;
			}
			if ( !curveops::IsCyclic( spline ) )
			{
				std::vector<gmx::liquid::RiverPoint> points;
				for ( const curveops::Sample &sample : curveops::Evaluate( curve.data, s ) )
					points.push_back( { sample.position.x, sample.position.y, sample.position.z, sample.flRadius } );
				const double depth = SettingOf( settings, "depth" );
				gmx::liquid::River river = RiverOf( std::move( points ), { SettingOf( settings, "width" ), depth, SettingOf( settings, "downstream" ) != 0.0 } );
				if ( river.rows.empty() )
					continue;
				if ( river.up >= 0 )
					Warning( "gmxbsp: a river flows up at %g %g %g\n", river.rows[river.up].x, river.rows[river.up].y, river.rows[river.up].z );
				Body of;
				of.material = look;
				of.flow = std::round( SettingOf( settings, "flow" ) * 4.0 ) / 4.0;
				of.blend = std::round( std::max( river.rows.back().width * 2.0, 64.0 ) );
				const auto same = std::find_if( Bodies().begin() + (std::ptrdiff_t)firstBody, Bodies().end(), [&]( const Body &b ) { return b.rings.empty() && b.material.surface == look.surface && b.flow == of.flow && b.blend == of.blend; } );
				const std::size_t body = (std::size_t)( same - Bodies().begin() );
				if ( same == Bodies().end() )
					Bodies().push_back( std::move( of ) );
				if ( depth > 0.0 )
					GmxcAddBed( river.rows, settings.nShapeGround == curvegeometry::ShapeGroundLowerAndRaise );
				Rivers().push_back( { body, std::move( river.rows ), depth } );
				continue;
			}
			double low, high;
			Area::Ring ring = RingOf( curve.data, s, low, high );
			if ( ring.size() < 3 )
				continue;
			if ( high - low > 1.0 )
				Warning( "gmxbsp: a lake's points aren't at one height at %g %g, the lowest is taken\n", ring[0][0], ring[0][1] );
			low = std::round( low * 64.0 ) / 64.0;
			auto body = std::find_if( own.begin(), own.end(), [&]( const Body &b ) { return b.height == low && b.material.surface == look.surface; } );
			if ( body == own.end() )
			{
				body = own.emplace( own.end() );
				body->material = look;
				body->height = low;
			}
			body->rings.push_back( std::move( ring ) );
			taken++;
		}
		curve.data.splines = std::move( left );
		if ( const double depth = SettingOf( settings, "depth" ); settings.nShapeGround != curvegeometry::ShapeGroundOff && depth > 0.0 )
		{
			for ( const Body &body : own )
				GmxcAddBed( Area( {}, body.rings ), body.height, depth, settings.nShapeGround == curvegeometry::ShapeGroundLowerAndRaise );
		}
		Bodies().insert( Bodies().end(), std::make_move_iterator( own.begin() ), std::make_move_iterator( own.end() ) );
	}
	if ( !Bodies().empty() )
		Msg( "gmxbsp: %d closed curves and %zu open ones are %zu liquids\n", taken, Rivers().size(), Bodies().size() );
}

void GmxcGroundLiquids()
{
	// where there's no ground to go by
	const double Usual = 2048.0;
	for ( River &river : Rivers() )
	{
		for ( RiverRow &row : river.rows )
		{
			const double step = GmxcGroundStep( row.x, row.y ), across[2] = { sin( row.turn ), -cos( row.turn ) };
			double half = row.width * 0.5, lowest = 1e300;
			if ( river.depth > 0.0 && step > 0.0 )
				half = std::max( half, step );
			for ( int side = -4; side <= 4; side++ )
			{
				double ground;
				if ( GmxcGroundAt( row.x + across[0] * half * side * 0.25, row.y + across[1] * half * side * 0.25, ground ) )
					lowest = std::min( lowest, ground );
			}
			// as far as the ground can come up through it, past the points its bed has
			if ( river.depth > 0.0 )
				half += step * 1.5;
			row.width = half * 2.0;
			row.depth = std::clamp( lowest < 1e300 ? row.z - lowest + 16.0 : std::max( row.depth, 64.0 ), 16.0, 8192.0 );
		}
	}
	for ( Body &body : Bodies() )
	{
		if ( body.rings.empty() )
			continue;
		double lowest;
		body.depth = Usual;
		if ( GmxcLowestGround( Area( {}, body.rings ), lowest ) )
			body.depth = std::max( std::ceil( body.height - lowest ) + 16.0, 16.0 );
	}
}

void GmxcWriteLiquids( gmxrecipes::Writer &writer )
{
	using namespace gmx::recipe;
	if ( Bodies().empty() )
		return;
	gmxrecipes::Recipe recipe = LiquidRecipe();
	auto &rows = recipe.sharedRows;
	const auto none = []( std::uint32_t index ) { return index == gmxmap::NoIndex ? -1.0 : (double)index; };
	for ( std::size_t b = 0; b < Bodies().size(); b++ )
	{
		const Body &body = Bodies()[b];
		rows[LiquidBodies].Add( { (double)body.material.surface, none( body.material.under ), (double)body.material.contents, 0, body.height, body.depth, 0, 0, body.flow, body.blend, 0 } );
		for ( const Area::Ring &ring : body.rings )
		{
			rows[LiquidRings].Add( { (double)b, (double)ring.size() } );
			for ( const auto &corner : ring )
				rows[LiquidCorners].Add( { corner[0], corner[1] } );
		}
	}
	for ( const River &river : Rivers() )
		rows[LiquidRivers].Add( { (double)river.body, river.rows.back().along, 0, 0, 0, 0 } );
	const std::uint32_t number = writer.Add( recipe );

	// each square's stretches of the rivers, with the first row that's past them
	struct Stretch
	{
		std::size_t river, first, count;
	};
	const double Size = gmxmap::SweepCellSize;
	std::map<std::pair<int, int>, std::vector<Stretch>> squares;
	std::size_t rowsMade = 0;
	for ( std::size_t v = 0; v < Rivers().size(); v++ )
	{
		const std::vector<RiverRow> &all = Rivers()[v].rows;
		const auto squareOf = [&]( std::size_t i ) { return std::pair( (int)floor( all[i].y / Size ), (int)floor( all[i].x / Size ) ); };
		for ( std::size_t i = 0, next; i + 1 < all.size(); i = next )
		{
			for ( next = i + 1; next + 1 < all.size() && squareOf( next ) == squareOf( i ); )
				next++;
			squares[squareOf( i )].push_back( { v, i, next - i + 1 } );
			rowsMade += next - i + 1;
		}
	}
	for ( const auto &[key, stretches] : squares )
	{
		gmxmap::RecipeCell cell{};
		cell.index[0] = key.second, cell.index[1] = key.first;
		cell.recipe = number;
		const double x0 = key.second * Size, y0 = key.first * Size;
		double low[3] = { 1e300, 1e300, 1e300 }, high[3] = { -1e300, -1e300, -1e300 };
		for ( const Stretch &stretch : stretches )
		{
			for ( std::size_t i = stretch.first; i < stretch.first + stretch.count; i++ )
			{
				const RiverRow &row = Rivers()[stretch.river].rows[i];
				const double half = row.width * 0.5;
				low[0] = std::min( low[0], row.x - half ), low[1] = std::min( low[1], row.y - half ), low[2] = std::min( low[2], row.z - row.depth );
				high[0] = std::max( high[0], row.x + half ), high[1] = std::max( high[1], row.y + half ), high[2] = std::max( high[2], row.z );
			}
		}
		cell.base = floor( low[2] );
		const double corner[3] = { x0, y0, cell.base };
		for ( int axis = 0; axis < 3; axis++ )
			cell.boundsMin[axis] = (float)( low[axis] - corner[axis] ), cell.boundsMax[axis] = (float)( high[axis] - corner[axis] );
		std::vector<gmxlists::Rows> lists( recipe.lists.size() );
		for ( const Stretch &stretch : stretches )
		{
			const std::vector<RiverRow> &all = Rivers()[stretch.river].rows;
			lists[LiquidStretches].Add( { (double)stretch.river, all[stretch.first].along, (double)stretch.count } );
			for ( std::size_t i = stretch.first; i < stretch.first + stretch.count; i++ )
			{
				const double turn = std::round( all[i].turn / 3.14159265358979323846 * 32768.0 );
				lists[LiquidRows].Add( { all[i].x - x0, all[i].y - y0, all[i].z - cell.base, turn < 0.0 ? turn + 65536.0 : turn, all[i].width, all[i].depth, all[i].speed } );
			}
		}
		const std::vector<std::uint8_t> block = gmxlists::Pack( recipe.lists, lists );
		writer.AddCell( cell, writer.Compress( block ), block.size() );
	}
	if ( rowsMade )
		Msg( "gmxbsp: %zu rows of %zu rivers in %zu squares\n", rowsMade, Rivers().size(), squares.size() );
	std::vector<Body>().swap( Bodies() );
	std::vector<River>().swap( Rivers() );
}

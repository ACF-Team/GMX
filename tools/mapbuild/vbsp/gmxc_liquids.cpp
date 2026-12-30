// gmxc: curves with a liquid's material (gmxc_liquids.h)

#include "gmxc_liquids.h"

#include "gmxc_heightmaps.h"

#include "gmx/liquid/area.h"
#include "gmx/liquid/join.h"
#include "gmx/liquid/river.h"
#include "hammer/curvegeometry.h"
#include "recipe/builtin.h"
#include "recipe/sandbox.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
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
		/// 1 + the one of SEAS it is
		std::uint32_t sea = 0;
		/// What moves it, -1 for nothing, and how far down and up
		int entity = -1;
		double low = 0.0, high = 0.0;
		std::vector<Area::Ring> rings;
	};

	struct River
	{
		std::size_t body;
		std::vector<RiverRow> rows;
		/// liquid.depth
		double depth;
		/// 1 + the bodies its end runs into and its start comes out of, 0 for none, and their surfaces there
		std::size_t into = 0, outOf = 0;
		double intoHeight = 0.0, outOfHeight = 0.0;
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

void GmxcTakeLiquids( GmxcObjects &objects, const std::function<bool( const std::string &, GmxcLiquidMaterial & )> &material, const std::function<int( int curve )> &entityOf )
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
		std::optional<int> entity;
		const auto tiedTo = [&] { return entity ? *entity : *( entity = entityOf( curve.id ) ); };
		std::vector<hammermesh::Spline> left;
		const bool meant = std::any_of( curve.settings.begin(), curve.settings.end(), []( const auto &setting ) { return setting.first.rfind( "liquid.", 0 ) == 0; } );
		bool said = false;
		for ( std::uint32_t s = 0; s < curve.data.splines.size(); s++ )
		{
			const hammermesh::Spline &spline = curve.data.splines[s];
			GmxcLiquidMaterial look;
			if ( spline.material >= curve.data.materials.size() || !material( curve.data.materials[spline.material], look ) )
			{
				if ( !said && ( meant || look.water || tiedTo() >= 0 ) )
				{
					said = true;
					Warning( "gmxbsp: curve %d isn't a liquid, its material %s has no %%compilewater\n", curve.id, spline.material < curve.data.materials.size() ? curve.data.materials[spline.material].c_str() : "" );
				}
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
				of.entity = tiedTo();
				const auto same = std::find_if( Bodies().begin() + (std::ptrdiff_t)firstBody, Bodies().end(), [&]( const Body &b ) { return b.rings.empty() && b.material.surface == look.surface && b.flow == of.flow; } );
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
				body->entity = tiedTo();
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

void GmxcGroundLiquids( const std::vector<gmxmap::Sea> &seas, const std::function<void( int entity, double deepest, double &low, double &high )> &move )
{
	std::map<int, double> deepest;
	const auto deeper = [&]( const Body &body, double by ) {
		if ( body.entity >= 0 )
			deepest[body.entity] = std::max( deepest[body.entity], by );
	};
	// where there's no ground to go by
	const double Usual = 2048.0;
	// what a river runs into can be deeper than its own bed
	std::vector<Area> others;
	for ( const gmxmap::Sea &sea : seas )
		others.emplace_back( sea );
	for ( const Body &body : Bodies() )
	{
		gmxmap::Sea sea{};
		sea.surface = body.height;
		if ( !body.rings.empty() )
			others.emplace_back( sea, body.rings );
	}
	const auto inOther = [&]( const RiverRow &row ) {
		return std::any_of( others.begin(), others.end(), [&]( const Area &other ) { return fabs( other.surface - row.z ) < 48.0 && other.Inside( row.x, row.y ); } );
	};
	for ( River &river : Rivers() )
	{
		// a place right at a fall's edge looks down over it
		const auto atFall = [&]( const RiverRow &row ) {
			return std::any_of( river.rows.begin(), river.rows.end(), [&]( const RiverRow &edge ) { return edge.drop && fabs( edge.along - row.along ) < std::max( row.width * 1.5, 512.0 ); } );
		};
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
			if ( !atFall( row ) && !inOther( row ) )
				deeper( Bodies()[river.body], lowest < 1e300 ? row.z - lowest : row.depth );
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
		deeper( body, body.depth - 16.0 );
	}
	for ( const auto &[entity, by] : deepest )
	{
		double low = 0.0, high = 0.0;
		// in the lists' quarters, and just under it
		move( entity, std::ceil( by ) + 1.0, low, high );
		for ( Body &body : Bodies() )
		{
			if ( body.entity == entity )
				body.low = low, body.high = high;
		}
	}
}

namespace
{
	/// Liquids further over each other than this don't run into each other
	const double Reach = 48.0;

	/// A river's place nearest to one, false when that's past its banks
	bool OnRiver( const River &river, double x, double y, double z, RiverRow &on )
	{
		double best = 1e300;
		for ( std::size_t i = 0; i + 1 < river.rows.size(); i++ )
		{
			const RiverRow &a = river.rows[i], &b = river.rows[i + 1];
			if ( a.drop )
				continue;
			const double dx = b.x - a.x, dy = b.y - a.y, square = dx * dx + dy * dy;
			const double t = square > 0.0 ? std::clamp( ( ( x - a.x ) * dx + ( y - a.y ) * dy ) / square, 0.0, 1.0 ) : 0.0;
			const double away = hypot( x - a.x - dx * t, y - a.y - dy * t ), height = a.z + ( b.z - a.z ) * t;
			if ( away >= best || away > ( a.width + ( b.width - a.width ) * t ) * 0.5 || fabs( height - z ) > Reach )
				continue;
			best = away;
			on = a;
			on.x += dx * t, on.y += dy * t, on.z = height, on.along = a.along + ( b.along - a.along ) * t;
		}
		return best < 1e300;
	}

	struct Level
	{
		const Area *area;
		std::size_t body;
	};

	/// What a river's end lies in: one of Rivers(), or of Bodies()
	struct Target
	{
		int river = -1, body = -1;
		bool None() const { return river < 0 && body < 0; }
	};

	/// Rows whose last ones are in something else have its surface there, and those before them go to it over that far. surfaceAt:
	/// false for a row that isn't. start: they're turned round
	template <class Fn>
	void GoTo( std::vector<RiverRow> &rows, bool start, double over, Fn surfaceAt )
	{
		std::size_t i = rows.size();
		double by = 0.0, surface;
		while ( i > 0 && surfaceAt( rows[i - 1], surface ) )
			by = surface - rows[--i].z, rows[i].z = surface;
		double away = 0.0;
		for ( ; i > 0 && i < rows.size(); i-- )
		{
			RiverRow &row = rows[i - 1];
			away += hypot( rows[i].x - row.x, rows[i].y - row.y );
			// not past a fall
			if ( away >= over || ( start ? rows[i] : row ).drop )
				break;
			const double t = 1.0 - away / over;
			row.z += by * t * t * ( 3.0 - 2.0 * t );
		}
	}

	/// How far a river's joined to what its end lies in: rows are added to it where that's too short. start: its first end
	double JoinEnd( std::size_t v, bool start, const std::vector<Level> &levels, Target &into, double &height )
	{
		River &river = Rivers()[v];
		if ( start )
			std::reverse( river.rows.begin(), river.rows.end() );
		const RiverRow end = river.rows.back();
		const double want = end.width * 2.0;
		double joined = 0.0;
		// how far back it's in something, which says it for a place
		const auto within = [&]( const auto &in ) {
			double length = 0.0;
			for ( std::size_t i = river.rows.size() - 1; i > 0 && in( river.rows[i - 1] ); i-- )
				length += hypot( river.rows[i].x - river.rows[i - 1].x, river.rows[i].y - river.rows[i - 1].y );
			return length;
		};
		for ( std::size_t o = 0; o < Rivers().size() && into.None(); o++ )
		{
			const River &other = Rivers()[o];
			RiverRow on;
			if ( o == v || !OnRiver( other, end.x, end.y, end.z, on ) )
				continue;
			const RiverRow &first = other.rows.front(), &last = other.rows.back();
			const bool first_ = hypot( first.x - end.x, first.y - end.y ) < 16.0, last_ = hypot( last.x - end.x, last.y - end.y ) < 16.0;
			// where one goes on as another its end lies over that one's start. The other way round is that one's to say
			if ( start ? last_ || first_ : last_ )
				continue;
			into.river = (int)o;
			height = on.z;
			if ( first_ )
			{
				for ( std::size_t i = 1; i < other.rows.size() && !other.rows[i - 1].drop && joined < want; i++ )
				{
					joined += hypot( other.rows[i].x - other.rows[i - 1].x, other.rows[i].y - other.rows[i - 1].y );
					river.rows.push_back( other.rows[i] );
					river.rows.back().drop = false;
				}
			}
			else
			{
				joined = std::max( within( [&]( const RiverRow &row ) { return OnRiver( other, row.x, row.y, row.z, on ); } ), end.width * 0.5 );
				GoTo( river.rows, start, want, [&]( const RiverRow &row, double &surface ) { return OnRiver( other, row.x, row.y, row.z, on ) && ( surface = on.z, true ); } );
			}
		}
		for ( const Level &level : levels )
		{
			const double surface = level.area->surface;
			if ( !into.None() || fabs( surface - end.z ) > Reach || !level.area->Inside( end.x, end.y ) )
				continue;
			into.body = (int)level.body;
			height = surface;
			joined = within( [&]( const RiverRow &row ) { return fabs( row.z - surface ) <= Reach && level.area->Inside( row.x, row.y ); } );
			// straight on
			const double way = start ? end.turn + 3.14159265358979323846 : end.turn, step = std::clamp( want / 8.0, 16.0, 256.0 );
			for ( RiverRow row = end; joined < want; joined += step )
			{
				row.x += cos( way ) * step, row.y += sin( way ) * step;
				row.z = surface;
				row.drop = false;
				if ( !level.area->Inside( row.x, row.y ) )
					break;
				river.rows.push_back( row );
			}
			GoTo( river.rows, start, want, [&]( const RiverRow &row, double &its ) { its = surface; return fabs( row.z - surface ) <= Reach && level.area->Inside( row.x, row.y ); } );
		}
		// a little too high or low to run into it
		for ( std::size_t l = 0; l < levels.size() && into.None(); l++ )
		{
			if ( fabs( levels[l].area->surface - end.z ) > 256.0 || !levels[l].area->Inside( end.x, end.y ) )
				continue;
			Warning( "gmxbsp: two waters touch at different heights at %g %g %g\n", end.x, end.y, end.z );
			break;
		}
		if ( start )
			std::reverse( river.rows.begin(), river.rows.end() );
		return into.None() ? 0.0 : std::clamp( joined, 16.0, want );
	}

	/// More rows where it's joined over that far to what its ends lie in
	void Finer( std::vector<RiverRow> &rows, bool start, bool end, double joined )
	{
		const double apart = std::max( joined / 16.0, 24.0 ), length = rows.back().along;
		std::vector<RiverRow> finer;
		for ( std::size_t i = 0; i < rows.size(); i++ )
		{
			finer.push_back( rows[i] );
			if ( i + 1 == rows.size() || rows[i].drop || !( ( start && rows[i].along < joined ) || ( end && rows[i + 1].along > length - joined ) ) )
				continue;
			const RiverRow a = rows[i], &b = rows[i + 1];
			const int parts = (int)ceil( ( b.along - a.along ) / apart );
			// the short way round
			const double turned = remainder( b.turn - a.turn, 2.0 * 3.14159265358979323846 );
			for ( int k = 1; k < parts; k++ )
			{
				const double t = (double)k / parts;
				RiverRow row = a;
				for ( double RiverRow::*of : { &RiverRow::x, &RiverRow::y, &RiverRow::z, &RiverRow::width, &RiverRow::depth, &RiverRow::speed, &RiverRow::along } )
					row.*of = a.*of + ( b.*of - a.*of ) * t;
				row.turn = a.turn + turned * t;
				finer.push_back( row );
			}
		}
		rows = std::move( finer );
	}

	/// What runs into what, once the rivers' beds are dug
	void JoinRivers( const std::vector<gmxmap::Sea> &seas )
	{
		std::vector<Area> areas;
		std::vector<Level> levels;
		areas.reserve( Bodies().size() + seas.size() );
		for ( std::size_t b = 0; b < Bodies().size(); b++ )
		{
			if ( Bodies()[b].rings.empty() )
				continue;
			gmxmap::Sea sea{};
			sea.surface = Bodies()[b].height;
			levels.push_back( { &areas.emplace_back( sea, Bodies()[b].rings ), b } );
		}
		for ( std::size_t s = 0; s < seas.size() && !Rivers().empty(); s++ )
		{
			Body body;
			body.material.surface = seas[s].surfaceMaterial, body.material.under = seas[s].undersideMaterial, body.material.contents = seas[s].contents;
			body.height = seas[s].surface, body.depth = seas[s].surface - seas[s].bottom;
			body.sea = (std::uint32_t)s + 1;
			levels.push_back( { &areas.emplace_back( seas[s] ), Bodies().size() } );
			Bodies().push_back( std::move( body ) );
		}
		for ( std::size_t a = 0; a < levels.size(); a++ )
		{
			for ( std::size_t b = a + 1; b < levels.size(); b++ )
			{
				const Body &one = Bodies()[levels[a].body], &other = Bodies()[levels[b].body];
				if ( fabs( one.height - other.height ) <= 0.5 || one.rings.empty() || other.rings.empty() )
					continue;
				if ( const auto at = gmx::liquid::TouchAt( one.rings, other.rings ) )
					Warning( "gmxbsp: two waters touch at different heights at %g %g %g\n", ( *at )[0], ( *at )[1], std::max( one.height, other.height ) );
			}
		}
		std::vector<Target> into( Rivers().size() ), outOf( Rivers().size() );
		std::vector<double> blend( Rivers().size() );
		// the others' rows as they were drawn
		const std::vector<River> drawn = Rivers();
		std::vector<River> made = Rivers();
		for ( std::size_t v = 0; v < drawn.size(); v++ )
		{
			River &river = made[v];
			std::swap( Rivers()[v], river );
			const double end = JoinEnd( v, false, levels, into[v], Rivers()[v].intoHeight ), start = JoinEnd( v, true, levels, outOf[v], Rivers()[v].outOfHeight );
			std::swap( Rivers()[v], river );
			blend[v] = end > 0.0 && start > 0.0 ? std::min( end, start ) : std::max( end, start );
		}
		Rivers() = std::move( made );
		// each has a body of its own then: how far it's joined over is that one's
		for ( std::size_t v = 0; v < Rivers().size(); v++ )
		{
			River &river = Rivers()[v];
			if ( into[v].None() && outOf[v].None() )
				continue;
			Body own = Bodies()[river.body];
			own.blend = std::max( std::round( blend[v] ), 1.0 );
			river.body = Bodies().size();
			Bodies().push_back( own );
			double along = 0.0;
			for ( std::size_t i = 0; i < river.rows.size(); i++ )
			{
				along += i ? hypot( river.rows[i].x - river.rows[i - 1].x, river.rows[i].y - river.rows[i - 1].y ) : 0.0;
				river.rows[i].along = along;
			}
			Finer( river.rows, !outOf[v].None(), !into[v].None(), own.blend );
		}
		const auto bodyOf = [&]( const Target &of ) { return of.river >= 0 ? Rivers()[of.river].body + 1 : (std::size_t)( of.body + 1 ); };
		for ( std::size_t v = 0; v < Rivers().size(); v++ )
			Rivers()[v].into = bodyOf( into[v] ), Rivers()[v].outOf = bodyOf( outOf[v] );
	}
}

void GmxcWriteLiquids( gmxrecipes::Writer &writer, const std::vector<gmxmap::Sea> &seas, const std::function<int( int entity )> &modelOf )
{
	using namespace gmx::recipe;
	if ( Bodies().empty() )
		return;
	JoinRivers( seas );
	gmxrecipes::Recipe recipe = LiquidRecipe();
	auto &rows = recipe.sharedRows;
	const auto none = []( std::uint32_t index ) { return index == gmxmap::NoIndex ? -1.0 : (double)index; };
	for ( std::size_t b = 0; b < Bodies().size(); b++ )
	{
		const Body &body = Bodies()[b];
		rows[LiquidBodies].Add( { (double)body.material.surface, none( body.material.under ), (double)body.material.contents, (double)body.sea, body.height, body.depth, body.low, body.high, body.flow, body.blend,
			body.entity < 0 ? 0.0 : (double)modelOf( body.entity ) } );
		for ( const Area::Ring &ring : body.rings )
		{
			rows[LiquidRings].Add( { (double)b, (double)ring.size() } );
			for ( const auto &corner : ring )
				rows[LiquidCorners].Add( { corner[0], corner[1] } );
		}
	}
	for ( const River &river : Rivers() )
		rows[LiquidRivers].Add( { (double)river.body, river.rows.back().along, (double)river.into, (double)river.outOf, river.intoHeight, river.outOfHeight } );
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

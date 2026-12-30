// gmxc: closed curves with a liquid's material (gmxc_liquids.h)

#include "gmxc_liquids.h"

#include "gmxc_heightmaps.h"

#include "gmx/liquid/area.h"
#include "hammer/curvegeometry.h"
#include "recipe/builtin.h"
#include "recipe/sandbox.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
	using gmx::liquid::Area;

	struct Body
	{
		GmxcLiquidMaterial material;
		double height = 0.0, depth = 0.0;
		std::vector<Area::Ring> rings;
	};

	std::vector<Body> &Bodies()
	{
		static std::vector<Body> bodies;
		return bodies;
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
	int taken = 0, open = 0;
	for ( hammermesh::Curve &curve : objects.curves )
	{
		curvegeometry::Settings settings;
		for ( const auto &[key, value] : curve.settings )
			curvegeometry::ReadKey( settings, key.c_str(), value.c_str() );
		// one that makes geometry is that, whatever it's of
		if ( !curve.baked.Empty() || curvegeometry::MakesGeometry( settings ) )
			continue;
		// an object's rings at the same height are one body, islands and all
		std::vector<Body> own;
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
				open++;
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
		Bodies().insert( Bodies().end(), std::make_move_iterator( own.begin() ), std::make_move_iterator( own.end() ) );
	}
	if ( taken )
		Msg( "gmxbsp: %d closed curves are %d liquids\n", taken, (int)Bodies().size() );
	if ( open )
		Warning( "gmxbsp: %d open curves of a liquid are left out\n", open );
}

void GmxcGroundLiquids()
{
	// where there's no ground to go by
	const double Usual = 2048.0;
	for ( Body &body : Bodies() )
	{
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
		rows[LiquidBodies].Add( { (double)body.material.surface, none( body.material.under ), (double)body.material.contents, 0, body.height, body.depth, 0, 0, 0, 1024, 0 } );
		for ( const Area::Ring &ring : body.rings )
		{
			rows[LiquidRings].Add( { (double)b, (double)ring.size() } );
			for ( const auto &corner : ring )
				rows[LiquidCorners].Add( { corner[0], corner[1] } );
		}
	}
	writer.Add( recipe );
	std::vector<Body>().swap( Bodies() );
}

#include "gmxc_lights.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

namespace gmxlights
{
	namespace
	{
		constexpr double Degrees = 3.14159265358979323846 / 180.0;

		/// The numbers a key begins with, how many there are of them
		template <std::size_t Most>
		std::size_t NumbersOf( const char *text, double ( &numbers )[Most] )
		{
			std::size_t count = 0;
			for ( char *end; count < Most; text = end, ++count )
			{
				const double number = strtod( text, &end );
				if ( end == text )
					break;
				numbers[count] = number;
			}
			return count;
		}

		double Number( const Keys &keys, const char *key, double fallback = 0.0 )
		{
			const char *value = keys( key );
			return *value ? atof( value ) : fallback;
		}

		bool Three( const Keys &keys, const char *key, double ( &numbers )[3] )
		{
			return NumbersOf( keys( key ), numbers ) == 3;
		}

		/// SetupLightNormalFromProps
		void NormalOf( const Keys &keys, double ( &normal )[3] )
		{
			double angles[3] = {}, angle = Number( keys, "angle" ), pitch = Number( keys, "pitch" );
			if ( !Three( keys, "angles", angles ) )
				angles[0] = angles[1] = 0.0;
			if ( !angle )
				angle = angles[1];
			if ( !pitch )
				pitch = angles[0];
			// straight up and down
			const double level = angle == -1.0 || angle == -2.0 ? 0.0 : cos( pitch * Degrees );
			normal[0] = cos( angle * Degrees ) * level;
			normal[1] = sin( angle * Degrees ) * level;
			normal[2] = sin( pitch * Degrees );
		}

		/// 1 / a light's falloff goes through 1 at its middle, 2 at half and 256 at none, without ever going down on the way:
		/// SolveInverseQuadraticMonotonic. And 2 at half in any case
		void FalloffOf( double half, double none, double &constant, double &linear, double &quadratic )
		{
			const double x[3] = { 0.0, half, none };
			for ( int i = 0; i <= 20; ++i )
			{
				const double straight = 1.0 + 255.0 * half / none, share = i * 0.05;
				const double y[3] = { 1.0, 2.0 + ( straight - 2.0 ) * share, 256.0 };
				const double all = ( x[0] - x[1] ) * ( x[0] - x[2] ) * ( x[1] - x[2] );
				if ( all == 0.0 )
					break;
				quadratic = ( x[2] * ( y[1] - y[0] ) + x[1] * ( y[0] - y[2] ) + x[0] * ( y[2] - y[1] ) ) / all;
				linear = ( x[2] * x[2] * ( y[0] - y[1] ) + x[0] * x[0] * ( y[1] - y[2] ) + x[1] * x[1] * ( y[2] - y[0] ) ) / all;
				constant = ( x[0] * x[2] * ( x[2] - x[0] ) * y[1] + x[1] * x[1] * ( x[2] * y[0] - x[0] * y[2] ) + x[1] * ( x[0] * x[0] * y[2] - x[2] * x[2] * y[0] ) ) / all;
				if ( 2.0 * quadratic + linear >= 0.0 )
					break;
			}
			const double at = constant + half * ( linear + half * quadratic );
			if ( at == 0.0 )
				return;
			constant *= 2.0 / at;
			linear *= 2.0 / at;
			quadratic *= 2.0 / at;
		}
	}

	bool ColourOf( const char *value, bool hdr, float ( &light )[3] )
	{
		double v[8] = {};
		const std::size_t count = NumbersOf( value, v );
		const double *from = count == 8 && hdr ? v + 4 : v;
		if ( ( count != 1 && count != 3 && count != 4 && count != 8 ) || from[0] < 0.0 || from[1] < 0.0 || from[2] < 0.0 || from[3] < 0.0 )
			return false;
		const double scale = count >= 4 ? from[3] / 255.0 : 1.0;
		for ( int i = 0; i < 3; i++ )
			light[i] = (float)( pow( from[count == 1 ? 0 : i] / 255.0, 2.2 ) * scale );
		return true;
	}

	bool LightOf( const Keys &keys, const double *to, gmxmap::Light &light )
	{
		light = {};
		light.name = gmxmap::NoIndex;
		float colour[3] = {};
		if ( !ColourOf( keys( "_lightHDR" ), true, colour ) )
			ColourOf( keys( "_light" ), true, colour );
		double scale = Number( keys, "_lightscaleHDR", 1.0 );

		double constant = 0.0, linear = 0.0, quadratic = 0.0;
		const double half = Number( keys, "_fifty_percent_distance" );
		if ( half > 0.0 )
		{
			double none = Number( keys, "_zero_percent_distance" );
			if ( none <= half )
				none = 2.0 * half;
			constant = 1.0;
			FalloffOf( half, none, constant, linear, quadratic );
			if ( atoi( keys( "_hardfalloff" ) ) )
			{
				light.fadeFrom = (float)( 0.75 * none + 0.25 * half );
				light.fadeTo = (float)none;
			}
			else if ( const double least = quadratic ? linear / ( -2.0 * quadratic ) : 0.0; least > 0.0 )
			{
				// further than that it would get brighter again
				light.fadeFrom = (float)least;
				light.fadeTo = (float)( 10.0 * least );
			}
		}
		else
		{
			auto part = [&]( const char *key ) {
				const double value = Number( keys, key );
				return value < 0.001 ? 0.0 : value;
			};
			constant = part( "_constant_attn" );
			linear = part( "_linear_attn" );
			quadratic = part( "_quadratic_attn" );
			if ( constant + linear + quadratic == 0.0 )
				constant = 1.0;
			// its brightness is what it is 100 units away
			scale *= constant + 100.0 * linear + 100.0 * 100.0 * quadratic;
			light.distance = (float)std::max( Number( keys, "_distance" ), 0.0 );
		}
		light.constant = (float)constant;
		light.linear = (float)linear;
		light.quadratic = (float)quadratic;
		for ( int i = 0; i < 3; i++ )
			light.color[i] = (float)( colour[i] * std::max( scale, 0.0 ) );

		double normal[3];
		const double length = to ? sqrt( to[0] * to[0] + to[1] * to[1] + to[2] * to[2] ) : 0.0;
		if ( length <= 0.0 )
			NormalOf( keys, normal );
		for ( int i = 0; i < 3; i++ )
			light.normal[i] = (float)( length > 0.0 ? to[i] / length : normal[i] );
		if ( !strcmp( keys( "classname" ), "light_spot" ) )
		{
			double inner = Number( keys, "_inner_cone" ), outer = Number( keys, "_cone" );
			inner = inner ? inner : 10.0;
			outer = std::max( outer ? outer : inner, inner );
			// all round with both at 180
			if ( inner != 180.0 || outer != 180.0 )
			{
				light.flags = gmxmap::LightIsSpot;
				light.inner = (float)cos( std::min( inner, 90.0 ) * Degrees );
				light.outer = (float)cos( std::min( outer, 90.0 ) * Degrees );
				light.exponent = (float)Number( keys, "_exponent" );
			}
		}

		light.behind = (float)std::clamp( Number( keys, "gmx_behind", 1.0 ), 0.0, 1.0 );
		light.size = (float)std::max( Number( keys, "gmx_size" ), 0.0 );
		light.above = (float)std::clamp( Number( keys, "gmx_above", 1.0 ), 0.0, 1.0 );
		light.seconds = (float)std::max( Number( keys, "gmx_seconds" ), 0.0 );
		return light.color[0] > 0.0f || light.color[1] > 0.0f || light.color[2] > 0.0f;
	}

	Lights Collect( const Map &map )
	{
		Lights out;
		std::map<std::string, std::uint32_t> known;
		auto add = [&]( const Placed &at, const gmxmap::Light &light ) {
			const auto [place, isNew] = known.try_emplace( std::string( (const char *)&light, sizeof( light ) ), (std::uint32_t)out.lights.size() );
			if ( isNew )
				out.lights.push_back( light );
			gmxmap::LightPlace record{};
			std::copy_n( at.origin, 3, record.origin );
			record.light = place->second;
			return record;
		};
		std::set<std::string> carried( map.unused.begin(), map.unused.end() );
		for ( const OnModel &model : map.models )
			carried.insert( model.names.begin(), model.names.end() );

		std::map<std::string, std::size_t> last;
		struct Carried
		{
			gmxmap::LightPlace place;
			bool onTop;
		};
		std::map<std::string, std::vector<Carried>> onModels;
		for ( const Placed &at : map.lights )
		{
			const std::string name = at.keys( "targetname" );
			if ( name.empty() )
				out.gone.push_back( at.entity );
			else
			{
				// the last one spawned says whether they start on
				if ( const auto before = last.find( name ); before != last.end() )
					out.gone.push_back( before->second );
				last[name] = at.entity;
			}
			double target[3];
			const char *to = at.keys( "target" );
			const bool aims = *to && map.target( to, target );
			for ( int i = 0; i < 3; i++ )
				target[i] = aims ? target[i] - at.origin[i] : 0.0;
			gmxmap::Light light;
			const bool shines = LightOf( at.keys, aims ? target : nullptr, light );
			auto *of = carried.count( name ) ? &onModels[name] : nullptr;
			// a dark one can still have a name that something goes by
			if ( !shines && name.empty() )
				continue;
			const int style = atoi( at.keys( "style" ) );
			light.style = style > 0 && style < (int)gmxmap::LightStyles ? style : 0;
			if ( !name.empty() )
				light.name = map.string( name );
			gmxmap::LightPlace record = add( at, light );
			if ( !shines )
				continue;
			if ( !of )
			{
				out.places.push_back( record );
				continue;
			}
			record.on = gmxmap::LightOnFoliage;
			std::fill_n( record.origin, 3, 0.0 );
			const bool placed = Three( at.keys, "gmx_offset", record.origin );
			of->push_back( { record, !placed } );
		}
		for ( const auto &[name, entity] : last )
			out.kept.push_back( entity );
		for ( std::size_t m = 0; m < map.models.size(); ++m )
		{
			for ( const std::string &name : map.models[m].names )
			{
				const auto lights = onModels.find( name );
				if ( lights == onModels.end() )
					continue;
				for ( const Carried &light : lights->second )
				{
					auto &record = out.places.emplace_back( light.place );
					if ( light.onTop )
						record.origin[2] = map.models[m].top;
					record.index = (std::uint32_t)m;
				}
			}
		}
		for ( const std::string &name : carried )
		{
			if ( !onModels.count( name ) )
				out.missing.push_back( name );
		}
		return out;
	}
}

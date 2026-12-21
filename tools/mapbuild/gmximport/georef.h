//========= Copyright Valve Corporation, All rights reserved. ============//
//
// A map's place on Earth: a latitude and longitude at its origin, and points on the map to and from places on Earth
// through a transverse Mercator about that origin (a sphere; off by about 1 in 1000 at 300 km from the origin).
// A unit is a real inch at scale 1. At a scale of 4/3 the world is built a third bigger than the real one, heights too
//
//=============================================================================//

#ifndef GEOREF_H
#define GEOREF_H
#pragma once

#include <cmath>

namespace georef
{
	// the mean radius, in metres
	constexpr double EarthRadius = 6371008.8;
	constexpr double UnitMetres = 0.0254;
	constexpr double Pi = 3.14159265358979323846;

	struct Place
	{
		double flLatitude = 0.0, flLongitude = 0.0;
		// map size over real size
		double flScale = 1.0;
	};

	// Real metres in map units
	inline double Units( const Place &place, double flMetres )
	{
		return flMetres * place.flScale / UnitMetres;
	}

	// Map units in real metres
	inline double Metres( const Place &place, double flUnits )
	{
		return flUnits * UnitMetres / place.flScale;
	}

	// A place on Earth on the map: x east, y north, in units from the origin
	inline void ToMap( const Place &origin, double flLatitude, double flLongitude, double &x, double &y )
	{
		const double phi = flLatitude * Pi / 180.0, phi0 = origin.flLatitude * Pi / 180.0;
		const double lambda = ( flLongitude - origin.flLongitude ) * Pi / 180.0;
		const double b = std::cos( phi ) * std::sin( lambda );
		x = Units( origin, EarthRadius * 0.5 * std::log( ( 1.0 + b ) / ( 1.0 - b ) ) );
		y = Units( origin, EarthRadius * ( std::atan2( std::tan( phi ), std::cos( lambda ) ) - phi0 ) );
	}

	// A point on the map on Earth
	inline void FromMap( const Place &origin, double x, double y, double &flLatitude, double &flLongitude )
	{
		const double phi0 = origin.flLatitude * Pi / 180.0;
		const double d = Metres( origin, y ) / EarthRadius + phi0;
		const double e = Metres( origin, x ) / EarthRadius;
		flLatitude = std::asin( std::sin( d ) / std::cosh( e ) ) * 180.0 / Pi;
		flLongitude = origin.flLongitude + std::atan2( std::sinh( e ), std::cos( d ) ) * 180.0 / Pi;
	}
}

#endif // GEOREF_H

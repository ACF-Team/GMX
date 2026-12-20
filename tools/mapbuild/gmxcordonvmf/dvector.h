#pragma once

// The vector hammer/curvegeometry.h works in, for a tool without the SDK's

#include <cmath>

class DVector
{
public:
	double x, y, z;

	DVector() = default;
	constexpr DVector( double X, double Y, double Z ) : x( X ), y( Y ), z( Z ) {}

	double operator[]( int i ) const { return ( &x )[i]; }
	double &operator[]( int i ) { return ( &x )[i]; }

	DVector operator-() const { return DVector( -x, -y, -z ); }
	DVector operator+( const DVector &v ) const { return DVector( x + v.x, y + v.y, z + v.z ); }
	DVector operator-( const DVector &v ) const { return DVector( x - v.x, y - v.y, z - v.z ); }
	DVector operator*( double s ) const { return DVector( x * s, y * s, z * s ); }

	double Dot( const DVector &v ) const { return x * v.x + y * v.y + z * v.z; }
	DVector Cross( const DVector &v ) const { return DVector( y * v.z - z * v.y, z * v.x - x * v.z, x * v.y - y * v.x ); }
	double Length() const { return std::sqrt( x * x + y * y + z * z ); }
	DVector Min( const DVector &v ) const { return DVector( x < v.x ? x : v.x, y < v.y ? y : v.y, z < v.z ? z : v.z ); }
	DVector Max( const DVector &v ) const { return DVector( x > v.x ? x : v.x, y > v.y ? y : v.y, z > v.z ? z : v.z ); }
};

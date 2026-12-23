//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Numbers rules files set by name
//
//=============================================================================//

#ifndef VALUES_H
#define VALUES_H
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

namespace values
{
	struct Value
	{
		const char *pszKey;
		double *pValue;
		double flLeast, flMost;
	};

	// False when none has that name. One past its limits goes as far as they do
	inline bool Set( std::initializer_list<Value> values, const char *pszKey, const char *pszValue )
	{
		for ( const Value &value : values )
		{
			if ( _stricmp( value.pszKey, pszKey ) )
				continue;
			char *pEnd = nullptr;
			const double v = strtod( pszValue, &pEnd );
			if ( pEnd == pszValue || !std::isfinite( v ) )
				printf( "gmximport: \"%s\" takes a number, not \"%s\"\n", pszKey, pszValue );
			else
				*value.pValue = std::clamp( v, value.flLeast, value.flMost );
			return true;
		}
		return false;
	}
}

#endif // VALUES_H

//========= Copyright Valve Corporation, All rights reserved. ============//
//
// OpenStreetMap's .osm XML: a small scanner for the few elements it has, not a general XML parser
//
//=============================================================================//

#include "osm.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace osm
{
	namespace
	{
		std::string Unescape( const char *p, const char *pEnd )
		{
			std::string out;
			out.reserve( pEnd - p );
			while ( p < pEnd )
			{
				if ( *p != '&' )
				{
					out += *p++;
					continue;
				}
				const char *pSemi = (const char *)memchr( p, ';', pEnd - p );
				if ( !pSemi )
				{
					out.append( p, pEnd );
					break;
				}
				const std::string name( p + 1, pSemi );
				if ( name == "amp" )
					out += '&';
				else if ( name == "lt" )
					out += '<';
				else if ( name == "gt" )
					out += '>';
				else if ( name == "quot" )
					out += '"';
				else if ( name == "apos" )
					out += '\'';
				else if ( !name.empty() && name[0] == '#' )
				{
					const unsigned long c = name.size() > 1 && ( name[1] == 'x' || name[1] == 'X' ) ? strtoul( name.c_str() + 2, nullptr, 16 )
																									  : strtoul( name.c_str() + 1, nullptr, 10 );
					// as UTF-8
					if ( c < 0x80 )
						out += (char)c;
					else if ( c < 0x800 )
					{
						out += (char)( 0xC0 | ( c >> 6 ) );
						out += (char)( 0x80 | ( c & 0x3F ) );
					}
					else if ( c < 0x10000 )
					{
						out += (char)( 0xE0 | ( c >> 12 ) );
						out += (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
						out += (char)( 0x80 | ( c & 0x3F ) );
					}
					else
					{
						out += (char)( 0xF0 | ( c >> 18 ) );
						out += (char)( 0x80 | ( ( c >> 12 ) & 0x3F ) );
						out += (char)( 0x80 | ( ( c >> 6 ) & 0x3F ) );
						out += (char)( 0x80 | ( c & 0x3F ) );
					}
				}
				else
					out.append( p, pSemi + 1 );
				p = pSemi + 1;
			}
			return out;
		}

		struct Attribute
		{
			const char *pName, *pNameEnd, *pValue, *pValueEnd;

			bool Is( const char *psz ) const { return (size_t)( pNameEnd - pName ) == strlen( psz ) && !memcmp( pName, psz, pNameEnd - pName ); }
		};

		// An element's attributes from just after its name; p ends past the tag, bClosed for <.../>
		const char *Attributes( const char *p, const char *pEnd, std::vector<Attribute> &out, bool &bClosed )
		{
			out.clear();
			bClosed = false;
			while ( p < pEnd )
			{
				while ( p < pEnd && ( *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ) )
					p++;
				if ( p >= pEnd )
					break;
				if ( *p == '>' )
					return p + 1;
				if ( *p == '/' )
				{
					bClosed = true;
					p++;
					continue;
				}
				Attribute a;
				a.pName = p;
				while ( p < pEnd && *p != '=' && *p != ' ' && *p != '>' && *p != '/' )
					p++;
				a.pNameEnd = p;
				while ( p < pEnd && *p != '"' && *p != '\'' && *p != '>' )
					p++;
				if ( p >= pEnd || *p == '>' )
					continue;
				const char quote = *p++;
				a.pValue = p;
				while ( p < pEnd && *p != quote )
					p++;
				a.pValueEnd = p;
				if ( p < pEnd )
					p++;
				out.push_back( a );
			}
			return p;
		}

		double Number( const Attribute &a ) { return strtod( std::string( a.pValue, a.pValueEnd ).c_str(), nullptr ); }
		int64_t Integer( const Attribute &a ) { return strtoll( std::string( a.pValue, a.pValueEnd ).c_str(), nullptr, 10 ); }
	}

	const std::string &Way::Tag( const char *pszKey ) const
	{
		static const std::string s_Empty;
		for ( const auto &tag : tags )
		{
			if ( tag.first == pszKey )
				return tag.second;
		}
		return s_Empty;
	}

	const Node *Data::FindNode( int64_t id ) const
	{
		auto it = std::lower_bound( nodes.begin(), nodes.end(), id, []( const Node &n, int64_t i ) { return n.id < i; } );
		return it != nodes.end() && it->id == id ? &*it : nullptr;
	}

	const Tags *Data::FindNodeTags( int64_t id ) const
	{
		auto it = std::lower_bound( nodeTags.begin(), nodeTags.end(), id, []( const std::pair<int64_t, Tags> &n, int64_t i ) { return n.first < i; } );
		return it != nodeTags.end() && it->first == id ? &it->second : nullptr;
	}

	bool Read( const char *pszPath, Data &data, std::string &error )
	{
		data = Data();
		FILE *fp = fopen( pszPath, "rb" );
		if ( !fp )
		{
			error = std::string( "Can't open " ) + pszPath;
			return false;
		}
		std::vector<char> text;
		char buffer[1 << 16];
		size_t n;
		while ( ( n = fread( buffer, 1, sizeof( buffer ), fp ) ) > 0 )
			text.insert( text.end(), buffer, buffer + n );
		fclose( fp );
		text.push_back( '\0' );

		const char *p = text.data(), *pEnd = p + text.size() - 1;
		std::vector<Attribute> attributes;
		enum { None, InNode, InWay, InRelation } context = None;
		bool bOsm = false;
		while ( p < pEnd )
		{
			p = (const char *)memchr( p, '<', pEnd - p );
			if ( !p )
				break;
			p++;
			if ( p < pEnd && ( *p == '?' || *p == '!' ) )
			{
				const char *pClose = strstr( p, *p == '!' && p + 2 < pEnd && p[1] == '-' && p[2] == '-' ? "-->" : ">" );
				p = pClose ? pClose + 1 : pEnd;
				continue;
			}
			const bool bEndTag = p < pEnd && *p == '/';
			if ( bEndTag )
				p++;
			const char *pName = p;
			while ( p < pEnd && *p != ' ' && *p != '>' && *p != '/' && *p != '\t' && *p != '\r' && *p != '\n' )
				p++;
			const std::string name( pName, p );
			if ( bEndTag )
			{
				if ( name == "node" || name == "way" || name == "relation" )
					context = None;
				p = (const char *)memchr( p, '>', pEnd - p );
				p = p ? p + 1 : pEnd;
				continue;
			}
			bool bClosed;
			p = Attributes( p, pEnd, attributes, bClosed );
			if ( name == "osm" )
				bOsm = true;
			else if ( name == "bounds" )
			{
				for ( const Attribute &a : attributes )
				{
					if ( a.Is( "minlat" ) )
						data.flSouth = Number( a );
					else if ( a.Is( "maxlat" ) )
						data.flNorth = Number( a );
					else if ( a.Is( "minlon" ) )
						data.flWest = Number( a );
					else if ( a.Is( "maxlon" ) )
						data.flEast = Number( a );
				}
				data.bBounds = true;
			}
			else if ( name == "node" )
			{
				Node node = {};
				for ( const Attribute &a : attributes )
				{
					if ( a.Is( "id" ) )
						node.id = Integer( a );
					else if ( a.Is( "lat" ) )
						node.flLatitude = Number( a );
					else if ( a.Is( "lon" ) )
						node.flLongitude = Number( a );
				}
				data.nodes.push_back( node );
				context = bClosed ? None : InNode;
			}
			else if ( name == "way" )
			{
				data.ways.emplace_back();
				for ( const Attribute &a : attributes )
				{
					if ( a.Is( "id" ) )
						data.ways.back().id = Integer( a );
				}
				context = bClosed ? None : InWay;
			}
			else if ( name == "relation" )
				context = bClosed ? None : InRelation;
			else if ( name == "nd" && context == InWay )
			{
				for ( const Attribute &a : attributes )
				{
					if ( a.Is( "ref" ) )
						data.ways.back().nodes.push_back( Integer( a ) );
				}
			}
			else if ( name == "tag" && ( context == InWay || context == InNode ) )
			{
				std::string key, value;
				for ( const Attribute &a : attributes )
				{
					if ( a.Is( "k" ) )
						key = Unescape( a.pValue, a.pValueEnd );
					else if ( a.Is( "v" ) )
						value = Unescape( a.pValue, a.pValueEnd );
				}
				if ( context == InWay )
					data.ways.back().tags.emplace_back( std::move( key ), std::move( value ) );
				else
				{
					if ( data.nodeTags.empty() || data.nodeTags.back().first != data.nodes.back().id )
						data.nodeTags.push_back( { data.nodes.back().id, {} } );
					data.nodeTags.back().second.emplace_back( std::move( key ), std::move( value ) );
				}
			}
		}
		if ( !bOsm )
		{
			error = std::string( pszPath ) + " isn't an OpenStreetMap file";
			return false;
		}
		if ( !std::is_sorted( data.nodes.begin(), data.nodes.end(), []( const Node &a, const Node &b ) { return a.id < b.id; } ) )
			std::sort( data.nodes.begin(), data.nodes.end(), []( const Node &a, const Node &b ) { return a.id < b.id; } );
		std::sort( data.nodeTags.begin(), data.nodeTags.end(), []( const auto &a, const auto &b ) { return a.first < b.first; } );
		return true;
	}
}

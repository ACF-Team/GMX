//========= Copyright Valve Corporation, All rights reserved. ============//
//
// OpenStreetMap's .osm files (XML, as openstreetmap.org, JOSM and Overpass export them): nodes and ways with their
// tags. Relations are left out
//
//=============================================================================//

#ifndef OSM_H
#define OSM_H
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace osm
{
	struct Node
	{
		int64_t id;
		double flLatitude, flLongitude;
	};

	struct Way
	{
		int64_t id = 0;
		std::vector<int64_t> nodes;
		std::vector<std::pair<std::string, std::string>> tags;

		// "" when it hasn't the tag
		const std::string &Tag( const char *pszKey ) const;
	};

	typedef std::vector<std::pair<std::string, std::string>> Tags;

	struct Data
	{
		// by id
		std::vector<Node> nodes;
		// the nodes that have tags, by id
		std::vector<std::pair<int64_t, Tags>> nodeTags;
		std::vector<Way> ways;
		double flWest = 0, flSouth = 0, flEast = 0, flNorth = 0;
		bool bBounds = false;

		// nullptr when the file hasn't it
		const Node *FindNode( int64_t id ) const;
		// nullptr for a node without tags
		const Tags *FindNodeTags( int64_t id ) const;
	};

	bool Read( const char *pszPath, Data &data, std::string &error );
}

#endif // OSM_H

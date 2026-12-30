#pragma once

// The light and light_spot entities of a map with live lighting, made into its LIGHTS and LIGHT_PLACES. What their keys mean is
// what vrad takes them for

#include "gmxmap.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace gmxlights
{
	/// An entity's key, "" without it
	using Keys = std::function<const char *( const char *key )>;

	/// A light key's colour, linear, times its brightness over 255. Its second half when it has one and hdr. False without a colour,
	/// which stays as it was
	bool ColourOf( const char *value, bool hdr, float ( &light )[3] );

	/// Without its style and name. False for one that's dark. to: from it to its target, null without one
	bool LightOf( const Keys &keys, const double *to, gmxmap::Light &light );

	struct Placed
	{
		/// Its number in the map
		std::size_t entity;
		double origin[3];
		Keys keys;
	};

	/// What a FOLIAGE_MODEL has on it
	struct OnModel
	{
		std::vector<std::string> names;
		/// How high it is
		float top;
	};

	struct Map
	{
		/// A target's place. False when there's none of that name
		std::function<bool( const char *name, double ( &origin )[3] )> target;
		/// STRINGS
		std::function<std::uint32_t( const std::string &text )> string;
		std::vector<Placed> lights;
		/// By FOLIAGE_MODEL
		std::vector<OnModel> models;
		/// Lights that gmx_foliages without a plant name
		std::vector<std::string> unused;
	};

	struct Lights
	{
		std::vector<gmxmap::Light> lights;
		std::vector<gmxmap::LightPlace> places;
		/// Entities the game has no use for. One of each name isn't among them, for what's fired at it
		std::vector<std::size_t> gone, kept;
		/// Names a gmx_foliage has that no light does
		std::vector<std::string> missing;
	};
	Lights Collect( const Map &map );
}

#pragma once

// The editor's maps (.gmxmap) for programs that work on a VMF and its .meshes, over the editor's own library (editor/made.h).
// This header is C++17, as gmximport is built. What's behind it is C++23, built on its own

#include <string>

namespace editormap
{
	bool Is( const std::string &path );

	/// Writes what programs are shown of a map to a VMF and its .meshes. Gives back what went wrong, or nothing
	std::string Take( const std::string &map, const std::string &vmf );

	/// Puts what a program made of those files in the map, in place of what was made the last time. A map that isn't there yet
	/// is made of all of it. everything: with no record of the last time, all that's in the map is taken for made, not only
	/// what has a tag. Gives back what went wrong, or nothing
	std::string Put( const std::string &vmf, const std::string &map, bool everything );

	/// Takes what's in a map with no record yet for made, so what people change from then on stays. everything as in Put
	std::string Record( const std::string &map, bool everything );
}

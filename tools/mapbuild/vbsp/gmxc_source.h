#pragma once

// gmxc: a .gmxmap in place of a VMF and its .meshes. Its entities are loaded as vbsp loads a VMF's, the rest is taken as
// it's compiled

#include "gmxc_map.h"

#include <functional>

struct entity_t;
struct mapbrush_t;

/// Loads a map's entities, but for those GmxcTakeOwnEntities has, and its heightmaps
void GmxcOpenMap( const char *pszFileName );
/// The map GmxcOpenMap opened, null without one
gmxc::MapSource *GmxcOpenedMap();
/// Entities that don't stay one, as signs, each only there while take has it
void GmxcTakeOwnEntities( const std::function<void( entity_t &entity )> &take );
/// A world brush as vbsp loads it, only there while take has it
void GmxcLoadBrush( const gmxc::MapBrush &brush, const std::function<void( mapbrush_t &brush )> &take );

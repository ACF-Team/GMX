#pragma once

#include "gmx/math/frustum.h"
#include "gmx/math/vector.h"
#include "gmx/world/vmt.h"

#include <array>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// A stock map's water that shows the view's reflection ($reflecttexture), and the part of a view it takes up. The
// engine draws the reflection for the whole view, wherever the water is in it

namespace gmx::world
{
	/// A flat piece of it
	struct WaterPiece
	{
		std::vector<math::Vector3d> points;
		/// How far its ripples move the reflection, as a share of the view's width and height
		double ripple = 0.0;
		/// Those of the leaves it's in, sorted. None for one that's always seen
		std::vector<int> clusters;
	};

	/// The part of a view something takes up: tangents of the angles from its middle
	struct ViewPart
	{
		double left = 0.0;
		double right = 0.0;
		double bottom = 0.0;
		double top = 0.0;
	};

	struct MapWater
	{
		std::vector<WaterPiece> pieces;
		/// Some of it is on an entity that can move
		bool moves = false;
		/// The world's bounds
		math::Vector3d min;
		math::Vector3d max;
		/// By leaf, -1 for a solid one
		std::vector<int> leafClusters;
		int clusters = 0;
		/// The visibility lump
		std::vector<std::uint8_t> vis;

		/// A bit for each cluster seen from the leaf. Empty when all are
		std::vector<std::uint8_t> SeenFrom(int leaf) const;
	};

	struct MapWaterFiles
	{
		/// size bytes of the map file from offset. Nullopt when they aren't all there
		std::function<std::optional<std::vector<std::uint8_t>>(std::size_t offset, std::size_t size)> readMap;
		/// path as "materials/x.vmt"
		std::function<std::optional<Vmt>(const std::string& path)> material;
		std::function<std::optional<std::vector<std::uint8_t>>(const std::string& path)> file;
	};

	std::expected<MapWater, std::string> ReadMapWater(const MapWaterFiles& files);

	/// A view by its frustum: the way it looks, what's right and up of it, and how far it goes to each side. The planes are
	/// in the engine's order: right, left, top, bottom, near, far
	struct ViewAxes
	{
		math::Vector3d forward;
		math::Vector3d right;
		math::Vector3d up;
		ViewPart whole;
	};
	/// Nullopt for one without perspective
	std::optional<ViewAxes> AxesOf(const math::Frustum& frustum);

	/// The part of a reflection that the water shows, ripples included. axes are the reflection's, eye the main view's, seen
	/// is MapWater::SeenFrom's. Nullopt when no water is in view
	std::optional<ViewPart> ReflectionShown(const MapWater& water, const ViewAxes& axes, const math::Vector3d& eye, const std::vector<std::uint8_t>& seen);

	/// The frustum of a part of the view from eye, its near and far planes as they are
	math::Frustum FrustumOf(const math::Frustum& whole, const ViewAxes& axes, const ViewPart& part, const math::Vector3d& eye);
}

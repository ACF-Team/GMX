#pragma once

#include "editor/region.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	/// From the map's middle, along each axis
	inline constexpr double FarthestPlace = 1073741824.0;

	enum class Viewpoint
	{
		Front,
		Back,
		Right,
		Left,
		Top,
		Bottom,
	};

	/// What a view is seen from. It turns around its target, as Blender's views do
	struct Camera
	{
		math::Vector3d target;
		/// From the target. Orthographic views keep the size things have at the target
		double distance = 1024.0;
		/// In degrees, as an entity's angles
		double pitch = 25.0;
		double yaw = 60.0;
		bool orthographic = false;
		/// Top to bottom, in degrees
		double fov = 50.0;
		/// Orthographic views leave out what's nearer than this far past the target. None for nothing left out
		std::optional<double> cut;

		math::Vector3d Forward() const;
		math::Vector3d Right() const;
		math::Vector3d Up() const;
		math::Vector3d Position() const { return target - Forward() * distance; }
		/// At the target's distance
		double UnitsPerPixel(int height) const;

		/// Right and down are positive, from the middle of the view. depth is along Forward
		struct Seen
		{
			double x = 0.0;
			double y = 0.0;
			double depth = 0.0;
		};
		Seen See(const math::Vector3d& point, int height) const;
		/// Of what's seen at a place, a unit long. x and y as in Seen
		Ray RayAt(double x, double y, int height) const;

		/// Everything in the picture
		Region Sees(int width, int height) const;

		/// By a mouse's movement in pixels
		void Turn(double x, double y);
		void Pan(double x, double y, int height);
		/// Zooming in stops this near the target, a little past where a perspective view starts
		static constexpr double Nearest = 4.0;
		/// What's under x and y at the target's distance stays there. Smaller than 1 goes nearer
		void Zoom(double factor, double x, double y, int height);
		/// Puts the target this far along Forward. The picture stays the same
		void Reach(double depth);
		/// Orthographic views only. low and high are where what's in the view starts and ends, along Forward from the
		/// map's middle. It goes from one to the other in 16 to 64 steps, fewer the farther it's zoomed out, and leaves
		/// nothing out again once it's back at the start
		void MoveThrough(int steps, double grid, double low, double high, int height);
		void Frame(const Box& box, int width, int height);
		void LookFrom(Viewpoint side);
		std::optional<Viewpoint> LooksFrom() const;

		/// "Front Orthographic"
		std::string Name() const;
		/// "X -60" for a cut view from a side, "Clip Start 128" for one that's turned. Empty when nothing's cut
		std::string CutName() const;

		std::string Text() const;
		static std::optional<Camera> Parse(std::string_view text);

		bool operator==(const Camera&) const = default;
	};

	/// A line each. What can't be read is left out
	std::string TextOf(const std::vector<Camera>& cameras);
	std::vector<Camera> ParseCameras(std::string_view text);

	/// Part of the way from one to the other
	Camera Between(const Camera& from, const Camera& to, double part);
}

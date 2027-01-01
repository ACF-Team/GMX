#pragma once

#include "gmx/level/level.h"

#include "shaderapi/gmx_shaderapi.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// A map's foliage (gmxmap::Foliage) drawn on the GPU by gmx_shaderapi: its models' levels of detail are world meshes, and
// their materials the world's that gmxbsp packed for them. Squares of plants go to video memory as the eye comes near

namespace gmx::client
{
	class Plants
	{
	public:
		/// Null without any foliage, or where it can't be drawn. Main thread
		static std::unique_ptr<Plants> Of(const std::shared_ptr<const level::Level>& level);
		~Plants();
		Plants(const Plants&) = delete;
		Plants& operator=(const Plants&) = delete;

		/// What it's drawn with, under materials/. SetPlantDraws takes their places
		struct Material
		{
			std::string name;
			/// LIGHTS, those on what's drawn with it. The same material is there again for others
			std::vector<std::uint32_t> lights;
		};
		const std::vector<Material>& Materials() const { return materials_; }

		struct View
		{
			math::Vector3d eye;
			/// The eye in the frame
			math::Vector3d inFrame;
			/// Rows taking a place from the eye to clip space x, y and w
			std::array<float, 12> toClip{};
			/// How high a unit is, one away, over the view's height
			float pixels = 0.0f;
			/// Only this far from the eye
			double reach = 1e300;
			/// How many times bigger than usual things are in it
			double zoom = 1.0;
			/// A shadow, which is enough with less detail
			bool shadow = false;
			/// Leave out what's hidden behind the view's world
			bool hides = false;
		};
		/// Picks what a view has of it, for draws with the materials after it. False with none. Main thread, in order
		/// with the drawing
		bool Pick(const View& view, const std::function<bool(const partition::Bounds&)>& visible);

	private:
		Plants();
		std::shared_ptr<const level::Level> level_;
		std::vector<Material> materials_;
		/// The squares in video memory, by their place in Level::foliageCells
		struct Held
		{
			GmxWorldMesh mesh{};
			/// The Pick it was last in
			std::uint64_t used = 0;
		};
		std::unordered_map<std::uint32_t, Held> cells_;
		std::uint64_t picks_ = 0;
		/// How far a plant reaches past its square, and how high
		double wide_ = 0.0, high_ = 0.0;
		std::vector<GmxWorldMesh> meshes_;
	};
}

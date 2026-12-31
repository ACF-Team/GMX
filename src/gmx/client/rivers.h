#pragma once

#include "gmx/client/water.h"
#include "gmx/level/level.h"

#include "shaderapi/gmx_shaderapi.h"

#include <functional>
#include <memory>
#include <utility>
#include <vector>

// The surfaces of Level::rivers in video memory, for DrawWater

namespace gmx::client
{
	class Rivers
	{
	public:
		/// Null without any, or without gmx_shaderapi. Main thread
		static std::unique_ptr<Rivers> Of(const std::shared_ptr<const level::Level>& level);
		~Rivers();
		Rivers(const Rivers&) = delete;
		Rivers& operator=(const Rivers&) = delete;

		/// What a view has of them, from its frame. material: IMaterial of one of MATERIALS for one of Level::liquidBodies, null for
		/// one that can't be drawn
		void Pick(const math::Vector3d& eye, const math::Vector3d& frame, const std::function<bool(const partition::Bounds&)>& visible, const std::function<void*(std::uint32_t, std::uint32_t)>& material,
			std::vector<WaterRun>& picked) const;

	private:
		explicit Rivers(std::shared_ptr<const level::Level> level) : level_(std::move(level)) {}
		struct Run
		{
			/// MATERIALS
			std::uint32_t material;
			std::uint32_t first, count;
			bool falls;
			int order;
			/// Level::liquidBodies': its own and the other's, for those that something moves, else NoLiquid
			std::uint32_t body, other;
			/// The box it's in, from the square's corner, and half its size
			math::Vector3d middle, extent;
		};
		struct Mesh
		{
			GmxWorldMesh mesh{};
			std::vector<Run> runs;
		};
		struct Square
		{
			math::Vector3d corner;
			partition::Bounds bounds;
			Mesh near, far;
			/// Level::liquidSeams'
			bool seam = false;
		};
		static Mesh Make(IGmxShaderApi* api, const level::Level& level, const liquid::Surface& surface, const recipe::LiquidSurface& made, bool seam);
		std::shared_ptr<const level::Level> level_;
		std::vector<Square> squares_;
		/// The bounds of squares_ by stretches of land, and which of those each is in
		std::vector<partition::Bounds> groups_;
		std::vector<std::uint32_t> groupOf_;
		/// How many runs the last view had
		mutable std::size_t picked_ = 0;
	};
}

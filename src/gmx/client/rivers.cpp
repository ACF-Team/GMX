#include "gmx/client/rivers.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/render_thread.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <utility>

namespace gmx::client
{
	namespace
	{
		/// From here on they're drawn with less in them
		constexpr double FarFrom = 32768.0;
		/// How wide the land of a Group is
		constexpr double GroupSize = 262144.0;
		/// Source's gravity, in units a second a second
		constexpr double Gravity = 600.0;
		constexpr int FallParts = 12, FallAcross = 8;
		/// Falls are drawn over all the others
		constexpr int Last = 1 << 20;

		using Corner = GmxWaterCorner;

		/// How far out to a side the water reaches at a fall's edge: until the ground comes up through it
		double ReachOf(const level::Level& level, const math::Vector3d& middle, double x, double y, double most)
		{
			constexpr double Step = 8.0;
			for (double out = Step; out < most; out += Step)
			{
				const auto ground = level.GroundHeightNear(middle.x + x * out, middle.y + y * out, middle.z);
				if (ground && *ground >= middle.z)
					return out;
			}
			return most;
		}
	}

	namespace
	{
		/// How far another liquid's surface is over a corner, where there's one. base: what its place is from
		float OverOf(const recipe::LiquidCorner& corner, double base)
		{
			constexpr double None = -4096.0;
			return corner.other ? static_cast<float>(std::max(corner.otherHeight - base - corner.z, None)) : static_cast<float>(None);
		}

		/// All of it until its ripples are the other's
		float ShownOf(float share)
		{
			const float over = std::clamp(share * 2.0f - 1.0f, 0.0f, 1.0f);
			return 1.0f - over * over * (3.0f - 2.0f * over);
		}
	}

	Rivers::Mesh Rivers::Make(IGmxShaderApi* api, const level::Level& level, const liquid::Surface& surface, const recipe::LiquidSurface& made, bool seam)
	{
		std::vector<Corner> corners(made.corners.size());
		std::vector<std::uint32_t> indices;
		struct Rise
		{
			double x = 0.0, y = 0.0, area = 0.0;
		};
		std::vector<Rise> rises(corners.size());
		/// By how they're ordered, their material, whether they fall and what moves them
		std::map<std::tuple<int, std::uint32_t, bool, std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>> runs;
		const auto moved = [&](std::uint32_t body) { return body != recipe::NoLiquid && level.liquidBodies[body].model ? body : recipe::NoLiquid; };
		const auto materialOf = [&](std::uint32_t body) {
			const auto material = level.liquidBodies[body].material;
			return material < 0 ? gmxmap::NoIndex : static_cast<std::uint32_t>(material);
		};
		for (std::size_t i = 0; i < corners.size(); ++i)
		{
			const auto& c = made.corners[i];
			corners[i] = {{c.x, c.y, c.z}, c.depth, {c.ripples[0], c.ripples[1]}, c.share, {0.0f, 0.0f}, OverOf(c, surface.Corner()[2]), seam ? 1.0f - c.share : ShownOf(c.share)};
		}
		for (const auto& triangle : made.triangles)
		{
			const auto &a = made.corners[triangle.corners[0]], &b = made.corners[triangle.corners[1]], &c = made.corners[triangle.corners[2]];
			const double abx = double{b.x} - a.x, aby = double{b.y} - a.y, acx = double{c.x} - a.x, acy = double{c.y} - a.y, up = double{b.z} - a.z, more = double{c.z} - a.z;
			auto& run = runs[{level.liquidOrder[triangle.body], materialOf(triangle.body), false, moved(triangle.body), moved(triangle.other)}];
			for (const auto corner : triangle.corners)
			{
				run.push_back(corner);
				rises[corner].x += up * acy - more * aby;
				rises[corner].y += more * abx - up * acx;
				rises[corner].area += abx * acy - aby * acx;
			}
		}
		for (std::size_t i = 0; i < rises.size(); ++i)
		{
			if (rises[i].area > 0.0)
			{
				corners[i].slope[0] = static_cast<float>(rises[i].x / rises[i].area);
				corners[i].slope[1] = static_cast<float>(rises[i].y / rises[i].area);
			}
		}

		// a sheet from each edge to where it lands
		const auto& corner = surface.Corner();
		for (const auto& drop : made.drops)
		{
			auto& run = runs[{Last, materialOf(drop.body), true, moved(drop.body), recipe::NoLiquid}];
			for (std::uint32_t p = drop.pointFirst; p + 1 < drop.pointFirst + drop.pointCount; ++p)
			{
				const auto &lip = made.points[p], &foot = made.points[p + 1];
				const double x = lip.way[1], y = -lip.way[0], fall = std::max(double{lip.z} - foot.z, 1.0), along = std::hypot(double{foot.x} - lip.x, double{foot.y} - lip.y);
				const math::Vector3d middle{corner[0] + lip.x, corner[1] + lip.y, corner[2] + lip.z};
				const double right = ReachOf(level, middle, x, y, lip.width * 0.5), left = ReachOf(level, middle, -x, -y, lip.width * 0.5);
				const auto base = static_cast<std::uint32_t>(corners.size());
				for (int part = 0; part <= FallParts; ++part)
				{
					const double t = static_cast<double>(part) / FallParts, seconds = t * std::sqrt(2.0 * fall / Gravity);
					for (int side = 0; side <= FallAcross; ++side)
					{
						const double out = -left + (left + right) * side / FallAcross;
						Corner c{};
						c.place[0] = static_cast<float>(lip.x + (foot.x - lip.x) * t + x * out);
						c.place[1] = static_cast<float>(lip.y + (foot.y - lip.y) * t + y * out);
						c.place[2] = static_cast<float>(lip.z - fall * t * t);
						c.flow[0] = static_cast<float>(out);
						c.flow[1] = static_cast<float>(seconds);
						c.share = -1.0f;
						c.otherOver = -1.0f;
						c.shown = 1.0f;
						const double steep = -2.0 * fall * t / std::max(along, 1.0);
						c.slope[0] = static_cast<float>(lip.way[0] * steep);
						c.slope[1] = static_cast<float>(lip.way[1] * steep);
						corners.push_back(c);
						if (part == FallParts || side == FallAcross)
							continue;
						const auto at = base + static_cast<std::uint32_t>(part * (FallAcross + 1) + side), under = at + FallAcross + 1;
						run.insert(run.end(), {at, under, under + 1, at, under + 1, at + 1});
					}
				}
			}
		}

		Mesh mesh;
		for (const auto& [key, run] : runs)
		{
			const auto [order, material, falls, body, other] = key;
			if (material == gmxmap::NoIndex || run.empty())
				continue;
			math::Vector3d low{1e30, 1e30, 1e30}, high{-1e30, -1e30, -1e30};
			for (const auto i : run)
			{
				const auto& at = corners[i].place;
				low = {std::min(low.x, double{at[0]}), std::min(low.y, double{at[1]}), std::min(low.z, double{at[2]})};
				high = {std::max(high.x, double{at[0]}), std::max(high.y, double{at[1]}), std::max(high.z, double{at[2]})};
			}
			// a unit more: nothing's hidden by the edge of what it lies on
			mesh.runs.push_back({material, static_cast<std::uint32_t>(indices.size()), static_cast<std::uint32_t>(run.size()), falls, order, body, other, (low + high) * 0.5,
				(high - low) * 0.5 + math::Vector3d{1.0, 1.0, 1.0}});
			indices.insert(indices.end(), run.begin(), run.end());
		}
		if (mesh.runs.empty() || !api->MakeWaterMesh(corners.data(), static_cast<int>(corners.size()), indices.data(), static_cast<int>(indices.size()), mesh.mesh))
			mesh.runs.clear();
		return mesh;
	}

	std::unique_ptr<Rivers> Rivers::Of(const std::shared_ptr<const level::Level>& level)
	{
		auto* api = HostNow().ShaderApi();
		if (!api || !level || (level->rivers.Empty() && level->liquidSeams.empty()))
			return nullptr;
		std::unique_ptr<Rivers> rivers(new Rivers(level));
		auto surfaces = level->rivers.All();
		surfaces.insert(surfaces.end(), level->liquidSeams.begin(), level->liquidSeams.end());
		for (const auto& surface : surfaces)
		{
			const auto& corner = surface->Corner();
			const auto& bounds = surface->Bounds();
			const bool seam = rivers->squares_.size() >= level->rivers.All().size();
			rivers->squares_.push_back({{corner[0], corner[1], corner[2]}, {{bounds.min[0], bounds.min[1], bounds.min[2]}, {bounds.max[0], bounds.max[1], bounds.max[2]}},
				Make(api, *level, *surface, surface->Made(), seam), Make(api, *level, *surface, surface->far, seam), seam});
		}
		std::map<std::pair<double, double>, std::size_t> groupAt;
		for (std::uint32_t i = 0; i < rivers->squares_.size(); ++i)
		{
			const auto& bounds = rivers->squares_[i].bounds;
			const auto [at, made] = groupAt.try_emplace({std::floor(bounds.min.x / GroupSize), std::floor(bounds.min.y / GroupSize)}, rivers->groups_.size());
			if (made)
				rivers->groups_.push_back(bounds);
			auto& group = rivers->groups_[at->second];
			group = {{std::min(group.min.x, bounds.min.x), std::min(group.min.y, bounds.min.y), std::min(group.min.z, bounds.min.z)},
				{std::max(group.max.x, bounds.max.x), std::max(group.max.y, bounds.max.y), std::max(group.max.z, bounds.max.z)}};
			rivers->groupOf_.push_back(static_cast<std::uint32_t>(at->second));
		}
		return rivers;
	}

	Rivers::~Rivers()
	{
		auto free = [squares = std::move(squares_)] {
			auto* api = HostNow().ShaderApi();
			for (const auto& square : squares)
			{
				for (const auto* mesh : {&square.near, &square.far})
				{
					if (api && !mesh->runs.empty())
						api->FreeWorldMesh(mesh->mesh);
				}
			}
		};
		if (!QueueOnRenderThread(free))
			free();
	}

	void Rivers::Pick(const math::Vector3d& eye, const math::Vector3d& frame, const std::function<bool(const partition::Bounds&)>& visible, const std::function<void*(std::uint32_t, std::uint32_t)>& material,
		std::vector<WaterRun>& picked) const
	{
		std::vector<std::uint8_t> seen;
		for (const auto& group : groups_)
			seen.push_back(visible(group));
		std::map<std::pair<std::uint32_t, std::uint32_t>, void*> materials;
		const std::pair<const std::pair<std::uint32_t, std::uint32_t>, void*>* last = nullptr;
		const auto materialOf = [&](const Run& run) {
			// mostly the one before's
			if (last && last->first == std::pair(run.material, run.body))
				return last->second;
			const auto [at, added] = materials.try_emplace({run.material, run.body});
			if (added)
				at->second = material(run.material, run.body);
			last = &*at;
			return at->second;
		};
		picked.reserve(picked.size() + picked_ + picked_ / 8);
		// what's drawn over what goes by their order
		for (std::size_t index = 0; index < squares_.size(); ++index)
		{
			if (!seen[groupOf_[index]])
				continue;
			const auto& square = squares_[index];
			if (!visible(square.bounds))
				continue;
			const auto& mesh = partition::DistanceTo(square.bounds, eye) > FarFrom ? square.far : square.near;
			for (const auto& run : mesh.runs)
			{
				const auto riseOf = [&](std::uint32_t body) { return body == recipe::NoLiquid ? 0.0 : level_->RiseOf(body); };
				const double rise = riseOf(run.body), other = riseOf(run.other) - rise;
				if ((run.body != recipe::NoLiquid && level_->Gone(run.body)) || (square.seam && other != 0.0))
					continue;
				if (auto* its = materialOf(run))
				{
					const auto* look = level_->liquidMoves ? level_->liquidMoves->LookOf(run.body) : nullptr;
					const double further = run.other == recipe::NoLiquid && run.body == recipe::NoLiquid ? 0.0 : other;
					const auto from = square.corner + math::Vector3d{0.0, 0.0, rise} - frame;
					const auto offset = from.ToFloat(), middle = (from + run.middle).ToFloat(), extent = run.extent.ToFloat();
					picked.push_back({its, run.order,
						{mesh.mesh.block, mesh.mesh.vertexOffset, mesh.mesh.firstIndex + run.first, run.count, mesh.mesh.wide, run.falls, {offset.x, offset.y, offset.z}, static_cast<float>(further),
							run.body == recipe::NoLiquid || !level_->liquidMoves ? 1.0f : static_cast<float>(level_->liquidMoves->Flow(run.body)), 0, {middle.x, middle.y, middle.z},
							{extent.x, extent.y, extent.z + static_cast<float>(std::abs(further))}},
						look ? look->color : std::nullopt});
				}
			}
		}
		picked_ = picked.size();
	}
}

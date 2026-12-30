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

	Rivers::Mesh Rivers::Make(IGmxShaderApi* api, const level::Level& level, const liquid::Surface& surface, const recipe::LiquidSurface& made)
	{
		std::vector<Corner> corners(made.corners.size());
		std::vector<std::uint32_t> indices;
		struct Rise
		{
			double x = 0.0, y = 0.0, area = 0.0;
		};
		std::vector<Rise> rises(corners.size());
		/// By how they're ordered, their material and whether they fall
		std::map<std::tuple<int, std::uint32_t, bool>, std::vector<std::uint32_t>> runs;
		const auto materialOf = [&](std::uint32_t body) {
			const auto material = level.liquidBodies[body].material;
			return material < 0 ? gmxmap::NoIndex : static_cast<std::uint32_t>(material);
		};
		for (std::size_t i = 0; i < corners.size(); ++i)
		{
			const auto& c = made.corners[i];
			corners[i] = {{c.x, c.y, c.z}, c.depth, {c.flow[0], c.flow[1]}, c.share, {0.0f, 0.0f}, 0.0f};
		}
		for (const auto& triangle : made.triangles)
		{
			const auto &a = made.corners[triangle.corners[0]], &b = made.corners[triangle.corners[1]], &c = made.corners[triangle.corners[2]];
			const double abx = double{b.x} - a.x, aby = double{b.y} - a.y, acx = double{c.x} - a.x, acy = double{c.y} - a.y, up = double{b.z} - a.z, more = double{c.z} - a.z;
			auto& run = runs[{level.liquidOrder[triangle.body], materialOf(triangle.body), false}];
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
			auto& run = runs[{Last, materialOf(drop.body), true}];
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
			const auto [order, material, falls] = key;
			if (material == gmxmap::NoIndex || run.empty())
				continue;
			mesh.runs.push_back({material, static_cast<std::uint32_t>(indices.size()), static_cast<std::uint32_t>(run.size()), falls, order});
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
		std::unique_ptr<Rivers> rivers(new Rivers);
		auto surfaces = level->rivers.All();
		surfaces.insert(surfaces.end(), level->liquidSeams.begin(), level->liquidSeams.end());
		for (const auto& surface : surfaces)
		{
			const auto& corner = surface->Corner();
			const auto& bounds = surface->Bounds();
			rivers->squares_.push_back({{corner[0], corner[1], corner[2]}, {{bounds.min[0], bounds.min[1], bounds.min[2]}, {bounds.max[0], bounds.max[1], bounds.max[2]}},
				Make(api, *level, *surface, surface->Made()), Make(api, *level, *surface, surface->far)});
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

	void Rivers::Pick(const math::Vector3d& eye, const std::function<bool(const partition::Bounds&)>& visible, const std::function<void*(std::uint32_t)>& material,
		std::vector<WaterRun>& picked) const
	{
		for (const auto& square : squares_)
		{
			if (!visible(square.bounds))
				continue;
			const auto& mesh = partition::DistanceTo(square.bounds, eye) > FarFrom ? square.far : square.near;
			for (const auto& run : mesh.runs)
			{
				if (auto* its = material(run.material))
					picked.push_back({its, mesh.mesh, run.first, run.count, run.falls, run.order, square.corner});
			}
		}
	}
}

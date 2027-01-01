#include "gmx/client/plants.h"

#include "gmx/client/draw_host.h"
#include "gmx/client/game_files.h"
#include "gmx/client/render_thread.h"
#include "gmx/log.h"
#include "gmx/world/studio_model.h"

#include "gmxmap.h"
#include "shaderapi/gmx_shaderapi.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>

namespace gmx::client
{
	namespace
	{
		/// The least a plant's high, in pixels, for each level of detail before the last, and where the last thins out
		constexpr float LevelPixels[4] = {190.0f, 85.0f, 22.0f, 2.5f};
		/// Past this they're too small to see
		constexpr double Reach = 196608.0;
		/// A square is let go this much further off than it's drawn
		constexpr double Kept = 32768.0;
		/// Zooming in reaches this many times further at most. Those out there go to video memory so many squares a view,
		/// and are let go once they haven't been in this many
		constexpr double MostZoom = 4.0;
		constexpr int SquaresAhead = 24;
		constexpr std::uint64_t PicksKept = 600;
		constexpr int Levels = 4;
		/// Of a map's plants, the most a model is made higher than it is
		constexpr float MostScale = gmxmap::FoliageMostScale;
	}

	Plants::Plants() = default;

	std::unique_ptr<Plants> Plants::Of(const std::shared_ptr<const level::Level>& level)
	{
		auto* api = HostNow().ShaderApi();
		if (!level || level->foliage.empty() || !api)
			return nullptr;
		if (!api->PlantsReady())
		{
			Log::Warning("map {}: its trees aren't drawn, this GPU has no indirect draws", level->name);
			return nullptr;
		}
		std::unique_ptr<Plants> plants(new Plants);
		plants->level_ = level;
		std::vector<GmxPlantModel> models;
		std::vector<GmxPlantPart> parts;
		std::map<std::pair<std::string, std::vector<std::uint32_t>>, int> batches;
		// by foliage model, what's on it
		std::vector<std::vector<std::uint32_t>> lights(level->foliageModels.size());
		for (const auto& place : level->lightPlaces)
		{
			if (place.on == gmxmap::LightOnFoliage)
				lights[place.index].push_back(place.light);
		}
		std::vector<std::string> missing;
		float highest = 0.0f, widest = 0.0f;
		for (std::size_t m = 0; m < level->foliageModels.size(); ++m)
		{
			auto path = Normalized(level->String(level->models[level->foliageModels[m].model].name));
			auto& model = models.emplace_back(GmxPlantModel{0.0f, 1.0f, 1.0f, 1});
			auto base = path.ends_with(".mdl") ? path.substr(0, path.size() - 4) : path;
			auto mdl = ReadGameFile(base + ".mdl"), vvd = ReadGameFile(base + ".vvd"), vtx = ReadGameFile(base + ".dx90.vtx");
			if (!mdl || !vvd || !vtx)
			{
				missing.push_back(path);
				continue;
			}
			int made = 0;
			for (int lod = 0; lod < Levels; ++lod)
			{
				auto studio = world::ParseStudioModel(*mdl, *vvd, *vtx, lod);
				if (!studio || (lod > 0 && lod >= static_cast<int>(studio->switchPoints.size())) || studio->meshes.empty())
					break;
				if (lod == 0)
				{
					float low = 0.0f, high = 1.0f, wide = 0.0f;
					for (const auto& mesh : studio->meshes)
					{
						for (const auto& v : mesh.vertices)
						{
							low = std::min(low, v.position.z);
							high = std::max(high, v.position.z);
							wide = std::max(wide, std::hypot(v.position.x, v.position.y));
						}
					}
					model = {(low + high) * 0.5f, std::hypot((high - low) * 0.5f, wide), high, 0};
					highest = std::max(highest, high);
					widest = std::max(widest, wide);
				}
				for (const auto& mesh : studio->meshes)
				{
					std::vector<GmxWorldVertex> vertices;
					for (const auto& v : mesh.vertices)
					{
						auto& out = vertices.emplace_back();
						out = {{v.position.x, v.position.y, v.position.z}, {}, {v.uv[0], v.uv[1]}, 0xffffffffu};
						const float normal[3] = {v.normal.x, v.normal.y, v.normal.z};
						for (int k = 0; k < 3; ++k)
							out.normal[k] = static_cast<signed char>(std::lround(std::clamp(normal[k], -1.0f, 1.0f) * 127.0f));
					}
					std::vector<std::uint32_t> indices(mesh.indices.begin(), mesh.indices.end());
					GmxWorldMesh place{};
					if (vertices.empty() || indices.empty() ||
						!api->MakeWorldMesh(vertices.data(), static_cast<int>(vertices.size()), false, indices.data(), static_cast<int>(indices.size()), nullptr, 0, place))
						continue;
					plants->meshes_.push_back(place);
					// the first of its folders that gmxbsp found it in
					int which = world::MaterialOf(*studio, mesh, 0);
					std::string material;
					for (const auto& folder : studio->materialFolders)
					{
						if (which < 0 || which >= static_cast<int>(studio->materials.size()))
							break;
						auto name = gmxmap::FoliageMaterial(level->name, Normalized(folder + studio->materials[static_cast<std::size_t>(which)]));
						if (ReadGameFile("materials/" + name + ".vmt"))
						{
							material = name;
							break;
						}
					}
					if (material.empty())
						continue;
					auto [batch, added] = batches.emplace(std::pair(material, lights[m]), static_cast<int>(plants->materials_.size()));
					if (added)
						plants->materials_.push_back({material, lights[m]});
					parts.push_back({static_cast<int>(m), lod, batch->second, place.block, place.wide, place.vertexOffset, place.firstIndex, static_cast<unsigned>(indices.size())});
				}
				made = lod + 1;
			}
			model.levels = std::max(made, 1);
		}
		for (const auto& path : missing)
			Log::Warning("map {}: tree model {} isn't there", level->name, path);
		if (parts.empty())
			return nullptr;
		std::ranges::stable_sort(parts, {}, [](const GmxPlantPart& part) { return std::tuple(part.batch, part.block, part.wide); });
		auto set = [models, parts] {
			if (auto* now = HostNow().ShaderApi())
				now->SetPlantModels(models.data(), static_cast<int>(models.size()), parts.data(), static_cast<int>(parts.size()));
		};
		if (!QueueOnRenderThread(set))
			set();
		plants->wide_ = widest * MostScale;
		plants->high_ = highest * MostScale;
		Log::Info("map {}: {} plants of {} models, {} materials", level->name, level->foliage.size(), models.size(), plants->materials_.size());
		return plants;
	}

	Plants::~Plants()
	{
		std::vector<GmxWorldMesh> meshes = std::move(meshes_);
		for (const auto& [index, held] : cells_)
			meshes.push_back(held.mesh);
		auto free = [meshes = std::move(meshes)] {
			if (auto* api = HostNow().ShaderApi())
			{
				api->SetPlantModels(nullptr, 0, nullptr, 0);
				for (const auto& mesh : meshes)
					api->FreeWorldMesh(mesh);
			}
		};
		if (!QueueOnRenderThread(free))
			free();
	}

	bool Plants::Pick(const View& view, const std::function<bool(const partition::Bounds&)>& visible)
	{
		auto* api = HostNow().ShaderApi();
		if (!api)
			return false;
		std::vector<GmxPlantCell> cells;
		std::vector<GmxWorldMesh> freed;
		double reach = std::min(view.reach, Reach * std::clamp(view.zoom, 1.0, MostZoom));
		int ahead = 0;
		++picks_;
		auto boundsOf = [&](const gmxmap::FoliageCell& cell) {
			double x = cell.index[0] * gmxmap::FoliageCellSize, y = cell.index[1] * gmxmap::FoliageCellSize;
			return partition::Bounds{{x - wide_, y - wide_, cell.low}, {x + gmxmap::FoliageCellSize + wide_, y + gmxmap::FoliageCellSize + wide_, cell.low + cell.step * gmxmap::FoliagePlaces + high_}};
		};
		if (!view.shadow)
		{
			std::erase_if(cells_, [&](const auto& held) {
				if (partition::DistanceTo(boundsOf(level_->foliageCells[held.first]), view.eye) <= Reach + Kept || held.second.used + PicksKept >= picks_)
					return false;
				if (held.second.mesh.place)
					freed.push_back(held.second.mesh);
				return true;
			});
		}
		math::Vector3d around{reach, reach, reach};
		level_->ForEachFoliageCell(partition::Bounds{view.eye - around, view.eye + around}, [&](const gmxmap::FoliageCell& cell) {
			auto bounds = boundsOf(cell);
			double distance = partition::DistanceTo(bounds, view.eye);
			if (distance > reach || !visible(bounds))
				return;
			const auto index = static_cast<std::uint32_t>(&cell - level_->foliageCells.data());
			if (distance > Reach && !cells_.contains(index) && ++ahead > SquaresAhead)
				return;
			auto [held, added] = cells_.try_emplace(index);
			held->second.used = picks_;
			auto& mesh = held->second.mesh;
			if (added)
			{
				// as a world mesh of one triangle, the plants for its pieces
				static_assert(sizeof(GmxWorldPiece) % sizeof(gmxmap::Foliage) == 0);
				constexpr std::uint32_t PerPiece = sizeof(GmxWorldPiece) / sizeof(gmxmap::Foliage);
				std::vector<GmxWorldPiece> pieces((cell.count + PerPiece - 1) / PerPiece);
				std::memcpy(pieces.data(), level_->foliage.data() + cell.first, cell.count * sizeof(gmxmap::Foliage));
				GmxWorldVertex corner{};
				const std::uint32_t indices[3] = {0, 0, 0};
				api->MakeWorldMesh(&corner, 1, false, indices, 3, pieces.data(), static_cast<int>(pieces.size()), mesh);
			}
			if (!mesh.pieces)
				return;
			auto corner = math::Vector3d{cell.index[0] * gmxmap::FoliageCellSize, cell.index[1] * gmxmap::FoliageCellSize, cell.low} - view.eye;
			cells.push_back({{static_cast<float>(corner.x), static_cast<float>(corner.y), static_cast<float>(corner.z)}, cell.step, mesh.pieces, cell.count});
		});
		if (!freed.empty())
		{
			QueueOnRenderThread([api, freed = std::move(freed)] {
				for (const auto& mesh : freed)
					api->FreeWorldMesh(mesh);
			});
		}
		if (cells.empty())
			return false;
		GmxPlantView picked{};
		std::ranges::copy(view.toClip, picked.toClip);
		std::ranges::copy(LevelPixels, picked.levelPixels);
		picked.pixels = view.pixels;
		picked.leastLevel = view.shadow ? 1 : 0;
		picked.hides = view.hides;
		for (std::size_t i = 0; i < 3; ++i)
			picked.eye[i] = static_cast<float>(view.inFrame[i]);
		return QueueOnRenderThread([api, picked, cells = std::move(cells)] { api->CullPlants(cells.data(), static_cast<int>(cells.size()), picked); });
	}
}

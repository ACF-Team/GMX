#include "hammer/terrain_tool.h"

#include "hammer/terrain_icon.h"
#include "hammer/world_preview.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <vector>

namespace gmx::hammer
{
	namespace
	{
		constexpr HammerColor BrushColour{255, 205, 60, 255};
		/// Units a dab raises or lowers at full strength
		constexpr double RaisePerDab = 24.0;
		/// Dabs a second while the button's held
		constexpr double DabsPerSecond = 30.0;
		constexpr std::chrono::milliseconds ShowEvery{60};

		constexpr const char* PanelLayout = R"(
"Layout"
{
	"Status"		{ "ControlName" "Label"		"xpos" "8"		"ypos" "4"		"wide" "268"	"tall" "18"	"labelText" "" }
	"ModeLabel"		{ "ControlName" "Label"		"xpos" "8"		"ypos" "30"		"wide" "70"		"tall" "18"	"labelText" "Mode:" }
	"Mode"			{ "ControlName" "ComboBox"	"xpos" "80"		"ypos" "28"		"wide" "196"	"tall" "20"	"items" "Raise;Lower;Smooth;Flatten;Paint" }
	"RadiusLabel"	{ "ControlName" "Label"		"xpos" "8"		"ypos" "56"		"wide" "70"		"tall" "18"	"labelText" "Radius:" }
	"Radius"		{ "ControlName" "Slider"	"xpos" "80"		"ypos" "54"		"wide" "150"	"tall" "20"	"min" "64"	"max" "16384" }
	"RadiusValue"	{ "ControlName" "Label"		"xpos" "234"	"ypos" "56"		"wide" "42"		"tall" "18"	"labelText" "" }
	"StrengthLabel"	{ "ControlName" "Label"		"xpos" "8"		"ypos" "82"		"wide" "70"		"tall" "18"	"labelText" "Strength:" }
	"Strength"		{ "ControlName" "Slider"	"xpos" "80"		"ypos" "80"		"wide" "150"	"tall" "20"	"min" "1"	"max" "100" }
	"StrengthValue"	{ "ControlName" "Label"		"xpos" "234"	"ypos" "82"		"wide" "42"		"tall" "18"	"labelText" "" }
	"TextureLabel"	{ "ControlName" "Label"		"xpos" "8"		"ypos" "108"	"wide" "70"		"tall" "18"	"labelText" "Texture:" }
	"Texture"		{ "ControlName" "ComboBox"	"xpos" "80"		"ypos" "106"	"wide" "196"	"tall" "20"	"items" "Texture 1;Texture 2;Texture 3;Texture 4" }
	"CreateHeightmap"	{ "ControlName" "Button"	"xpos" "8"		"ypos" "136"	"wide" "132"	"tall" "22"	"labelText" "Create Heightmap"	"command" "createheightmap" }
	"CreateBlend"	{ "ControlName" "Button"	"xpos" "144"	"ypos" "136"	"wide" "132"	"tall" "22"	"labelText" "Create Blend Map"	"command" "createblend" }
}
)";

		bool WriteFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
		{
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			return bool(file);
		}

		std::optional<std::vector<std::uint8_t>> ReadFile(const std::filesystem::path& path)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return std::nullopt;
			return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		}

		double NumberOr(IHammerEntity* entity, const char* key, double fallback)
		{
			const char* text = entity->GetKeyValue(key, "");
			char* end = nullptr;
			double value = std::strtod(text, &end);
			return end == text ? fallback : value;
		}

		/// 1 at the middle, 0 at the edge, smooth both ends
		double Falloff(double distance, double radius)
		{
			double t = std::clamp(distance / radius, 0.0, 1.0);
			double s = 1.0 - t * t;
			return s * s;
		}
	}

	void TerrainTool::Register(IHammerHost* host)
	{
		host_ = host;

		HammerToolInfo info{};
		info.pszName = "Terrain";
		info.pszTooltip = "Sculpt and paint the GMX ground";
		info.pIconRGBA = TerrainIconRGBA;
		info.nIconWidth = TerrainIconWidth;
		info.nIconHeight = TerrainIconHeight;
		info.pszKeybind = "GMX_Terrain";
		host->RegisterTool(this, info);

		panel_ = host->CreatePanel("Frame", nullptr, "GmxTerrain");
		panel_->SetText("Terrain");
		panel_->SetSize(284, 196);
		panel_->LoadControlSettings(PanelLayout);
		panel_->SetListener(this);
		panel_->FindChild("Mode")->SetValue(0.0f);
		panel_->FindChild("Radius")->SetValue(float(radius_));
		panel_->FindChild("Strength")->SetValue(float(strength_));
		panel_->FindChild("Texture")->SetValue(0.0f);
	}

	IHammerEntity* TerrainTool::MapSettings(IHammerDocument* doc) const
	{
		IHammerEntity* found = nullptr;
		int count = doc->GetEntityCount();
		for (int i = 0; i < count; ++i)
		{
			IHammerEntity* entity = doc->GetEntity(i);
			if (std::strcmp(entity->GetClassName(), "gmx_map") == 0 && (!found || entity->GetID() < found->GetID()))
				found = entity;
		}
		return found;
	}

	IHammerEntity* TerrainTool::CurrentGround(IHammerDocument* doc) const
	{
		if (!doc)
			return nullptr;
		if (aimDoc_ == doc && aimGround_)
		{
			if (IHammerEntity* entity = doc->FindEntityByID(aimGround_))
				return entity;
		}
		int count = doc->GetEntityCount();
		for (int i = 0; i < count; ++i)
		{
			IHammerEntity* entity = doc->GetEntity(i);
			if (entity->IsSelected() && std::strcmp(entity->GetClassName(), "gmx_ground") == 0)
				return entity;
		}
		return MapSettings(doc);
	}

	std::filesystem::path TerrainTool::Beside(IHammerDocument* doc, const std::string& name, const char* fileName) const
	{
		std::filesystem::path path(name);
		if (path.is_absolute())
			return path;
		const char* vmf = fileName ? fileName : doc->GetFileName();
		if (!vmf || !*vmf)
			return {};
		return std::filesystem::path(vmf).parent_path() / path;
	}

	TerrainTool::Terrain* TerrainTool::TerrainOf(IHammerDocument* doc, IHammerEntity* ground, std::string* why)
	{
		auto fail = [&](std::string text) -> Terrain* {
			if (why)
				*why = std::move(text);
			return nullptr;
		};
		if (!doc)
			return fail("No map is open.");
		if (!ground)
			return fail("The map has no gmx_map or gmx_ground.");
		const bool bounded = std::strcmp(ground->GetClassName(), "gmx_ground") == 0;
		if (std::strcmp(ground->GetKeyValue("ground", bounded ? "flat" : ""), "heightmap") != 0)
			return fail(bounded ? "This gmx_ground isn't a heightmap." : "gmx_map's ground isn't a heightmap.");
		std::string heightKey = ground->GetKeyValue("ground_file", "");
		std::string blendKey = ground->GetKeyValue("ground_blendfile", "");
		double offset = 0.0;
		if (bounded)
		{
			HammerVector mins{}, maxs{};
			ground->GetBounds(mins, maxs);
			offset = maxs.z;
		}

		auto& terrains = terrains_[doc];
		auto it = terrains.find(ground->GetID());
		if (it != terrains.end() && it->second.heightKey == heightKey && it->second.blendKey == blendKey)
		{
			it->second.offset = offset;
			return &it->second;
		}

		auto heightPath = Beside(doc, heightKey);
		auto bytes = heightPath.empty() ? std::nullopt : ReadFile(heightPath);
		if (!bytes)
			return fail(std::format("The heightmap \"{}\" couldn't be read.", heightKey));
		auto grid = TerrainGrid::FromHeightFile(*bytes);
		if (!grid)
			return fail(std::format("The heightmap \"{}\" couldn't be read: {}.", heightKey, grid.error()));
		if (!blendKey.empty())
		{
			auto blendBytes = ReadFile(Beside(doc, blendKey));
			if (!blendBytes)
				return fail(std::format("The blend map \"{}\" couldn't be read.", blendKey));
			if (auto loaded = grid->LoadBlendFile(*blendBytes); !loaded)
				return fail(std::format("The blend map \"{}\" couldn't be read: {}.", blendKey, loaded.error()));
		}

		Terrain& terrain = terrains[ground->GetID()];
		terrain = Terrain{heightKey, blendKey, std::move(*grid), offset};
		preview_.SetGround(doc, ground->GetID(), std::make_shared<const TerrainGrid>(terrain.grid), 0.0, 0.0, -1.0, -1.0);
		return &terrain;
	}

	void TerrainTool::OnDocumentClosed(IHammerDocument* doc)
	{
		terrains_.erase(doc);
		if (aimDoc_ == doc)
		{
			aimDoc_ = nullptr;
			aim_.reset();
			stroking_ = false;
		}
	}

	void TerrainTool::OnDocumentSaved(IHammerDocument* doc, const char* fileName)
	{
		auto it = terrains_.find(doc);
		if (it == terrains_.end())
			return;
		for (auto& [entity, terrain] : it->second)
		{
			if (terrain.heightsUnsaved)
			{
				auto path = Beside(doc, terrain.heightKey, fileName);
				if (!path.empty() && WriteFile(path, terrain.grid.HeightFile()))
					terrain.heightsUnsaved = false;
				else
					host_->Msg(HAMMER_MSG_ERROR, std::format("The heightmap \"{}\" couldn't be saved.", path.string()).c_str());
			}
			if (terrain.blendUnsaved && terrain.grid.HasBlend())
			{
				auto path = Beside(doc, terrain.blendKey, fileName);
				if (!path.empty() && WriteFile(path, terrain.grid.BlendFile()))
					terrain.blendUnsaved = false;
				else
					host_->Msg(HAMMER_MSG_ERROR, std::format("The blend map \"{}\" couldn't be saved.", path.string()).c_str());
			}
		}
		UpdatePanel();
	}

	void TerrainTool::OnActiveDocumentChanged(IHammerDocument*)
	{
		UpdatePanel();
	}

	void TerrainTool::OnEntityChanged(IHammerEntity* entity)
	{
		const bool bounded = std::strcmp(entity->GetClassName(), "gmx_ground") == 0;
		if (!bounded && std::strcmp(entity->GetClassName(), "gmx_map") != 0)
			return;
		// another heightmap, or none: the preview reads the files again
		IHammerDocument* doc = entity->GetDocument();
		auto found = terrains_.find(doc);
		if (found == terrains_.end())
			return;
		auto it = found->second.find(entity->GetID());
		if (it != found->second.end() && (it->second.heightKey != entity->GetKeyValue("ground_file", "") ||
											 it->second.blendKey != entity->GetKeyValue("ground_blendfile", "") ||
											 std::strcmp(entity->GetKeyValue("ground", bounded ? "flat" : ""), "heightmap") != 0))
		{
			found->second.erase(it);
			preview_.SetGround(doc, entity->GetID(), nullptr, 0.0, 0.0, -1.0, -1.0);
		}
		UpdatePanel();
	}

	void TerrainTool::OnActivate(IHammerDocument*)
	{
		panel_->SetVisible(true);
		UpdatePanel();
	}

	void TerrainTool::OnDeactivate(IHammerDocument*)
	{
		panel_->SetVisible(false);
		stroking_ = false;
		aim_.reset();
		host_->RedrawAllViews();
	}

	bool TerrainTool::Aim(IHammerView* view, const HammerVector2D& point)
	{
		IHammerDocument* doc = view->GetDocument();
		aimDoc_ = doc;
		if (view->GetViewType() == HAMMER_VIEW_3D)
		{
			HammerVector start, end, normal;
			view->BuildRay(point, start, end);
			double fraction = 1.0;
			if (!preview_.PickRay(doc, start, end, fraction, normal))
			{
				aim_.reset();
				return false;
			}
			aim_ = HammerVector{start.x + (end.x - start.x) * fraction, start.y + (end.y - start.y) * fraction,
				start.z + (end.z - start.z) * fraction};
			double height = 0.0;
			aimGround_ = 0;
			preview_.GroundAt(doc, aim_->x, aim_->y, height, aim_->z + 1.0, &aimGround_);
			return true;
		}

		// the top view only: the others don't show where on the ground
		int horizontal = 0, vertical = 0, depth = 0;
		view->GetAxes(horizontal, vertical, depth);
		if (depth != 2)
		{
			aim_.reset();
			return false;
		}
		HammerVector world{};
		view->ClientToWorld(world, point);
		double height = 0.0;
		aimGround_ = 0;
		world.z = preview_.GroundAt(doc, world.x, world.y, height, 1e300, &aimGround_) ? height : 0.0;
		aim_ = world;
		return true;
	}

	void TerrainTool::BeginStroke(IHammerView* view, const HammerVector2D& point)
	{
		IHammerDocument* doc = view->GetDocument();
		if (!Aim(view, point))
			return;
		std::string why;
		IHammerEntity* ground = CurrentGround(doc);
		Terrain* terrain = TerrainOf(doc, ground, &why);
		if (!terrain)
		{
			panel_->FindChild("Status")->SetText(why.c_str());
			return;
		}
		if (mode_ == Mode::Paint && !terrain->grid.HasBlend())
		{
			panel_->FindChild("Status")->SetText("The ground has no blend map.");
			return;
		}
		strokeGround_ = ground->GetID();
		doc->MarkUndoPosition(mode_ == Mode::Paint ? "Paint Terrain" : "Sculpt Terrain");
		doc->KeepUndoState(this);
		flattenHeight_ = aim_->z;
		stroking_ = true;
		lastDab_ = {};
		Dab(doc);
	}

	void TerrainTool::Dab(IHammerDocument* doc)
	{
		auto now = std::chrono::steady_clock::now();
		if (now - lastDab_ < std::chrono::duration<double>(1.0 / DabsPerSecond))
			return;
		lastDab_ = now;

		IHammerEntity* ground = doc->FindEntityByID(strokeGround_);
		Terrain* terrain = ground ? TerrainOf(doc, ground) : nullptr;
		if (!terrain || !aim_)
			return;
		TerrainGrid& grid = terrain->grid;
		const double spacing = grid.Spacing(), scale = grid.Scale();
		const double cx = (aim_->x - grid.OriginX()) / spacing, cy = (aim_->y - grid.OriginY()) / spacing;
		const double reach = radius_ / spacing;
		auto lowI = std::uint32_t(std::clamp(std::floor(cx - reach), 0.0, double(grid.Columns() - 1)));
		auto highI = std::uint32_t(std::clamp(std::ceil(cx + reach), 0.0, double(grid.Columns() - 1)));
		auto lowJ = std::uint32_t(std::clamp(std::floor(cy - reach), 0.0, double(grid.Rows() - 1)));
		auto highJ = std::uint32_t(std::clamp(std::ceil(cy + reach), 0.0, double(grid.Rows() - 1)));
		if (cx + reach < 0.0 || cy + reach < 0.0 || cx - reach > grid.Columns() - 1 || cy - reach > grid.Rows() - 1)
			return;
		const double amount = strength_ / 100.0;

		// smoothing reads the heights as they were before this dab
		std::vector<std::int16_t> before;
		if (mode_ == Mode::Smooth)
		{
			auto i0 = lowI > 0 ? lowI - 1 : 0, j0 = lowJ > 0 ? lowJ - 1 : 0;
			auto i1 = std::min(highI + 1, grid.Columns() - 1), j1 = std::min(highJ + 1, grid.Rows() - 1);
			before.reserve(std::size_t(i1 - i0 + 1) * (j1 - j0 + 1));
			for (auto j = j0; j <= j1; ++j)
				for (auto i = i0; i <= i1; ++i)
					before.push_back(grid.Height(i, j));
		}
		auto beforeAt = [&](std::uint32_t i, std::uint32_t j) {
			auto i0 = lowI > 0 ? lowI - 1 : 0, j0 = lowJ > 0 ? lowJ - 1 : 0;
			auto i1 = std::min(highI + 1, grid.Columns() - 1);
			return before[std::size_t(j - j0) * (i1 - i0 + 1) + (i - i0)];
		};

		for (auto j = lowJ; j <= highJ; ++j)
		{
			for (auto i = lowI; i <= highI; ++i)
			{
				double distance = std::hypot((i - cx) * spacing, (j - cy) * spacing);
				double weight = Falloff(distance, radius_);
				if (weight <= 0.0)
					continue;
				if (mode_ == Mode::Paint)
				{
					auto weights = grid.Blend(i, j);
					const int k = texture_ - 1;
					double gain = std::min(255.0 - weights[k], 255.0 * weight * amount * 0.25);
					if (gain <= 0.0)
						continue;
					int others = 0;
					for (int o = 0; o < 4; ++o)
						others += o == k ? 0 : weights[o];
					std::array<std::uint8_t, 4> out{};
					double left = 255.0 - (weights[k] + gain);
					int given = 0;
					for (int o = 0; o < 4; ++o)
					{
						if (o == k)
							continue;
						out[o] = std::uint8_t(others > 0 ? std::lround(weights[o] * left / others) : 0);
						given += out[o];
					}
					out[k] = std::uint8_t(std::clamp(255 - given, 0, 255));
					grid.SetBlend(i, j, out);
					continue;
				}
				double steps = grid.Height(i, j);
				switch (mode_)
				{
				case Mode::Raise:
					steps += RaisePerDab * amount * weight / scale;
					break;
				case Mode::Lower:
					steps -= RaisePerDab * amount * weight / scale;
					break;
				case Mode::Smooth:
				{
					double total = 0.0;
					int count = 0;
					for (int dj = -1; dj <= 1; ++dj)
					{
						for (int di = -1; di <= 1; ++di)
						{
							auto ni = std::int64_t(i) + di, nj = std::int64_t(j) + dj;
							if (ni < 0 || nj < 0 || ni >= grid.Columns() || nj >= grid.Rows())
								continue;
							total += beforeAt(std::uint32_t(ni), std::uint32_t(nj));
							++count;
						}
					}
					steps += (total / count - steps) * weight * amount;
					break;
				}
				case Mode::Flatten:
					steps += ((flattenHeight_ - terrain->offset) / scale - steps) * weight * amount;
					break;
				case Mode::Paint:
					break;
				}
				grid.SetHeight(i, j, std::int16_t(std::clamp(std::lround(steps), -32768l, 32767l)));
			}
		}

		(mode_ == Mode::Paint ? terrain->blendUnsaved : terrain->heightsUnsaved) = true;
		auto& pending = terrain->pending;
		pending.minI = std::min(pending.minI, lowI);
		pending.minJ = std::min(pending.minJ, lowJ);
		pending.maxI = std::max(pending.maxI, highI);
		pending.maxJ = std::max(pending.maxJ, highJ);
		doc->SetModified();
	}

	void TerrainTool::Show(IHammerDocument* doc, int entity, Terrain& terrain, const TerrainGrid::Region& region)
	{
		if (region.Empty())
			return;
		const auto& grid = terrain.grid;
		preview_.SetGround(doc, entity, std::make_shared<const TerrainGrid>(grid), grid.OriginX() + region.minI * grid.Spacing(),
			grid.OriginY() + region.minJ * grid.Spacing(), grid.OriginX() + region.maxI * grid.Spacing(),
			grid.OriginY() + region.maxJ * grid.Spacing());
		lastShown_ = std::chrono::steady_clock::now();
	}

	void TerrainTool::OnFrame()
	{
		// held still, the brush keeps working
		if (stroking_ && aimDoc_)
			Dab(aimDoc_);
		if (std::chrono::steady_clock::now() - lastShown_ < ShowEvery)
			return;
		for (auto& [doc, terrains] : terrains_)
		{
			for (auto& [entity, terrain] : terrains)
			{
				if (terrain.pending.Empty())
					continue;
				Show(doc, entity, terrain, terrain.pending);
				terrain.pending = {UINT32_MAX, UINT32_MAX, 0, 0};
			}
		}
	}

	bool TerrainTool::OnLMouseDown3D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		BeginStroke(view, point);
		return true;
	}

	bool TerrainTool::OnLMouseUp3D(IHammerView*, unsigned, const HammerVector2D&)
	{
		stroking_ = false;
		UpdatePanel();
		return true;
	}

	bool TerrainTool::OnMouseMove3D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		Aim(view, point);
		if (aimGround_ != shownGround_)
			UpdatePanel();
		if (stroking_)
			Dab(view->GetDocument());
		view->Redraw();
		return false;
	}

	bool TerrainTool::OnLMouseDown2D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		BeginStroke(view, point);
		return true;
	}

	bool TerrainTool::OnLMouseUp2D(IHammerView*, unsigned, const HammerVector2D&)
	{
		stroking_ = false;
		UpdatePanel();
		return true;
	}

	bool TerrainTool::OnMouseMove2D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		Aim(view, point);
		if (aimGround_ != shownGround_)
			UpdatePanel();
		if (stroking_)
			Dab(view->GetDocument());
		host_->RedrawAllViews();
		// Hammer's own handling of the 2D views' mouse (the cursor position in the status bar) goes on
		return false;
	}

	void TerrainTool::DrawBrush(IHammerRender* render, bool view3D)
	{
		if (!aim_ || render->GetHammerView()->GetDocument() != aimDoc_)
			return;
		render->SetHammerRenderMode(view3D ? HAMMER_RENDER_FLAT_NOZ : HAMMER_RENDER_WIREFRAME);
		render->SetHammerDrawColor(BrushColour);
		render->DrawHammerCircle(*aim_, {0.0, 0.0, 1.0}, float(radius_), 64);
		render->DrawHammerCircle(*aim_, {0.0, 0.0, 1.0}, float(radius_ * 0.5), 48);
	}

	void TerrainTool::RenderTool3D(IHammerRender* render)
	{
		DrawBrush(render, true);
	}

	void TerrainTool::RenderTool2D(IHammerRender* render)
	{
		DrawBrush(render, false);
	}

	// a snapshot is every terrain of the map's, by entity: Hammer restores one to undo any of them
	using UndoGrids = std::map<int, TerrainGrid>;

	void* TerrainTool::SaveUndoState(IHammerDocument* doc)
	{
		auto it = terrains_.find(doc);
		if (it == terrains_.end())
			return nullptr;
		auto* grids = new UndoGrids;
		for (const auto& [entity, terrain] : it->second)
			grids->emplace(entity, terrain.grid);
		return grids;
	}

	void TerrainTool::RestoreUndoState(IHammerDocument* doc, void* state)
	{
		auto it = terrains_.find(doc);
		if (!state || it == terrains_.end())
			return;
		for (const auto& [entity, restored] : *static_cast<UndoGrids*>(state))
		{
			auto found = it->second.find(entity);
			if (found == it->second.end())
				continue;
			Terrain& terrain = found->second;
			auto region = restored.ChangedFrom(terrain.grid);
			if (region.Empty())
				continue;
			terrain.grid = restored;
			terrain.heightsUnsaved = true;
			terrain.blendUnsaved = terrain.grid.HasBlend();
			Show(doc, entity, terrain, region);
		}
		doc->Redraw();
	}

	void TerrainTool::FreeUndoState(void* state)
	{
		delete static_cast<UndoGrids*>(state);
	}

	void TerrainTool::CreateHeightmap()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		if (!doc)
			return;
		IHammerEntity* ground = CurrentGround(doc);
		IHammerEntity* settings = MapSettings(doc);
		IHammerPanel* status = panel_->FindChild("Status");
		if (!ground)
		{
			status->SetText("The map has no gmx_map or gmx_ground.");
			return;
		}
		const char* vmf = doc->GetFileName();
		if (!vmf || !*vmf)
		{
			status->SetText("Save the map before creating a heightmap.");
			return;
		}

		// over flat ground's extent, or a gmx_ground's brushes, at the ground's spacing and height, one unit a step
		double spacing = settings ? NumberOr(settings, "ground_spacing", 512.0) : 512.0;
		const bool bounded = std::strcmp(ground->GetClassName(), "gmx_ground") == 0;
		TerrainGrid grid;
		std::string name = std::filesystem::path(vmf).stem().string();
		if (bounded)
		{
			HammerVector mins{}, maxs{};
			ground->GetBounds(mins, maxs);
			double x0 = std::floor(mins.x / spacing) * spacing, y0 = std::floor(mins.y / spacing) * spacing;
			auto columns = std::uint32_t(std::clamp(std::ceil((maxs.x - x0) / spacing), 1.0, 16384.0)) + 1;
			auto rows = std::uint32_t(std::clamp(std::ceil((maxs.y - y0) / spacing), 1.0, 16384.0)) + 1;
			grid = TerrainGrid::Flat(columns, rows, spacing, x0, y0, 1.0, 0);
			name += std::format("_ground{}.gmxh", ground->GetID());
		}
		else
		{
			double extent = NumberOr(ground, "ground_extent", 32768.0);
			double height = NumberOr(ground, "ground_height", 0.0);
			auto samples = std::uint32_t(std::clamp(std::ceil(2.0 * extent / spacing), 1.0, 16384.0)) + 1;
			grid = TerrainGrid::Flat(samples, samples, spacing, -extent, -extent, 1.0,
				std::int16_t(std::clamp(std::lround(height), -32768l, 32767l)));
			name += "_ground.gmxh";
		}
		auto path = Beside(doc, name);
		if (!WriteFile(path, grid.HeightFile()))
		{
			status->SetText(std::format("The heightmap \"{}\" couldn't be written.", name).c_str());
			return;
		}
		doc->MarkUndoPosition("Create Heightmap");
		ground->SetKeyValue("ground", "heightmap");
		ground->SetKeyValue("ground_file", name.c_str());
		ground->SetKeyValue("ground_blendfile", "");
		UpdatePanel();
	}

	void TerrainTool::CreateBlendMap()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		IHammerPanel* status = panel_->FindChild("Status");
		std::string why;
		IHammerEntity* ground = CurrentGround(doc);
		Terrain* terrain = TerrainOf(doc, ground, &why);
		if (!terrain)
		{
			status->SetText(why.c_str());
			return;
		}
		const char* vmf = doc->GetFileName();
		if (!vmf || !*vmf)
		{
			status->SetText("Save the map before creating a blend map.");
			return;
		}
		TerrainGrid grid = terrain->grid;
		grid.AddBlend();
		std::string name = std::filesystem::path(vmf).stem().string();
		if (std::strcmp(ground->GetClassName(), "gmx_ground") == 0)
			name += std::format("_ground{}.gmxw", ground->GetID());
		else
			name += "_ground.gmxw";
		if (!WriteFile(Beside(doc, name), grid.BlendFile()))
		{
			status->SetText(std::format("The blend map \"{}\" couldn't be written.", name).c_str());
			return;
		}
		doc->MarkUndoPosition("Create Blend Map");
		ground->SetKeyValue("ground_blendfile", name.c_str());
		UpdatePanel();
	}

	void TerrainTool::UpdatePanel()
	{
		if (!panel_)
			return;
		IHammerDocument* doc = host_->GetActiveDocument();
		std::string why;
		IHammerEntity* ground = CurrentGround(doc);
		shownGround_ = aimGround_;
		Terrain* terrain = TerrainOf(doc, ground, &why);
		std::string status = why;
		if (terrain)
		{
			const auto& grid = terrain->grid;
			status = std::format("Heightmap: {} x {}, {:g} units apart", grid.Columns(), grid.Rows(), grid.Spacing());
			if (terrain->heightsUnsaved || terrain->blendUnsaved)
				status += " (unsaved)";
		}
		panel_->FindChild("Status")->SetText(status.c_str());

		const bool bounded = ground && std::strcmp(ground->GetClassName(), "gmx_ground") == 0;
		bool heightmap = ground && std::strcmp(ground->GetKeyValue("ground", bounded ? "flat" : ""), "heightmap") == 0;
		panel_->FindChild("CreateHeightmap")->SetEnabled(ground && !heightmap);
		panel_->FindChild("CreateBlend")->SetEnabled(terrain && !terrain->grid.HasBlend());
		panel_->FindChild("Texture")->SetEnabled(mode_ == Mode::Paint);
		panel_->FindChild("RadiusValue")->SetText(std::format("{:g}", radius_).c_str());
		panel_->FindChild("StrengthValue")->SetText(std::format("{:g}", strength_).c_str());
	}

	void TerrainTool::OnCommand(IHammerPanel*, const char* command)
	{
		if (std::strcmp(command, "createheightmap") == 0)
			CreateHeightmap();
		else if (std::strcmp(command, "createblend") == 0)
			CreateBlendMap();
	}

	void TerrainTool::OnValueChanged(IHammerPanel* panel)
	{
		const char* name = panel->GetName();
		if (std::strcmp(name, "Mode") == 0)
			mode_ = Mode(std::clamp(int(panel->GetValue()), 0, 4));
		else if (std::strcmp(name, "Radius") == 0)
			radius_ = std::round(panel->GetValue());
		else if (std::strcmp(name, "Strength") == 0)
			strength_ = std::round(panel->GetValue());
		else if (std::strcmp(name, "Texture") == 0)
			texture_ = std::clamp(int(panel->GetValue()) + 1, 1, 4);
		UpdatePanel();
		host_->RedrawAllViews();
	}
}

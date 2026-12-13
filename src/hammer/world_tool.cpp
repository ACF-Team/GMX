#include "hammer/world_tool.h"

#include "hammer/world_icon.h"
#include "hammer/world_preview.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>

namespace gmx::hammer
{
	namespace
	{
		constexpr const char* PanelLayout = R"(
"Layout"
{
	"Show"			{ "ControlName" "CheckButton"	"xpos" "8"		"ypos" "4"		"wide" "268"	"tall" "20"	"labelText" "Show the generated world" }
	"Status"		{ "ControlName" "Label"			"xpos" "8"		"ypos" "28"		"wide" "268"	"tall" "36"	"labelText" "" }
	"LayersLabel"	{ "ControlName" "Label"			"xpos" "8"		"ypos" "68"		"wide" "268"	"tall" "18"	"labelText" "Grounds and the layers on them:" }
	"Layers"		{ "ControlName" "ListPanel"		"xpos" "8"		"ypos" "88"		"wide" "268"	"tall" "120" }
	"Select"		{ "ControlName" "Button"		"xpos" "8"		"ypos" "214"	"wide" "86"		"tall" "22"	"labelText" "Select"	"command" "select" }
	"AddMap"		{ "ControlName" "Button"		"xpos" "98"		"ypos" "214"	"wide" "178"	"tall" "22"	"labelText" "Add GMX Map Settings"	"command" "addmap" }
	"GoLabel"		{ "ControlName" "Label"			"xpos" "8"		"ypos" "246"	"wide" "50"		"tall" "18"	"labelText" "Go to:" }
	"GoTo"			{ "ControlName" "TextEntry"		"xpos" "60"		"ypos" "244"	"wide" "170"	"tall" "20"	"command" "goto" }
	"Go"			{ "ControlName" "Button"		"xpos" "234"	"ypos" "244"	"wide" "42"		"tall" "20"	"labelText" "Go"	"command" "goto" }
	"Cursor"		{ "ControlName" "Label"			"xpos" "8"		"ypos" "272"	"wide" "268"	"tall" "18"	"labelText" "" }
}
)";

		bool IsLayerClass(std::string_view name)
		{
			return name == "gmx_layer" || name.starts_with("gmx_layer_");
		}

		std::string Coordinate(double value)
		{
			return std::format("{:.0f}", value);
		}
	}

	void WorldTool::Register(IHammerHost* host)
	{
		host_ = host;

		HammerToolInfo info{};
		info.pszName = "World";
		info.pszTooltip = "The GMX world: its settings, grounds, layers and preview";
		info.pIconRGBA = WorldIconRGBA;
		info.nIconWidth = WorldIconWidth;
		info.nIconHeight = WorldIconHeight;
		info.pszKeybind = "GMX_World";
		host->RegisterTool(this, info);

		panel_ = host->CreatePanel("Frame", nullptr, "GmxWorld");
		panel_->SetText("World");
		panel_->SetSize(284, 330);
		panel_->LoadControlSettings(PanelLayout);
		panel_->SetListener(this);
		panel_->FindChild("Show")->SetValue(preview_.IsVisible() ? 1.0f : 0.0f);
	}

	void WorldTool::OnActiveDocumentChanged(IHammerDocument*)
	{
		if (active_)
			UpdatePanel();
	}

	void WorldTool::OnEntitiesChanged()
	{
		if (active_)
			UpdatePanel();
	}

	void WorldTool::OnActivate(IHammerDocument*)
	{
		active_ = true;
		panel_->SetVisible(true);
		UpdatePanel();
	}

	void WorldTool::OnDeactivate(IHammerDocument*)
	{
		active_ = false;
		panel_->SetVisible(false);
	}

	void WorldTool::ShowCursor(IHammerDocument* doc, const HammerVector& at, bool picked)
	{
		std::string text = std::format("Cursor: {} {}", Coordinate(at.x), Coordinate(at.y));
		double ground = 0.0;
		if (picked)
			text += " " + Coordinate(at.z);
		else if (preview_.GroundAt(doc, at.x, at.y, ground))
			text += std::format(", ground at {}", Coordinate(ground));
		panel_->FindChild("Cursor")->SetText(text.c_str());
	}

	bool WorldTool::OnMouseMove3D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		HammerVector hit, normal;
		if (view->PickSurface(point, hit, normal))
			ShowCursor(view->GetDocument(), hit, true);
		return false;
	}

	bool WorldTool::OnMouseMove2D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		int horizontal = 0, vertical = 0, depth = 0;
		view->GetAxes(horizontal, vertical, depth);
		if (depth == 2)
		{
			HammerVector world{};
			view->ClientToWorld(world, point);
			ShowCursor(view->GetDocument(), world, false);
		}
		return false;
	}

	void WorldTool::UpdatePanel()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		IHammerPanel* list = panel_->FindChild("Layers");
		const int selected = int(list->GetValue());
		list->RemoveAllItems();
		listed_.clear();
		if (!doc)
		{
			panel_->FindChild("Status")->SetText("No map is open.");
			panel_->FindChild("AddMap")->SetEnabled(false);
			panel_->FindChild("Select")->SetEnabled(false);
			return;
		}

		struct Listed
		{
			int id;
			std::string text;
			/// The ground's entity, for a layer
			int ground = 0;
		};
		std::vector<Listed> grounds, layers;
		bool hasSettings = false;
		int count = doc->GetEntityCount();
		for (int i = 0; i < count; ++i)
		{
			IHammerEntity* entity = doc->GetEntity(i);
			std::string_view className = entity->GetClassName();
			if (className == "gmx_map")
			{
				hasSettings = true;
				if (*entity->GetKeyValue("ground", ""))
					grounds.insert(grounds.begin(), {entity->GetID(), "ground (gmx_map)"});
			}
			else if (className == "gmx_ground")
			{
				HammerVector mins{}, maxs{};
				entity->GetBounds(mins, maxs);
				grounds.push_back({entity->GetID(), std::format("ground at {} {} {} (gmx_ground)", Coordinate((mins.x + maxs.x) * 0.5),
														Coordinate((mins.y + maxs.y) * 0.5), Coordinate(maxs.z))});
			}
			else if (IsLayerClass(className))
			{
				std::string generator = className.size() > 10 ? std::string(className.substr(10)) : entity->GetKeyValue("generator", "");
				std::string name = entity->GetKeyValue("name", "");
				HammerVector origin{};
				entity->GetOrigin(origin);
				layers.push_back({entity->GetID(), std::format("{} ({})", name.empty() ? "unnamed" : name, generator),
					preview_.GroundOfLayer(doc, origin.x, origin.y, origin.z)});
			}
		}
		// gmx_map's ground first, then the gmx_grounds, each with its layers as gmxbsp runs them
		const bool mapGround = !grounds.empty() && grounds.front().text.ends_with("(gmx_map)");
		std::stable_sort(grounds.begin() + (mapGround ? 1 : 0), grounds.end(), [](const Listed& a, const Listed& b) { return a.id < b.id; });
		std::ranges::sort(layers, {}, &Listed::id);
		auto add = [&](const Listed& item, const std::string& text) {
			list->AddItem(text.c_str());
			listed_.push_back(item.id);
		};
		for (const auto& ground : grounds)
		{
			add(ground, ground.text);
			for (const auto& layer : layers)
			{
				if (layer.ground == ground.id)
					add(layer, "    " + layer.text);
			}
		}
		for (const auto& layer : layers)
		{
			if (!std::ranges::any_of(grounds, [&](const Listed& ground) { return ground.id == layer.ground; }))
				add(layer, layer.text + ", not over a ground");
		}
		list->SetValue(float(std::min(selected, list->GetItemCount() - 1)));

		panel_->FindChild("Status")->SetText(preview_.Describe(doc).c_str());
		panel_->FindChild("AddMap")->SetEnabled(!hasSettings);
		panel_->FindChild("Select")->SetEnabled(!listed_.empty());
	}

	void WorldTool::GoTo()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		if (!doc)
			return;
		char text[256] = {};
		panel_->FindChild("GoTo")->GetText(text, sizeof(text));
		double values[3] = {};
		int read = 0;
		const char* at = text;
		for (; read < 3; ++read)
		{
			char* end = nullptr;
			values[read] = std::strtod(at, &end);
			if (end == at)
				break;
			at = end;
		}
		if (read < 2)
		{
			panel_->FindChild("Cursor")->SetText("Type a point as x y, or x y z.");
			return;
		}
		HammerVector point{values[0], values[1], values[2]};
		double ground = 0.0;
		if (read == 2 && preview_.GroundAt(doc, point.x, point.y, ground))
			point.z = ground;
		doc->CenterViews(point);
	}

	void WorldTool::AddMapSettings()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		if (!doc)
			return;
		doc->MarkUndoPosition("New Entity");
		IHammerEntity* entity = doc->CreateEntity("gmx_map", {0.0, 0.0, 0.0});
		if (!entity)
		{
			panel_->FindChild("Status")->SetText("The game data has no gmx_map. Check gmx.fgd is in the configuration.");
			return;
		}
		entity->SetKeyValue("ground", "flat");
		entity->SetKeyValue("ground_material", "gm_construct/flatgrass");
		doc->SelectEntity(entity, false);
		UpdatePanel();
	}

	void WorldTool::SelectLayer()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		int index = int(panel_->FindChild("Layers")->GetValue());
		if (!doc || index < 0 || index >= int(listed_.size()))
			return;
		if (IHammerEntity* entity = doc->FindEntityByID(listed_[index]))
		{
			doc->SelectEntity(entity, false);
			HammerVector origin;
			entity->GetOrigin(origin);
			doc->CenterViews(origin);
		}
	}

	void WorldTool::OnCommand(IHammerPanel*, const char* command)
	{
		if (std::strcmp(command, "goto") == 0)
			GoTo();
		else if (std::strcmp(command, "addmap") == 0)
			AddMapSettings();
		else if (std::strcmp(command, "select") == 0)
			SelectLayer();
	}

	void WorldTool::OnValueChanged(IHammerPanel* panel)
	{
		if (std::strcmp(panel->GetName(), "Show") == 0)
			preview_.SetVisible(panel->GetValue() != 0.0f);
	}
}

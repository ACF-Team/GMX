#include "hammer/features_tool.h"

#include "hammer/features_icon.h"
#include "hammer/world_preview.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>

namespace gmx::hammer
{
	namespace
	{
		constexpr std::uint32_t FeaturesMagic = 0x46584d47; // "GMXF"
		constexpr HammerColor PathColour{240, 200, 80, 255};
		constexpr HammerColor OutlineColour{240, 140, 90, 255};
		constexpr HammerColor SelectedColour{255, 255, 255, 255};
		constexpr HammerColor DrawingColour{90, 220, 255, 255};
		/// Features further than this from a 3D view's camera aren't drawn
		constexpr double DrawDistance = 32768.0;
		/// Over the ground in 3D views
		constexpr double Lift = 8.0;

		constexpr unsigned KeyBackspace = 0x08;
		constexpr unsigned KeyEnter = 0x0D;
		constexpr unsigned KeyEscape = 0x1B;
		constexpr unsigned KeyDelete = 0x2E;

		constexpr const char* PanelLayout = R"(
"Layout"
{
	"Status"		{ "ControlName" "Label"			"xpos" "8"		"ypos" "4"		"wide" "268"	"tall" "18"	"labelText" "" }
	"StyleLabel"	{ "ControlName" "Label"			"xpos" "8"		"ypos" "30"		"wide" "70"		"tall" "18"	"labelText" "Style:" }
	"Style"			{ "ControlName" "ComboBox"		"xpos" "80"		"ypos" "28"		"wide" "196"	"tall" "20" }
	"SizeLabel"		{ "ControlName" "Label"			"xpos" "8"		"ypos" "56"		"wide" "70"		"tall" "18"	"labelText" "Width:" }
	"Size"			{ "ControlName" "TextEntry"		"xpos" "80"		"ypos" "54"		"wide" "100"	"tall" "20" }
	"Bridge"		{ "ControlName" "CheckButton"	"xpos" "188"	"ypos" "54"		"wide" "88"		"tall" "20"	"labelText" "Bridge" }
	"CreateFile"	{ "ControlName" "Button"		"xpos" "8"		"ypos" "84"		"wide" "132"	"tall" "22"	"labelText" "Create File"	"command" "createfile" }
	"Delete"		{ "ControlName" "Button"		"xpos" "144"	"ypos" "84"		"wide" "132"	"tall" "22"	"labelText" "Delete Feature"	"command" "delete" }
	"Help"			{ "ControlName" "Label"			"xpos" "8"		"ypos" "114"	"wide" "268"	"tall" "36"	"labelText" "" }
}
)";

		bool IsLayerClass(std::string_view name)
		{
			return name == "gmx_layer" || name.starts_with("gmx_layer_");
		}

		std::string GeneratorOf(IHammerEntity* entity)
		{
			std::string_view name = entity->GetClassName();
			return name.size() > 10 ? std::string(name.substr(10)) : entity->GetKeyValue("generator", "");
		}

		std::vector<std::string> Split(std::string_view text, char separator)
		{
			std::vector<std::string> out;
			std::size_t start = 0;
			while (start <= text.size())
			{
				auto end = text.find(separator, start);
				if (end == std::string_view::npos)
					end = text.size();
				std::string part(text.substr(start, end - start));
				std::erase(part, ' ');
				if (!part.empty())
					out.push_back(part);
				start = end + 1;
			}
			return out;
		}

		template <class T>
		void Put(std::vector<std::uint8_t>& bytes, const T& value)
		{
			auto at = bytes.size();
			bytes.resize(at + sizeof(T));
			std::memcpy(bytes.data() + at, &value, sizeof(T));
		}

		/// As ParseFeatures reads them (gmx/world/features.h)
		std::vector<std::uint8_t> Encode(const std::vector<world::Feature>& features)
		{
			std::vector<std::uint8_t> bytes;
			Put(bytes, FeaturesMagic);
			Put(bytes, std::uint32_t{1});
			Put(bytes, std::uint32_t(features.size()));
			for (const auto& feature : features)
			{
				Put(bytes, feature.style);
				Put(bytes, feature.flags);
				Put(bytes, feature.size);
				Put(bytes, std::uint32_t(feature.points.size()));
				for (const auto& point : feature.points)
				{
					Put(bytes, point.x);
					Put(bytes, point.y);
				}
			}
			return bytes;
		}

		void FindBounds(world::Feature& feature)
		{
			if (feature.points.empty())
				return;
			feature.min = feature.max = feature.points.front();
			for (const auto& point : feature.points)
			{
				feature.min = {std::min(feature.min.x, point.x), std::min(feature.min.y, point.y), 0.0};
				feature.max = {std::max(feature.max.x, point.x), std::max(feature.max.y, point.y), 0.0};
			}
		}

		bool Same(const world::Feature& a, const world::Feature& b)
		{
			if (a.style != b.style || a.flags != b.flags || a.size != b.size || a.points.size() != b.points.size())
				return false;
			for (std::size_t i = 0; i < a.points.size(); ++i)
			{
				if (a.points[i].x != b.points[i].x || a.points[i].y != b.points[i].y)
					return false;
			}
			return true;
		}

		/// From p to the segment a b, in x and y
		double DistanceToSegment(const math::Vector3d& p, const math::Vector3d& a, const math::Vector3d& b)
		{
			double dx = b.x - a.x, dy = b.y - a.y;
			double length = dx * dx + dy * dy;
			double t = length > 0.0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / length, 0.0, 1.0) : 0.0;
			return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
		}

		std::optional<std::vector<std::uint8_t>> ReadFile(const std::filesystem::path& path)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file)
				return std::nullopt;
			return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		}

		bool WriteFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes)
		{
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			return bool(file);
		}
	}

	void FeaturesTool::Register(IHammerHost* host)
	{
		host_ = host;

		HammerToolInfo info{};
		info.pszName = "Features";
		info.pszTooltip = "Draw the roads and buildings of a GMX layer";
		info.pIconRGBA = FeaturesIconRGBA;
		info.nIconWidth = FeaturesIconWidth;
		info.nIconHeight = FeaturesIconHeight;
		info.pszKeybind = "GMX_Features";
		host->RegisterTool(this, info);

		panel_ = host->CreatePanel("Frame", nullptr, "GmxFeatures");
		panel_->SetText("Features");
		panel_->SetSize(284, 186);
		panel_->LoadControlSettings(PanelLayout);
		panel_->SetListener(this);
		panel_->FindChild("Size")->SetText("256");
	}

	bool FeaturesTool::IsPaths(IHammerEntity* entity) const
	{
		return GeneratorOf(entity) == "paths";
	}

	IHammerEntity* FeaturesTool::LayerEntity(IHammerDocument* doc) const
	{
		if (!doc)
			return nullptr;
		IHammerEntity* only = nullptr;
		int found = 0;
		int count = doc->GetEntityCount();
		for (int i = 0; i < count; ++i)
		{
			IHammerEntity* entity = doc->GetEntity(i);
			if (!IsLayerClass(entity->GetClassName()))
				continue;
			auto generator = GeneratorOf(entity);
			if (generator != "paths" && generator != "footprints")
				continue;
			if (entity->IsSelected())
				return entity;
			only = entity;
			++found;
		}
		return found == 1 ? only : nullptr;
	}

	std::filesystem::path FeaturesTool::FileOf(IHammerDocument* doc, const std::string& key, const char* fileName) const
	{
		std::filesystem::path path(key);
		if (path.is_absolute())
			return path;
		const char* vmf = fileName ? fileName : doc->GetFileName();
		if (!vmf || !*vmf)
			return {};
		return std::filesystem::path(vmf).parent_path() / path;
	}

	FeaturesTool::Layer* FeaturesTool::LayerOf(IHammerDocument* doc, IHammerEntity* entity, std::string* why)
	{
		auto fail = [&](std::string text) -> Layer* {
			if (why)
				*why = std::move(text);
			return nullptr;
		};
		if (!entity)
			return fail("Select a paths or footprints layer.");
		std::string key = entity->GetKeyValue("file", "");
		if (key.empty())
			return fail("The layer has no features file.");
		auto& layers = layers_[doc];
		auto it = layers.find(entity->GetID());
		if (it != layers.end() && it->second.fileKey == key)
			return &it->second;

		auto path = FileOf(doc, key);
		auto bytes = path.empty() ? std::nullopt : ReadFile(path);
		if (!bytes)
			return fail(std::format("The features file \"{}\" couldn't be read.", key));
		auto features = world::ParseFeatures(*bytes);
		if (!features)
			return fail(std::format("The features file \"{}\" couldn't be read: {}.", key, features.error()));
		Layer& layer = layers[entity->GetID()];
		layer = Layer{key, std::make_shared<const std::vector<world::Feature>>(std::move(*features))};
		return &layer;
	}

	void FeaturesTool::OnDocumentClosed(IHammerDocument* doc)
	{
		layers_.erase(doc);
		if (doc_ == doc)
		{
			doc_ = nullptr;
			drawing_.clear();
			selected_ = dragging_ = -1;
		}
	}

	void FeaturesTool::OnDocumentSaved(IHammerDocument* doc, const char* fileName)
	{
		auto it = layers_.find(doc);
		if (it == layers_.end())
			return;
		for (auto& [id, layer] : it->second)
		{
			if (!layer.unsaved)
				continue;
			auto path = FileOf(doc, layer.fileKey, fileName);
			if (!path.empty() && WriteFile(path, Encode(*layer.features)))
				layer.unsaved = false;
			else
				host_->Msg(HAMMER_MSG_ERROR, std::format("The features file \"{}\" couldn't be saved.", path.string()).c_str());
		}
		UpdatePanel();
	}

	void FeaturesTool::OnActiveDocumentChanged(IHammerDocument*)
	{
		if (active_)
			OnActivate(nullptr);
	}

	void FeaturesTool::OnEntitiesChanged(IHammerDocument* doc)
	{
		if (active_ && doc == doc_)
			UpdatePanel();
	}

	void FeaturesTool::OnActivate(IHammerDocument*)
	{
		active_ = true;
		doc_ = host_->GetActiveDocument();
		IHammerEntity* entity = LayerEntity(doc_);
		layerId_ = entity ? entity->GetID() : 0;
		drawing_.clear();
		selected_ = dragging_ = -1;
		panel_->SetVisible(true);
		UpdatePanel();
	}

	void FeaturesTool::OnDeactivate(IHammerDocument*)
	{
		active_ = false;
		panel_->SetVisible(false);
		drawing_.clear();
		dragging_ = -1;
		cursor_.reset();
		host_->RedrawAllViews();
	}

	bool FeaturesTool::Aim(IHammerView* view, const HammerVector2D& point, HammerVector& at) const
	{
		IHammerDocument* doc = view->GetDocument();
		if (view->GetViewType() == HAMMER_VIEW_3D)
		{
			HammerVector start, end, normal;
			view->BuildRay(point, start, end);
			double fraction = 1.0;
			if (!preview_.PickRay(doc, start, end, fraction, normal))
				return false;
			at = {start.x + (end.x - start.x) * fraction, start.y + (end.y - start.y) * fraction, start.z + (end.z - start.z) * fraction};
			return true;
		}
		// features are in x and y: the top view
		int horizontal = 0, vertical = 0, depth = 0;
		view->GetAxes(horizontal, vertical, depth);
		if (depth != 2)
			return false;
		view->ClientToWorld(at, point);
		double height = 0.0;
		at.z = preview_.GroundAt(doc, at.x, at.y, height) ? height : 0.0;
		return true;
	}

	double FeaturesTool::Reach(IHammerView* view, const HammerVector& at) const
	{
		if (view->GetViewType() == HAMMER_VIEW_3D)
		{
			HammerVector eye{};
			view->GetCameraPosition(eye);
			return std::max(8.0, std::hypot(at.x - eye.x, at.y - eye.y, at.z - eye.z) * 0.02);
		}
		return 8.0 / std::max(1e-9f, view->GetZoom());
	}

	void FeaturesTool::Click(IHammerView* view, unsigned flags, const HammerVector2D& point)
	{
		IHammerDocument* doc = view->GetDocument();
		if (doc != doc_)
			OnActivate(nullptr);
		std::string why;
		Layer* layer = LayerOf(doc, doc->FindEntityByID(layerId_), &why);
		if (!layer)
		{
			panel_->FindChild("Status")->SetText(why.c_str());
			return;
		}
		HammerVector at{};
		if (!Aim(view, point, at))
			return;
		const math::Vector3d here{at.x, at.y, 0.0};
		const double reach = Reach(view, at);
		const auto& features = *layer->features;

		if (flags & HAMMER_MOUSE_CONTROL)
		{
			selected_ = -1;
			double best = reach;
			for (std::size_t f = 0; f < features.size(); ++f)
			{
				const auto& points = features[f].points;
				bool closed = !IsPaths(doc->FindEntityByID(layerId_));
				for (std::size_t k = 0; k + (closed ? 0 : 1) < points.size(); ++k)
				{
					double distance = DistanceToSegment(here, points[k], points[(k + 1) % points.size()]);
					if (distance < best)
					{
						best = distance;
						selected_ = int(f);
					}
				}
			}
			if (selected_ >= 0)
			{
				const auto& feature = features[std::size_t(selected_)];
				style_ = feature.style;
				size_ = feature.size;
				bridge_ = (feature.flags & world::Feature::Bridge) != 0;
			}
			UpdatePanel();
			host_->RedrawAllViews();
			return;
		}

		// a point of the selected feature: dragged
		if (selected_ >= 0 && selected_ < int(features.size()) && drawing_.empty())
		{
			const auto& points = features[std::size_t(selected_)].points;
			for (std::size_t k = 0; k < points.size(); ++k)
			{
				if (std::hypot(points[k].x - here.x, points[k].y - here.y) < reach)
				{
					doc->MarkUndoPosition("Move Feature Point");
					doc->KeepUndoState(this);
					dragging_ = int(k);
					return;
				}
			}
		}

		selected_ = -1;
		drawing_.push_back(here);
		UpdatePanel();
		host_->RedrawAllViews();
	}

	void FeaturesTool::Finish(IHammerDocument* doc)
	{
		IHammerEntity* entity = doc->FindEntityByID(layerId_);
		Layer* layer = LayerOf(doc, entity);
		if (!layer)
			return;
		const bool paths = IsPaths(entity);
		if (drawing_.size() < (paths ? 2u : 3u))
		{
			panel_->FindChild("Status")->SetText(paths ? "A line needs two points or more." : "An outline needs three points or more.");
			return;
		}
		world::Feature feature;
		feature.style = std::uint8_t(style_);
		feature.flags = paths && bridge_ ? world::Feature::Bridge : 0;
		feature.size = float(size_);
		feature.points = std::move(drawing_);
		FindBounds(feature);
		drawing_.clear();
		auto features = *layer->features;
		features.push_back(std::move(feature));
		selected_ = int(features.size()) - 1;
		Change(doc, layerId_, std::move(features), "New Feature");
	}

	void FeaturesTool::Change(IHammerDocument* doc, int id, std::vector<world::Feature> features, const char* name)
	{
		if (name)
		{
			doc->MarkUndoPosition(name);
			doc->KeepUndoState(this);
		}
		auto& layer = layers_[doc][id];
		Features before = layer.features;
		layer.features = std::make_shared<const std::vector<world::Feature>>(std::move(features));
		layer.unsaved = true;
		doc->SetModified();
		Show(doc, id, before.get());
		UpdatePanel();
	}

	void FeaturesTool::Show(IHammerDocument* doc, int id, const std::vector<world::Feature>* before)
	{
		auto& layer = layers_[doc][id];
		const auto& after = *layer.features;
		double minX = 0.0, minY = 0.0, maxX = -1.0, maxY = -1.0;
		auto add = [&](const world::Feature& feature) {
			double margin = feature.size;
			if (minX > maxX)
			{
				minX = feature.min.x - margin;
				minY = feature.min.y - margin;
				maxX = feature.max.x + margin;
				maxY = feature.max.y + margin;
				return;
			}
			minX = std::min(minX, feature.min.x - margin);
			minY = std::min(minY, feature.min.y - margin);
			maxX = std::max(maxX, feature.max.x + margin);
			maxY = std::max(maxY, feature.max.y + margin);
		};
		const std::size_t count = std::max(after.size(), before ? before->size() : 0);
		for (std::size_t i = 0; i < count; ++i)
		{
			const world::Feature* a = before && i < before->size() ? &(*before)[i] : nullptr;
			const world::Feature* b = i < after.size() ? &after[i] : nullptr;
			if (a && b && Same(*a, *b))
				continue;
			if (a)
				add(*a);
			if (b)
				add(*b);
		}
		if (minX > maxX && before)
			return;
		preview_.SetFile(doc, FileOf(doc, layer.fileKey), Encode(after), minX, minY, maxX, maxY);
	}

	bool FeaturesTool::Key(IHammerView* view, unsigned key)
	{
		IHammerDocument* doc = view->GetDocument();
		switch (key)
		{
		case KeyEnter:
			Finish(doc);
			break;
		case KeyEscape:
			if (!drawing_.empty())
				drawing_.clear();
			else
				selected_ = -1;
			UpdatePanel();
			break;
		case KeyBackspace:
			if (drawing_.empty())
				return false;
			drawing_.pop_back();
			break;
		case KeyDelete:
			DeleteSelected();
			break;
		default:
			return false;
		}
		host_->RedrawAllViews();
		return true;
	}

	void FeaturesTool::DeleteSelected()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		Layer* layer = doc ? LayerOf(doc, doc->FindEntityByID(layerId_)) : nullptr;
		if (!layer || selected_ < 0 || selected_ >= int(layer->features->size()))
			return;
		auto features = *layer->features;
		features.erase(features.begin() + selected_);
		selected_ = -1;
		Change(doc, layerId_, std::move(features), "Delete Feature");
	}

	bool FeaturesTool::OnLMouseDown3D(IHammerView* view, unsigned flags, const HammerVector2D& point)
	{
		Click(view, flags, point);
		return true;
	}

	bool FeaturesTool::OnLMouseUp3D(IHammerView*, unsigned, const HammerVector2D&)
	{
		dragging_ = -1;
		return true;
	}

	bool FeaturesTool::OnMouseMove3D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		HammerVector at{};
		if (Aim(view, point, at))
			cursor_ = at;
		if (dragging_ >= 0 && cursor_)
		{
			IHammerDocument* doc = view->GetDocument();
			if (Layer* layer = LayerOf(doc, doc->FindEntityByID(layerId_)); layer && selected_ < int(layer->features->size()))
			{
				auto features = *layer->features;
				auto& feature = features[std::size_t(selected_)];
				feature.points[std::size_t(dragging_)] = {cursor_->x, cursor_->y, 0.0};
				FindBounds(feature);
				Change(doc, layerId_, std::move(features), nullptr);
			}
		}
		view->Redraw();
		return false;
	}

	bool FeaturesTool::OnKeyDown3D(IHammerView* view, unsigned key, unsigned, unsigned)
	{
		return Key(view, key);
	}

	bool FeaturesTool::OnLMouseDown2D(IHammerView* view, unsigned flags, const HammerVector2D& point)
	{
		Click(view, flags, point);
		return true;
	}

	bool FeaturesTool::OnLMouseUp2D(IHammerView*, unsigned, const HammerVector2D&)
	{
		dragging_ = -1;
		return true;
	}

	bool FeaturesTool::OnMouseMove2D(IHammerView* view, unsigned flags, const HammerVector2D& point)
	{
		OnMouseMove3D(view, flags, point);
		host_->RedrawAllViews();
		// Hammer's own handling of the 2D views' mouse (the cursor position in the status bar) goes on
		return false;
	}

	bool FeaturesTool::OnKeyDown2D(IHammerView* view, unsigned key, unsigned, unsigned)
	{
		return Key(view, key);
	}

	void FeaturesTool::Draw(IHammerRender* render, bool view3D)
	{
		IHammerView* view = render->GetHammerView();
		IHammerDocument* doc = view->GetDocument();
		if (doc != doc_)
			return;
		IHammerEntity* entity = doc->FindEntityByID(layerId_);
		Layer* layer = LayerOf(doc, entity);
		const bool paths = entity && IsPaths(entity);
		HammerVector eye{};
		view->GetCameraPosition(eye);

		auto onGround = [&](double x, double y) {
			double height = 0.0;
			HammerVector p{x, y, 0.0};
			if (preview_.GroundAt(doc, x, y, height))
				p.z = height;
			p.z += Lift;
			return p;
		};
		// along the ground in 3D views, a straight line in 2D ones
		auto segment = [&](const math::Vector3d& a, const math::Vector3d& b) {
			if (!view3D)
			{
				render->DrawHammerLine(onGround(a.x, a.y), onGround(b.x, b.y));
				return;
			}
			double length = std::hypot(b.x - a.x, b.y - a.y);
			int steps = std::clamp(int(length / 256.0), 1, 64);
			HammerVector from = onGround(a.x, a.y);
			for (int s = 1; s <= steps; ++s)
			{
				double t = double(s) / steps;
				HammerVector to = onGround(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
				render->DrawHammerLine(from, to);
				from = to;
			}
		};

		render->SetHammerRenderMode(view3D ? HAMMER_RENDER_FLAT_NOZ : HAMMER_RENDER_WIREFRAME);
		render->SetHammerHandleStyle(6, HAMMER_HANDLE_SQUARE);
		if (layer)
		{
			const auto& features = *layer->features;
			for (std::size_t f = 0; f < features.size(); ++f)
			{
				const auto& feature = features[f];
				if (feature.points.empty())
					continue;
				if (view3D && std::hypot(std::clamp(eye.x, feature.min.x, feature.max.x) - eye.x,
								  std::clamp(eye.y, feature.min.y, feature.max.y) - eye.y) > DrawDistance)
					continue;
				const bool selected = int(f) == selected_;
				render->SetHammerDrawColor(selected ? SelectedColour : paths ? PathColour : OutlineColour);
				for (std::size_t k = 0; k + 1 < feature.points.size(); ++k)
					segment(feature.points[k], feature.points[k + 1]);
				if (!paths && feature.points.size() > 2)
					segment(feature.points.back(), feature.points.front());
				if (selected)
				{
					render->SetHammerHandleColor(SelectedColour);
					for (const auto& point : feature.points)
						render->DrawHammerHandle(onGround(point.x, point.y));
				}
			}
		}

		if (!drawing_.empty())
		{
			render->SetHammerDrawColor(DrawingColour);
			render->SetHammerHandleColor(DrawingColour);
			for (std::size_t k = 0; k + 1 < drawing_.size(); ++k)
				segment(drawing_[k], drawing_[k + 1]);
			for (const auto& point : drawing_)
				render->DrawHammerHandle(onGround(point.x, point.y));
			if (cursor_)
				segment(drawing_.back(), {cursor_->x, cursor_->y, 0.0});
		}
	}

	void FeaturesTool::RenderTool3D(IHammerRender* render)
	{
		Draw(render, true);
	}

	void FeaturesTool::RenderTool2D(IHammerRender* render)
	{
		Draw(render, false);
	}

	void* FeaturesTool::SaveUndoState(IHammerDocument* doc)
	{
		auto* snapshot = new std::map<int, Features>();
		for (const auto& [id, layer] : layers_[doc])
			(*snapshot)[id] = layer.features;
		return snapshot;
	}

	void FeaturesTool::RestoreUndoState(IHammerDocument* doc, void* state)
	{
		auto& layers = layers_[doc];
		for (const auto& [id, features] : *static_cast<std::map<int, Features>*>(state))
		{
			auto it = layers.find(id);
			if (it == layers.end() || it->second.features == features)
				continue;
			Features before = it->second.features;
			it->second.features = features;
			it->second.unsaved = true;
			Show(doc, id, before.get());
		}
		drawing_.clear();
		selected_ = dragging_ = -1;
		UpdatePanel();
		doc->Redraw();
	}

	void FeaturesTool::FreeUndoState(void* state)
	{
		delete static_cast<std::map<int, Features>*>(state);
	}

	void FeaturesTool::CreateFile()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		IHammerEntity* entity = doc ? doc->FindEntityByID(layerId_) : nullptr;
		IHammerPanel* status = panel_->FindChild("Status");
		if (!entity)
		{
			status->SetText("Select a paths or footprints layer.");
			return;
		}
		const char* vmf = doc->GetFileName();
		if (!vmf || !*vmf)
		{
			status->SetText("Save the map before creating a features file.");
			return;
		}
		std::string layerName = entity->GetKeyValue("name", "");
		std::string name = std::format("{}_{}.gmxf", std::filesystem::path(vmf).stem().string(),
			layerName.empty() ? std::format("layer{}", entity->GetID()) : layerName);
		if (!WriteFile(FileOf(doc, name), Encode({})))
		{
			status->SetText(std::format("The features file \"{}\" couldn't be written.", name).c_str());
			return;
		}
		doc->MarkUndoPosition("Create Features File");
		entity->SetKeyValue("file", name.c_str());
		UpdatePanel();
	}

	void FeaturesTool::ApplyPanel()
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		Layer* layer = doc ? LayerOf(doc, doc->FindEntityByID(layerId_)) : nullptr;
		if (!layer || selected_ < 0 || selected_ >= int(layer->features->size()))
			return;
		auto features = *layer->features;
		auto& feature = features[std::size_t(selected_)];
		world::Feature changed = feature;
		changed.style = std::uint8_t(style_);
		changed.size = float(size_);
		changed.flags = bridge_ ? std::uint8_t(feature.flags | world::Feature::Bridge) : std::uint8_t(feature.flags & ~world::Feature::Bridge);
		if (Same(changed, feature))
			return;
		feature = changed;
		Change(doc, layerId_, std::move(features), "Edit Feature");
	}

	void FeaturesTool::UpdatePanel()
	{
		if (!panel_ || !active_)
			return;
		IHammerDocument* doc = host_->GetActiveDocument();
		IHammerEntity* entity = doc ? doc->FindEntityByID(layerId_) : nullptr;
		std::string why;
		Layer* layer = doc ? LayerOf(doc, entity, &why) : nullptr;
		const bool paths = entity && IsPaths(entity);

		std::string status = why;
		if (layer)
		{
			std::string name = entity->GetKeyValue("name", "");
			status = std::format("{} ({}): {} {}{}", name.empty() ? "unnamed" : name, GeneratorOf(entity), layer->features->size(),
				paths ? "lines" : "outlines", layer->unsaved ? ", unsaved" : "");
		}
		panel_->FindChild("Status")->SetText(status.c_str());

		IHammerPanel* style = panel_->FindChild("Style");
		style->RemoveAllItems();
		if (entity)
		{
			auto styles = Split(entity->GetKeyValue(paths ? "materials" : "walls", ""), ';');
			for (std::size_t i = 0; i < styles.size(); ++i)
			{
				std::string first = styles[i].substr(0, styles[i].find(','));
				style->AddItem(std::format("{}: {}", i + 1, first).c_str());
			}
		}
		if (style->GetItemCount() == 0)
			style->AddItem("1");
		style_ = std::clamp(style_, 0, style->GetItemCount() - 1);
		style->SetValue(float(style_));

		panel_->FindChild("SizeLabel")->SetText(paths ? "Width:" : "Height:");
		panel_->FindChild("Size")->SetText(std::format("{:g}", size_).c_str());
		IHammerPanel* bridge = panel_->FindChild("Bridge");
		bridge->SetEnabled(paths);
		bridge->SetValue(paths && bridge_ ? 1.0f : 0.0f);
		panel_->FindChild("CreateFile")->SetEnabled(entity && !*entity->GetKeyValue("file", ""));
		panel_->FindChild("Delete")->SetEnabled(layer && selected_ >= 0);
		panel_->FindChild("Help")->SetText(paths ? "Click adds points, Enter ends the line.\nCtrl+Click selects, Delete removes."
												 : "Click adds corners, Enter ends the outline.\nCtrl+Click selects, Delete removes.");
	}

	void FeaturesTool::OnCommand(IHammerPanel*, const char* command)
	{
		if (std::strcmp(command, "createfile") == 0)
			CreateFile();
		else if (std::strcmp(command, "delete") == 0)
			DeleteSelected();
	}

	void FeaturesTool::OnValueChanged(IHammerPanel* panel)
	{
		const char* name = panel->GetName();
		if (std::strcmp(name, "Style") == 0)
			style_ = std::max(0, int(panel->GetValue()));
		else if (std::strcmp(name, "Bridge") == 0)
			bridge_ = panel->GetValue() != 0.0f;
		else if (std::strcmp(name, "Size") == 0)
		{
			char text[64] = {};
			panel->GetText(text, sizeof(text));
			char* end = nullptr;
			double value = std::strtod(text, &end);
			if (end == text || !(value > 0.0))
				return;
			size_ = value;
		}
		else
			return;
		ApplyPanel();
	}
}

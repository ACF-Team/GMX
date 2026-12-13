#include "hammer/measure_tool.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gmx::hammer
{
	namespace
	{
		constexpr double MetresPerUnit = 0.0254;

		constexpr HammerColor KeptColour{110, 190, 255, 255};
		constexpr HammerColor CurrentColour{255, 205, 60, 255};

		constexpr unsigned KeyEnter = 0x0D;
		constexpr unsigned KeyEscape = 0x1B;

		constexpr const char* PanelLayout = R"(
"Layout"
{
	"Distance"	{ "ControlName" "Label"	"xpos" "8"	"ypos" "4"	"wide" "264"	"tall" "18"	"labelText" "Drag in a view to measure" }
	"Axes"		{ "ControlName" "Label"	"xpos" "8"	"ypos" "24"	"wide" "264"	"tall" "18"	"labelText" "" }
	"Keep"		{ "ControlName" "Button"	"xpos" "8"	"ypos" "48"	"wide" "120"	"tall" "22"	"labelText" "Keep in map"	"command" "keep" }
	"Kept"		{ "ControlName" "ListPanel"	"xpos" "8"	"ypos" "78"	"wide" "264"	"tall" "120" }
	"Remove"	{ "ControlName" "Button"	"xpos" "8"	"ypos" "204"	"wide" "90"	"tall" "22"	"labelText" "Remove"	"command" "remove" }
	"RemoveAll"	{ "ControlName" "Button"	"xpos" "104"	"ypos" "204"	"wide" "90"	"tall" "22"	"labelText" "Remove all"	"command" "removeall" }
}
)";

		HammerVector Subtract(const HammerVector& a, const HammerVector& b)
		{
			return {a.x - b.x, a.y - b.y, a.z - b.z};
		}

		double Length(const HammerVector& v)
		{
			return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
		}

		double& Axis(HammerVector& v, int axis)
		{
			return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
		}

		void FormatLength(char* buffer, size_t size, double units)
		{
			std::snprintf(buffer, size, "%.1f units (%.2f m)", units, units * MetresPerUnit);
		}

		// "x y z", each the shortest text that reads back as the same double
		void FormatVector(char* buffer, size_t size, const HammerVector& v)
		{
			char* out = buffer;
			char* const end = buffer + size - 1;
			for (double component : {v.x, v.y, v.z})
			{
				if (out != buffer && out < end)
					*out++ = ' ';
				out = std::to_chars(out, end, component).ptr;
			}
			*out = '\0';
		}

		bool ParseVector(const char* text, HammerVector& v)
		{
			double* components[3] = {&v.x, &v.y, &v.z};
			for (double* component : components)
			{
				char* end = nullptr;
				*component = std::strtod(text, &end);
				if (end == text)
					return false;
				text = end;
			}
			return true;
		}

		// an octahedron around a point, size units from the middle to each corner
		void DrawMarker(IHammerRender* render, const HammerVector& at, float size, HammerColor colour)
		{
			HammerMeshVertex vertices[6] = {};
			const HammerVector offsets[6] = {{size, 0, 0}, {-size, 0, 0}, {0, size, 0}, {0, -size, 0}, {0, 0, size}, {0, 0, -size}};
			for (int i = 0; i < 6; ++i)
			{
				vertices[i].position = {at.x + offsets[i].x, at.y + offsets[i].y, at.z + offsets[i].z};
				vertices[i].normal = {offsets[i].x / size, offsets[i].y / size, offsets[i].z / size};
				vertices[i].color = colour;
			}
			const std::uint32_t indices[24] = {4, 0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 5, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3};

			HammerMesh mesh{};
			mesh.pVertices = vertices;
			mesh.nVertices = 6;
			mesh.pIndices = indices;
			mesh.nIndices = 24;
			mesh.primitive = HAMMER_PRIMITIVE_TRIANGLES;
			render->DrawHammerMesh(mesh);
		}

		// 40x32, the size of the tool palette's buttons
		std::vector<std::uint8_t> RulerIcon(int& width, int& height)
		{
			width = 40;
			height = 32;
			std::vector<std::uint8_t> rgba(std::size_t(width) * height * 4, 0);
			auto put = [&](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
				std::uint8_t* p = &rgba[(std::size_t(y) * width + x) * 4];
				p[0] = r;
				p[1] = g;
				p[2] = b;
				p[3] = 255;
			};
			for (int y = 11; y <= 21; ++y)
			{
				for (int x = 3; x <= 36; ++x)
				{
					const bool edge = y == 11 || y == 21 || x == 3 || x == 36;
					if (edge)
						put(x, y, 70, 55, 20);
					else
						put(x, y, 235, 200, 95);
				}
			}
			for (int x = 6; x <= 33; x += 3)
			{
				const int tick = (x - 6) % 9 == 0 ? 6 : 3;
				for (int y = 12; y < 12 + tick; ++y)
					put(x, y, 70, 55, 20);
			}
			return rgba;
		}
	}

	void MeasureTool::Register(IHammerHost* host)
	{
		host_ = host;

		int width = 0;
		int height = 0;
		const auto icon = RulerIcon(width, height);
		HammerToolInfo info{};
		info.pszName = "Measure";
		info.pszTooltip = "Measure distances (GMX)";
		info.pIconRGBA = icon.data();
		info.nIconWidth = width;
		info.nIconHeight = height;
		info.pszKeybind = "GMX_Measure";
		host->RegisterTool(this, info);
		host->RegisterVMFHandler(this);

		panel_ = host->CreatePanel("Frame", nullptr, "GmxMeasure");
		panel_->SetText("Measure");
		panel_->SetSize(280, 270);
		panel_->LoadControlSettings(PanelLayout);
		panel_->SetListener(this);
	}

	void MeasureTool::OnDocumentClosed(IHammerDocument* doc)
	{
		kept_.erase(doc);
		if (currentDoc_ == doc)
		{
			currentDoc_ = nullptr;
			hasCurrent_ = false;
			dragging_ = false;
		}
	}

	void MeasureTool::OnActiveDocumentChanged(IHammerDocument*)
	{
		UpdatePanel();
	}

	void MeasureTool::OnActivate(IHammerDocument*)
	{
		panel_->SetVisible(true);
		UpdatePanel();
	}

	void MeasureTool::OnDeactivate(IHammerDocument*)
	{
		panel_->SetVisible(false);
		dragging_ = false;
	}

	bool MeasureTool::PointAt(IHammerView* view, const HammerVector2D& point, HammerVector& world) const
	{
		if (view->GetViewType() == HAMMER_VIEW_3D)
		{
			HammerVector normal;
			return view->PickSurface(point, world, normal);
		}

		// on the view's plane, at the depth the measurement started at
		view->ClientToWorld(world, point);
		view->GetDocument()->Snap(world);
		int horizontal = 0;
		int vertical = 0;
		int depth = 0;
		view->GetAxes(horizontal, vertical, depth);
		HammerVector start = current_.start;
		Axis(world, depth) = dragging_ ? Axis(start, depth) : 0.0;
		return true;
	}

	bool MeasureTool::Begin(IHammerView* view, const HammerVector2D& point)
	{
		dragging_ = false;
		HammerVector world;
		if (!PointAt(view, point, world))
			return true;

		currentDoc_ = view->GetDocument();
		current_ = {world, world};
		hasCurrent_ = true;
		dragging_ = true;
		UpdatePanel();
		host_->RedrawAllViews();
		return true;
	}

	bool MeasureTool::Drag(IHammerView* view, const HammerVector2D& point)
	{
		if (!dragging_ || view->GetDocument() != currentDoc_)
			return false;

		HammerVector world;
		if (PointAt(view, point, world))
		{
			current_.end = world;
			UpdatePanel();
			host_->RedrawAllViews();
		}
		return true;
	}

	bool MeasureTool::Key(IHammerView* view, unsigned key)
	{
		if (key == KeyEnter)
		{
			Keep(view->GetDocument());
			return true;
		}
		if (key == KeyEscape && hasCurrent_)
		{
			hasCurrent_ = false;
			dragging_ = false;
			UpdatePanel();
			host_->RedrawAllViews();
			return true;
		}
		return false;
	}

	bool MeasureTool::OnLMouseDown3D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		return Begin(view, point);
	}

	bool MeasureTool::OnLMouseUp3D(IHammerView*, unsigned, const HammerVector2D&)
	{
		dragging_ = false;
		return true;
	}

	bool MeasureTool::OnMouseMove3D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		return Drag(view, point);
	}

	bool MeasureTool::OnKeyDown3D(IHammerView* view, unsigned key, unsigned, unsigned)
	{
		return Key(view, key);
	}

	bool MeasureTool::OnLMouseDown2D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		return Begin(view, point);
	}

	bool MeasureTool::OnLMouseUp2D(IHammerView*, unsigned, const HammerVector2D&)
	{
		dragging_ = false;
		return true;
	}

	bool MeasureTool::OnMouseMove2D(IHammerView* view, unsigned, const HammerVector2D& point)
	{
		Drag(view, point);
		// Hammer's own handling of the 2D views' mouse (the cursor position in the status bar) goes on
		return false;
	}

	bool MeasureTool::OnKeyDown2D(IHammerView* view, unsigned key, unsigned, unsigned)
	{
		return Key(view, key);
	}

	void MeasureTool::Draw(IHammerRender* render, bool view3D)
	{
		IHammerView* view = render->GetHammerView();
		IHammerDocument* doc = view->GetDocument();
		HammerVector eye{};
		view->GetCameraPosition(eye);

		render->SetHammerRenderMode(HAMMER_RENDER_FLAT_NOZ);
		render->SetHammerHandleStyle(6, HAMMER_HANDLE_CIRCLE);

		auto draw = [&](const Measurement& m, HammerColor colour) {
			render->SetHammerDrawColor(colour);
			render->SetHammerHandleColor(colour);
			render->DrawHammerLine(m.start, m.end);
			if (view3D)
			{
				for (const HammerVector& at : {m.start, m.end})
					DrawMarker(render, at, std::max(1.0f, float(Length(Subtract(at, eye))) * 0.006f), colour);
			}
			else
			{
				render->DrawHammerHandle(m.start);
				render->DrawHammerHandle(m.end);
			}

			char text[64];
			FormatLength(text, sizeof(text), Length(Subtract(m.end, m.start)));
			const HammerVector middle{(m.start.x + m.end.x) * 0.5, (m.start.y + m.end.y) * 0.5, (m.start.z + m.end.z) * 0.5};
			render->DrawHammerText(middle, 8, -16, text);
		};

		if (auto it = kept_.find(doc); it != kept_.end())
		{
			for (const Measurement& m : it->second)
				draw(m, KeptColour);
		}
		if (hasCurrent_ && currentDoc_ == doc)
			draw(current_, CurrentColour);
	}

	void MeasureTool::RenderTool3D(IHammerRender* render)
	{
		Draw(render, true);
	}

	void MeasureTool::RenderTool2D(IHammerRender* render)
	{
		Draw(render, false);
	}

	void MeasureTool::Keep(IHammerDocument* doc)
	{
		if (!doc || !hasCurrent_ || currentDoc_ != doc)
			return;

		doc->MarkUndoPosition("Keep Measurement");
		doc->KeepUndoState(this);
		kept_[doc].push_back(current_);
		hasCurrent_ = false;
		doc->SetModified();
		UpdatePanel();
		host_->RedrawAllViews();
	}

	void MeasureTool::Remove(IHammerDocument* doc, int index)
	{
		auto it = kept_.find(doc);
		if (!doc || it == kept_.end() || it->second.empty())
			return;

		doc->MarkUndoPosition(index < 0 ? "Remove Measurements" : "Remove Measurement");
		doc->KeepUndoState(this);
		if (index < 0)
			it->second.clear();
		else if (index < int(it->second.size()))
			it->second.erase(it->second.begin() + index);
		doc->SetModified();
		UpdatePanel();
		host_->RedrawAllViews();
	}

	void MeasureTool::UpdatePanel()
	{
		if (!panel_)
			return;

		char text[128];
		IHammerPanel* distance = panel_->FindChild("Distance");
		IHammerPanel* axes = panel_->FindChild("Axes");
		IHammerDocument* doc = host_->GetActiveDocument();
		if (hasCurrent_ && currentDoc_ == doc)
		{
			const HammerVector delta = Subtract(current_.end, current_.start);
			FormatLength(text, sizeof(text), Length(delta));
			distance->SetText(text);
			std::snprintf(text, sizeof(text), "x %.1f   y %.1f   z %.1f", delta.x, delta.y, delta.z);
			axes->SetText(text);
		}
		else
		{
			distance->SetText("Drag in a view to measure");
			axes->SetText("");
		}
		panel_->FindChild("Keep")->SetEnabled(hasCurrent_ && currentDoc_ == doc);

		IHammerPanel* list = panel_->FindChild("Kept");
		const int selected = int(list->GetValue());
		list->RemoveAllItems();
		if (auto it = kept_.find(doc); it != kept_.end())
		{
			for (const Measurement& m : it->second)
			{
				FormatLength(text, sizeof(text), Length(Subtract(m.end, m.start)));
				list->AddItem(text);
			}
		}
		list->SetValue(float(std::min(selected, list->GetItemCount() - 1)));
	}

	void MeasureTool::OnCommand(IHammerPanel*, const char* command)
	{
		IHammerDocument* doc = host_->GetActiveDocument();
		if (std::strcmp(command, "keep") == 0)
			Keep(doc);
		else if (std::strcmp(command, "remove") == 0)
		{
			const int selected = int(panel_->FindChild("Kept")->GetValue());
			if (selected >= 0)
				Remove(doc, selected);
		}
		else if (std::strcmp(command, "removeall") == 0)
			Remove(doc, -1);
	}

	void MeasureTool::OnClose(IHammerPanel*)
	{
		// the frame comes back with the tool
	}

	const char* MeasureTool::GetChunkName()
	{
		return "gmx_measurements";
	}

	void MeasureTool::OnLoad(IHammerDocument* doc, IHammerChunkReader* chunk)
	{
		std::vector<Measurement>& kept = kept_[doc];
		kept.clear();
		for (int i = 0; i < chunk->GetChildCount(); ++i)
		{
			IHammerChunkReader* child = chunk->GetChild(i);
			Measurement m{};
			if (std::strcmp(child->GetName(), "measurement") == 0 && ParseVector(child->GetString("start"), m.start) &&
				ParseVector(child->GetString("end"), m.end))
				kept.push_back(m);
		}
	}

	void MeasureTool::OnSave(IHammerDocument* doc, IHammerChunkWriter* writer)
	{
		char text[128];
		for (const Measurement& m : kept_[doc])
		{
			writer->BeginChunk("measurement");
			FormatVector(text, sizeof(text), m.start);
			writer->KeyValue("start", text);
			FormatVector(text, sizeof(text), m.end);
			writer->KeyValue("end", text);
			writer->EndChunk();
		}
	}

	bool MeasureTool::HasData(IHammerDocument* doc)
	{
		auto it = kept_.find(doc);
		return it != kept_.end() && !it->second.empty();
	}

	void* MeasureTool::SaveUndoState(IHammerDocument* doc)
	{
		return new std::vector<Measurement>(kept_[doc]);
	}

	void MeasureTool::RestoreUndoState(IHammerDocument* doc, void* state)
	{
		kept_[doc] = *static_cast<std::vector<Measurement>*>(state);
		UpdatePanel();
		doc->Redraw();
	}

	void MeasureTool::FreeUndoState(void* state)
	{
		delete static_cast<std::vector<Measurement>*>(state);
	}
}

#pragma once

#include "hammer/ihammerextension.h"

#include "gmx/world/features.h"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// A Hammer tool that draws a paths or footprints layer's features: the lines roads and runways follow and the outlines
// buildings stand on, in the layer's GMXF features file. The file is written when the map is saved

namespace gmx::hammer
{
	class WorldPreview;

	class FeaturesTool final : public IHammerTool, public IHammerUndoable, public IHammerPanelListener
	{
	public:
		explicit FeaturesTool(WorldPreview& preview) : preview_(preview) {}

		void Register(IHammerHost* host);
		void OnDocumentClosed(IHammerDocument* doc);
		void OnDocumentSaved(IHammerDocument* doc, const char* fileName);
		void OnActiveDocumentChanged(IHammerDocument* doc);
		void OnEntitiesChanged(IHammerDocument* doc);

		// IHammerTool
		void OnActivate(IHammerDocument* doc) override;
		void OnDeactivate(IHammerDocument* doc) override;
		bool OnLMouseDown3D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnLMouseUp3D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnMouseMove3D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnKeyDown3D(IHammerView* view, unsigned key, unsigned repeats, unsigned flags) override;
		bool OnLMouseDown2D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnLMouseUp2D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnMouseMove2D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnKeyDown2D(IHammerView* view, unsigned key, unsigned repeats, unsigned flags) override;
		void RenderTool3D(IHammerRender* render) override;
		void RenderTool2D(IHammerRender* render) override;

		// IHammerUndoable
		void* SaveUndoState(IHammerDocument* doc) override;
		void RestoreUndoState(IHammerDocument* doc, void* state) override;
		void FreeUndoState(void* state) override;

		// IHammerPanelListener
		void OnCommand(IHammerPanel* panel, const char* command) override;
		void OnValueChanged(IHammerPanel* panel) override;

	private:
		using Features = std::shared_ptr<const std::vector<world::Feature>>;

		struct Layer
		{
			/// The layer's "file" as it was read
			std::string fileKey;
			Features features;
			bool unsaved = false;
		};

		/// A map's layers, by their entities' IDs
		using Layers = std::map<int, Layer>;

		/// The selected paths or footprints layer, else the map's only one
		IHammerEntity* LayerEntity(IHammerDocument* doc) const;
		/// Read from its file the first time. Nullptr and why when it can't be
		Layer* LayerOf(IHammerDocument* doc, IHammerEntity* entity, std::string* why = nullptr);
		std::filesystem::path FileOf(IHammerDocument* doc, const std::string& key, const char* fileName = nullptr) const;
		bool IsPaths(IHammerEntity* entity) const;

		bool Aim(IHammerView* view, const HammerVector2D& point, HammerVector& at) const;
		/// Units a click can be from what it picks
		double Reach(IHammerView* view, const HammerVector& at) const;
		void Click(IHammerView* view, unsigned flags, const HammerVector2D& point);
		bool Key(IHammerView* view, unsigned key);
		void Finish(IHammerDocument* doc);
		/// A layer's features changed: kept for undo first when name is set, then shown in the preview
		void Change(IHammerDocument* doc, int id, std::vector<world::Feature> features, const char* name);
		void Show(IHammerDocument* doc, int id, const std::vector<world::Feature>* before);
		void CreateFile();
		void DeleteSelected();
		void ApplyPanel();
		void UpdatePanel();
		void Draw(IHammerRender* render, bool view3D);

		WorldPreview& preview_;
		IHammerHost* host_ = nullptr;
		IHammerPanel* panel_ = nullptr;
		std::map<IHammerDocument*, Layers> layers_;
		bool active_ = false;

		/// The layer being worked on, in doc_
		IHammerDocument* doc_ = nullptr;
		int layerId_ = 0;
		/// The feature being drawn
		std::vector<math::Vector3d> drawing_;
		std::optional<HammerVector> cursor_;
		int selected_ = -1;
		/// The selected feature's point being dragged
		int dragging_ = -1;

		int style_ = 0;
		double size_ = 256.0;
		bool bridge_ = false;
	};
}

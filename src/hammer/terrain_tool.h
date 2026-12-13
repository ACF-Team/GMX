#pragma once

#include "hammer/ihammerextension.h"
#include "hammer/terrain_grid.h"

#include <chrono>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

// A Hammer tool that sculpts and paints a heightmap ground, gmx_map's or a gmx_ground's: raise, lower, smooth and flatten
// its heights, and paint its blend map's four textures. It works on the ground under the brush. The heightmap and blend
// map files are written when the map is saved

namespace gmx::hammer
{
	class WorldPreview;

	class TerrainTool final : public IHammerTool, public IHammerUndoable, public IHammerPanelListener
	{
	public:
		explicit TerrainTool(WorldPreview& preview) : preview_(preview) {}

		void Register(IHammerHost* host);
		void OnDocumentClosed(IHammerDocument* doc);
		void OnDocumentSaved(IHammerDocument* doc, const char* fileName);
		void OnActiveDocumentChanged(IHammerDocument* doc);
		void OnEntityChanged(IHammerEntity* entity);
		void OnFrame();

		// IHammerTool
		void OnActivate(IHammerDocument* doc) override;
		void OnDeactivate(IHammerDocument* doc) override;
		bool ContinuousMouse() override { return true; }
		bool OnLMouseDown3D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnLMouseUp3D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnMouseMove3D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnLMouseDown2D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnLMouseUp2D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnMouseMove2D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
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
		enum class Mode
		{
			Raise,
			Lower,
			Smooth,
			Flatten,
			Paint,
		};

		struct Terrain
		{
			/// Its entity's ground_file and ground_blendfile as they were read
			std::string heightKey;
			std::string blendKey;
			TerrainGrid grid;
			/// The height its heights are from: a gmx_ground's top, 0 for gmx_map's
			double offset = 0.0;
			bool heightsUnsaved = false;
			bool blendUnsaved = false;
			/// Not yet shown in the preview, in samples
			TerrainGrid::Region pending{UINT32_MAX, UINT32_MAX, 0, 0};
		};

		/// A doc's terrains, by their ground's entity
		using Terrains = std::map<int, Terrain>;

		/// A ground's terrain, read from its files the first time. Nullptr and why when it has none
		Terrain* TerrainOf(IHammerDocument* doc, IHammerEntity* ground, std::string* why = nullptr);
		IHammerEntity* MapSettings(IHammerDocument* doc) const;
		/// The ground the tool works on: the one under the brush, else a selected gmx_ground, else gmx_map
		IHammerEntity* CurrentGround(IHammerDocument* doc) const;
		std::filesystem::path Beside(IHammerDocument* doc, const std::string& name, const char* fileName = nullptr) const;

		bool Aim(IHammerView* view, const HammerVector2D& point);
		void BeginStroke(IHammerView* view, const HammerVector2D& point);
		void Dab(IHammerDocument* doc);
		void Show(IHammerDocument* doc, int entity, Terrain& terrain, const TerrainGrid::Region& region);
		void CreateHeightmap();
		void CreateBlendMap();
		void UpdatePanel();
		void DrawBrush(IHammerRender* render, bool view3D);

		WorldPreview& preview_;
		IHammerHost* host_ = nullptr;
		IHammerPanel* panel_ = nullptr;
		std::map<IHammerDocument*, Terrains> terrains_;

		Mode mode_ = Mode::Raise;
		double radius_ = 1024.0;
		double strength_ = 25.0;
		int texture_ = 1;

		/// Where the brush is, in aimDoc_, and the entity of the ground it's on. 0 for none
		IHammerDocument* aimDoc_ = nullptr;
		std::optional<HammerVector> aim_;
		int aimGround_ = 0;
		/// The ground the panel shows
		int shownGround_ = 0;
		/// The ground a stroke works on
		int strokeGround_ = 0;
		bool stroking_ = false;
		double flattenHeight_ = 0.0;
		std::chrono::steady_clock::time_point lastDab_{};
		std::chrono::steady_clock::time_point lastShown_{};
	};
}

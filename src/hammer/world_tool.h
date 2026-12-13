#pragma once

#include "hammer/ihammerextension.h"

#include <vector>

// A Hammer tool for the GMX world as a whole: whether the generated world is shown, gmx_map's settings at a glance, the
// grounds and the layers on each in the order gmxbsp runs them, going to a point anywhere in the world, and where the
// cursor is

namespace gmx::hammer
{
	class WorldPreview;

	class WorldTool final : public IHammerTool, public IHammerPanelListener
	{
	public:
		explicit WorldTool(WorldPreview& preview) : preview_(preview) {}

		void Register(IHammerHost* host);
		void OnActiveDocumentChanged(IHammerDocument* doc);
		void OnEntitiesChanged();

		// IHammerTool
		void OnActivate(IHammerDocument* doc) override;
		void OnDeactivate(IHammerDocument* doc) override;
		bool OnMouseMove3D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;
		bool OnMouseMove2D(IHammerView* view, unsigned flags, const HammerVector2D& point) override;

		// IHammerPanelListener
		void OnCommand(IHammerPanel* panel, const char* command) override;
		void OnValueChanged(IHammerPanel* panel) override;

	private:
		void UpdatePanel();
		/// picked: at is on a surface in a 3D view, else it's a point of the top view
		void ShowCursor(IHammerDocument* doc, const HammerVector& at, bool picked);
		void GoTo();
		void AddMapSettings();
		void SelectLayer();

		WorldPreview& preview_;
		IHammerHost* host_ = nullptr;
		IHammerPanel* panel_ = nullptr;
		bool active_ = false;
		/// The entities the layer list shows, by their IDs, in its order
		std::vector<int> listed_;
	};
}

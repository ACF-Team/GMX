#pragma once

#include "hammer/ihammerextension.h"

#include <map>
#include <vector>

// A Hammer tool that measures distances in the 3D and 2D views. Measurements can be kept in the map

namespace gmx::hammer
{
	class MeasureTool final : public IHammerTool, public IHammerVMFHandler, public IHammerUndoable, public IHammerPanelListener
	{
	public:
		void Register(IHammerHost* host);
		void OnDocumentClosed(IHammerDocument* doc);
		void OnActiveDocumentChanged(IHammerDocument* doc);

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

		// IHammerVMFHandler
		const char* GetChunkName() override;
		void OnLoad(IHammerDocument* doc, IHammerChunkReader* chunk) override;
		void OnSave(IHammerDocument* doc, IHammerChunkWriter* writer) override;
		bool HasData(IHammerDocument* doc) override;

		// IHammerUndoable
		void* SaveUndoState(IHammerDocument* doc) override;
		void RestoreUndoState(IHammerDocument* doc, void* state) override;
		void FreeUndoState(void* state) override;

		// IHammerPanelListener
		void OnCommand(IHammerPanel* panel, const char* command) override;
		void OnClose(IHammerPanel* frame) override;

	private:
		struct Measurement
		{
			HammerVector start;
			HammerVector end;
		};

		bool Begin(IHammerView* view, const HammerVector2D& point);
		bool Drag(IHammerView* view, const HammerVector2D& point);
		bool Key(IHammerView* view, unsigned key);
		bool PointAt(IHammerView* view, const HammerVector2D& point, HammerVector& world) const;
		void Keep(IHammerDocument* doc);
		void Remove(IHammerDocument* doc, int index);
		void Draw(IHammerRender* render, bool view3D);
		void UpdatePanel();

		IHammerHost* host_ = nullptr;
		IHammerPanel* panel_ = nullptr;
		std::map<IHammerDocument*, std::vector<Measurement>> kept_;

		// the measurement being made, in currentDoc_
		IHammerDocument* currentDoc_ = nullptr;
		Measurement current_{};
		bool hasCurrent_ = false;
		bool dragging_ = false;
	};
}

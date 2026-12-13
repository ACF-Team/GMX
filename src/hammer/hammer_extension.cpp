// gmx.dll as a Hammer extension: a game configuration that lists it in "Extensions" loads it, and Hammer asks for the
// interface through CreateInterface. Nothing here boots GMX, Hammer isn't the game

#include "hammer/features_tool.h"
#include "hammer/measure_tool.h"
#include "hammer/terrain_tool.h"
#include "hammer/world_tool.h"
#include "hammer/world_preview.h"
#include "gmx/version.h"

#include <cstring>
#include <string>

namespace gmx::hammer
{
	namespace
	{
		class Extension final : public IHammerExtension
		{
		public:
			bool Init(IHammerHost* host) override
			{
				host_ = host;
				preview_.Init(host);
				world_.Register(host);
				terrain_.Register(host);
				features_.Register(host);
				measure_.Register(host);
				const std::string message = "GMX " + std::string(Version) + " is running in Hammer";
				host->Msg(HAMMER_MSG_INFO, message.c_str());
				return true;
			}

			void Shutdown() override
			{
				preview_.Shutdown();
			}

			void OnDocumentOpened(IHammerDocument* doc) override
			{
				preview_.OnDocumentOpened(doc);
			}

			void OnDocumentClosed(IHammerDocument* doc) override
			{
				measure_.OnDocumentClosed(doc);
				terrain_.OnDocumentClosed(doc);
				features_.OnDocumentClosed(doc);
				preview_.OnDocumentClosed(doc);
			}

			void OnActiveDocumentChanged(IHammerDocument* doc) override
			{
				measure_.OnActiveDocumentChanged(doc);
				terrain_.OnActiveDocumentChanged(doc);
				world_.OnActiveDocumentChanged(doc);
				features_.OnActiveDocumentChanged(doc);
			}

			void OnDocumentSaved(IHammerDocument* doc, const char* fileName) override
			{
				// the tools' files first, then the preview reads them
				terrain_.OnDocumentSaved(doc, fileName);
				features_.OnDocumentSaved(doc, fileName);
				preview_.OnDocumentSaved(doc);
			}

			void OnFrame() override
			{
				terrain_.OnFrame();
				preview_.OnFrame();
			}

			void OnEntityAdded(IHammerEntity* entity) override
			{
				preview_.OnEntityAdded(entity);
				world_.OnEntitiesChanged();
				features_.OnEntitiesChanged(entity->GetDocument());
			}

			void OnEntityRemoved(IHammerEntity* entity) override
			{
				preview_.OnEntityRemoved(entity);
				world_.OnEntitiesChanged();
				features_.OnEntitiesChanged(entity->GetDocument());
			}

			void OnEntityChanged(IHammerEntity* entity) override
			{
				terrain_.OnEntityChanged(entity);
				preview_.OnEntityChanged(entity);
				world_.OnEntitiesChanged();
				features_.OnEntitiesChanged(entity->GetDocument());
			}

			void RenderDocument3D(IHammerRender* render) override
			{
				preview_.Render3D(render);
			}

			void RenderDocument2D(IHammerRender* render) override
			{
				preview_.Render2D(render);
			}

			bool PickRay(IHammerDocument* doc, const HammerVector& start, const HammerVector& end, double& fraction,
				HammerVector& normal) override
			{
				return preview_.PickRay(doc, start, end, fraction, normal);
			}

		private:
			IHammerHost* host_ = nullptr;
			WorldPreview preview_;
			WorldTool world_{preview_};
			TerrainTool terrain_{preview_};
			FeaturesTool features_{preview_};
			MeasureTool measure_;
		};

		Extension extension;
	}
}

extern "C" __declspec(dllexport) void* CreateInterface(const char* name, int* returnCode)
{
	const bool known = name && std::strcmp(name, HAMMER_EXTENSION_INTERFACE_VERSION) == 0;
	// IFACE_OK and IFACE_FAILED in Source's interface.h
	if (returnCode)
		*returnCode = known ? 0 : 1;
	return known ? static_cast<IHammerExtension*>(&gmx::hammer::extension) : nullptr;
}

// gmx.dll as a Hammer extension: a game configuration that lists it in "Extensions" loads it, and Hammer asks for the
// interface through CreateInterface. Nothing here boots GMX, Hammer isn't the game

#include "hammer/measure_tool.h"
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
				measure_.Register(host);
				const std::string message = "GMX " + std::string(Version) + " is running in Hammer";
				host->Msg(HAMMER_MSG_INFO, message.c_str());
				return true;
			}

			void Shutdown() override
			{
			}

			void OnDocumentClosed(IHammerDocument* doc) override
			{
				measure_.OnDocumentClosed(doc);
			}

			void OnActiveDocumentChanged(IHammerDocument* doc) override
			{
				measure_.OnActiveDocumentChanged(doc);
			}

		private:
			IHammerHost* host_ = nullptr;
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

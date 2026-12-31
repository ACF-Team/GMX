#include "gmx/client/vgui_status.h"

#include "gmx/engine/handshake_patch.h"
#include "gmx/log.h"
#include "gmx/network_version.h"
#include "gmx/platform/process.h"
#include "gmx/platform/shader_api_patch.h"
#include "shaderapi/gmx_shaderapi.h"
#include "vgui/gmx_vgui.h"

#include <windows.h>

namespace gmx::client
{
	namespace
	{
		int Server()
		{
			auto server = engine::CurrentServer();
			if (server.rejection == engine::Rejection::ServerNewer)
				return gmxVguiNewer;
			if (server.rejection == engine::Rejection::ServerOlder)
				return gmxVguiOlder;
			if (server.rejection == engine::Rejection::NoVulkan)
				return gmxVguiNoVulkan;
			switch (server.kind)
			{
			case engine::ServerKind::Checking:
				return gmxVguiChecking;
			case engine::ServerKind::Gmx:
				return gmxVguiGmx;
			case engine::ServerKind::Stock:
				return gmxVguiStock;
			default:
				return gmxVguiLocal;
			}
		}

		unsigned ServerNetwork()
		{
			return engine::CurrentServer().network;
		}

		void Say(const char* message)
		{
			Log::Info("vgui: {}", message);
		}

		int Vulkan(int installed[2], int card[2])
		{
			auto* api = platform::ShaderApi();
			return api && api->VulkanVersions(installed, card) ? 1 : 0;
		}

		int Card(char* name, int size, long long* memory)
		{
			auto* api = platform::ShaderApi();
			return api && api->Card(name, size, memory) ? 1 : 0;
		}

		int Picked(const char* setting, float* value)
		{
			auto* api = platform::ShaderApi();
			return api && api->QualityPicked(setting, value) ? 1 : 0;
		}

		const GmxVguiHost host{
			.version = GMX_VGUI_VERSION,
			.server = &Server,
			.serverNetwork = &ServerNetwork,
			.network = NetworkVersion,
			.log = &Say,
			.vulkan = &Vulkan,
			.card = &Card,
			.picked = &Picked,
		};
	}

	void InstallVguiStatus()
	{
		static bool tried = false;
		if (tried)
			return;
		tried = true;
		if (auto* api = platform::ShaderApi())
			api->StartQuality();
		auto path = platform::ThisModulePath().replace_filename("gmx_vgui.dll");
		auto* module = LoadLibraryW(path.c_str());
		if (!module)
			return Log::Warning("vgui: no {}, the dialogs don't say what the server is", path.string());
		auto install = reinterpret_cast<GmxVguiInstallFn>(GetProcAddress(module, "GmxVguiInstall"));
		if (!install || !install(&host))
			Log::Warning("vgui: {} didn't start", path.string());
	}
}

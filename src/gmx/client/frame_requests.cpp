#include "gmx/client/frame_requests.h"

#include "gmx/client/frame_profile.h"
#include "gmx/log.h"
#include "gmx/platform/module.h"
#include "gmx/platform/process.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace gmx::client
{
	namespace
	{
		/// Frames between looks for a request
		constexpr int FramesPerCheck = 30;

		using CreateInterfaceFn = void* (*)(const char* name, int* code);
		using ClientCmdFn = void (*)(void* engine, const char* command);
		/// IVEngineClient::ClientCmd_Unrestricted: mov rcx, rdx; jmp Cbuf_AddText (engine.dll 0x18007d190 in 2026.09.17)
		constexpr int ClientCmdUnrestrictedSlot = 106;

		/// gmx_command.request's lines, into the console's command buffer
		void RunRequestedCommands()
		{
			auto request = platform::ThisModulePath().replace_filename("gmx_command.request");
			std::error_code error;
			if (!std::filesystem::exists(request, error))
				return;
			std::vector<std::string> lines;
			{
				std::ifstream in(request);
				for (std::string line; std::getline(in, line);)
				{
					if (!line.empty())
						lines.push_back(line + "\n");
				}
			}
			std::filesystem::remove(request, error);
			auto module = platform::FindLoadedModule("engine.dll");
			auto create = module ? reinterpret_cast<CreateInterfaceFn>(platform::FindExport(*module, "CreateInterface")) : nullptr;
			auto* engine = create ? create("VEngineClient015", nullptr) : nullptr;
			if (!engine)
				return Log::Error("commands: no IVEngineClient");
			auto command = reinterpret_cast<ClientCmdFn>((*static_cast<void* const* const*>(engine))[ClientCmdUnrestrictedSlot]);
			for (const auto& line : lines)
				command(engine, line.c_str());
			Log::Info("commands: {} line(s) run", lines.size());
		}

		void ReadProfileRequest()
		{
			auto request = platform::ThisModulePath().replace_filename("gmx_profile.request");
			std::error_code error;
			if (!std::filesystem::exists(request, error))
				return;
			int seconds = 0;
			std::vector<std::string> skips;
			{
				std::ifstream in(request);
				in >> seconds;
				for (std::string word; in >> word;)
					skips.push_back(word);
			}
			std::filesystem::remove(request, error);
			StartProfile(seconds > 0 ? seconds : 10, skips);
		}
	}

	void ReadFrameRequests()
	{
		static int frames = 0;
		if (++frames % FramesPerCheck != 0)
			return;
		RunRequestedCommands();
		if (!Profiling())
			ReadProfileRequest();
	}
}

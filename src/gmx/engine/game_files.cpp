#include "gmx/engine/game_files.h"

#include "gmx/engine/map_files_patch.h"
#include "gmx/engine/map_files_sites.h"
#include "gmx/log.h"

namespace gmx::engine
{
	namespace
	{
		template <class Fn>
		Fn Virtual(void* object, int slot)
		{
			return (*reinterpret_cast<Fn**>(object))[slot];
		}
	}

	// IBaseFileSystem's Read, Open, Close, Seek and Tell. Size is overloaded, so its slot isn't certain
	std::optional<std::vector<std::uint8_t>> ReadGameFile(const std::string& name)
	{
		struct Files
		{
			bool known = false;
			int read = 0, open = 0, close = 0, seek = 0, tell = 0;
		};
		static const Files found = [] {
			Files unknown;
			auto read = sites::BaseFileSystemReadSlot.Get();
			auto open = sites::BaseFileSystemOpenSlot.Get();
			auto close = sites::BaseFileSystemCloseSlot.Get();
			auto seek = sites::BaseFileSystemSeekSlot.Get();
			auto tell = sites::BaseFileSystemTellSlot.Get();
			if (!read || !open || !close || !seek || !tell)
				return unknown;
			return Files{true, *read, *open, *close, *seek, *tell};
		}();
		auto* files = GameBaseFileSystem();
		if (!found.known || !files)
			return std::nullopt;
		auto* handle = Virtual<void* (*)(void*, const char*, const char*, const char*)>(files, found.open)(files, name.c_str(), "rb", "GAME");
		if (!handle)
			return std::nullopt;
		Virtual<void (*)(void*, void*, std::int64_t, int)>(files, found.seek)(files, handle, 0, 2);
		auto size = Virtual<unsigned (*)(void*, void*)>(files, found.tell)(files, handle);
		Virtual<void (*)(void*, void*, std::int64_t, int)>(files, found.seek)(files, handle, 0, 0);
		// a read can stop short, in VPKs
		std::vector<std::uint8_t> bytes(size);
		std::size_t got = 0;
		while (got < bytes.size())
		{
			auto read = Virtual<int (*)(void*, void*, int, void*)>(files, found.read)(files, bytes.data() + got, static_cast<int>(bytes.size() - got), handle);
			if (read <= 0)
				break;
			got += static_cast<std::size_t>(read);
		}
		Virtual<void (*)(void*, void*)>(files, found.close)(files, handle);
		if (got != bytes.size())
		{
			Log::Warning("game files: {} read {} of {} bytes", name, got, bytes.size());
			return std::nullopt;
		}
		return bytes;
	}
}

#include "gmx/engine/map_files_patch.h"

#include "gmx/engine/bsp_header.h"
#include "gmx/engine/map_files_sites.h"
#include "gmx/hooking/detour.h"
#include "gmx/level/level.h"
#include "gmx/log.h"
#include "gmx/platform/module.h"
#include "gmx/platform/process.h"
#include "gmx/vphysics/static_objects.h"

#include "gmxbsplib.h"
#include "gmxmaplib.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace gmx::engine
{
	namespace
	{
		// IFileSystem
		constexpr const char* FileSystemVersion = "VFileSystem022";
		/// IBaseFileSystem::Seek's FILESYSTEM_SEEK_HEAD
		constexpr int SeekHead = 0;

		using OpenExFn = void* (*)(void* self, const char* name, const char* options, unsigned flags, const char* pathId, char** resolved);
		using OpenFn = void* (*)(void* self, const char* name, const char* options, const char* pathId);
		using AddSearchPathFn = void (*)(void* self, const char* path, const char* pathId, int addType);
		using GetSearchPathFn = int (*)(void* self, const char* pathId, bool packFiles, char* out, int outSize);
		using ReadFn = int (*)(void* self, void* out, int size, void* file);
		using CloseFn = void (*)(void* self, void* file);
		/// Seek(file, position, seekType): the position is 64-bit
		using SeekFn = void (*)(void* self, void* file, std::int64_t position, int seekType);

		struct Converted
		{
			std::uint64_t size = 0;
			std::uint64_t hash = 0;
			std::string stockPath;
		};

		/// A GMX map's world GMX has read, kept while its file looks the same
		struct OpenedLevel
		{
			/// Its header, game lump entries and GMX directory
			std::vector<std::uint8_t> fingerprint;
			std::chrono::steady_clock::time_point loaded;
			std::shared_ptr<const level::Level> level;
		};

		/// Where a GMX map the engine opened is
		struct PendingLevel
		{
			void* fileSystem = nullptr;
			std::string name;
			std::string path;
			std::optional<std::string> pathId;
		};

		/// The game's numbers the hooks use (map_files_sites.h), for this build
		struct Layout
		{
			int getSearchPathSlot = 0;
			std::uint32_t baseFileSystemOffset = 0;
			int readSlot = 0;
			int closeSlot = 0;
			int seekSlot = 0;
		};

		std::expected<Layout, std::string> ResolveLayout()
		{
			Layout layout;
			std::string missing;
			auto take = [&missing](const auto& value, auto& into) {
				if (auto got = value.Get())
					into = *got;
				else if (missing.empty())
					missing = got.error();
			};
			take(sites::GetSearchPathSlot, layout.getSearchPathSlot);
			take(sites::BaseFileSystemOffset, layout.baseFileSystemOffset);
			take(sites::BaseFileSystemReadSlot, layout.readSlot);
			take(sites::BaseFileSystemCloseSlot, layout.closeSlot);
			take(sites::BaseFileSystemSeekSlot, layout.seekSlot);
			if (!missing.empty())
				return std::unexpected(missing);
			return layout;
		}

		struct State
		{
			Layout layout;
			std::vector<Detour> detours;
			OpenExFn openEx = nullptr;
			OpenFn open = nullptr;
			AddSearchPathFn addSearchPath = nullptr;
			std::mutex mutex;
			std::map<std::string, Converted> converted;
			std::map<std::string, OpenedLevel> levels;
			/// The GMX map the engine opened last. Its world is read when LastOpenedLevel first asks for it
			std::optional<PendingLevel> lastOpened;
			/// Held while a level is read, so two asking at once read it once
			std::mutex reading;
		};

		State& Current()
		{
			static State state;
			return state;
		}

		const Layout& Offsets()
		{
			return Current().layout;
		}

		thread_local int raw = 0;

		template <class Fn>
		Fn Slot(void* object, int slot)
		{
			return reinterpret_cast<Fn>((*static_cast<void***>(object))[slot]);
		}

		void* BaseOf(void* fileSystem)
		{
			return static_cast<std::byte*>(fileSystem) + Offsets().baseFileSystemOffset;
		}

		void* FileSystemOf(void* base)
		{
			return static_cast<std::byte*>(base) - Offsets().baseFileSystemOffset;
		}

		std::string Lower(std::string_view text)
		{
			std::string out(text);
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			std::ranges::replace(out, '\\', '/');
			return out;
		}

		/// The map's name for a path to a .bsp in a maps folder
		std::optional<std::string> MapNameOf(const char* path)
		{
			if (!path)
				return std::nullopt;
			auto lower = Lower(path);
			if (!lower.ends_with(".bsp"))
				return std::nullopt;
			auto slash = lower.rfind('/');
			auto folder = lower.substr(0, slash == std::string::npos ? 0 : slash);
			if (folder != "maps" && !folder.ends_with("/maps"))
				return std::nullopt;
			auto file = slash == std::string::npos ? lower : lower.substr(slash + 1);
			return file.substr(0, file.size() - 4);
		}

		std::uint64_t Hash(const std::vector<std::uint8_t>& data)
		{
			std::uint64_t hash = 14695981039346656037ull;
			for (auto b : data)
				hash = (hash ^ b) * 1099511628211ull;
			return hash;
		}

		/// The whole file if it's a GMX map, empty if it's another map, nullopt if it won't open
		std::optional<std::vector<std::uint8_t>> ReadIfGmx(void* fileSystem, const char* path, const char* pathId)
		{
			auto& state = Current();
			void* file = state.openEx(fileSystem, path, "rb", 0, pathId, nullptr);
			if (!file)
				return std::nullopt;
			auto* base = BaseOf(fileSystem);
			std::vector<std::uint8_t> data(8);
			int got = Slot<ReadFn>(base, Offsets().readSlot)(base, data.data(), static_cast<int>(data.size()), file);
			if (got != static_cast<int>(data.size()) ||
				MapFormatOf({reinterpret_cast<const std::byte*>(data.data()), data.size()}) != MapFormat::Gmx)
			{
				Slot<CloseFn>(base, Offsets().closeSlot)(base, file);
				return std::vector<std::uint8_t>{};
			}
			constexpr int Chunk = 1 << 20;
			for (;;)
			{
				auto at = data.size();
				data.resize(at + Chunk);
				int read = Slot<ReadFn>(base, Offsets().readSlot)(base, data.data() + at, Chunk, file);
				data.resize(at + std::max(read, 0));
				if (read < Chunk)
					break;
			}
			Slot<CloseFn>(base, Offsets().closeSlot)(base, file);
			return data;
		}

		/// size bytes from position, false if the file has fewer
		bool ReadAt(void* base, void* file, std::size_t position, std::size_t size, std::vector<std::uint8_t>& out)
		{
			out.clear();
			if (size == 0)
				return true;
			if (position > std::numeric_limits<std::size_t>::max() - size ||
				position + size > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()))
				return false;
			// its last byte first, so a size past the file's end isn't allocated
			std::uint8_t last = 0;
			Slot<SeekFn>(base, Offsets().seekSlot)(base, file, static_cast<std::int64_t>(position + size - 1), SeekHead);
			if (Slot<ReadFn>(base, Offsets().readSlot)(base, &last, 1, file) != 1)
				return false;
			out.resize(size);
			Slot<SeekFn>(base, Offsets().seekSlot)(base, file, static_cast<std::int64_t>(position), SeekHead);
			constexpr std::size_t Piece = 64 << 20;
			for (std::size_t at = 0; at < size; at += Piece)
			{
				auto length = static_cast<int>(std::min(Piece, size - at));
				if (Slot<ReadFn>(base, Offsets().readSlot)(base, out.data() + at, length, file) != length)
					return false;
			}
			return true;
		}

		/// A GMX map's header, game lump entries and directory. Empty when the file isn't a GMX map
		std::vector<std::uint8_t> GmxFingerprint(void* base, void* file)
		{
			std::vector<std::uint8_t> header;
			if (!ReadAt(base, file, 0, sizeof(gmxmap::StockHeader), header))
				return {};
			auto probe = gmxmap::DirectoryProbeSize(header.data(), header.size());
			if (probe <= header.size())
				return {};
			gmxmap::StockHeader stock;
			std::memcpy(&stock, header.data(), sizeof(stock));
			std::vector<std::uint8_t> entries;
			auto gameAt = static_cast<std::size_t>(stock.lumps[gmxmap::StockGameLump].offset);
			if (probe <= gameAt || !ReadAt(base, file, gameAt, probe - gameAt, entries))
				return {};
			// HasDirectory wants the game lump where the header says it is
			std::vector<std::uint8_t> start(probe);
			std::memcpy(start.data(), header.data(), header.size());
			std::memcpy(start.data() + gameAt, entries.data(), entries.size());
			if (!gmxmap::HasDirectory(start.data(), start.size()))
				return {};
			std::int32_t count = 0;
			std::memcpy(&count, entries.data(), 4);
			for (std::int32_t i = 0; i < count; ++i)
			{
				gmxmap::GameLumpEntry entry;
				std::memcpy(&entry, entries.data() + 4 + static_cast<std::size_t>(i) * sizeof(entry), sizeof(entry));
				std::vector<std::uint8_t> directory;
				if (entry.id == gmxmap::DirectoryId && ReadAt(base, file, static_cast<std::size_t>(entry.offset), sizeof(gmxmap::Directory), directory))
				{
					header.insert(header.end(), entries.begin(), entries.end());
					header.insert(header.end(), directory.begin(), directory.end());
					return header;
				}
			}
			return {};
		}

		/// Whether the file at path is a GMX map, from its fingerprint
		bool IsGmxMap(void* fileSystem, const char* path, const char* pathId)
		{
			void* file = Current().openEx(fileSystem, path, "rb", 0, pathId, nullptr);
			if (!file)
				return false;
			auto* base = BaseOf(fileSystem);
			bool gmx = !GmxFingerprint(base, file).empty();
			Slot<CloseFn>(base, Offsets().closeSlot)(base, file);
			return gmx;
		}

		/// A lump of the GMX map at path again, from where stored's entry says, if the file is still the one fingerprint is
		/// of
		bool ReadLumpAgain(void* fileSystem, const char* path, const char* pathId, const std::vector<std::uint8_t>& fingerprint,
			gmxmap::StoredLump& stored)
		{
			void* file = Current().openEx(fileSystem, path, "rb", 0, pathId, nullptr);
			if (!file)
				return false;
			auto* base = BaseOf(fileSystem);
			bool read = GmxFingerprint(base, file) == fingerprint &&
				ReadAt(base, file, static_cast<std::size_t>(stored.entry.offset), static_cast<std::size_t>(stored.entry.length), stored.data);
			Slot<CloseFn>(base, Offsets().closeSlot)(base, file);
			return read;
		}

		/// A stretch of the GMX map at path again, if the file is still the one fingerprint is of
		bool ReadRangeAgain(void* fileSystem, const char* path, const char* pathId, const std::vector<std::uint8_t>& fingerprint,
			std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out)
		{
			// one at a time: sweep cells are made on several threads
			static std::mutex reading;
			std::scoped_lock lock(reading);
			void* file = Current().openEx(fileSystem, path, "rb", 0, pathId, nullptr);
			if (!file)
				return false;
			auto* base = BaseOf(fileSystem);
			bool read = GmxFingerprint(base, file) == fingerprint && ReadAt(base, file, static_cast<std::size_t>(offset), length, out);
			Slot<CloseFn>(base, Offsets().closeSlot)(base, file);
			return read;
		}

		/// The world of the GMX map at path, read once while it stays the same. Nullopt when it isn't a GMX map, null when
		/// it's one GMX can't read
		std::optional<std::shared_ptr<const level::Level>> OpenLevel(void* fileSystem, const std::string& name, const char* path,
			const char* pathId)
		{
			auto& state = Current();
			void* file = state.openEx(fileSystem, path, "rb", 0, pathId, nullptr);
			if (!file)
				return std::nullopt;
			auto* base = BaseOf(fileSystem);
			auto close = [&] { Slot<CloseFn>(base, Offsets().closeSlot)(base, file); };
			auto fingerprint = GmxFingerprint(base, file);
			if (fingerprint.empty())
			{
				close();
				return std::nullopt;
			}
			auto now = std::chrono::steady_clock::now();
			{
				std::scoped_lock lock(state.mutex);
				auto known = state.levels.find(name);
				// a level in use, or one read moments ago while the map loads
				if (known != state.levels.end() && known->second.fingerprint == fingerprint &&
					(known->second.level == level::CurrentLevel() || now - known->second.loaded < std::chrono::seconds(60)))
				{
					close();
					return known->second.level;
				}
			}
			auto started = std::chrono::steady_clock::now();
			std::shared_ptr<level::Level> loaded;
			auto range = level::CurrentLightRange();
			// the lumps a level wants, each read from the file as it's wanted, so the file and its big lumps are never all held
			gmxmap::StockHeader stock;
			std::memcpy(&stock, fingerprint.data(), sizeof(stock));
			gmxmap::Directory directory;
			std::memcpy(&directory, fingerprint.data() + fingerprint.size() - sizeof(directory), sizeof(directory));
			std::string error;
			std::vector<std::uint8_t> entityBytes;
			const auto& entityLump = stock.lumps[gmxmap::StockEntitiesLump];
			if (directory.magic != gmxmap::DirectoryMagic)
				error = "the GMX directory's magic is wrong";
			else if (directory.version != gmxmap::DirectoryVersion || directory.lumpCount != gmxmap::LumpCount)
				error = std::format("GMX directory version {} with {} lumps, this reads version {} with {}", directory.version, directory.lumpCount,
					gmxmap::DirectoryVersion, gmxmap::LumpCount);
			else if (!gmxmap::KnowsAll(directory, &error))
				;
			else if (entityLump.offset < 0 || entityLump.length < 0 ||
					 !ReadAt(base, file, static_cast<std::size_t>(entityLump.offset), static_cast<std::size_t>(entityLump.length), entityBytes))
				error = "the entity lump is cut short";
			std::string entities(entityBytes.begin(), entityBytes.end());
			while (!entities.empty() && entities.back() == '\0')
				entities.pop_back();
			level::LumpSource lumps = [&](int lump, gmxmap::Bytes& out, std::string& why) {
				gmxmap::StoredLump stored;
				stored.lump = lump;
				stored.entry = directory.lumps[lump];
				if (!ReadAt(base, file, static_cast<std::size_t>(stored.entry.offset), static_cast<std::size_t>(stored.entry.length), stored.data))
				{
					why = std::format("GMX lump {} is cut short", lump);
					return false;
				}
				return gmxmap::Unpack(stored, out, &why);
			};
			// what's read a stretch at a time as it's needed stays in the file
			level::StretchSource stretches = [fileSystem, path = std::string(path), pathId = pathId ? std::optional<std::string>(pathId) : std::nullopt, fingerprint,
												 &directory](int lump) -> level::StretchReader {
				const auto entry = directory.lumps[lump];
				if (entry.length == 0 || (entry.flags & gmxmap::LumpCompressed) != 0)
					return {};
				return [=](std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out) {
					return offset <= entry.length && length <= entry.length - offset &&
						ReadRangeAgain(fileSystem, path.c_str(), pathId ? pathId->c_str() : nullptr, fingerprint, entry.offset + offset, length, out);
				};
			};
			// a dedicated server draws nothing: collision and traces take only the vertices' shapes
			auto made = error.empty() ? level::Level::Load(name, std::move(entities), lumps, range,
											platform::IsDedicatedServer() ? level::VertexUse::Shape : level::VertexUse::Drawn, stretches)
									  : std::unexpected(error);
			close();
			if (!made)
				Log::Error("map {}: not a GMX map GMX can read: {}", name, made.error());
			else
			{
				loaded = std::move(*made);
				if (loaded->light.Baked())
				{
					// where they are in the file, to read them again when they're needed
					int lump = range == level::LightRange::Hdr ? gmxmap::LightmapsHdrLump : gmxmap::LightmapsLump;
					loaded->light.stored.lump = lump;
					loaded->light.stored.entry = directory.lumps[lump];
					loaded->light.reread = [fileSystem, path = std::string(path), pathId = pathId ? std::optional<std::string>(pathId) : std::nullopt,
												fingerprint, name](gmxmap::StoredLump& stored) {
						if (ReadLumpAgain(fileSystem, path.c_str(), pathId ? pathId->c_str() : nullptr, fingerprint, stored))
							return true;
						Log::Warning("map {}: its lightmaps can't be read again, it's changed or gone", name);
						return false;
					};
				}
				if (const auto* props = vphysics::PhysicsInterfaces().surfaceProps)
				{
					loaded->ResolveSurfaces([props](const char* surface) {
						return vphysics::Virtual<vphysics::GetSurfaceIndexFn>(props, vphysics::PhysicsSlots().getSurfaceIndex)(props, surface);
					});
				}
				const char* light = range == level::LightRange::None ? "no light read" : loaded->light.live ? loaded->light.Lit() ? "lit live" : "no sun or sky"
					: !loaded->light.Baked() ? "no light baked"
					: range == level::LightRange::Hdr ? "HDR light" : "LDR light";
				Log::Info("map {}: GMX map, {} tiles, {} heightmap chunks, {} instances, {}, {:.1f} MB, read in {:.2f} s", name, loaded->tiles.size(),
					loaded->chunks.size(), loaded->instances.size(), light, loaded->Bytes() / 1048576.0,
					std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
				std::string parts;
				for (const auto& [part, bytes] : loaded->BytesByPart())
				{
					if (bytes >= 1048576)
						parts += std::format("{}{} {:.0f} MB", parts.empty() ? "" : ", ", part, bytes / 1048576.0);
				}
				Log::Info("map {}: in memory, {}", name, parts);
			}
			std::scoped_lock lock(state.mutex);
			state.levels[name] = OpenedLevel{std::move(fingerprint), now, loaded};
			return std::shared_ptr<const level::Level>(loaded);
		}

		/// The MOD search path's folders, in order. The list also holds VPKs
		std::vector<std::filesystem::path> ModFolders(void* fileSystem)
		{
			char paths[8192] = {};
			Slot<GetSearchPathFn>(fileSystem, Offsets().getSearchPathSlot)(fileSystem, "MOD", false, paths, sizeof(paths));
			std::string_view list(paths);
			std::vector<std::filesystem::path> folders;
			while (!list.empty())
			{
				auto end = list.find(';');
				std::filesystem::path entry(list.substr(0, end));
				std::error_code error;
				if (!entry.empty() && std::filesystem::is_directory(entry, error))
					folders.push_back(entry);
				list = end == std::string_view::npos ? std::string_view{} : list.substr(end + 1);
			}
			return folders;
		}

		std::expected<std::string, std::string> WriteStock(void* fileSystem, const std::string& name, std::uint64_t hash,
			const gmxbsp::Bytes& stock)
		{
			std::error_code error;
			auto folder = CacheFolder(fileSystem);
			std::filesystem::create_directories(folder, error);
			if (error)
				return std::unexpected(std::format("can't make {}: {}", folder.string(), error.message()));
			// named by content, so a copy the engine has open is never rewritten
			auto path = folder / std::format("{}_{:016x}.bsp", name, hash);
			if (std::filesystem::file_size(path, error) == stock.size() && !error)
				return path.string();
			auto temporary = path;
			temporary += ".part";
			{
				std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
				out.write(reinterpret_cast<const char*>(stock.data()), static_cast<std::streamsize>(stock.size()));
				if (!out)
					return std::unexpected(std::format("can't write {}", temporary.string()));
			}
			std::filesystem::rename(temporary, path, error);
			if (error)
				return std::unexpected(std::format("can't write {}: {}", path.string(), error.message()));
			return path.string();
		}

		std::optional<Converted> Convert(void* fileSystem, const std::string& name, const std::vector<std::uint8_t>& data,
			std::uint64_t hash)
		{
			gmxbsp::Map map;
			std::string error;
			if (!gmxbsp::LoadMemory(data.data(), data.size(), map, &error))
			{
				Log::Error("map {}: not a GMX map GMX can read: {}", name, error);
				return std::nullopt;
			}
			for (auto& lump : map.stock)
				lump.compressed = false;
			gmxbsp::Bytes stock;
			if (!gmxbsp::NarrowToStock(map, false, stock, &error))
			{
				Log::Error("map {}: doesn't fit the engine's stock layouts: {}", name, error);
				return std::nullopt;
			}
			auto path = WriteStock(fileSystem, name, hash, stock);
			if (!path)
			{
				Log::Error("map {}: {}", name, path.error());
				return std::nullopt;
			}
			Log::Info("map {}: GMX BSP, the engine reads its stock copy {}", name, *path);
			return Converted{data.size(), hash, *path};
		}

		/// Where the engine should open a map file instead, if it's a GMX map
		std::optional<std::string> Redirect(void* fileSystem, const char* path, const char* pathId)
		{
			auto name = MapNameOf(path);
			if (!name || raw > 0)
				return std::nullopt;
			auto& state = Current();
			// a GMX map is a stock map the engine reads as it is. Its world is read once the engine loads it: Lua's
			// file.Exists and file.Size open files too
			if (IsGmxMap(fileSystem, path, pathId))
			{
				std::scoped_lock lock(state.mutex);
				state.lastOpened = PendingLevel{fileSystem, *name, path, pathId ? std::optional<std::string>(pathId) : std::nullopt};
				return std::nullopt;
			}
			auto data = ReadIfGmx(fileSystem, path, pathId);
			if (!data || data->empty())
			{
				std::scoped_lock lock(state.mutex);
				if (data)
					state.lastOpened.reset();
				return std::nullopt;
			}

			auto hash = Hash(*data);
			std::scoped_lock lock(state.mutex);
			auto known = state.converted.find(*name);
			if (known == state.converted.end() || known->second.size != data->size() || known->second.hash != hash)
			{
				auto converted = Convert(fileSystem, *name, *data, hash);
				if (!converted)
					return std::nullopt;
				known = state.converted.insert_or_assign(*name, std::move(*converted)).first;
			}
			state.lastOpened.reset();
			return known->second.stockPath;
		}

		/// The IFileSystem the hooks have seen, for where it isn't registered as an interface
		std::atomic<void*> seenFileSystem = nullptr;

		void* OpenExHook(void* self, const char* name, const char* options, unsigned flags, const char* pathId, char** resolved)
		{
			auto& state = Current();
			seenFileSystem = self;
			if (auto stock = Redirect(self, name, pathId))
				return state.openEx(self, stock->c_str(), options, flags, nullptr, resolved);
			return state.openEx(self, name, options, flags, pathId, resolved);
		}

		void* OpenHook(void* self, const char* name, const char* options, const char* pathId)
		{
			auto& state = Current();
			seenFileSystem = FileSystemOf(self);
			if (auto stock = Redirect(FileSystemOf(self), name, pathId))
				return state.open(self, stock->c_str(), options, nullptr);
			return state.open(self, name, options, pathId);
		}

		void AddSearchPathHook(void* self, const char* path, const char* pathId, int addType)
		{
			auto& state = Current();
			seenFileSystem = self;
			if (auto stock = Redirect(self, path, nullptr))
			{
				Log::Info("map files: {} searched as {}", path, *stock);
				return state.addSearchPath(self, stock->c_str(), pathId, addType);
			}
			state.addSearchPath(self, path, pathId, addType);
		}
	}

	std::filesystem::path CacheFolder(void* fileSystem)
	{
		auto folders = ModFolders(fileSystem);
		// not a maps folder: the stock copies aren't maps to redirect themselves
		return (folders.empty() ? std::filesystem::path{} : folders.front()) / "cache" / "gmx";
	}

	namespace
	{
		void* CreateFileSystemInterface(const char* version)
		{
			using CreateInterfaceFn = void* (*)(const char* name, int* code);
			auto module = platform::FindLoadedModule(platform::FileSystemModule);
			auto create = module ? reinterpret_cast<CreateInterfaceFn>(platform::FindExport(*module, "CreateInterface")) : nullptr;
			return create ? create(version, nullptr) : nullptr;
		}
	}

	void* GameFileSystem()
	{
		if (auto* registered = CreateFileSystemInterface(FileSystemVersion))
			return registered;
		return seenFileSystem.load();
	}

	void* GameBaseFileSystem()
	{
		if (auto* registered = CreateFileSystemInterface("VBaseFileSystem011"))
			return registered;
		auto* full = seenFileSystem.load();
		return full ? static_cast<std::byte*>(full) + Current().layout.baseFileSystemOffset : nullptr;
	}

	std::optional<std::filesystem::path> GameCacheFolder()
	{
		auto* fileSystem = GameFileSystem();
		if (!fileSystem)
			return std::nullopt;
		return CacheFolder(fileSystem);
	}

	RawMapFiles::RawMapFiles()
	{
		++raw;
	}

	RawMapFiles::~RawMapFiles()
	{
		--raw;
	}

	void ForgetLevel(const level::Level* level)
	{
		auto& state = Current();
		std::scoped_lock lock(state.mutex);
		std::erase_if(state.levels, [level](const auto& entry) { return entry.second.level.get() == level; });
		if (level && state.lastOpened && state.lastOpened->name == level->name)
			state.lastOpened.reset();
	}

	std::shared_ptr<const level::Level> LastOpenedLevel()
	{
		auto& state = Current();
		std::scoped_lock reading(state.reading);
		std::optional<PendingLevel> pending;
		{
			std::scoped_lock lock(state.mutex);
			pending = state.lastOpened;
		}
		if (!pending)
			return nullptr;
		auto level = OpenLevel(pending->fileSystem, pending->name, pending->path.c_str(), pending->pathId ? pending->pathId->c_str() : nullptr);
		std::shared_ptr<const level::Level> opened = level ? *level : nullptr;
		// it's the map now: the others' worlds go once nothing else holds them
		std::scoped_lock lock(state.mutex);
		std::erase_if(state.levels, [&](const auto& entry) { return entry.first != pending->name; });
		return opened;
	}

	std::expected<void, std::string> MapFilesPatch::Apply(const ModuleImage& image)
	{
		auto openEx = sites::OpenEx.Resolve(image);
		if (!openEx)
			return std::unexpected(openEx.error());
		auto open = sites::BaseFileSystemOpen.Resolve(image);
		if (!open)
			return std::unexpected(open.error());
		auto addSearchPath = sites::AddSearchPath.Resolve(image);
		if (!addSearchPath)
			return std::unexpected(addSearchPath.error());
		auto layout = ResolveLayout();
		if (!layout)
			return std::unexpected(layout.error());

		auto& state = Current();
		state.layout = *layout;
		for (auto [target, hook, original] : {
				 std::tuple{openEx->Address(), reinterpret_cast<void*>(&OpenExHook), reinterpret_cast<void**>(&state.openEx)},
				 std::tuple{open->Address(), reinterpret_cast<void*>(&OpenHook), reinterpret_cast<void**>(&state.open)},
				 std::tuple{addSearchPath->Address(), reinterpret_cast<void*>(&AddSearchPathHook),
					 reinterpret_cast<void**>(&state.addSearchPath)},
			 })
		{
			auto detour = Detour::Create(reinterpret_cast<void*>(target), hook);
			if (!detour)
			{
				state.detours.clear();
				return std::unexpected(detour.error());
			}
			*original = detour->Original<void*>();
			state.detours.push_back(std::move(*detour));
		}
		// stock can't load a GMX map, so this changes nothing for stock play
		for (auto& detour : state.detours)
		{
			if (auto enabled = detour.EnableAlways(); !enabled)
			{
				state.detours.clear();
				return enabled;
			}
		}
		return {};
	}
}

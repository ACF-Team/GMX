#include "gmx/level/level_file.h"

#include "gmxmaplib.h"

#include <cstring>
#include <format>
#include <fstream>
#include <mutex>
#include <utility>

namespace gmx::level
{
	std::vector<std::uint8_t> FileFingerprint(const FileReader& read)
	{
		std::vector<std::uint8_t> header;
		if (!read(0, sizeof(gmxmap::StockHeader), header))
			return {};
		auto probe = gmxmap::DirectoryProbeSize(header.data(), header.size());
		if (probe <= header.size())
			return {};
		gmxmap::StockHeader stock;
		std::memcpy(&stock, header.data(), sizeof(stock));
		std::vector<std::uint8_t> entries;
		auto gameAt = static_cast<std::size_t>(stock.lumps[gmxmap::StockGameLump].offset);
		if (probe <= gameAt || !read(gameAt, probe - gameAt, entries))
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
			if (entry.id == gmxmap::DirectoryId && read(static_cast<std::size_t>(entry.offset), sizeof(gmxmap::Directory), directory))
			{
				header.insert(header.end(), entries.begin(), entries.end());
				header.insert(header.end(), directory.begin(), directory.end());
				return header;
			}
		}
		return {};
	}

	bool FileIsLitLive(const std::vector<std::uint8_t>& fingerprint, const FileReader& read)
	{
		if (fingerprint.size() < sizeof(gmxmap::StockHeader) + sizeof(gmxmap::Directory))
			return false;
		gmxmap::Directory directory;
		std::memcpy(&directory, fingerprint.data() + fingerprint.size() - sizeof(directory), sizeof(directory));
		if (directory.magic != gmxmap::DirectoryMagic || directory.version != gmxmap::DirectoryVersion)
			return false;
		gmxmap::StoredLump stored;
		stored.lump = gmxmap::WorldLump;
		stored.entry = directory.lumps[gmxmap::WorldLump];
		constexpr std::uint64_t Most = 1 << 16;
		gmxmap::Bytes bytes;
		std::string error;
		if (stored.entry.length > Most || !read(stored.entry.offset, static_cast<std::size_t>(stored.entry.length), stored.data) ||
			!gmxmap::Unpack(stored, bytes, &error) || bytes.size() < sizeof(gmxmap::World))
			return false;
		gmxmap::World world;
		std::memcpy(&world, bytes.data(), sizeof(world));
		return world.lighting == gmxmap::Realtime;
	}

	std::expected<std::shared_ptr<Level>, std::string> LoadFile(const std::string& name, const std::vector<std::uint8_t>& fingerprint, const FileReader& read,
		FileReader later, LightRange range, VertexUse use)
	{
		if (fingerprint.size() < sizeof(gmxmap::StockHeader) + sizeof(gmxmap::Directory))
			return std::unexpected("it isn't a GMX map");
		gmxmap::StockHeader stock;
		std::memcpy(&stock, fingerprint.data(), sizeof(stock));
		gmxmap::Directory directory;
		std::memcpy(&directory, fingerprint.data() + fingerprint.size() - sizeof(directory), sizeof(directory));
		std::string error;
		if (directory.magic != gmxmap::DirectoryMagic)
			return std::unexpected("the GMX directory's magic is wrong");
		if (directory.version != gmxmap::DirectoryVersion || directory.lumpCount != gmxmap::LumpCount)
			return std::unexpected(std::format("GMX directory version {} with {} lumps, this reads version {} with {}", directory.version, directory.lumpCount,
				gmxmap::DirectoryVersion, gmxmap::LumpCount));
		if (!gmxmap::KnowsAll(directory, &error))
			return std::unexpected(error);
		const auto& entityLump = stock.lumps[gmxmap::StockEntitiesLump];
		std::vector<std::uint8_t> entityBytes;
		if (entityLump.offset < 0 || entityLump.length < 0 || !read(static_cast<std::size_t>(entityLump.offset), static_cast<std::size_t>(entityLump.length), entityBytes))
			return std::unexpected("the entity lump is cut short");
		std::string entities(entityBytes.begin(), entityBytes.end());
		while (!entities.empty() && entities.back() == '\0')
			entities.pop_back();
		LumpSource lumps = [&](int lump, gmxmap::Bytes& out, std::string& why) {
			gmxmap::StoredLump stored;
			stored.lump = lump;
			stored.entry = directory.lumps[lump];
			if (!read(stored.entry.offset, static_cast<std::size_t>(stored.entry.length), stored.data))
			{
				why = std::format("GMX lump {} is cut short", lump);
				return false;
			}
			return gmxmap::Unpack(stored, out, &why);
		};
		// what's read a stretch at a time as it's needed stays in the file
		StretchSource stretches = [&](int lump) -> StretchReader {
			const auto entry = directory.lumps[lump];
			if (entry.length == 0 || (entry.flags & gmxmap::LumpCompressed) != 0)
				return {};
			return [entry, later](std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out) {
				return offset <= entry.length && length <= entry.length - offset && later(entry.offset + offset, length, out);
			};
		};
		auto loaded = Level::Load(name, std::move(entities), lumps, range, use, stretches);
		if (loaded && (*loaded)->light.Baked())
		{
			// where they are in the file, to read them again when they're needed
			auto& light = (*loaded)->light;
			light.stored.lump = range == LightRange::Hdr ? gmxmap::LightmapsHdrLump : gmxmap::LightmapsLump;
			light.stored.entry = directory.lumps[light.stored.lump];
			light.reread = [later](gmxmap::StoredLump& stored) { return later(stored.entry.offset, static_cast<std::size_t>(stored.entry.length), stored.data); };
		}
		return loaded;
	}

	std::expected<std::shared_ptr<Level>, std::string> LoadFile(const std::filesystem::path& path, LightRange range)
	{
		struct Open
		{
			std::ifstream file;
			std::uint64_t size = 0;
			std::mutex reading;
		};
		auto open = std::make_shared<Open>();
		open->file.open(path, std::ios::binary);
		if (!open->file)
			return std::unexpected("it can't be opened");
		open->size = static_cast<std::uint64_t>(open->file.seekg(0, std::ios::end).tellg());
		FileReader read = [open](std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out) {
			if (offset > open->size || length > open->size - offset)
				return false;
			std::scoped_lock lock(open->reading);
			out.resize(length);
			open->file.clear();
			open->file.seekg(static_cast<std::streamoff>(offset));
			return static_cast<bool>(open->file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(length)));
		};
		const auto name = path.stem().u8string();
		return LoadFile(std::string(name.begin(), name.end()), FileFingerprint(read), read, read, range);
	}
}

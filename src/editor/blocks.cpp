#include "editor/blocks.h"

#include "editor/files.h"

#include "hammer/hammermesh.h"

// zstd's own, which it exports with a prefix
extern "C" unsigned long long ZSTD_XXH64(const void* input, std::size_t length, unsigned long long seed);

#include <algorithm>
#include <atomic>
#include <cstring>
#include <format>
#include <stdexcept>

namespace gmx::editor
{
	namespace
	{
		struct Header
		{
			char magic[4] = {'G', 'M', 'X', 'B'};
			std::uint32_t version = 1;
			std::uint32_t plane = 1;
			std::uint32_t reserved = 0;
			std::uint64_t size = 0;
		};
		static_assert(sizeof(Header) == 24);

		std::uint64_t Hash(std::span<const std::byte> bytes, std::uint64_t seed)
		{
			return ZSTD_XXH64(bytes.data(), bytes.size(), seed);
		}

		std::span<const std::uint8_t> Unsigned(std::span<const std::byte> bytes)
		{
			return {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()};
		}

		Header HeaderOf(std::string_view file, std::string_view name)
		{
			Header header, right;
			if (file.size() >= sizeof(header))
				std::memcpy(&header, file.data(), sizeof(header));
			if (file.size() < sizeof(header) || std::memcmp(header.magic, right.magic, 4) || header.plane == 0 || header.plane > 64)
				throw std::runtime_error(std::format("data {} is broken", name));
			if (header.version != right.version)
				throw std::runtime_error(std::format("data {} is from a newer GMX", name));
			return header;
		}
	}

	std::string Blocks::NameOf(std::span<const std::byte> bytes)
	{
		return std::format("{:016x}{:016x}", Hash(bytes, 0), Hash(bytes, 0x9E3779B97F4A7C15u));
	}

	bool Blocks::IsName(std::string_view name)
	{
		return name.size() == 32 && std::ranges::all_of(name, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
	}

	std::filesystem::path Blocks::PathOf(std::string_view name) const
	{
		return folder_ / name.substr(0, 2) / name.substr(2);
	}

	std::string Blocks::Store(std::span<const std::byte> bytes, std::size_t plane) const
	{
		auto name = NameOf(bytes);
		auto path = PathOf(name);
		std::error_code ignored;
		if (std::filesystem::exists(path, ignored))
			return name;

		thread_local std::vector<std::uint8_t> planes, packed;
		auto raw = Unsigned(bytes);
		if (plane > 1 && bytes.size() % plane == 0)
		{
			planes.resize(bytes.size());
			hammermesh::detail::SplitPlanes(raw.data(), planes.data(), raw.size(), plane);
			raw = planes;
		}
		else
			plane = 1;
		Header header;
		header.plane = static_cast<std::uint32_t>(plane);
		header.size = bytes.size();
		packed.resize(sizeof(header) + ZSTD_compressBound(raw.size()));
		std::memcpy(packed.data(), &header, sizeof(header));
		auto size = ZSTD_compress(packed.data() + sizeof(header), packed.size() - sizeof(header), raw.data(), raw.size(), 1);
		if (ZSTD_isError(size))
			throw std::runtime_error("data can't be packed");

		// whole or not at all: another thread, or a crash, never leaves half of one under its name
		static std::atomic<unsigned> count = 0;
		auto unfinished = path;
		unfinished += std::format(".{}.new", count++);
		std::filesystem::create_directories(path.parent_path());
		WriteFile(unfinished, std::as_bytes(std::span(packed.data(), sizeof(header) + size)));
		MoveFileOver(unfinished, path);
		return name;
	}

	std::size_t Blocks::SizeOf(std::string_view name) const
	{
		return static_cast<std::size_t>(HeaderOf(ReadFile(PathOf(name)), name).size);
	}

	void Blocks::Load(std::string_view name, std::span<std::byte> bytes) const
	{
		if (!IsName(name))
			throw std::runtime_error(std::format("{} isn't the name of any data", name));
		auto file = ReadFile(PathOf(name));
		auto header = HeaderOf(file, name);
		thread_local std::vector<std::uint8_t> planes;
		auto* out = reinterpret_cast<std::uint8_t*>(bytes.data());
		if (header.plane > 1)
		{
			planes.resize(bytes.size());
			out = planes.data();
		}
		if (header.size != bytes.size() || header.size % header.plane ||
			ZSTD_decompress(out, bytes.size(), file.data() + sizeof(header), file.size() - sizeof(header)) != bytes.size())
			throw std::runtime_error(std::format("data {} is broken", name));
		if (header.plane > 1)
			hammermesh::detail::JoinPlanes(planes.data(), reinterpret_cast<std::uint8_t*>(bytes.data()), bytes.size(), header.plane);
		if (NameOf(bytes) != name)
			throw std::runtime_error(std::format("data {} is broken", name));
	}

	void Blocks::Remove(std::string_view name) const
	{
		std::error_code ignored;
		std::filesystem::remove(PathOf(name), ignored);
	}

	std::vector<std::string> Blocks::All() const
	{
		std::vector<std::string> names;
		std::error_code error;
		for (auto& folder : std::filesystem::directory_iterator(folder_, error))
		{
			if (!folder.is_directory(error))
				continue;
			for (auto& file : std::filesystem::directory_iterator(folder.path(), error))
			{
				auto name = TextOf(folder.path().filename()) + TextOf(file.path().filename());
				if (IsName(name))
					names.push_back(std::move(name));
			}
		}
		return names;
	}
}

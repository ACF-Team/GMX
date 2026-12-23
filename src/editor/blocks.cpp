#include "editor/blocks.h"

#include "editor/files.h"

#include "hammer/hammermesh.h"

// zstd's own, which it exports with a prefix
extern "C" unsigned long long ZSTD_XXH64(const void* input, std::size_t length, unsigned long long seed);

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <memory>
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

		constexpr char Letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

		struct FreePacker
		{
			void operator()(ZSTD_CCtx* packer) const { ZSTD_freeCCtx(packer); }
		};
		struct FreeUnpacker
		{
			void operator()(ZSTD_DCtx* unpacker) const { ZSTD_freeDCtx(unpacker); }
		};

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

	std::string PackText(std::span<const std::byte> bytes, std::size_t plane)
	{
		thread_local std::vector<std::uint8_t> planes, packed;
		thread_local std::unique_ptr<ZSTD_CCtx, FreePacker> packer(ZSTD_createCCtx());
		auto raw = Unsigned(bytes);
		if (plane > 1)
		{
			planes.resize(raw.size());
			hammermesh::detail::SplitPlanes(raw.data(), planes.data(), raw.size(), plane);
			raw = planes;
		}
		// the first byte is the plane's
		packed.resize(1 + ZSTD_compressBound(raw.size()));
		packed[0] = static_cast<std::uint8_t>(plane);
		const auto size = ZSTD_compressCCtx(packer.get(), packed.data() + 1, packed.size() - 1, raw.data(), raw.size(), 1);
		if (ZSTD_isError(size))
			throw std::runtime_error("data can't be packed");
		packed.resize(1 + size);

		std::string text((packed.size() + 2) / 3 * 4, '=');
		packed.resize((packed.size() + 2) / 3 * 3);
		std::fill(packed.begin() + 1 + static_cast<std::ptrdiff_t>(size), packed.end(), std::uint8_t(0));
		std::size_t out = 0;
		for (std::size_t i = 0; i < packed.size(); i += 3)
		{
			const auto three = static_cast<unsigned>(packed[i] << 16 | packed[i + 1] << 8 | packed[i + 2]);
			for (int shift : {18, 12, 6, 0})
				text[out++] = Letters[three >> shift & 63];
		}
		// what only fills up the last three
		text.resize((1 + size) / 3 * 4 + ((1 + size) % 3 ? (1 + size) % 3 + 1 : 0));
		return text;
	}

	bool UnpackText(std::string_view text, std::span<std::byte> bytes)
	{
		thread_local std::vector<std::uint8_t> planes, packed;
		thread_local std::unique_ptr<ZSTD_DCtx, FreeUnpacker> unpacker(ZSTD_createDCtx());
		static constexpr auto Values = [] {
			std::array<std::uint8_t, 256> values{};
			values.fill(255);
			for (std::uint8_t i = 0; i < 64; ++i)
				values[static_cast<unsigned char>(Letters[i])] = i;
			return values;
		}();
		if (text.size() % 4 == 1)
			return false;
		packed.resize(text.size() / 4 * 3 + 3);
		std::size_t size = 0, i = 0;
		unsigned bad = 0;
		auto value = [&](std::size_t at) -> unsigned {
			const auto letter = Values[static_cast<unsigned char>(text[at])];
			bad |= letter;
			return letter;
		};
		for (; i + 4 <= text.size(); i += 4)
		{
			const auto three = value(i) << 18 | value(i + 1) << 12 | value(i + 2) << 6 | value(i + 3);
			packed[size++] = static_cast<std::uint8_t>(three >> 16);
			packed[size++] = static_cast<std::uint8_t>(three >> 8);
			packed[size++] = static_cast<std::uint8_t>(three);
		}
		if (i < text.size())
		{
			const auto left = text.size() - i;
			const auto three = value(i) << 18 | value(i + 1) << 12 | (left > 2 ? value(i + 2) << 6 : 0);
			packed[size++] = static_cast<std::uint8_t>(three >> 16);
			if (left > 2)
				packed[size++] = static_cast<std::uint8_t>(three >> 8);
		}
		if (bad > 63 || size < 2)
			return false;
		const std::size_t plane = packed[0];
		if (plane == 0 || bytes.size() % plane)
			return false;
		auto* out = reinterpret_cast<std::uint8_t*>(bytes.data());
		if (plane > 1)
		{
			planes.resize(bytes.size());
			out = planes.data();
		}
		if (ZSTD_decompressDCtx(unpacker.get(), out, bytes.size(), packed.data() + 1, size - 1) != bytes.size())
			return false;
		if (plane > 1)
			hammermesh::detail::JoinPlanes(planes.data(), reinterpret_cast<std::uint8_t*>(bytes.data()), bytes.size(), plane);
		return true;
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
		if (Has(name))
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
		MakeFolder(path.parent_path());
		try
		{
			WriteFile(unfinished, std::as_bytes(std::span(packed.data(), sizeof(header) + size)));
			MoveFileOver(unfinished, path);
		}
		catch (...)
		{
			DropFile(unfinished);
			throw;
		}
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

	bool Blocks::Has(std::string_view name) const
	{
		std::error_code error;
		return std::filesystem::exists(PathOf(name), error);
	}

	void Blocks::Remove(std::string_view name) const
	{
		DropFile(PathOf(name));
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

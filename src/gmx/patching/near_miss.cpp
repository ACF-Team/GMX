#include "gmx/patching/near_miss.h"

#include "gmx/platform/module.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace gmx
{
	namespace
	{
		constexpr std::size_t MostShown = 6;
		constexpr std::size_t JumpSize = 14;

		std::string Jumps(std::uintptr_t to)
		{
			return std::format(", there's a jump to {}: another mod has changed it", DescribeAddress(to));
		}
	}

	std::uintptr_t JumpTarget(std::span<const std::byte> bytes, std::uintptr_t address)
	{
		auto read = [&]<class T>(std::size_t at, T) {
			T value{};
			std::memcpy(&value, bytes.data() + at, sizeof(value));
			return value;
		};
		if (bytes.size() >= 5 && bytes[0] == std::byte{0xE9})
			return address + 5 + static_cast<std::intptr_t>(read(1, std::int32_t{}));
		if (bytes.size() >= 2 && bytes[0] == std::byte{0xEB})
			return address + 2 + static_cast<std::intptr_t>(read(1, std::int8_t{}));
		// its target is right behind it, as hooking libraries write it
		if (bytes.size() >= JumpSize && bytes[0] == std::byte{0xFF} && bytes[1] == std::byte{0x25} && read(2, std::int32_t{}) == 0)
			return static_cast<std::uintptr_t>(read(6, std::uint64_t{}));
		return 0;
	}

	std::string DescribeAddress(std::uintptr_t address)
	{
		if (auto module = platform::ModuleContaining(reinterpret_cast<const void*>(address)))
			return std::format("{}+{:#x}", module->name, address - module->base);
		return std::format("{:#x}, in no module", address);
	}

	std::string DescribeBytes(std::uintptr_t address, std::size_t count)
	{
		std::span<const std::byte> bytes(reinterpret_cast<const std::byte*>(address), count);
		std::string text = DescribeAddress(address) + " has";
		for (auto b : bytes)
			text += std::format(" {:02X}", std::to_integer<unsigned>(b));
		if (auto to = JumpTarget(bytes, address))
			text += Jumps(to);
		return text;
	}

	std::string DescribeNearest(const Signature& signature, std::span<const std::byte> range)
	{
		auto nearest = signature.FindNearest(range);
		if (!nearest)
			return "nothing like it";
		auto at = reinterpret_cast<std::uintptr_t>(range.data()) + nearest->offset;
		auto text = std::format("closest at {}, {} of {} bytes differ:", DescribeAddress(at), nearest->differences.size(), signature.Size());
		for (std::size_t i = 0; i < std::min(nearest->differences.size(), MostShown); ++i)
		{
			const auto& d = nearest->differences[i];
			text += std::format("{} +{} has {:02X} for {:02X}", i ? "," : "", d.at, std::to_integer<unsigned>(range[nearest->offset + d.at]), std::to_integer<unsigned>(d.expected));
		}
		if (nearest->differences.size() > MostShown)
			text += ", ...";
		if (auto to = JumpTarget(range.subspan(nearest->offset, std::min(range.size() - nearest->offset, JumpSize)), at))
			text += Jumps(to);
		return text;
	}
}

#pragma once

#include "gmx/memory/signature.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

// Why a pattern wasn't found, in words somebody can work with: the place that looks most like it, what's different there,
// and whether something else has put a jump there

namespace gmx
{
	/// "closest at client.dll+0x12ab40, 3 of 28 bytes differ: +4 has 90 for 48, ...", or that nothing's close. range is
	/// from a module's code
	std::string DescribeNearest(const Signature& signature, std::span<const std::byte> range);

	/// "client.dll+0x12ab40 has 48 89 5C ...", and where a jump there goes
	std::string DescribeBytes(std::uintptr_t address, std::size_t count);

	/// "engine.dll+0x1234", or the bare address outside of any module
	std::string DescribeAddress(std::uintptr_t address);

	/// Where the jump at the start of bytes goes, 0 for none: E9 rel32, EB rel8 or FF 25
	std::uintptr_t JumpTarget(std::span<const std::byte> bytes, std::uintptr_t address);
}

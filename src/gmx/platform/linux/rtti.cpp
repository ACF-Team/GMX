#include "gmx/platform/rtti.h"

#include "gmx/memory/code.h"
#include "gmx/memory/image_search.h"

#include <cctype>
#include <cxxabi.h>
#include <format>
#include <typeinfo>
#include <vector>

// Itanium C++ ABI RTTI: a vtable is offset-to-top, then its class's type_info, then the functions. A type_info is a
// vtable pointer then its mangled name, "14CServerGameDLL" for a class at namespace scope

namespace gmx::platform
{
	namespace
	{
		std::string Mangled(std::string_view className)
		{
			std::vector<std::string_view> parts;
			for (std::size_t at = 0;;)
			{
				auto next = className.find("::", at);
				parts.push_back(className.substr(at, next - at));
				if (next == std::string_view::npos)
					break;
				at = next + 2;
			}
			std::string name;
			for (auto part : parts)
				name += std::format("{}{}", part.size(), part);
			return parts.size() > 1 ? "N" + name + "E" : name;
		}

		/// The class name in a mangled type_info name, for a class at namespace scope; the mangled name otherwise
		std::string_view Unmangled(const char* name)
		{
			std::string_view text(name);
			std::size_t digits = 0;
			while (digits < text.size() && std::isdigit(static_cast<unsigned char>(text[digits])))
				++digits;
			if (digits == 0)
				return text;
			auto length = std::stoul(std::string(text.substr(0, digits)));
			if (digits + length != text.size())
				return text;
			return text.substr(digits);
		}

		/// The type_infos in image whose name is the class's
		std::vector<std::uintptr_t> FindTypeInfos(const ModuleImage& image, std::string_view className)
		{
			std::vector<std::uintptr_t> found;
			for (auto name : FindStrings(image, Mangled(className)))
			{
				for (auto* pointer : FindWords(image, name))
					found.push_back(reinterpret_cast<std::uintptr_t>(pointer - 1));
			}
			return found;
		}

		const std::type_info* TypeOf(const void* object)
		{
			if (!object)
				return nullptr;
			auto* vtable = *static_cast<const std::uintptr_t* const*>(object);
			if (!vtable)
				return nullptr;
			return reinterpret_cast<const std::type_info*>(vtable[-1]);
		}

		bool Derives(const std::type_info* type, std::string_view className)
		{
			if (!type)
				return false;
			if (Unmangled(type->name()) == className)
				return true;
			if (auto* single = dynamic_cast<const abi::__si_class_type_info*>(type))
				return Derives(single->__base_type, className);
			if (auto* multiple = dynamic_cast<const abi::__vmi_class_type_info*>(type))
			{
				for (unsigned i = 0; i < multiple->__base_count; ++i)
				{
					if (Derives(multiple->__base_info[i].__base_type, className))
						return true;
				}
			}
			return false;
		}
	}

	std::expected<const std::uintptr_t*, std::string> FindVTable(const ModuleImage& image, std::string_view className)
	{
		return FindVTable(image, className, 0);
	}

	std::expected<const std::uintptr_t*, std::string> FindVTable(const ModuleImage& image, std::string_view className,
		std::uint32_t baseOffset)
	{
		auto typeInfos = FindTypeInfos(image, className);
		if (typeInfos.empty())
			return std::unexpected(std::format("no type_info for {}", className));

		std::vector<const std::uintptr_t*> found;
		auto offsetToTop = -static_cast<std::intptr_t>(baseOffset);
		for (auto typeInfo : typeInfos)
		{
			for (auto* pointer : FindWords(image, typeInfo))
			{
				auto before = reinterpret_cast<std::uintptr_t>(pointer - 1);
				if (IsReadable(image, before, sizeof(std::intptr_t)) && ReadAt<std::intptr_t>(before) == offsetToTop)
					found.push_back(pointer + 1);
			}
		}
		if (found.size() != 1)
			return std::unexpected(std::format("{} vtables for {} at {:#x}, expected one", found.size(), className, baseOffset));
		return found.front();
	}

	std::string_view ClassNameOf(const void* object)
	{
		auto* type = TypeOf(object);
		return type ? Unmangled(type->name()) : std::string_view{};
	}

	bool DerivesFrom(const void* object, std::string_view className)
	{
		return Derives(TypeOf(object), className);
	}

	const void* CompleteObject(const void* object)
	{
		if (!object)
			return nullptr;
		auto* vtable = *static_cast<const std::intptr_t* const*>(object);
		return static_cast<const std::byte*>(object) + vtable[-2];
	}
}

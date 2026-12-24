#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Small made-up files laid out as the game's

namespace gmx::editor::fixtures
{
	/// Gone with the test
	class Folder
	{
	public:
		Folder()
		{
			static std::atomic<int> count = 0;
			path = std::filesystem::temp_directory_path() / ("gmx_content_" + std::to_string(std::random_device()()) + "_" + std::to_string(++count));
			std::filesystem::create_directories(path);
		}
		~Folder()
		{
			std::error_code error;
			std::filesystem::remove_all(path, error);
		}
		Folder(const Folder&) = delete;
		Folder& operator=(const Folder&) = delete;

		void Write(const std::string& name, std::string_view text) const
		{
			std::filesystem::create_directories((path / name).parent_path());
			std::ofstream(path / name, std::ios::binary) << text;
		}

		std::filesystem::path path;
	};

	template <class T>
	void Put(std::string& out, T value)
	{
		out.append(reinterpret_cast<const char*>(&value), sizeof(value));
	}
	inline void PutText(std::string& out, std::string_view text)
	{
		out += text;
		out += '\0';
	}

	using Files = std::vector<std::pair<std::string, std::string>>;

	/// The _dir.vpk and its _000.vpk. The first head bytes of each file are in the first one
	inline std::pair<std::string, std::string> Vpk(const Files& files, std::size_t head = 0)
	{
		std::map<std::string, std::map<std::string, std::map<std::string, std::string>>> tree;
		for (const auto& [name, data] : files)
		{
			const auto slash = name.rfind('/'), dot = name.rfind('.');
			tree[name.substr(dot + 1)][slash == name.npos ? " " : name.substr(0, slash)][name.substr(slash + 1, dot - slash - 1)] = data;
		}
		std::string list, part;
		for (const auto& [type, folders] : tree)
		{
			PutText(list, type);
			for (const auto& [folder, names] : folders)
			{
				PutText(list, folder);
				for (const auto& [name, data] : names)
				{
					PutText(list, name);
					const auto first = std::min(head, data.size());
					Put<std::uint32_t>(list, 0);
					Put(list, static_cast<std::uint16_t>(first));
					Put<std::uint16_t>(list, 0);
					Put(list, static_cast<std::uint32_t>(part.size()));
					Put(list, static_cast<std::uint32_t>(data.size() - first));
					Put<std::uint16_t>(list, 0xffff);
					list += data.substr(0, first);
					part += data.substr(first);
				}
				PutText(list, "");
			}
			PutText(list, "");
		}
		PutText(list, "");
		std::string out;
		Put<std::uint32_t>(out, 0x55aa1234);
		Put<std::uint32_t>(out, 1);
		Put(out, static_cast<std::uint32_t>(list.size()));
		return {out + list, part};
	}

	inline std::string Gma(const std::string& title, const Files& files)
	{
		std::string out = "GMAD";
		Put<std::uint8_t>(out, 3);
		Put<std::uint64_t>(out, 0);
		Put<std::uint64_t>(out, 0);
		PutText(out, "");
		PutText(out, title);
		PutText(out, "what it is");
		PutText(out, "who made it");
		Put<std::int32_t>(out, 1);
		std::uint32_t number = 0;
		for (const auto& [name, data] : files)
		{
			Put(out, ++number);
			PutText(out, name);
			Put(out, static_cast<std::int64_t>(data.size()));
			Put<std::uint32_t>(out, 0);
		}
		Put<std::uint32_t>(out, 0);
		for (const auto& [name, data] : files)
			out += data;
		Put<std::uint32_t>(out, 0);
		return out;
	}

	/// Only what's packed in it, none of it compressed
	inline std::string Bsp(const Files& files)
	{
		std::string zip, list;
		for (const auto& [name, data] : files)
		{
			const auto at = static_cast<std::uint32_t>(zip.size());
			const auto size = static_cast<std::uint32_t>(data.size());
			zip += "PK\x03\x04" + std::string(14, '\0');
			list += "PK\x01\x02" + std::string(16, '\0');
			for (auto* out : {&zip, &list})
			{
				Put(*out, size);
				Put(*out, size);
				Put(*out, static_cast<std::uint16_t>(name.size()));
				Put<std::uint16_t>(*out, 0);
			}
			zip += name + data;
			list += std::string(10, '\0');
			Put(list, at);
			list += name;
		}
		const auto listAt = static_cast<std::uint32_t>(zip.size()), listSize = static_cast<std::uint32_t>(list.size());
		zip += list + "PK\x05\x06" + std::string(4, '\0');
		Put(zip, static_cast<std::uint16_t>(files.size()));
		Put(zip, static_cast<std::uint16_t>(files.size()));
		Put(zip, listSize);
		Put(zip, listAt);
		Put<std::uint16_t>(zip, 0);
		std::string out(1036, '\0');
		const std::uint32_t start = 1036, size = static_cast<std::uint32_t>(zip.size());
		std::memcpy(out.data(), "VBSP", 4);
		std::memcpy(out.data() + 648, &start, 4);
		std::memcpy(out.data() + 652, &size, 4);
		return out + zip;
	}

	/// Only its header and key values
	inline std::string Mdl(bool isStatic, std::string_view keyValues, const std::array<float, 6>& box)
	{
		std::string out(408, '\0');
		const auto at = [&](std::size_t place, auto value) { std::memcpy(out.data() + place, &value, sizeof(value)); };
		std::memcpy(out.data(), "IDST", 4);
		at(104, box);
		at(152, std::uint32_t(isStatic ? 0x10 : 0));
		at(312, static_cast<std::uint32_t>(out.size()));
		at(316, static_cast<std::uint32_t>(keyValues.size()));
		return out + std::string(keyValues);
	}

	/// BGRA with all its mips, each of one colour
	inline std::string Vtf(int width, int height, std::uint32_t color, int mips = 1)
	{
		std::string out(80, '\0');
		const auto at = [&](std::size_t place, auto value) { std::memcpy(out.data() + place, &value, sizeof(value)); };
		std::memcpy(out.data(), "VTF", 4);
		at(4, std::uint32_t(7));
		at(8, std::uint32_t(2));
		at(12, std::uint32_t(80));
		at(16, static_cast<std::uint16_t>(width));
		at(18, static_cast<std::uint16_t>(height));
		at(24, std::uint16_t(1));
		at(52, std::int32_t(12));
		at(56, static_cast<std::uint8_t>(mips));
		at(57, std::int32_t(-1));
		at(63, std::uint16_t(1));
		for (int level = mips - 1; level >= 0; --level)
		{
			for (int i = 0; i < std::max(1, width >> level) * std::max(1, height >> level); ++i)
				Put(out, color);
		}
		return out;
	}
}

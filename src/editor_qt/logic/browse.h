#pragma once

#include "editor_qt/logic/editor.h"

#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// What the browser shows of a library

namespace gmx::editor
{
	using Names = std::unordered_set<std::string>;

	/// Every folder there is, each after the one it's in
	std::vector<std::string> FoldersOf(const std::vector<std::string>& items);

	struct BrowseChoice
	{
		/// Empty for everything
		std::string folder;
		/// Only those that aren't in one
		bool loose = false;
		SearchWords words{{}};
		/// Null ones don't matter
		const Names* used = nullptr;
		const Names* liked = nullptr;
	};
	/// In order. Used and liked ones are there too when the library doesn't have them
	std::vector<std::string_view> Browse(const std::vector<std::string>& items, const BrowseChoice& choice);

	/// Finds what a map has of a library, for any thread
	class UsedNames
	{
	public:
		UsedNames(const Editor& editor, std::size_t library);

		Names In(const Table& objects) const;

	private:
		void Add(Names& names, std::string_view name) const;

		std::size_t library_;
		/// Of each class that has any
		std::unordered_map<std::string, std::vector<std::string>> keys_;
	};

	/// The library an entity's key takes from. None for other keys
	std::optional<std::size_t> LibraryOf(FgdType type);
	/// As a library has it: "Materials\Brick\wall.vmt" is "brick/wall"
	std::string LibraryName(std::size_t library, std::string_view name);
	/// As an entity's key has it, "models/props_c17/oildrum001.mdl"
	std::string KeyValueOf(std::size_t library, FgdType type, const std::string& item);
}

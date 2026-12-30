#pragma once

// A map's recipes: their text and what their lists' columns are, out of the recipe lumps (gmxmap.h) and into them.
// Header only

#include "gmxlists.h"
#include "gmxmap.h"

#include <zstd.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace gmxrecipes
{
	/// The set of steps there is, and the newest a map can ask for. 2 has liquids, and Whole
	inline constexpr std::uint32_t Steps = 2;

	struct Recipe
	{
		std::string name;
		std::uint32_t version = 1;
		/// The oldest set it works with
		std::uint32_t steps = 1;
		/// gmxmap::Recipe's
		std::uint32_t farLevels = 0;
		std::string text;
		std::vector<gmxlists::List> shared, lists;
		/// The shared block's rows
		std::vector<gmxlists::Rows> sharedRows;
	};

	/// The lumps' bytes
	struct Lumps
	{
		std::vector<std::uint8_t> recipes, text, lists, cells, data;
	};

	/// A stretch of RECIPE_DATA. False when it can't be read
	using ReadData = std::function<bool(std::uint64_t offset, std::size_t length, std::vector<std::uint8_t>& out)>;

	/// No block is longer than this unpacked
	inline constexpr std::uint32_t MostBlock = 256u << 20;

	/// A block of RECIPE_DATA unpacked. False when it can't be read or isn't full bytes
	inline bool ReadBlock(const ReadData& read, std::uint64_t offset, std::uint32_t length, std::uint32_t full, std::vector<std::uint8_t>& block)
	{
		std::vector<std::uint8_t> packed;
		if (full > MostBlock || !read || !read(offset, length, packed) || packed.size() != length)
			return false;
		block.resize(full);
		const auto made = ZSTD_decompress(block.data(), block.size(), packed.data(), packed.size());
		return !ZSTD_isError(made) && made == block.size();
	}

	class Writer
	{
	public:
		/// name: STRINGS' index of a string. level: Zstandard's
		Writer(std::function<std::uint32_t(const std::string&)> name, int level) : name_(std::move(name)), level_(level) {}

		/// The recipe's number
		std::uint32_t Add(const Recipe& recipe)
		{
			gmxmap::Recipe record{};
			record.name = name_(recipe.name);
			record.version = recipe.version;
			record.steps = recipe.steps;
			record.farLevels = recipe.farLevels;
			record.textFirst = static_cast<std::uint32_t>(lumps_.text.size());
			record.textLength = static_cast<std::uint32_t>(recipe.text.size());
			lumps_.text.insert(lumps_.text.end(), recipe.text.begin(), recipe.text.end());
			record.sharedFirst = AddLists(recipe.shared);
			record.sharedCount = static_cast<std::uint32_t>(recipe.shared.size());
			record.listFirst = AddLists(recipe.lists);
			record.listCount = static_cast<std::uint32_t>(recipe.lists.size());
			const auto block = gmxlists::Pack(recipe.shared, recipe.sharedRows);
			record.sharedFull = static_cast<std::uint32_t>(block.size());
			const auto packed = Compress(block);
			record.sharedLength = static_cast<std::uint32_t>(packed.size());
			record.shared = AddData(packed);
			recipes_.push_back(record);
			return static_cast<std::uint32_t>(recipes_.size()) - 1;
		}

		/// A block as RECIPE_DATA has it. Any thread
		std::vector<std::uint8_t> Compress(const std::vector<std::uint8_t>& block) const
		{
			std::vector<std::uint8_t> packed(ZSTD_compressBound(block.size()));
			const auto length = ZSTD_compress(packed.data(), packed.size(), block.data(), block.size(), level_);
			packed.resize(ZSTD_isError(length) ? 0 : length);
			return packed;
		}

		/// cell: its place, recipe, base and bounds. packed: from Compress, full its length before
		void AddCell(gmxmap::RecipeCell cell, const std::vector<std::uint8_t>& packed, std::size_t full)
		{
			cell.data = AddData(packed);
			cell.dataLength = static_cast<std::uint32_t>(packed.size());
			cell.dataFull = static_cast<std::uint32_t>(full);
			cells_.push_back(cell);
		}

		Lumps Take()
		{
			std::sort(cells_.begin(), cells_.end(), [](const gmxmap::RecipeCell& a, const gmxmap::RecipeCell& b) { return KeyOf(a) < KeyOf(b); });
			auto put = [](std::vector<std::uint8_t>& out, const auto& records) {
				const auto* bytes = reinterpret_cast<const std::uint8_t*>(records.data());
				out.insert(out.end(), bytes, bytes + records.size() * sizeof(records[0]));
			};
			put(lumps_.recipes, recipes_);
			put(lumps_.lists, std::vector<gmxmap::RecipeListsHeader>{{static_cast<std::uint32_t>(lists_.size()), static_cast<std::uint32_t>(columns_.size())}});
			put(lumps_.lists, lists_);
			put(lumps_.lists, columns_);
			put(lumps_.cells, cells_);
			return std::move(lumps_);
		}

		static std::tuple<std::uint32_t, std::int32_t, std::int32_t, std::uint32_t> KeyOf(const gmxmap::RecipeCell& cell)
		{
			return {cell.level, cell.index[1], cell.index[0], cell.recipe};
		}

	private:
		std::uint32_t AddLists(const std::vector<gmxlists::List>& lists)
		{
			const auto first = static_cast<std::uint32_t>(lists_.size());
			for (const auto& list : lists)
			{
				lists_.push_back({name_(list.name), static_cast<std::uint32_t>(columns_.size()), static_cast<std::uint32_t>(list.columns.size()), 0});
				for (const auto& column : list.columns)
					columns_.push_back({name_(column.name), static_cast<std::uint32_t>(column.kind), column.step, column.of});
			}
			return first;
		}

		std::uint64_t AddData(const std::vector<std::uint8_t>& packed)
		{
			const auto at = lumps_.data.size();
			lumps_.data.insert(lumps_.data.end(), packed.begin(), packed.end());
			return at;
		}

		std::function<std::uint32_t(const std::string&)> name_;
		int level_;
		Lumps lumps_;
		std::vector<gmxmap::Recipe> recipes_;
		std::vector<gmxmap::RecipeList> lists_;
		std::vector<gmxmap::RecipeColumn> columns_;
		std::vector<gmxmap::RecipeCell> cells_;
	};

	/// What a map has, all of it checked but its squares' blocks. False with why
	inline bool Read(const std::vector<gmxmap::Recipe>& records, const std::vector<std::uint8_t>& text, const std::vector<std::uint8_t>& lists,
		const std::vector<gmxmap::RecipeCell>& cells, const std::vector<std::string>& strings, std::uint32_t materials, const ReadData& read,
		std::vector<Recipe>& out, std::string& error)
	{
		auto fail = [&](const char* why) {
			error = why;
			return false;
		};
		out.clear();
		if (records.empty())
			return cells.empty() || fail("RECIPE_CELLS without RECIPES");
		gmxmap::RecipeListsHeader header{};
		if (lists.size() < sizeof(header))
			return fail("RECIPE_LISTS is cut short");
		std::memcpy(&header, lists.data(), sizeof(header));
		if (sizeof(header) + std::uint64_t{header.listCount} * sizeof(gmxmap::RecipeList) + std::uint64_t{header.columnCount} * sizeof(gmxmap::RecipeColumn) != lists.size())
			return fail("RECIPE_LISTS isn't as long as its header says");
		std::vector<gmxmap::RecipeList> listRecords(header.listCount);
		std::vector<gmxmap::RecipeColumn> columnRecords(header.columnCount);
		if (header.listCount)
			std::memcpy(listRecords.data(), lists.data() + sizeof(header), listRecords.size() * sizeof(gmxmap::RecipeList));
		if (header.columnCount)
			std::memcpy(columnRecords.data(), lists.data() + sizeof(header) + listRecords.size() * sizeof(gmxmap::RecipeList), columnRecords.size() * sizeof(gmxmap::RecipeColumn));
		auto inside = [](std::uint64_t first, std::uint64_t count, std::size_t size) { return first + count <= size; };

		for (const auto& record : records)
		{
			Recipe recipe;
			if (record.name >= strings.size() || !inside(record.textFirst, record.textLength, text.size()) || !inside(record.sharedFirst, record.sharedCount, listRecords.size()) ||
				!inside(record.listFirst, record.listCount, listRecords.size()))
				return fail("a recipe is past its lumps");
			recipe.name = strings[record.name];
			recipe.version = record.version;
			recipe.steps = record.steps;
			recipe.farLevels = record.farLevels;
			recipe.text.assign(reinterpret_cast<const char*>(text.data()) + record.textFirst, record.textLength);
			auto take = [&](std::uint32_t first, std::uint32_t count, bool shared, std::vector<gmxlists::List>& to) {
				for (std::uint32_t l = first; l < first + count; ++l)
				{
					const auto& list = listRecords[l];
					if (list.name >= strings.size() || !inside(list.columnFirst, list.columnCount, columnRecords.size()) || !list.columnCount || list.columnCount > 32)
						return false;
					gmxlists::List made{strings[list.name], {}};
					for (std::uint32_t c = list.columnFirst; c < list.columnFirst + list.columnCount; ++c)
					{
						const auto& column = columnRecords[c];
						const auto kind = static_cast<gmxlists::Kind>(column.kind);
						if (column.name >= strings.size() || kind >= gmxlists::Kind::Count || !std::isfinite(column.step) || !(column.step > 0.0f) ||
							(kind == gmxlists::Kind::Material && !shared) || (kind == gmxlists::Kind::SharedRow && shared) || (kind == gmxlists::Kind::Sweep && shared) ||
							(kind == gmxlists::Kind::Row && column.of >= count) || (kind == gmxlists::Kind::SharedRow && column.of >= record.sharedCount))
							return false;
						made.columns.push_back({strings[column.name], kind, column.step, column.of});
					}
					to.push_back(std::move(made));
				}
				return true;
			};
			if (!take(record.sharedFirst, record.sharedCount, true, recipe.shared) || !take(record.listFirst, record.listCount, false, recipe.lists))
				return fail("a recipe's list has a column that can't be");
			std::vector<std::uint8_t> block;
			gmxlists::Bounds bounds;
			bounds.materials = materials;
			if (!ReadBlock(read, record.shared, record.sharedLength, record.sharedFull, block) ||
				!gmxlists::Unpack(recipe.shared, block.data(), block.size(), bounds, recipe.sharedRows))
				return fail("a recipe's shared lists can't be read");
			out.push_back(std::move(recipe));
		}
		for (std::size_t c = 0; c < cells.size(); ++c)
		{
			const auto& cell = cells[c];
			if (cell.recipe >= records.size() || cell.level > 24 || !std::isfinite(cell.base) || cell.dataFull > MostBlock)
				return fail("a square of RECIPE_CELLS has something that can't be");
			for (int axis = 0; axis < 3; ++axis)
			{
				if (!std::isfinite(cell.boundsMin[axis]) || !std::isfinite(cell.boundsMax[axis]))
					return fail("a square of RECIPE_CELLS has no bounds");
			}
			if (c && !(Writer::KeyOf(cells[c - 1]) < Writer::KeyOf(cell)))
				return fail("RECIPE_CELLS isn't in order");
		}
		return true;
	}
}

#pragma once

#include "editor/game_places.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Garry's Mod's files outside the game: in folders, VPKs and addons (.gma), found as the game finds them. Of files with the
// same name the one in the first place counts

namespace gmx::editor
{
	/// A list of them, for any thread. It never changes
	class GameFiles
	{
	public:
		/// Goes over all places at once. One that's as it was in before isn't read again. Null when it was stopped
		static std::shared_ptr<const GameFiles> Find(std::span<const GamePlace> places, const GameFiles* before = nullptr, std::stop_token stop = {});

		/// Kept with Save. Null when it isn't there or isn't whole
		static std::shared_ptr<const GameFiles> Load(const std::filesystem::path& path);
		/// False when it couldn't
		bool Save(const std::filesystem::path& path) const;

		std::size_t Count() const { return sorted_.size(); }
		/// Lower case with forward slashes, in order: "materials/brick/brickwall001a.vmt"
		std::string_view Name(std::size_t file) const;
		/// The first and one past the last whose names start with this
		std::pair<std::size_t, std::size_t> Under(std::string_view start) const;
		std::optional<std::size_t> Find(std::string_view name) const;

		/// The first most bytes of it. None when it can't be read
		std::optional<std::vector<std::uint8_t>> Read(std::size_t file, std::size_t most = SIZE_MAX) const;
		std::optional<std::vector<std::uint8_t>> Read(std::string_view name, std::size_t most = SIZE_MAX) const;
		std::size_t SizeOf(std::size_t file) const;
		/// Another number once the file is another
		std::uint64_t StampOf(std::size_t file) const;
		/// The file itself or what it's in
		const GamePlace& PlaceOf(std::size_t file) const;

		/// Whether both have the same files
		bool Same(const GameFiles& other) const;

	private:
		struct Entry
		{
			/// In names
			std::uint32_t name = 0;
			std::uint16_t nameSize = 0;
			/// Which of a VPK's parts. For a file on its own 1 when it's spelled in another way, that's in names after it
			std::uint16_t part = 0;
			/// The first bytes of it, in the VPK itself
			std::uint32_t head = 0;
			std::uint32_t headSize = 0;
			/// The rest. When it was written for a file on its own
			std::uint64_t at = 0;
			std::uint64_t size = 0;
		};
		struct Pack
		{
			GamePlace place;
			std::uint64_t size = 0;
			std::uint64_t time = 0;
			std::string names;
			/// In order of their names
			std::vector<Entry> entries;
		};
		using PackPtr = std::shared_ptr<const Pack>;
		struct Place
		{
			std::uint32_t pack;
			std::uint32_t entry;
		};

		static PackPtr Open(const GamePlace& place, const std::stop_token& stop);
		static bool OpenFolder(Pack& pack, const std::stop_token& stop);
		static bool OpenVpk(Pack& pack);
		static bool OpenGma(Pack& pack);
		static bool OpenMap(Pack& pack);
		static void Add(Pack& pack, std::string_view name, Entry entry);
		static std::string_view NameIn(const Pack& pack, const Entry& entry) { return std::string_view(pack.names).substr(entry.name, entry.nameSize); }
		const Entry& At(std::size_t file) const { return packs_[sorted_[file].pack]->entries[sorted_[file].entry]; }
		void Sort();

		std::vector<PackPtr> packs_;
		std::vector<Place> sorted_;
	};
}

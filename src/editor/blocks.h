#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Big arrays, in files of up to about a megabyte named after what's in them. What's the same is one file, and one that
// changed is a new one beside it

namespace gmx::editor
{
	/// Bytes packed into letters, for a word of text. plane is the size of the numbers in them, which they pack better by
	std::string PackText(std::span<const std::byte> bytes, std::size_t plane);
	/// Fills bytes from it. False when it isn't of so many
	bool UnpackText(std::string_view text, std::span<std::byte> bytes);

	class Blocks
	{
	public:
		explicit Blocks(std::filesystem::path folder) : folder_(std::move(folder)) {}

		/// 32 hex digits
		static std::string NameOf(std::span<const std::byte> bytes);
		static bool IsName(std::string_view name);

		/// The block's name. Writes nothing when it's there. plane is the size of the numbers in it, which it packs better
		/// by. Any thread, throws std::runtime_error
		std::string Store(std::span<const std::byte> bytes, std::size_t plane) const;
		/// Fills bytes, which have to be as many as are in it. Any thread, throws std::runtime_error
		void Load(std::string_view name, std::span<std::byte> bytes) const;
		/// How many bytes are in it. Throws as Load does
		std::size_t SizeOf(std::string_view name) const;

		bool Has(std::string_view name) const;
		void Remove(std::string_view name) const;
		std::vector<std::string> All() const;

	private:
		std::filesystem::path PathOf(std::string_view name) const;

		std::filesystem::path folder_;
	};
}

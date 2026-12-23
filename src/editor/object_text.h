#pragma once

#include "editor/blocks.h"
#include "editor/object.h"
#include "editor/section.h"
#include "editor/text.h"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gmx::editor
{
	/// Arrays up to this many bytes are lines anyone can read
	inline constexpr std::size_t LineArrayBytes = 1024;
	/// Up to this many they're packed in a word, bigger ones are blocks
	inline constexpr std::size_t TextArrayBytes = 262144;

	/// The text of shapes with blocks, which take reading all of them to write again. Any thread
	class ShapeTexts
	{
	public:
		struct Kept
		{
			/// So its address stays its own
			std::shared_ptr<const void> shape;
			std::string text;
			std::vector<std::string> names;
		};

		/// Null for one that isn't kept
		std::shared_ptr<const Kept> Find(const void* shape) const;
		void Keep(std::shared_ptr<const Kept> text);
		/// Lets go of the ones nothing else has any more
		void Trim();

	private:
		mutable std::mutex mutex_;
		std::unordered_map<const void*, std::shared_ptr<const Kept>> texts_;
	};

	/// As text, its big arrays put in blocks. names gets every block it has. Throws std::runtime_error
	void WriteObject(TextWriter& text, const Object& object, const Blocks& blocks, std::vector<std::string>& names, ShapeTexts& texts);
	/// The object whose first line text is at, and past it. Throws TextError or std::runtime_error
	Object ReadObject(TextReader& text, const Blocks& blocks, std::vector<std::string>& names);

	/// What's in a section, its name aside
	void WriteSection(TextWriter& text, const Section& section);
	Section ReadSection(TextReader& text, std::size_t depth);
}

#include "editor/shared_text.h"

#include <array>
#include <mutex>
#include <unordered_set>

namespace gmx::editor
{
	namespace
	{
		struct Hash
		{
			using is_transparent = void;
			std::size_t operator()(std::string_view text) const { return std::hash<std::string_view>()(text); }
		};

		struct Part
		{
			std::mutex mutex;
			std::unordered_set<std::string, Hash, std::equal_to<>> texts;
		};

		// never taken down: text outlives whatever else ends with the program
		std::array<Part, 256>& Parts()
		{
			static auto& parts = *new std::array<Part, 256>;
			return parts;
		}
	}

	const std::string& SharedText::None()
	{
		static const auto& none = *new std::string;
		return none;
	}

	const std::string* SharedText::Find(std::string_view text)
	{
		if (text.empty())
			return &None();
		const auto hash = Hash()(text);
		// what this thread asked for before, without the lock
		thread_local std::array<const std::string*, 4096> recent{};
		auto& seen = recent[hash % recent.size()];
		if (seen && *seen == text)
			return seen;
		auto& part = Parts()[(hash >> 16) % 256];
		std::scoped_lock lock(part.mutex);
		auto place = part.texts.find(text);
		if (place == part.texts.end())
			place = part.texts.emplace(text).first;
		return seen = &*place;
	}
}

#include "editor_qt/logic/sky_text.h"

#include "editor/runs.h"
#include "gmx/world/heavens.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <iterator>
#include <string_view>

namespace gmx::editor
{
	namespace
	{
		bool IsOfSky(const ObjectPtr& object)
		{
			constexpr std::array<std::string_view, 3> Others{"light_environment", "env_sun", "env_skypaint"};
			if (!object || !object->entity)
				return false;
			const std::string& name = object->entity->classname;
			return std::ranges::contains(world::HeavenKinds, name, world::ClassOf) || std::ranges::contains(Others, name);
		}

		void Write(std::string& out, std::string_view key, std::string_view value)
		{
			// a quote would end it
			if (key.find_first_of("\"\n") == key.npos && value.find_first_of("\"\n") == value.npos)
				out += std::format("\"{}\" \"{}\"\n", key, value);
		}
	}

	std::optional<std::string> SkyText::Update(const Table& objects)
	{
		found_.resize(Table::BucketCount);
		std::vector<std::size_t> others;
		for (std::size_t b = 0; b < Table::BucketCount; ++b)
		{
			if (!seen_.Shares(objects, b))
				others.push_back(b);
		}
		std::atomic<bool> changed = !text_;
		ForEach(others.size(), 16, others.size() > 64 ? Threads::All : Threads::One, [&](std::size_t i) {
			Table::Bucket now;
			std::ranges::copy_if(objects.At(others[i]), std::back_inserter(now), IsOfSky);
			if (now == found_[others[i]])
				return;
			found_[others[i]] = std::move(now);
			changed = true;
		});
		seen_ = objects;
		if (!changed)
			return std::nullopt;
		std::string text;
		auto add = [&](const ObjectPtr& object) {
			text += "{\n";
			Write(text, "classname", object->entity->classname.Str());
			const auto &origin = object->placement.origin, &angles = object->placement.angles;
			Write(text, "origin", std::format("{} {} {}", origin.x, origin.y, origin.z));
			Write(text, "angles", std::format("{} {} {}", angles.x, angles.y, angles.z));
			bool named = false;
			for (const auto& [key, value] : object->entity->settings)
			{
				if (key == "classname" || key == "origin" || key == "angles")
					continue;
				named = named || key == "targetname";
				Write(text, key.Str(), value.Str());
			}
			if (!named && !object->name.empty())
				Write(text, "targetname", object->name.Str());
			text += "}\n";
		};
		for (const auto& bucket : found_)
			std::ranges::for_each(bucket, add);
		if (text_ == text)
			return std::nullopt;
		text_ = text;
		return text;
	}
}

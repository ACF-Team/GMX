#include "editor_qt/logic/sky_text.h"

#include <algorithm>
#include <array>
#include <format>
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
			return name.starts_with("gmx_") || std::ranges::contains(Others, name);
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
		bool changed = !text_;
		for (std::size_t b = 0; b < Table::BucketCount && !changed; ++b)
		{
			if (seen_.Shares(objects, b))
				continue;
			const auto &was = seen_.At(b), &is = objects.At(b);
			// only those that aren't in both
			auto other = [](const Table::Bucket& in, const Table& than) {
				return std::ranges::any_of(in, [&](const ObjectPtr& object) { return IsOfSky(object) && than.Find(object->id) != object; });
			};
			changed = other(was, objects) || other(is, seen_);
		}
		seen_ = objects;
		if (!changed)
			return std::nullopt;
		std::string text;
		objects.ForEach([&](const ObjectPtr& object) {
			if (!IsOfSky(object))
				return;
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
		});
		if (text_ == text)
			return std::nullopt;
		text_ = text;
		return text;
	}
}

#include "editor_qt/logic/browse.h"

#include "editor/game_sounds.h"

#include "gmx/world/vmt.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		bool Before(std::string_view a, std::string_view b)
		{
			// what's in a folder comes right after it
			return std::ranges::lexicographical_compare(a, b, [](char x, char y) { return (x == '/' ? '\0' : x) < (y == '/' ? '\0' : y); });
		}
	}

	std::optional<std::size_t> LibraryOf(FgdType type)
	{
		switch (type)
		{
		case FgdType::Material:
		case FgdType::Sprite:
		case FgdType::Decal:
			return 0;
		case FgdType::Studio:
			return 1;
		case FgdType::Sound:
			return 3;
		default:
			return std::nullopt;
		}
	}

	std::vector<std::string> FoldersOf(const std::vector<std::string>& items)
	{
		std::vector<std::string> folders;
		std::unordered_set<std::string_view> seen;
		for (const std::string_view item : items)
		{
			for (auto end = item.rfind('/'); end != item.npos && end > 0; end = item.rfind('/', end - 1))
			{
				// with it the ones it's in are there already
				if (!seen.insert(item.substr(0, end)).second)
					break;
				folders.emplace_back(item.substr(0, end));
			}
		}
		std::ranges::sort(folders, Before);
		return folders;
	}

	std::vector<std::string_view> Browse(const std::vector<std::string>& items, const BrowseChoice& choice)
	{
		std::vector<std::string_view> shown;
		const auto fits = [&](const std::string& item) {
			return (choice.folder.empty() || (item.size() > choice.folder.size() && item[choice.folder.size()] == '/' && item.starts_with(choice.folder))) &&
				(!choice.loose || !item.contains('/')) && (!choice.used || choice.used->contains(item)) && (!choice.liked || choice.liked->contains(item)) && choice.words.In(item);
		};
		if (const auto* few = choice.used ? choice.used : choice.liked)
		{
			for (const auto& item : *few)
			{
				if (fits(item))
					shown.emplace_back(item);
			}
			std::ranges::sort(shown);
			return shown;
		}
		for (const auto& item : items)
		{
			if (fits(item))
				shown.emplace_back(item);
		}
		return shown;
	}

	std::string LibraryName(std::size_t library, std::string_view name)
	{
		if (library == 2)
			return std::string(name);
		if (library == 3)
		{
			// one without a file's end is a sound script's
			auto file = SoundFile(name);
			return file.ends_with(".wav") || file.ends_with(".mp3") || file.ends_with(".ogg") ? file : std::string(name);
		}
		auto item = world::Normalized(name);
		item.erase(0, std::min(item.find_first_not_of('/'), item.size()));
		for (const std::string_view start : {"materials/", "models/"})
		{
			if ((start == "models/") == (library == 1) && item.starts_with(start))
				item.erase(0, start.size());
		}
		if (library == 0 && (item.ends_with(".vmt") || item.ends_with(".spr")))
			item.resize(item.size() - 4);
		return item;
	}

	std::string KeyValueOf(std::size_t library, FgdType type, const std::string& item)
	{
		if (library == 1)
			return "models/" + item;
		return type == FgdType::Sprite ? item + ".vmt" : item;
	}

	UsedNames::UsedNames(const Editor& editor, std::size_t library) : library_(library)
	{
		for (const auto& [classname, info] : editor.entities.All())
		{
			for (const auto& key : info.keys)
			{
				if (LibraryOf(key.type) == library)
					keys_[classname].push_back(key.name);
			}
		}
	}

	void UsedNames::Add(Names& names, std::string_view name) const
	{
		if (!name.empty())
			names.insert(LibraryName(library_, name));
	}

	Names UsedNames::In(const Table& objects) const
	{
		Names names;
		// many objects have the same ones
		std::unordered_set<const void*> seen;
		const auto addSettings = [&](const Settings& settings) {
			for (const auto& [key, value] : settings)
			{
				const auto lowered = Lowered(key.Str());
				if ((library_ == 0 && lowered.contains("material")) || (library_ == 1 && lowered == "model"))
					Add(names, value.Str());
			}
		};
		std::string last;
		objects.ForEach([&](const ObjectPtr& object) {
			if (const auto* mesh = std::get_if<MeshPtr>(&object->shape); mesh && *mesh && library_ == 0)
			{
				for (const auto& material : (*mesh)->materials)
				{
					if (material != last)
						Add(names, material);
					last = material;
				}
			}
			else if (const auto* curve = std::get_if<CurvePtr>(&object->shape); curve && *curve && library_ == 0)
			{
				for (const auto& material : (*curve)->materials)
					Add(names, material.Str());
			}
			else if (const auto* copies = std::get_if<CopiesPtr>(&object->shape); copies && *copies && library_ == 1)
				Add(names, (*copies)->model);
			if (object->settings && seen.insert(object->settings.get()).second)
				addSettings(*object->settings);
			if (!object->entity)
				return;
			const auto& entity = *object->entity;
			if (library_ == 2)
				return Add(names, entity.classname.Str());
			const auto known = keys_.find(entity.classname.Str());
			for (const auto& [key, value] : entity.settings)
			{
				const auto& text = value.Str();
				const bool typed = known != keys_.end() && std::ranges::contains(known->second, key.Str());
				// what no FGD says of a key its value does
				const bool looks = library_ == 0 ? text.ends_with(".vmt") : library_ == 1 ? text.ends_with(".mdl") : text.ends_with(".wav") || text.ends_with(".mp3");
				if (typed || looks)
					Add(names, text);
			}
		});
		return names;
	}
}

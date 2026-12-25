#include "editor/packing.h"

#include "editor/files.h"

#include "gmx/world/keyvalue_text.h"
#include "gmx/world/vmt.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		constexpr std::string_view SectionName = "packed", KeyName = "file";
		constexpr std::string_view SkySides[] = {"up", "dn", "lf", "rt", "ft", "bk"};

		std::string_view TextIn(const std::vector<std::uint8_t>& bytes)
		{
			return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
		}

		/// Goes from one file to those it names
		class Finder
		{
		public:
			explicit Finder(const GameFiles& files) : files_(files) {}

			bool Add(const std::string& name)
			{
				const auto file = files_.Find(name);
				if (!file)
					return false;
				if (!seen_.insert(*file).second)
					return true;
				const auto origin = OriginOf(files_.PlaceOf(*file));
				if (origin == Origin::Addon)
					found.files.push_back(*file);
				else if (origin == Origin::OtherGame)
					found.others.push_back(*file);
				if (name.ends_with(".vmt"))
					AddOfMaterial(*file, name);
				else if (name.ends_with(".mdl"))
					AddOfModel(*file, name);
				return true;
			}

			FilesToPack found;

		private:
			void AddNamed(const world::KeyValueNode& node)
			{
				for (const auto& child : node.children)
				{
					AddNamed(child);
					if (child.value.empty() || world::Normalized(child.key) == "$surfaceprop")
						continue;
					auto value = world::Normalized(child.value);
					if (value.ends_with(".vmt") && value.starts_with("materials/"))
					{
						Add(value);
						continue;
					}
					if (value.ends_with(".vtf"))
						value.resize(value.size() - 4);
					Add("materials/" + value + ".vtf");
					Add("materials/" + value + ".hdr.vtf");
					// one drawn from below or far away
					if (child.key.starts_with('$') && child.key.size() > 9 && world::Normalized(child.key).ends_with("material"))
						Add("materials/" + value + ".vmt");
				}
			}

			void AddOfMaterial(std::size_t file, const std::string& name)
			{
				if (const auto bytes = files_.Read(file))
					AddNamed(world::ParseKeyValueTree(TextIn(*bytes)));
				// a sky's other sides
				constexpr std::string_view skies = "materials/skybox/";
				const auto stem = std::string_view(name).substr(0, name.size() - 4);
				if (!name.starts_with(skies) || stem.size() < skies.size() + 3 || !std::ranges::contains(SkySides, stem.substr(stem.size() - 2)))
					return;
				for (const auto side : SkySides)
					Add(std::string(stem.substr(0, stem.size() - 2)) + std::string(side) + ".vmt");
			}

			void AddOfModel(std::size_t file, const std::string& name)
			{
				const auto stem = name.substr(0, name.size() - 4);
				for (const char* end : {".vvd", ".phy", ".ani", ".dx90.vtx", ".dx80.vtx", ".sw.vtx", ".vtx"})
					Add(stem + end);
				if (const auto phy = files_.Find(stem + ".phy"))
					AddPieces(*phy);
				const auto bytes = files_.Read(file);
				// studiohdr_t
				constexpr std::size_t headerSize = 408, textures = 204, folders = 212, included = 336, block = 348;
				if (!bytes || bytes->size() < headerSize || std::memcmp(bytes->data(), "IDST", 4) != 0)
					return;
				const auto at = [&](std::size_t place) {
					std::int32_t value = 0;
					if (place <= bytes->size() - sizeof(value))
						std::memcpy(&value, bytes->data() + place, sizeof(value));
					return value;
				};
				const auto text = [&](std::int64_t place) {
					const auto all = TextIn(*bytes);
					if (place <= 0 || place >= static_cast<std::int64_t>(all.size()))
						return std::string();
					const auto rest = all.substr(static_cast<std::size_t>(place));
					return world::Normalized(rest.substr(0, std::min<std::size_t>(rest.find('\0'), 260)));
				};
				/// Each entry of a list: where it is
				const auto each = [&](std::size_t list, std::size_t size, auto fn) {
					const std::int64_t count = at(list), first = at(list + 4);
					for (std::int64_t i = 0; i < count && first > 0 && first + (i + 1) * static_cast<std::int64_t>(size) <= static_cast<std::int64_t>(bytes->size()); ++i)
						fn(first + i * static_cast<std::int64_t>(size));
				};
				std::vector<std::string> places;
				each(folders, 4, [&](std::int64_t entry) { places.push_back(text(at(static_cast<std::size_t>(entry)))); });
				each(textures, 64, [&](std::int64_t entry) {
					const auto material = text(entry + at(static_cast<std::size_t>(entry)));
					for (const auto& place : places)
					{
						if (Add("materials/" + place + material + ".vmt"))
							break;
					}
				});
				each(included, 8, [&](std::int64_t entry) { Add(text(entry + at(static_cast<std::size_t>(entry) + 4))); });
				if (const auto animations = text(at(block)); !animations.empty())
					Add(animations);
			}

			/// What it breaks into
			void AddPieces(std::size_t phy)
			{
				const auto bytes = files_.Read(phy);
				if (!bytes)
					return;
				const auto all = TextIn(*bytes);
				constexpr std::string_view key = "\"model\" \"";
				for (auto at = all.find(key); at != all.npos; at = all.find(key, at + 1))
				{
					const auto rest = all.substr(at + key.size());
					auto piece = world::Normalized(rest.substr(0, std::min<std::size_t>(rest.find('"'), 260)));
					if (!piece.starts_with("models/"))
						piece = "models/" + piece;
					Add(piece.ends_with(".mdl") ? piece : piece + ".mdl");
				}
			}

			const GameFiles& files_;
			std::set<std::size_t> seen_;
		};

		template <class S>
		S* Find(S& settings)
		{
			const auto found = std::ranges::find_if(settings.sections, [](const Section& section) { return section.name == SectionName; });
			return found != settings.sections.end() ? &*found : nullptr;
		}
	}

	Origin OriginOf(const GamePlace& place)
	{
		if (!place.addon.empty() || place.kind == GamePlace::Kind::Gma || place.kind == GamePlace::Kind::Map)
			return Origin::Addon;
		const bool folder = place.kind == GamePlace::Kind::Folder;
		const auto name = SlashedOf((folder ? place.path : place.path.parent_path()).filename());
		if (name == "garrysmod")
			return folder ? Origin::Addon : Origin::Game;
		return name == "sourceengine" || name == "platform" ? Origin::Game : Origin::OtherGame;
	}

	std::vector<std::string> PackedIn(const Section& settings)
	{
		std::vector<std::string> files;
		if (const auto* section = Find(settings))
		{
			for (const auto& [key, value] : section->values)
			{
				if (key == KeyName)
					files.push_back(value.Str());
			}
		}
		return files;
	}

	bool IsPacked(const Section& settings, std::string_view file)
	{
		const auto* section = Find(settings);
		return section && std::ranges::any_of(section->values, [&](const auto& each) { return each.second == file; });
	}

	void SetPacked(Section& settings, std::string_view file, bool packed)
	{
		if (IsPacked(settings, file) == packed)
			return;
		if (!Find(settings))
			settings.sections.push_back({SectionName, {}, {}});
		auto& section = *Find(settings);
		if (!packed)
		{
			std::erase_if(section.values, [&](const auto& each) { return each.second == file; });
			if (section.values.empty() && section.sections.empty())
				std::erase_if(settings.sections, [](const Section& each) { return each.name == SectionName; });
			return;
		}
		const auto place = std::ranges::upper_bound(section.values, file, {}, [](const auto& each) -> std::string_view { return each.second.Str(); });
		section.values.insert(place, {SharedText(KeyName), SharedText(file)});
	}

	FilesToPack FindFilesToPack(const GameFiles& files, std::span<const std::string> marked)
	{
		Finder finder(files);
		for (const auto& name : marked)
		{
			if (!finder.Add(name))
				finder.found.missing.push_back(name);
		}
		std::ranges::sort(finder.found.files);
		std::ranges::sort(finder.found.others);
		return std::move(finder.found);
	}
}

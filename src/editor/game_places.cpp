#include "editor/game_places.h"

#include "editor/files.h"

#include "gmx/world/keyvalue_text.h"

#include <algorithm>
#include <set>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		namespace fs = std::filesystem;

		std::vector<fs::path> FilesIn(const fs::path& folder, std::string_view end)
		{
			std::vector<fs::path> found;
			std::error_code error;
			for (fs::directory_iterator at(folder, error), last; !error && at != last; at.increment(error))
			{
				if (SlashedOf(at->path().filename()).ends_with(end))
					found.push_back(at->path());
			}
			std::ranges::sort(found);
			return found;
		}

		world::KeyValueNode ReadKeyValues(const fs::path& path)
		{
			try
			{
				const auto root = world::ParseKeyValueTree(ReadFile(path));
				return root.children.empty() ? world::KeyValueNode() : root.children[0];
			}
			catch (const FileProblem&)
			{
				return {};
			}
		}
	}

	std::vector<GamePlace> PlacesOf(const fs::path& game)
	{
		using Kind = GamePlace::Kind;
		std::vector<GamePlace> places;
		std::error_code error;
		const auto own = game / "garrysmod";
		auto add = [&](const fs::path& folder) {
			for (auto& pack : FilesIn(folder, "_dir.vpk"))
			{
				if (pack.filename() != "fallbacks_dir.vpk")
					places.push_back({std::move(pack), Kind::Vpk});
			}
			if (fs::is_directory(folder, error))
				places.push_back({folder, Kind::Folder});
		};
		add(own);
		for (auto& addon : FilesIn(own / "addons", ""))
		{
			const auto name = SlashedOf(addon.filename());
			if (fs::is_directory(addon, error) && !name.starts_with('.'))
				places.push_back({std::move(addon), Kind::Folder, name});
			else if (name.ends_with(".gma"))
				places.push_back({std::move(addon), Kind::Gma, name});
		}
		std::set<std::string> off;
		for (const auto& each : ReadKeyValues(own / "cfg/addonnomount.txt").children)
			off.insert(each.value);
		for (const auto& addon : FilesIn(game / "../../workshop/content/4000", ""))
		{
			const auto id = SlashedOf(addon.filename());
			if (off.contains(id))
				continue;
			for (auto& pack : FilesIn(addon, ".gma"))
				places.push_back({std::move(pack), Kind::Gma, id});
		}
		add(game / "sourceengine");
		add(game / "platform");
		for (const auto& mount : ReadKeyValues(own / "cfg/mount.cfg").children)
		{
			auto folder = mount.value;
			std::ranges::replace(folder, '\\', '/');
			add(PathOf(folder));
		}
		constexpr std::pair<const char*, const char*> depots[] = {{"cstrike", "Counter-Strike Source/cstrike"}, {"dod", "Day of Defeat Source/dod"}, {"ep2", "Half-Life 2/ep2"},
			{"episodic", "Half-Life 2/episodic"}, {"hl2", "Half-Life 2/hl2"}, {"hl2mp", "Half-Life 2 Deathmatch/hl2mp"}, {"lostcoast", "Half-Life 2/lostcoast"},
			{"portal", "Portal/portal"}, {"tf", "Team Fortress 2/tf"}};
		const auto mounted = ReadKeyValues(own / "cfg/mountdepots.txt");
		for (const auto& [name, folder] : depots)
		{
			if (mounted.Number(name).value_or(0.0) != 0.0)
				add(game / ".." / folder);
		}
		// stands in for what no mounted game has
		if (auto fallbacks = own / "fallbacks_dir.vpk"; fs::exists(fallbacks, error))
			places.push_back({std::move(fallbacks), Kind::Vpk});
		// one mounted in two ways
		std::set<fs::path> seen;
		std::erase_if(places, [&](const GamePlace& place) { return !seen.insert(place.path.lexically_normal()).second; });
		return places;
	}
}

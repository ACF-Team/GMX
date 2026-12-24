#include "editor/game_sounds.h"

#include "gmx/world/keyvalue_text.h"
#include "gmx/world/vmt.h"

#include <algorithm>

namespace gmx::editor
{
	namespace
	{
		constexpr std::size_t LongestScript = std::size_t(1) << 24;

		const world::KeyValueNode* FirstWave(const world::KeyValueNode& sound)
		{
			if (const auto* wave = sound.Child("wave"))
				return wave;
			const auto* any = sound.Child("rndwave");
			return any ? any->Child("wave") : nullptr;
		}
	}

	std::string SoundFile(std::string_view name)
	{
		// engine's PSkipSoundChars
		name.remove_prefix(std::min(name.find_first_not_of("*?!#><^@)}$"), name.size()));
		auto file = world::Normalized(name);
		file.erase(0, std::min(file.find_first_not_of('/'), file.size()));
		return file;
	}

	GameSounds ReadGameSounds(const GameFiles& files)
	{
		GameSounds sounds;
		const auto [first, last] = files.Under("scripts/");
		for (auto i = first; i < last; ++i)
		{
			// game_sounds.txt, npc_sounds_zombie.txt, level_sounds_music.txt
			const auto name = files.Name(i);
			if (!name.ends_with(".txt") || !name.contains("sounds") || name.contains("manifest") || name.contains("soundscape"))
				continue;
			const auto bytes = files.Read(i, LongestScript);
			if (!bytes)
				continue;
			for (const auto& sound : world::ParseKeyValueTree({reinterpret_cast<const char*>(bytes->data()), bytes->size()}).children)
			{
				if (const auto* wave = sound.block ? FirstWave(sound) : nullptr)
					sounds.try_emplace(sound.key, SoundFile(wave->value));
			}
		}
		return sounds;
	}
}

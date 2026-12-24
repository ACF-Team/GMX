#pragma once

#include "editor/game_files.h"

#include <map>
#include <optional>
#include <string>

namespace gmx::editor
{
	/// Sound scripts' sounds, by their names as they're written, and the first file each plays: "ambient/rain.wav"
	using GameSounds = std::map<std::string, std::string>;
	GameSounds ReadGameSounds(const GameFiles& files);

	/// How a sound is played is before its name, "*#music/a.mp3". Where it is among the files
	std::string SoundFile(std::string_view name);
}

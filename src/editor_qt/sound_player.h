#pragma once

#include <QString>

#include <cstdint>
#include <memory>
#include <vector>

namespace gmx::editor
{
	/// Plays one sound at a time with what Windows has for it. Elsewhere it plays nothing
	class SoundPlayer
	{
	public:
		/// Sounds are put in a file there while they play
		explicit SoundPlayer(QString folder);
		~SoundPlayer();

		/// type is its file's: "wav" or "mp3". In place of the one that's playing. False when it can't be played
		bool Play(const std::vector<std::uint8_t>& sound, const QString& type);
		void Stop();
		bool IsPlaying() const;
		/// From 0 to 1
		void SetVolume(double volume);

	private:
		struct Player;
		void RemoveFiles();

		QString folder_;
		double volume_ = 0.5;
		int count_ = 0;
		std::vector<QString> files_;
		std::unique_ptr<Player> player_;
	};
}

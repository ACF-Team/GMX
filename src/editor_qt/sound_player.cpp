#include "editor_qt/sound_player.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLibrary>

#include <utility>

#ifdef Q_OS_WIN
#include <windows.h>

#include <mfplay.h>
#endif

namespace gmx::editor
{
#ifdef Q_OS_WIN
	struct SoundPlayer::Player
	{
		explicit Player(IMFPMediaPlayer* player) : player(player) {}
		~Player()
		{
			player->Shutdown();
			player->Release();
		}

		IMFPMediaPlayer* player;
	};
#else
	struct SoundPlayer::Player
	{
	};
#endif

	SoundPlayer::SoundPlayer(QString folder) : folder_(std::move(folder))
	{
		// what others left. One that's playing can't be removed
		for (const auto& left : QDir(folder_).entryList({"playing*"}, QDir::Files))
			QFile::remove(folder_ + "/" + left);
	}

	SoundPlayer::~SoundPlayer()
	{
		player_.reset();
		RemoveFiles();
	}

	void SoundPlayer::RemoveFiles()
	{
		// the last one can still be open for a moment
		std::erase_if(files_, [](const QString& file) { return QFile::remove(file) || !QFile::exists(file); });
	}

	void SoundPlayer::Stop()
	{
#ifdef Q_OS_WIN
		if (player_)
		{
			player_->player->Stop();
			player_->player->ClearMediaItem();
		}
#endif
		RemoveFiles();
	}

	bool SoundPlayer::Play(const std::vector<std::uint8_t>& sound, const QString& type)
	{
		Stop();
#ifdef Q_OS_WIN
		QDir().mkpath(folder_);
		QFile file(QString("%1/playing%2_%3.%4").arg(folder_).arg(QCoreApplication::applicationPid()).arg(++count_).arg(type));
		files_.push_back(file.fileName());
		if (!file.open(QIODevice::WriteOnly) || file.write(reinterpret_cast<const char*>(sound.data()), static_cast<qint64>(sound.size())) != static_cast<qint64>(sound.size()))
			return false;
		file.close();
		// one for all of them, letting go of it takes a fifth of a second
		if (!player_)
		{
			// some Windows come without it
			const auto make = reinterpret_cast<decltype(&MFPCreateMediaPlayer)>(QLibrary::resolve("mfplay", "MFPCreateMediaPlayer"));
			IMFPMediaPlayer* player = nullptr;
			if (!make || FAILED(make(nullptr, FALSE, 0, nullptr, nullptr, &player)) || !player)
				return false;
			player_ = std::make_unique<Player>(player);
		}
		auto* player = player_->player;
		IMFPMediaItem* item = nullptr;
		if (FAILED(player->CreateMediaItemFromURL(QDir::toNativeSeparators(file.fileName()).toStdWString().c_str(), TRUE, 0, &item)) || !item)
			return false;
		const bool set = SUCCEEDED(player->SetMediaItem(item));
		item->Release();
		player->SetVolume(static_cast<float>(volume_));
		return set && SUCCEEDED(player->Play());
#else
		(void)sound;
		(void)type;
		return false;
#endif
	}

	bool SoundPlayer::IsPlaying() const
	{
#ifdef Q_OS_WIN
		MFP_MEDIAPLAYER_STATE state = MFP_MEDIAPLAYER_STATE_EMPTY;
		return player_ && SUCCEEDED(player_->player->GetState(&state)) && state == MFP_MEDIAPLAYER_STATE_PLAYING;
#else
		return false;
#endif
	}

	void SoundPlayer::SetVolume(double volume)
	{
		volume_ = volume;
#ifdef Q_OS_WIN
		if (player_)
			player_->player->SetVolume(static_cast<float>(volume_));
#endif
	}
}

#pragma once

#include "editor_qt/logic/camera.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

class QProcess;
class QTimer;

namespace gmx::editor
{
	/// Compiles a map into the game with gmxbsp and plays it there, in the game that's open or one it opens
	class GamePlayer : public QObject
	{
	public:
		struct Order
		{
			/// The .gmxmap, saved
			std::filesystem::path map;
			bool play = true;
			bool fast = false;
			/// Where to spawn, none for the map's own place
			std::optional<Camera> camera;
		};

		/// game is Garry's Mod's folder
		GamePlayer(QString game, QString program, QObject* parent);
		~GamePlayer() override;

		void Start(Order order);
		/// The compiled map from before stays
		void Stop();
		bool Busy() const { return busy_; }
		/// What to say while it's busy: "Compiling "town" 0:12"
		QString Doing() const;

		/// What it's doing changed
		std::function<void()> changed;
		/// The compiled map, once it's in place
		std::function<void(const std::filesystem::path& bsp)> made;
		std::function<void(const QString& error)> failed;
		/// Doesn't take the screen from what's in front
		bool background = false;

		/// "my town" is my_town, as a map is told to the game
		static std::string GameName(const std::filesystem::path& map);
		/// Where the game has or will have it: an addon's maps folder when it's in one already, else its own
		std::filesystem::path PlaceOf(const std::filesystem::path& map) const;

	private:
		void Finish(bool right);
		/// Into place once the game lets go of the one before
		void Place();
		void Play();
		void End(const QString& error = {});
		bool GameRuns() const;
		/// False when it doesn't take them
		void Tell(const QString& lines, std::function<void(bool)> then);
		void ShowGame() const;

		QString game_;
		QString program_;
		QProcess* process_;
		QTimer* second_;
		QElapsedTimer since_;
		Order order_;
		std::filesystem::path folder_;
		QString step_;
		std::string last_;
		bool busy_ = false;
		bool stopped_ = false;
		/// The game was told to close its map
		bool closing_ = false;
		int tries_ = 0;
	};
}

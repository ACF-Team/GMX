#pragma once

#include "editor/map_file.h"
#include "editor_qt/logic/editor.h"

#include <QObject>
#include <QString>

#include <functional>
#include <future>
#include <memory>

class QProcess;
class QTimer;

namespace gmx::editor
{
	/// Compiles the open map as it is, saved or not, each time it changed, for the views to show. gmxbsp does it on its own,
	/// from a copy in a temporary folder. Not for big maps, which take it too long
	class LevelMaker : public QObject
	{
	public:
		static constexpr std::size_t MostObjects = Editor::MostLive;

		/// Null when gmxbsp isn't beside the editor
		static std::unique_ptr<LevelMaker> Make(Editor& editor, const QString& game);
		~LevelMaker() override;

		/// A compiled map that shows the open one, ours to remove once the next one's there
		std::function<void(const std::filesystem::path& file)> made;
		/// What gmxbsp said was wrong
		std::function<void(const QString& error)> failed;

		/// The open map changed, or it's another one. False for one that's too big
		bool Want();
		bool Working() const { return busy_; }
		/// What the last compiled map was made from
		const Table& Objects() const { return objects_; }

	private:
		LevelMaker(Editor& editor, const QString& game, const QString& program);
		void Start();
		void Compile();
		void Finish(bool right);

		Editor& editor_;
		QString game_;
		QString program_;
		std::filesystem::path folder_;
		std::unique_ptr<MapFile> copy_;
		Table objects_;
		std::future<void> saving_;
		QTimer* wait_;
		QProcess* process_;
		bool busy_ = false;
		bool again_ = false;
		int count_ = 0;
	};
}

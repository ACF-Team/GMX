#pragma once

#include "editor_qt/logic/live_meshes.h"
#include "editor_qt/logic/view_picture.h"

#include <QString>

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>

class QWindow;

namespace gmx::editor_view
{
	class Renderer;
}

namespace gmx::editor
{
	/// The game's renderer for the views (editor_view/view_api.h). It's there until the program ends once it's started
	class GameViews
	{
	public:
		/// Garry's Mod where Steam has it, empty for nowhere
		static QString FindGame();
		/// Null with why in error when it can't be started
		static std::unique_ptr<GameViews> Start(const QString& game, const QString& log, QString& error);
		~GameViews();

		std::unique_ptr<ViewPicture> Make();
		MeshTarget& Meshes();
		/// Of its texture, 0 0 for one that isn't there
		std::pair<int, int> MaterialSize(const std::string& material);
		/// The compiled map the views draw, empty for none. ours: it's removed once there's another
		void SetLevel(const std::filesystem::path& file, bool ours = false);
		/// The open map's entities for the sky and sun, in place of the compiled one's
		void SetEntities(const std::string& text);
		/// Different once the views have another one
		int LevelNumber() const;

	private:
		explicit GameViews(editor_view::Renderer& renderer);

		class Target;

		editor_view::Renderer& renderer_;
		std::unique_ptr<Target> meshes_;
		std::map<std::string, std::pair<int, int>> sizes_;
		/// The renderer's own, never shown
		std::unique_ptr<QWindow> window_;
	};
}

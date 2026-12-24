#pragma once

#include "editor_qt/logic/browse.h"

#include <QWidget>

#include <array>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

class QTimer;

namespace gmx::editor
{
	class Application;

	/// A library's folders and what's in them
	class Browser : public QWidget
	{
	public:
		Browser(Application& app, QWidget* parent);
		~Browser() override;

		std::string State() const;
		void Read(const std::string& state);
		void Tell(Editor::What what);

		std::size_t Library() const { return library_; }
		/// Another one
		void Show(std::size_t library);
		void Search(const std::string& text);
		/// Opens the folder it's in and goes to it
		void GoTo(const std::string& item);

		/// Only ones from the map, only favorites
		bool inMap = false;
		bool favorite = false;
		/// After one of those changed
		void Fill();

		/// Called for one that's clicked, in place of making it the one tools use. Null for that
		std::function<void(const std::string& item)> choose;
		/// The one marked while there's something to call
		std::string chosen;
		/// Called for a double click then
		std::function<void()> chooseLast;

	protected:
		void resizeEvent(QResizeEvent*) override;

	private:
		class Folders;
		class Items;

		void FillFolders();
		/// False while it's still being looked at
		bool FindUsed();
		Names Liked() const;
		std::string& Folder() { return folders_[library_]; }
		const std::string& Picked() const;

		Application& app_;
		std::size_t library_ = 0;
		/// "All", "In This Map", "Favorites" or a folder, one for each library
		std::array<std::string, 4> folders_;
		/// "All" while there's no such folder
		std::string shown_;
		/// Those of the library, and which of them show what's in them
		std::vector<std::string> all_;
		std::set<std::string> open_;
		std::shared_ptr<const std::vector<std::string>> items_;
		std::string search_;
		std::shared_ptr<const Names> used_;
		std::shared_ptr<const Names> liked_;
		/// Whether what's used is of another map or library
		bool stale_ = true;
		Folders* tree_;
		Items* list_;
		QTimer* again_;
		/// Of maps and libraries looked through
		int count_ = 0;
		/// Whether that thread still is
		bool busy_ = false;
		std::jthread looking_;
	};

	/// What the browser has for a key, picked from a small one under a widget. now is marked in it. again is true for another one
	/// after the first, which comes with sounds: a click plays one
	void BrowseFrom(QWidget& under, std::size_t library, const std::string& now, std::function<void(const std::string& item, bool again)> picked);
	void TellBrowsing(Editor::What what);
}

#pragma once

#include "editor/document.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gmx::editor
{
	/// An object with nothing in it but others
	bool IsFolder(const Object& object);
	/// An entity that's only drawn as lines
	bool IsTrigger(const Object& object);

	/// A map's objects in their folders as rows of a list: folders first, both by name. Follows the map's edits, so a change
	/// costs what it touches, not what the map holds
	class ObjectTree
	{
	public:
		struct Row
		{
			const Object* object = nullptr;
			int depth = 0;
			bool folder = false;
			bool open = false;
			/// Objects in a folder and the folders in it
			std::size_t inside = 0;
			/// In a hidden folder
			bool hidden = false;
		};
		using Filter = std::function<bool(const Object&)>;

		explicit ObjectTree(const Table& objects);
		ObjectTree(const ObjectTree&) = delete;
		ObjectTree& operator=(const ObjectTree&) = delete;

		/// With the edit already done to the table
		void Apply(const Edit& edit);

		/// Rows as deep as their folders are open. With a search or filter, only what they find and the folders it's in
		std::size_t RowCount() const;
		Row At(std::size_t row) const;
		/// Nothing when it's in a closed folder or not found
		std::optional<std::size_t> RowOf(Id id) const;
		void Visit(std::size_t first, std::size_t count, const std::function<void(std::size_t, const Row&)>& fn) const;

		void SetOpen(Id folder, bool open, bool inside = false);
		bool IsOpen(Id folder) const;
		/// Opens the folders it's in
		void Reveal(Id id);

		/// Names and classnames
		void Search(std::string text);
		void SetFilter(Filter filter);
		bool Searching() const { return !search_.empty() || filter_ != nullptr; }

		std::size_t FolderCount() const { return folders_.size() - 1; }
		void ForEachFolder(const std::function<void(const Object&)>& fn) const;
		/// Objects in a folder and in the folders in it, not the folders themselves
		std::size_t ObjectsInside(Id folder) const;
		/// Everything in a folder, deeper folders and itself too
		void Inside(Id folder, const std::function<void(const Object&)>& fn, std::size_t most = static_cast<std::size_t>(-1)) const
		{
			InsideOf(folder, fn, most);
		}

	private:
		struct Folder
		{
			const Object* object = nullptr;
			Folder* parent = nullptr;
			std::vector<Folder*> folders;
			std::vector<const Object*> objects;
			bool open = false;
			std::size_t inside = 0;
			/// What it has under it when it's open
			std::size_t rows = 0;
			/// Row of each folder in it, made when it's asked for
			mutable std::vector<std::size_t> starts;
			mutable bool startsMade = false;
		};
		using Folders = std::unordered_map<Id, Folder>;
		using Additions = std::unordered_map<Folder*, std::vector<const Object*>>;

		void InsideOf(Id folder, const std::function<void(const Object&)>& fn, std::size_t& most) const;
		static bool Before(const Object& a, const Object& b);
		static std::size_t RowsOf(const Folder& folder) { return 1 + (folder.open ? folder.rows : 0); }
		void Build();
		Folder& FolderFor(const Object& object);
		void Attach(Folder& folder);
		void Detach(Folder& folder);
		static void Change(Folder* folder, std::ptrdiff_t inside, std::ptrdiff_t rows);
		static void Add(Folder& folder, std::vector<const Object*>& objects);
		static void Remove(Folder& folder, const std::vector<const Object*>& objects);
		static const std::vector<std::size_t>& Starts(const Folder& folder);
		const Folder& Shown() const;
		void Find() const;
		bool FindIn(const Folder& folder, Folder& found) const;
		bool Matches(const Object& object) const;
		void VisitIn(const Folder& folder, int depth, bool hidden, std::size_t row, std::size_t first, std::size_t end,
			const std::function<void(std::size_t, const Row&)>& fn) const;
		std::optional<std::size_t> RowIn(const Folders& folders, const Object& object) const;

		const Table& objects_;
		Folders folders_;
		/// Objects at the top whose folder isn't there
		std::size_t lost_ = 0;
		std::string search_;
		Filter filter_;
		mutable Folders found_;
		mutable bool foundMade_ = false;
	};
}

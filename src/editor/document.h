#pragma once

#include "editor/table.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gmx::editor
{
	/// An object as it was and as it is. Null before for a new one, null after for one that's gone
	struct Change
	{
		ObjectPtr before;
		ObjectPtr after;

		Id Of() const { return before ? before->id : after->id; }
	};

	/// Something done to a map, one step of undo
	struct Edit
	{
		std::string name;
		/// Each object once
		std::vector<Change> changes;
	};

	/// A map being edited. Everything that changes it is an edit
	class Document
	{
	public:
		/// What an edit is made with. The map has none of it until it's finished
		class Draft
		{
		public:
			explicit Draft(const Table& objects) : objects_(objects) {}

			/// With what the draft did to it so far. Null for none
			const ObjectPtr& Find(Id id) const;
			void Put(Object object);
			void Remove(Id id);
			/// What it did so far, each object once
			const std::vector<Change>& Changes() const { return changes_; }

		private:
			friend class Document;

			std::size_t PlaceOf(Id id);

			const Table& objects_;
			std::vector<Change> changes_;
			std::unordered_map<Id, std::size_t> places_;
		};
		using Fn = std::function<void(Draft&)>;
		using Watcher = std::function<void(const Edit&)>;

		Document() = default;
		explicit Document(Table objects) : objects_(std::move(objects)) {}

		const Table& Objects() const { return objects_; }

		/// False when it changed nothing. When fn throws the map stays as it was
		bool Do(std::string_view name, const Fn& fn);
		/// The same with the changes made already, each object once
		bool Do(std::string_view name, std::vector<Change> changes);
		/// The last edit undone and fn done in its place, as when its settings are changed
		bool Again(const Fn& fn);

		bool Undo();
		bool Redo();
		/// What Undo and Redo are about to do. Null for nothing
		const Edit* NextUndo() const { return done_.empty() ? nullptr : &done_.back().edit; }
		const Edit* NextRedo() const { return undone_.empty() ? nullptr : &undone_.back().edit; }

		/// Which of its states the map is in: the same number again when undo or redo comes back to one
		std::uint64_t State() const { return done_.empty() ? first_ : done_.back().state; }

		/// Bytes undo may hold on to. The oldest edits are forgotten past it, never the last one
		void SetUndoLimit(std::size_t bytes);
		std::size_t UndoBytes() const { return bytes_; }

		/// Called after each change with what changed. An undone edit comes back to front
		void Watch(Watcher watcher) { watchers_.push_back(std::move(watcher)); }

	private:
		struct Step
		{
			Edit edit;
			std::size_t bytes = 0;
			std::uint64_t state = 0;
		};

		void Apply(const Edit& edit);
		void Forget();
		static Edit Backwards(const Edit& edit);

		Table objects_;
		std::deque<Step> done_;
		std::vector<Step> undone_;
		std::size_t bytes_ = 0;
		/// Before the oldest edit undo has
		std::uint64_t first_ = 0;
		std::uint64_t states_ = 0;
		std::size_t limit_ = std::size_t(1) << 30;
		std::vector<Watcher> watchers_;
	};
}

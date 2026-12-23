#include "editor/session.h"

#include <algorithm>
#include <chrono>
#include <unordered_map>

namespace gmx::editor
{
	namespace
	{
		/// Edits that waited together as one, with each object only as it ended up
		Edit Together(std::vector<Edit> edits)
		{
			if (edits.size() == 1)
				return std::move(edits.front());
			Edit all{edits.back().name, {}};
			std::unordered_map<Id, std::size_t> places;
			for (auto& edit : edits)
			{
				for (auto& change : edit.changes)
				{
					auto [place, made] = places.try_emplace(change.Of(), all.changes.size());
					if (made)
						all.changes.push_back(std::move(change));
					else
						all.changes[place->second].after = std::move(change.after);
				}
			}
			std::erase_if(all.changes, [](const Change& change) { return change.before == change.after; });
			return all;
		}
	}

	Session::Session(const std::filesystem::path& unsaved)
	{
		if (!unsaved.empty())
			file_ = MapFile::Unsaved(unsaved / (Id::New().Text() + std::string(MapFile::Extension)));
		Start();
	}

	Session::Session(MapFile::Opened opened, bool temporary)
		: document_(std::move(opened.objects)), settings_(std::move(opened.settings)), recovered_(opened.unsaved.size()), warnings_(std::move(opened.warnings)),
		  saved_(Point{0, settings_}), lock_(opened.file->Lock()), file_(std::move(opened.file))
	{
		if (!temporary)
			path_ = file_->Path();
		// they're in autosave already
		for (auto& edit : opened.unsaved)
		{
			document_.Do(edit.name, [&](Document::Draft& draft) {
				for (auto id : edit.gone)
					draft.Remove(id);
				for (auto& object : edit.put)
					draft.Put(std::move(object));
			});
		}
		if (file_->Unfinished())
			saved_.reset();
		Start();
	}

	std::expected<std::unique_ptr<Session>, std::string> Session::Open(const std::filesystem::path& path, std::shared_ptr<FileLock> lock)
	{
		auto opened = MapFile::Open(path, MapFile::For::Editing, std::move(lock));
		if (!opened)
			return std::unexpected(opened.error());
		return std::unique_ptr<Session>(new Session(std::move(*opened), false));
	}

	std::unique_ptr<Session> Session::Recover(const std::filesystem::path& unsaved)
	{
		std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> left;
		std::error_code error;
		std::filesystem::directory_iterator folders(unsaved, error);
		for (; !error && folders != std::filesystem::directory_iterator(); folders.increment(error))
		{
			std::error_code none;
			if (const auto time = std::filesystem::last_write_time(folders->path() / "autosave", none); !none)
				left.emplace_back(time, folders->path());
		}
		std::ranges::sort(left, std::greater());
		for (const auto& [time, folder] : left)
		{
			auto path = folder;
			path += MapFile::Extension;
			// another editor can have it open
			if (auto opened = MapFile::OpenUnsaved(path); opened && !opened->unsaved.empty())
				return std::unique_ptr<Session>(new Session(std::move(*opened), true));
		}
		return nullptr;
	}

	void Session::Start()
	{
		document_.Watch([this](const Edit& edit) {
			std::scoped_lock lock(mutex_);
			work_.emplace_back(edit);
			// back to what's on disk
			if (!going_ && IsAt(saved_))
				work_.emplace_back(Drop());
			wake_.notify_one();
		});
		thread_ = std::jthread([this](std::stop_token stop) { Work(stop); });
	}

	Session::~Session()
	{
		Close();
	}

	std::filesystem::path Session::Path() const
	{
		std::scoped_lock lock(mutex_);
		return jobs_ ? goingPath_ : path_;
	}

	bool Session::Changed() const
	{
		std::scoped_lock lock(mutex_);
		return !IsAt(going_ ? going_ : saved_);
	}

	bool Session::Saving() const
	{
		std::scoped_lock lock(mutex_);
		return jobs_ != 0;
	}

	bool Session::AutosaveFails() const
	{
		std::scoped_lock lock(mutex_);
		return autosaveFails_;
	}

	bool Session::ChangedOutside() const
	{
		std::scoped_lock lock(mutex_);
		return outside_;
	}

	std::size_t Session::Saves() const
	{
		std::scoped_lock lock(mutex_);
		return saves_;
	}

	std::shared_ptr<FileLock> Session::Lock() const
	{
		std::scoped_lock lock(mutex_);
		return lock_;
	}

	void Session::Save(const std::filesystem::path& path, Done done, bool over)
	{
		Job job{document_.Objects(), {document_.State(), settings_}, path, over, std::move(done)};
		std::scoped_lock lock(mutex_);
		going_ = job.point;
		goingPath_ = path;
		++jobs_;
		work_.emplace_back(std::move(job));
		wake_.notify_one();
	}

	void Session::Watch(std::function<void()> watcher)
	{
		std::scoped_lock lock(mutex_);
		watcher_ = std::move(watcher);
	}

	void Session::Forget()
	{
		std::scoped_lock lock(mutex_);
		work_.emplace_back(Drop());
		wake_.notify_one();
	}

	void Session::After(std::shared_future<void> gone)
	{
		std::scoped_lock lock(mutex_);
		after_ = std::move(gone);
	}

	void Session::Wait()
	{
		std::unique_lock lock(mutex_);
		idle_.wait(lock, [this] { return !busy_ && work_.empty(); });
	}

	void Session::Close()
	{
		if (!thread_.joinable())
			return;
		Wait();
		thread_.request_stop();
		thread_.join();
		file_.reset();
		std::scoped_lock lock(mutex_);
		lock_.reset();
	}

	void Session::Work(std::stop_token stop)
	{
		constexpr std::chrono::seconds Again(5);
		std::unique_lock lock(mutex_);
		auto some = [this] { return !work_.empty(); };
		for (;;)
		{
			// what autosave missed is tried again now and then, and once more at the end
			const bool found = autosaveFails_ ? wake_.wait_for(lock, stop, Again, some) : wake_.wait(lock, stop, some);
			if (!found && !autosaveFails_)
				return;
			busy_ = true;
			// the edits up to a save, and it
			std::vector<Edit> edits;
			std::optional<Job> job;
			bool drop = false;
			while (!work_.empty() && !job && !drop)
			{
				if (auto* edit = std::get_if<Edit>(&work_.front()))
					edits.push_back(std::move(*edit));
				else if (auto* save = std::get_if<Job>(&work_.front()))
					job = std::move(*save);
				else
					drop = true;
				work_.pop_front();
			}
			auto after = std::exchange(after_, {});
			lock.unlock();
			if (after.valid())
				after.wait();
			// what they alone hold on to goes in there, without the lock
			Do(std::move(edits), std::move(job), drop);
			lock.lock();
			busy_ = false;
			if (work_.empty())
				idle_.notify_all();
			if (!found && stop.stop_requested())
				return;
		}
	}

	void Session::Do(std::vector<Edit> edits, std::optional<Job> job, bool drop)
	{
		std::expected<MapFile::Saved, std::string> result;
		bool saved = false;
		if (job)
		{
			const bool other = !file_ || job->path != file_->Path();
			std::unique_ptr<MapFile> next;
			if (other && !(file_ && SamePath(job->path, file_->Path())))
				next = std::make_unique<MapFile>(job->path);
			auto& file = next ? next : file_;
			result = file->Save(job->objects, job->point.settings, job->over);
			saved = result.has_value();
			std::unique_ptr<MapFile> left;
			{
				std::scoped_lock lock(mutex_);
				outside_ = file->ChangedOutside();
				if (saved)
				{
					saved_ = job->point;
					path_ = job->path;
					++saves_;
					if (next)
						left = std::exchange(file_, std::move(next));
				}
				else if (!next && file_->Unfinished())
					saved_.reset();
				lock_ = file_ ? file_->Lock() : nullptr;
				if (--jobs_ == 0)
					going_.reset();
			}
			// what it had is in the new one
			if (left)
				left->Forget();
		}
		if (file_)
		{
			if (drop)
			{
				{
					// a map that isn't anywhere yet takes its folder with it
					std::scoped_lock lock(mutex_);
					lock_.reset();
				}
				file_->Forget();
			}
			else if (!saved && !edits.empty())
			{
				try
				{
					if (auto edit = Together(std::move(edits)); !edit.changes.empty())
						file_->Record(edit);
				}
				catch (const std::exception&)
				{
					// not enough memory for it
				}
			}
			else if (!saved && file_->Behind())
				file_->CatchUp();
		}
		std::function<void()> watcher;
		{
			std::scoped_lock lock(mutex_);
			const bool fails = file_ && file_->Behind();
			if (fails != autosaveFails_ || job)
				watcher = watcher_;
			autosaveFails_ = fails;
			if (file_ && !lock_)
				lock_ = file_->Lock();
		}
		if (job && job->done)
			job->done(result);
		if (watcher)
			watcher();
	}
}

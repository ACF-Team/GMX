#include "editor/session.h"

#include <optional>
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

	Session::Session()
	{
		Start();
	}

	Session::Session(MapFile::Opened opened)
		: document_(std::move(opened.objects)), settings_(opened.settings), savedSettings_(std::move(opened.settings)), path_(opened.file->Path()),
		  recovered_(opened.unsaved.size()), warnings_(std::move(opened.warnings)), file_(std::move(opened.file))
	{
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
		Start();
	}

	std::expected<std::unique_ptr<Session>, std::string> Session::Open(const std::filesystem::path& path)
	{
		auto opened = MapFile::Open(path);
		if (!opened)
			return std::unexpected(opened.error());
		return std::unique_ptr<Session>(new Session(std::move(*opened)));
	}

	void Session::Start()
	{
		document_.Watch([this](const Edit& edit) {
			std::scoped_lock lock(mutex_);
			work_.emplace_back(edit);
			wake_.notify_one();
		});
		thread_ = std::jthread([this](std::stop_token stop) { Work(stop); });
	}

	Session::~Session()
	{
		Wait();
	}

	void Session::Save(const std::filesystem::path& path, Done done)
	{
		path_ = path;
		saved_ = document_.State();
		savedSettings_ = settings_;
		failed_ = false;
		std::scoped_lock lock(mutex_);
		work_.emplace_back(Job{document_.Objects(), settings_, path, std::move(done)});
		wake_.notify_one();
	}

	void Session::Wait()
	{
		std::unique_lock lock(mutex_);
		idle_.wait(lock, [this] { return !busy_ && work_.empty(); });
	}

	void Session::Work(std::stop_token stop)
	{
		std::unique_lock lock(mutex_);
		while (wake_.wait(lock, stop, [this] { return !work_.empty(); }))
		{
			busy_ = true;
			// the edits up to a save, and it
			std::vector<Edit> edits;
			std::optional<Job> job;
			while (!work_.empty() && !job)
			{
				if (auto* edit = std::get_if<Edit>(&work_.front()))
					edits.push_back(std::move(*edit));
				else
					job = std::move(std::get<Job>(work_.front()));
				work_.pop_front();
			}
			lock.unlock();
			bool saved = false;
			if (job)
			{
				if (!file_ || file_->Path() != job->path)
					file_ = std::make_unique<MapFile>(job->path);
				auto result = file_->Save(job->objects, job->settings);
				saved = result.has_value();
				if (!saved)
					failed_ = true;
				if (job->done)
					job->done(result);
			}
			// a save has them in it
			if (!saved && file_ && !edits.empty())
			{
				if (auto edit = Together(std::move(edits)); !edit.changes.empty())
					file_->Record(edit);
			}
			// what they alone hold on to goes without the lock
			edits.clear();
			job.reset();
			lock.lock();
			busy_ = false;
			if (work_.empty())
				idle_.notify_all();
		}
	}
}

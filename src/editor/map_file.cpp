#include "editor/map_file.h"

#include "editor/parallel.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstring>
#include <format>
#include <fstream>
#include <mutex>
#include <new>
#include <set>
#include <thread>

namespace gmx::editor
{
	namespace
	{
		constexpr const char* ViewsName = "views";

		std::filesystem::path FolderOf(const std::filesystem::path& path)
		{
			return std::filesystem::path(LongPath(path)).replace_extension();
		}

		/// For git: what isn't part of the map. One of ours without all of it is made again
		void WriteIgnored(const std::filesystem::path& folder)
		{
			constexpr std::string_view ignored = "autosave*\n*.new\nsaving\nlock\nviews\n";
			constexpr std::string_view before[] = {"autosave\n*.new\nsaving\n", "autosave*\n*.new\nsaving\nlock\n"};
			const auto file = folder / ".gitignore";
			std::error_code error;
			if (!std::filesystem::exists(file, error) || std::ranges::find(before, ReadFile(file)) != std::end(before))
				WriteFile(file, ignored);
		}

		constexpr unsigned MostBits = Table::BucketBits;
		constexpr std::string_view Unready = ".new";
		constexpr std::uint64_t SmallAutosave = 64 << 20;

		/// Few enough objects a file for git and quick saves, and not a thousand files for a small map
		unsigned BitsFor(std::size_t objects, unsigned have)
		{
			auto fits = [&](unsigned bits) { return objects <= std::size_t(256) << bits; };
			if (fits(have) && (have == 0 || objects > std::size_t(32) << have))
				return have;
			unsigned bits = 0;
			while (bits < MostBits && !fits(bits))
				++bits;
			return bits;
		}

		std::filesystem::path With(std::filesystem::path path, std::string_view ending)
		{
			path += ending;
			return path;
		}

		/// What an autosave starts with
		struct AutosaveHeader
		{
			char magic[4] = {'A', 'U', 'T', 'O'};
			char name[16] = {};
		};
		static_assert(sizeof(AutosaveHeader) == 20);

		struct RecordHeader
		{
			char magic[4] = {'E', 'D', 'I', 'T'};
			std::uint32_t size = 0;
			char name[32] = {};
		};
		static_assert(sizeof(RecordHeader) == 40);

		/// The name in it, empty for one without
		std::string_view AutosaveName(std::string_view bytes)
		{
			const AutosaveHeader right;
			if (bytes.size() < sizeof(right) || std::memcmp(bytes.data(), right.magic, sizeof(right.magic)))
				return {};
			return bytes.substr(sizeof(right.magic), sizeof(right.name));
		}

		template <class T>
		std::span<const std::byte> BytesOf(const T& value)
		{
			return std::as_bytes(std::span(&value, 1));
		}

		/// A checkout's line ends aside
		bool SameText(std::string_view a, std::string_view b)
		{
			std::size_t j = 0;
			for (std::size_t i = 0; i < a.size(); ++i)
			{
				if (a[i] == '\r' && i + 1 < a.size() && a[i + 1] == '\n')
					continue;
				if (j == b.size() || a[i] != b[j++])
					return false;
			}
			return j == b.size();
		}
	}

	MapFile::MapFile(const std::filesystem::path& path)
		: path_(path), disk_(LongPath(path)), folder_(FolderOf(path)), blocks_(folder_ / "data"), names_(1), stale_(1, true)
	{
	}

	std::string MapFile::NameOf(std::size_t part, unsigned bits)
	{
		return std::format("{:0{}x}.txt", part, (bits + 3) / 4 + (bits == 0));
	}

	/// Which file of the map, and what's wrong with it
	std::string MapFile::Explain(const std::exception& error, std::string_view what) const
	{
		const auto name = TextOf(path_.filename());
		if (const auto* file = dynamic_cast<const FileProblem*>(&error))
		{
			const auto inside = file->path.lexically_relative(disk_.parent_path()).generic_u8string();
			return std::format("{} {}", inside.empty() ? error.what() : std::string(inside.begin(), inside.end()), file->problem);
		}
		if (dynamic_cast<const std::bad_alloc*>(&error))
			return std::format("{} can't be {}, not enough memory", name, what);
		return std::format("{}, {}", name, error.what());
	}

	MapFile::Seen MapFile::See() const
	{
		auto stamp = [](const std::filesystem::directory_entry& entry) -> std::optional<Stamp> {
			std::error_code error;
			Stamp seen{entry.file_size(error), {}};
			if (error)
				return std::nullopt;
			seen.time = entry.last_write_time(error);
			return error ? std::nullopt : std::optional(seen);
		};
		Seen seen;
		std::error_code error;
		seen.map = stamp(std::filesystem::directory_entry(disk_, error));
		seen.saving = stamp(std::filesystem::directory_entry(folder_ / "saving", error));
		std::filesystem::directory_iterator files(folder_ / "objects", error);
		for (; !error && files != std::filesystem::directory_iterator(); files.increment(error))
		{
			if (files->path().extension() != ".txt")
				continue;
			if (auto found = stamp(*files))
				seen.objects.emplace(TextOf(files->path().filename()), *found);
		}
		return seen;
	}

	std::string MapFile::MapText(std::size_t parts, const Section& settings) const
	{
		TextWriter text;
		text.Line("gmxmap");
		text.Number(1);
		text.Line("files");
		text.Number(parts);
		text.Line("settings");
		text.In();
		WriteSection(text, settings);
		return text.Take();
	}

	std::string_view MapFile::PartText(TextWriter& text, const Table& objects, std::size_t part, unsigned bits, std::vector<std::string>& names)
	{
		text.Clear();
		const std::size_t buckets = Table::BucketCount >> bits;
		for (std::size_t b = part * buckets; b < (part + 1) * buckets; ++b)
		{
			for (const auto& object : objects.At(b))
				WriteObject(text, *object, blocks_, names, texts_);
		}
		return text.View();
	}

	bool MapFile::Check(const Seen& seen, bool over)
	{
		const std::size_t parts = std::size_t(1) << bits_;
		const auto list = blocks_.All();
		const std::unordered_set<std::string_view> blocks(list.begin(), list.end());
		std::vector<std::size_t> other;
		for (std::size_t part = 0; part < parts; ++part)
		{
			const auto name = NameOf(part, bits_);
			const auto now = seen.objects.find(name);
			const auto was = seen_.objects.find(name);
			if (now == seen.objects.end())
				stale_[part] = true;
			else if (was == seen_.objects.end() || was->second != now->second)
				other.push_back(part);
			// what it needs beside it
			else if (!std::ranges::all_of(names_[part], [&](const auto& block) { return blocks.contains(block); }))
				stale_[part] = true;
		}
		const bool otherMap = seen.map && seen.map != seen_.map;
		staleMap_ = staleMap_ || !seen.map;
		if (over)
		{
			for (auto part : other)
				stale_[part] = true;
			staleMap_ = staleMap_ || otherMap;
			return true;
		}
		// a checkout there and back leaves the same text
		std::atomic<bool> lost = otherMap && !SameText(ReadFile(disk_), MapText(parts, settings_));
		Parallel(other.size(), [&](std::size_t i) {
			TextWriter text;
			std::vector<std::string> names;
			if (!lost && !SameText(ReadFile(FileOf(other[i], bits_)), PartText(text, saved_, other[i], bits_, names)))
				lost = true;
		});
		return !lost;
	}

	void MapFile::Hold(std::shared_ptr<FileLock> lock)
	{
		if (lock)
			lock_ = std::move(lock);
		if (lock_)
			return;
		try
		{
			lock_ = FileLock::Take(folder_ / "lock");
		}
		catch (const FileProblem& error)
		{
			throw FileProblem(disk_, error.problem);
		}
	}

	std::expected<MapFile::Saved, std::string> MapFile::Save(const Table& objects, const Section& settings, bool over)
	{
		outside_ = false;
		const bool made = !exists_;
		bool committed = false;
		std::vector<std::filesystem::path> written;
		std::vector<std::vector<std::string>> names;
		try
		{
			if (path_.extension() != Extension)
				throw FileProblem(disk_, std::format("isn't a {}", Extension));
			MakeFolder(folder_ / "objects");
			Hold();
			Finish();
			const auto seen = See();
			if (exists_ && !Check(seen, over))
			{
				outside_ = true;
				throw FileProblem(disk_, "was changed by another program");
			}
			const auto bits = BitsFor(objects.Size(), bits_);
			const std::size_t parts = std::size_t(1) << bits, buckets = Table::BucketCount >> bits;
			const bool same = exists_ && bits == bits_;

			std::vector<std::size_t> changed;
			for (std::size_t part = 0; part < parts; ++part)
			{
				bool differs = !same || stale_[part];
				for (std::size_t b = part * buckets; b < (part + 1) * buckets && !differs; ++b)
					differs = !objects.Same(saved_, b);
				if (differs)
					changed.push_back(part);
			}

			if (made)
			{
				// another map's, that's here still
				for (auto& name : blocks_.All())
					loose_.insert(std::move(name));
			}
			names = same ? names_ : std::vector<std::vector<std::string>>(parts);
			for (auto part : changed)
				written.push_back(FileOf(part, bits));
			std::atomic<std::size_t> bytes = 0;
			Parallel(changed.size(), [&](std::size_t i) {
				thread_local TextWriter text;
				names[changed[i]].clear();
				const auto lines = PartText(text, objects, changed[i], bits, names[changed[i]]);
				// an empty one too. One that isn't there is one that was lost
				WriteFile(With(written[i], Unready), lines);
				bytes += lines.size();
			});
			const Saved result{changed.size(), bytes};
			if (!same || staleMap_ || settings != settings_)
			{
				written.push_back(disk_);
				WriteFile(With(disk_, Unready), MapText(parts, settings));
			}

			// of another number of files, or another map that was here
			std::vector<std::string> gone;
			if (!same || seen.objects.size() > parts)
			{
				std::set<std::string> ours;
				for (std::size_t part = 0; part < parts; ++part)
					ours.insert(NameOf(part, bits));
				for (const auto& [name, stamp] : seen.objects)
				{
					if (!ours.contains(name) && name.find_first_not_of("0123456789abcdef") == name.size() - 4)
						gone.push_back(name);
				}
			}

			// The new files are all there. With this list written they take their places, whether by us or whoever opens it next
			TextWriter list;
			for (const auto& file : written)
			{
				list.Line("write");
				list.Word(file == disk_ ? std::string() : TextOf(file.filename()));
			}
			for (const auto& name : gone)
			{
				list.Line("remove");
				list.Word(name);
			}
			if (const auto autosave = AutosaveOnDisk())
			{
				list.Line("autosave");
				list.Word(*autosave);
			}
			list.Line("end");
			WriteFile(folder_ / "saving.new", list.Take());
			MoveFileOver(folder_ / "saving.new", folder_ / "saving");
			committed = true;

			for (std::size_t part = 0; part < names_.size(); ++part)
			{
				if (!same || names_[part] != names[part])
					loose_.insert(names_[part].begin(), names_[part].end());
			}
			names_ = std::move(names);
			stale_.assign(parts, false);
			staleMap_ = false;
			saved_ = now_ = objects;
			settings_ = settings;
			bits_ = bits;
			exists_ = true;
			autosave_.reset();
			autosaveSize_ = 0;
			behind_ = false;
			unfinished_ = true;

			Finish();
			WriteGitFiles();
			seen_ = See();
			DropLoose();
			texts_.Trim();
			return result;
		}
		catch (const std::exception& error)
		{
			auto problem = Explain(error, "saved");
			if (!committed)
			{
				// what's half done would only take room
				DropFile(folder_ / "saving.new");
				for (const auto& file : written)
					DropFile(With(file, Unready));
				std::unordered_set<std::string_view> needed(loose_.begin(), loose_.end());
				for (const auto& list : names_)
					needed.insert(list.begin(), list.end());
				for (const auto& list : names)
				{
					for (const auto& name : list)
					{
						if (!needed.contains(name))
							blocks_.Remove(name);
					}
				}
				if (made)
				{
					lock_.reset();
					DropFile(folder_ / "objects");
					DropFile(folder_);
				}
			}
			return std::unexpected(std::move(problem));
		}
	}

	/// Blocks nothing on disk has any more
	void MapFile::DropLoose()
	{
		std::unordered_set<std::string_view> used;
		for (const auto& list : names_)
			used.insert(list.begin(), list.end());
		for (const auto& name : loose_)
		{
			if (!used.contains(name))
				blocks_.Remove(name);
		}
		loose_.clear();
	}

	void MapFile::WriteGitFiles()
	{
		try
		{
			std::error_code error;
			if (!std::filesystem::exists(folder_ / ".gitattributes", error))
				WriteFile(folder_ / ".gitattributes", std::string_view("objects/* text eol=lf\ndata/** binary\n"));
			WriteIgnored(folder_);
		}
		catch (const FileProblem&)
		{
			// the map's fine without them
		}
	}

	std::string MapFile::ReadViews(const std::filesystem::path& path)
	{
		try
		{
			std::error_code error;
			const auto file = FolderOf(path) / ViewsName;
			return std::filesystem::exists(file, error) ? ReadFile(file) : std::string();
		}
		catch (const FileProblem&)
		{
			return {};
		}
	}

	void MapFile::WriteViews(const std::filesystem::path& path, std::string_view text)
	{
		try
		{
			std::error_code error;
			const auto folder = FolderOf(path);
			if (!std::filesystem::exists(folder, error))
				return;
			// before git can see it
			WriteIgnored(folder);
			WriteFile(folder / ViewsName, text);
		}
		catch (const FileProblem&)
		{
			// it starts somewhere else then
		}
	}

	std::optional<MapFile::Stopped> MapFile::ReadStopped() const
	{
		std::error_code error;
		if (!std::filesystem::exists(folder_ / "saving", error))
			return std::nullopt;
		const auto lines = ReadFile(folder_ / "saving");
		TextReader text(lines);
		Stopped stopped;
		while (text.At(0))
		{
			const auto what = text.Word();
			if (what == "end")
				break;
			const bool write = what == "write", autosave = what == "autosave";
			std::string name(text.Word());
			text.Next();
			if (autosave)
			{
				stopped.autosave = std::move(name);
				continue;
			}
			if (name.find_first_of("/\\:") != std::string::npos)
				text.Fail("not a file of the map's");
			(write ? stopped.written : stopped.gone).push_back(name.empty() ? disk_ : folder_ / "objects" / name);
		}
		return stopped;
	}

	void MapFile::Finish()
	{
		const auto stopped = ReadStopped();
		if (stopped)
		{
			// one begun after that save is another
			if (stopped->autosave && AutosaveOnDisk() == stopped->autosave)
				RemoveFile(folder_ / "autosave");
			Parallel(stopped->written.size(), [&](std::size_t i) {
				std::error_code error;
				// moved already when it was stopped after that
				if (auto ready = With(stopped->written[i], Unready); std::filesystem::exists(ready, error))
					MoveFileOver(ready, stopped->written[i]);
			});
			for (const auto& file : stopped->gone)
				RemoveFile(file);
			RemoveFile(folder_ / "saving");
			seen_ = See();
		}
		unfinished_ = false;
	}

	std::optional<std::string> MapFile::AutosaveOnDisk() const
	{
		std::error_code error;
		if (!std::filesystem::exists(folder_ / "autosave", error))
			return std::nullopt;
		std::ifstream file(folder_ / "autosave", std::ios::binary);
		char first[sizeof(AutosaveHeader)] = {};
		file.read(first, sizeof(first));
		return std::string(AutosaveName({first, static_cast<std::size_t>(file.gcount())}));
	}

	void MapFile::PrepareAutosave()
	{
		std::error_code error;
		// it would be of no use without them
		if (exists_ && !std::filesystem::exists(disk_, error))
			throw FileProblem(disk_, "is missing");
		if (exists_ && !std::filesystem::exists(folder_ / "objects", error))
			throw FileProblem(folder_, "is missing");
		MakeFolder(folder_);
		Hold();
	}

	std::uint64_t MapFile::PutEdit(OutFile& file, const Edit& edit)
	{
		// in pieces, for one of all of a big map
		constexpr std::size_t Piece = 4096, AtOnce = 16;
		const auto pieces = std::max<std::size_t>(1, (edit.changes.size() + Piece - 1) / Piece);
		std::uint64_t size = 0;
		for (std::size_t first = 0; first < pieces; first += AtOnce)
		{
			const auto count = std::min(AtOnce, pieces - first);
			std::vector<std::string> lines(count);
			std::vector<std::vector<std::string>> names(count);
			Parallel(count, [&](std::size_t i) {
				const auto piece = first + i;
				const auto changes = std::span(edit.changes).subspan(piece * Piece, std::min(Piece, edit.changes.size() - piece * Piece));
				TextWriter text;
				text.Line(piece + 1 == pieces ? "edit" : "part");
				text.Word(edit.name);
				for (const auto& change : changes)
				{
					if (change.after)
						continue;
					text.Line("gone");
					text.Word(change.before->id.Text());
				}
				for (const auto& change : changes)
				{
					if (change.after)
						WriteObject(text, *change.after, blocks_, names[i], texts_);
				}
				lines[i] = text.Take();
			});
			for (std::size_t i = 0; i < count; ++i)
			{
				loose_.insert(names[i].begin(), names[i].end());
				RecordHeader header;
				header.size = static_cast<std::uint32_t>(lines[i].size());
				const auto name = Blocks::NameOf(std::as_bytes(std::span(lines[i])));
				std::memcpy(header.name, name.data(), sizeof(header.name));
				file.Write(BytesOf(header));
				file.Write(std::as_bytes(std::span(lines[i])));
				size += sizeof(header) + lines[i].size();
			}
		}
		return size;
	}

	bool MapFile::Record(const Edit& edit)
	{
		for (const auto& change : edit.changes)
		{
			if (change.after)
				now_.Put(change.after);
			else
				now_.Take(change.before->id);
		}
		lastEdit_ = edit.name;
		std::error_code error;
		const auto file = folder_ / "autosave";
		if (behind_ || !autosave_ || autosaveSize_ > autosaveLimit_ || std::filesystem::file_size(file, error) != autosaveSize_)
			return CatchUp();
		behind_ = true;
		try
		{
			PrepareAutosave();
			OutFile out(file, autosaveSize_);
			const auto more = PutEdit(out, edit);
			out.Finish();
			autosaveSize_ += more;
			behind_ = false;
		}
		catch (const std::exception&)
		{
		}
		return !behind_;
	}

	/// All that's different from the last save
	Edit MapFile::Difference() const
	{
		Edit all{lastEdit_, {}};
		for (std::size_t b = 0; b < Table::BucketCount; ++b)
		{
			if (now_.Same(saved_, b))
				continue;
			const auto &before = saved_.At(b), &after = now_.At(b);
			auto was = before.begin();
			for (const auto& object : after)
			{
				for (; was != before.end() && (*was)->id < object->id; ++was)
					all.changes.push_back({*was, nullptr});
				const bool both = was != before.end() && (*was)->id == object->id;
				if (!both || *was != object)
					all.changes.push_back({both ? *was : nullptr, object});
				was += both;
			}
			for (; was != before.end(); ++was)
				all.changes.push_back({*was, nullptr});
		}
		return all;
	}

	bool MapFile::CatchUp()
	{
		behind_ = true;
		const auto file = folder_ / "autosave";
		try
		{
			PrepareAutosave();
			const auto all = Difference();
			AutosaveHeader header;
			const auto name = Id::New().Text();
			std::memcpy(header.name, name.data(), sizeof(header.name));
			OutFile out(With(file, Unready));
			out.Write(BytesOf(header));
			const auto size = sizeof(header) + (all.changes.empty() ? 0 : PutEdit(out, all));
			out.Finish();
			MoveFileOver(With(file, Unready), file);
			autosave_ = name;
			autosaveSize_ = size;
			autosaveLimit_ = std::max(SmallAutosave, 4 * size);
			behind_ = false;
		}
		catch (const std::exception&)
		{
			DropFile(With(file, Unready));
		}
		return !behind_;
	}

	void MapFile::Forget()
	{
		if (autosave_ && AutosaveOnDisk() == autosave_)
			DropFile(folder_ / "autosave");
		autosave_.reset();
		autosaveSize_ = 0;
		behind_ = false;
		now_ = saved_;
		if (!temporary_)
			return DropLoose();
		loose_.clear();
		if (!lock_)
			return;
		lock_.reset();
		std::error_code ignored;
		std::filesystem::remove_all(folder_, ignored);
	}

	std::unique_ptr<MapFile> MapFile::Unsaved(const std::filesystem::path& path)
	{
		auto file = std::make_unique<MapFile>(path);
		file->temporary_ = true;
		return file;
	}

	std::expected<MapFile::Opened, std::string> MapFile::OpenUnsaved(const std::filesystem::path& path)
	{
		Opened opened;
		opened.file = Unsaved(path);
		auto& file = *opened.file;
		try
		{
			file.Hold();
			file.Recover(opened, true);
			return opened;
		}
		catch (const std::exception& error)
		{
			return std::unexpected(file.Explain(error, "opened"));
		}
	}

	std::expected<MapFile::Opened, std::string> MapFile::Open(const std::filesystem::path& path, For what, std::shared_ptr<FileLock> lock)
	{
		const bool editing = what == For::Editing;
		for (int tries = 1;; ++tries)
		{
			Opened opened;
			opened.file = std::make_unique<MapFile>(path);
			auto& file = *opened.file;
			auto before = file.See();
			std::string problem;
			try
			{
				std::error_code error;
				for (const auto& needed : {file.disk_, file.folder_})
				{
					if (!std::filesystem::exists(needed, error))
						throw FileProblem(needed, "is missing");
				}
				if (editing)
				{
					file.Hold(lock);
					try
					{
						file.Finish();
					}
					catch (const FileProblem&)
					{
						// it's read as if it was
						file.unfinished_ = true;
					}
					for (auto& name : file.blocks_.All())
						file.loose_.insert(std::move(name));
				}
				before = file.See();
				file.Load(opened);
				if (!lock)
					file.Recover(opened, editing);
			}
			catch (const std::exception& error)
			{
				problem = file.Explain(error, "opened");
			}
			// not while someone saves it
			auto after = file.See();
			if (after == before)
			{
				if (!problem.empty())
					return std::unexpected(std::move(problem));
				file.seen_ = std::move(after);
				return opened;
			}
			if (tries == 40)
				return std::unexpected(problem.empty() ? file.Explain(FileProblem(file.disk_, "is being changed"), "opened") : std::move(problem));
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	}

	void MapFile::Load(Opened& opened)
	{
		// a stopped save's files where they are
		std::set<std::filesystem::path> unmoved;
		if (const auto stopped = ReadStopped())
			unmoved.insert(stopped->written.begin(), stopped->written.end());
		auto place = [&](const std::filesystem::path& file) {
			std::error_code error;
			auto ready = With(file, Unready);
			return unmoved.contains(file) && std::filesystem::exists(ready, error) ? ready : file;
		};

		std::size_t parts = 0;
		{
			const auto lines = ReadFile(place(disk_));
			TextReader text(lines);
			if (text.Done() || text.Word() != "gmxmap")
				throw FileProblem(disk_, "isn't a GMX map");
			if (text.Number<int>() > 1)
				throw FileProblem(disk_, "is from a newer GMX");
			text.Next();
			while (text.At(0))
			{
				auto word = text.Word();
				if (word == "files")
				{
					parts = text.Number<std::size_t>();
					text.Next();
				}
				else if (word == "settings")
				{
					text.Next();
					opened.settings = ReadSection(text, 1);
				}
				else
					text.Fail("not something a map has");
			}
			if (!std::has_single_bit(parts) || parts > Table::BucketCount)
				text.Fail("a number of files that can't be");
		}
		bits_ = static_cast<unsigned>(std::countr_zero(parts));
		names_.assign(parts, {});
		stale_.assign(parts, false);

		const std::size_t buckets = Table::BucketCount >> bits_;
		std::vector<Table::Bucket> table(Table::BucketCount);
		// objects in the wrong file or there twice, as a merge can leave them
		std::vector<ObjectPtr> strays;
		std::vector<char> stale(parts);
		std::mutex mutex;
		Parallel(parts, [&](std::size_t part) {
			const auto file = FileOf(part, bits_);
			const auto lines = ReadFile(place(file));
			try
			{
				TextReader text(lines);
				Id last;
				while (!text.Done())
				{
					auto object = std::make_shared<const Object>(ReadObject(text, blocks_, names_[part]));
					const auto bucket = Table::BucketOf(object->id);
					if (bucket / buckets == part && object->id > last)
					{
						last = object->id;
						table[bucket].push_back(std::move(object));
						continue;
					}
					stale[part] = true;
					std::scoped_lock lock(mutex);
					strays.push_back(std::move(object));
				}
			}
			catch (const FileProblem&)
			{
				throw;
			}
			catch (const TextError& error)
			{
				throw std::runtime_error(std::format("objects/{}, {}", NameOf(part, bits_), error.what()));
			}
		});

		opened.objects = Table(std::move(table));
		std::ranges::sort(strays, {}, [](const ObjectPtr& object) { return object->id; });
		for (auto& object : strays)
		{
			const auto id = object->id;
			if (opened.objects.Find(id))
				opened.warnings.push_back(std::format("{} is there twice, one was left out", object->name.empty() ? id.Text() : object->name.Str()));
			else
				opened.objects.Put(std::move(object));
			stale[Table::BucketOf(id) / buckets] = true;
		}
		for (std::size_t part = 0; part < parts; ++part)
			stale_[part] = stale[part];
		saved_ = now_ = opened.objects;
		settings_ = opened.settings;
		exists_ = true;
	}

	void MapFile::Recover(Opened& opened, bool keep)
	{
		std::error_code error;
		const auto file = folder_ / "autosave";
		if (!std::filesystem::exists(file, error))
			return;
		const auto bytes = ReadFile(file);
		const auto name = AutosaveName(bytes);
		if (const auto stopped = ReadStopped(); stopped && stopped->autosave == std::string(name))
			return;
		std::size_t at = name.empty() ? 0 : sizeof(AutosaveHeader);
		// one of several pieces, until all of them are there
		Recovered edit;
		std::string problem;
		while (at < bytes.size())
		{
			RecordHeader header, right;
			// cut short by what stopped the editor
			if (bytes.size() - at < sizeof(header))
				break;
			std::memcpy(&header, bytes.data() + at, sizeof(header));
			at += sizeof(header);
			if (std::memcmp(header.magic, right.magic, sizeof(right.magic)))
			{
				problem = "not an edit";
				break;
			}
			if (header.size > bytes.size() - at)
				break;
			std::string_view lines(bytes.data() + at, header.size);
			at += header.size;
			if (Blocks::NameOf(std::as_bytes(std::span(lines))) != std::string_view(header.name, sizeof(header.name)))
			{
				if (at != bytes.size())
					problem = "broken";
				break;
			}
			try
			{
				std::vector<std::string> names;
				TextReader text(lines);
				const auto what = text.Word();
				const bool whole = what == "edit";
				if (!whole && what != "part")
					text.Fail("not an edit");
				edit.name = text.Word();
				text.Next();
				while (!text.Done())
				{
					if (text.Starts('g'))
					{
						(void)text.Word();
						auto id = Id::Parse(text.Word());
						if (!id)
							text.Fail("not an id");
						edit.gone.push_back(*id);
						text.Next();
					}
					else
						edit.put.push_back(ReadObject(text, blocks_, names));
				}
				loose_.insert(names.begin(), names.end());
				if (whole)
					opened.unsaved.push_back(std::exchange(edit, {}));
			}
			catch (const std::exception& failed)
			{
				problem = failed.what();
				break;
			}
		}
		for (const auto& done : opened.unsaved)
		{
			for (auto id : done.gone)
				now_.Take(id);
			for (const auto& object : done.put)
				now_.Put(std::make_shared<const Object>(object));
			lastEdit_ = done.name;
		}
		autosave_ = name;
		autosaveSize_ = bytes.size();
		autosaveLimit_ = std::max<std::uint64_t>(SmallAutosave, 4 * bytes.size());
		// not after what can't be read
		behind_ = name.empty() || at != bytes.size() || !problem.empty() || !edit.name.empty();
		if (problem.empty())
			return;
		opened.warnings.push_back(std::format("Some of {}'s autosave can't be read", TextOf(path_.filename())));
		if (keep)
			std::filesystem::copy_file(file, With(file, ".old"), std::filesystem::copy_options::overwrite_existing, error);
	}
}

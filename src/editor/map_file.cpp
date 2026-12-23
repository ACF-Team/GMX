#include "editor/map_file.h"

#include "editor/files.h"
#include "editor/parallel.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <format>
#include <fstream>
#include <mutex>
#include <set>

namespace gmx::editor
{
	namespace
	{
		constexpr unsigned MostBits = Table::BucketBits;
		constexpr std::string_view Unfinished = ".new";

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

		struct RecordHeader
		{
			char magic[4] = {'E', 'D', 'I', 'T'};
			std::uint32_t size = 0;
			char name[32] = {};
		};
		static_assert(sizeof(RecordHeader) == 40);
	}

	MapFile::MapFile(const std::filesystem::path& path)
		: path_(path), folder_(std::filesystem::path(path).replace_extension()), blocks_(folder_ / "data"), names_(1), stale_(1, true)
	{
	}

	std::filesystem::path MapFile::FileOf(std::size_t part, unsigned bits) const
	{
		return folder_ / "objects" / std::format("{:0{}x}.txt", part, (bits + 3) / 4 + (bits == 0));
	}

	std::expected<MapFile::Saved, std::string> MapFile::Save(const Table& objects, const Section& settings)
	{
		try
		{
			if (path_.extension() != Extension)
				return std::unexpected(std::format("a map's name ends in {}", Extension));
			Finish();
			const auto bits = BitsFor(objects.Size(), bits_);
			const std::size_t parts = std::size_t(1) << bits, buckets = Table::BucketCount >> bits;
			const bool same = exists_ && bits == bits_;

			std::vector<std::size_t> changed;
			for (std::size_t part = 0; part < parts; ++part)
			{
				bool differs = !same || stale_[part];
				for (std::size_t b = part * buckets; b < (part + 1) * buckets && !differs; ++b)
					differs = !objects.Shares(saved_, b);
				if (differs)
					changed.push_back(part);
			}

			std::filesystem::create_directories(folder_ / "objects");
			auto names = same ? names_ : std::vector<std::vector<std::string>>(parts);
			std::vector<char> empty(changed.size());
			std::atomic<std::size_t> bytes = 0, files = 0;
			Parallel(changed.size(), [&](std::size_t i) {
				const auto part = changed[i];
				thread_local TextWriter text;
				text.Clear();
				names[part].clear();
				for (std::size_t b = part * buckets; b < (part + 1) * buckets; ++b)
				{
					for (const auto& object : objects.At(b))
						WriteObject(text, *object, blocks_, names[part], texts_);
				}
				const auto lines = text.View();
				empty[i] = lines.empty();
				if (lines.empty())
					return;
				WriteFile(With(FileOf(part, bits), Unfinished), lines);
				bytes += lines.size();
				++files;
			});

			std::vector<std::filesystem::path> written, gone;
			for (std::size_t i = 0; i < changed.size(); ++i)
				(empty[i] ? gone : written).push_back(FileOf(changed[i], bits));
			if (exists_ && !same)
			{
				// both can have a file of one name
				const std::set<std::filesystem::path> kept(written.begin(), written.end());
				for (std::size_t part = 0; part < std::size_t(1) << bits_; ++part)
				{
					if (auto file = FileOf(part, bits_); !kept.contains(file))
						gone.push_back(std::move(file));
				}
			}
			if (!same || settings != settings_)
			{
				TextWriter text;
				text.Line("gmxmap");
				text.Number(1);
				text.Line("files");
				text.Number(parts);
				text.Line("settings");
				text.In();
				WriteSection(text, settings);
				WriteFile(With(path_, Unfinished), text.Take());
				written.push_back(path_);
			}
			if (!exists_)
			{
				WriteFile(folder_ / ".gitattributes", "objects/* text eol=lf\ndata/** binary\n");
				WriteFile(folder_ / ".gitignore", "autosave\n*.new\nsaving\n");
			}
			Commit(written, gone);

			// blocks nothing on disk has any more
			std::unordered_set<std::string_view> used;
			for (const auto& list : names)
				used.insert(list.begin(), list.end());
			auto drop = [&](const std::string& name) {
				if (!used.contains(name))
					blocks_.Remove(name);
			};
			for (std::size_t part = 0; part < names_.size(); ++part)
			{
				if (!same || names_[part] != names[part])
					std::ranges::for_each(names_[part], drop);
			}
			std::ranges::for_each(loose_, drop);
			loose_.clear();

			names_ = std::move(names);
			stale_.assign(parts, false);
			saved_ = objects;
			settings_ = settings;
			bits_ = bits;
			exists_ = true;
			texts_.Trim();
			return Saved{files, bytes};
		}
		catch (const std::exception& error)
		{
			return std::unexpected(error.what());
		}
	}

	// The new files are all there. With this list written they take their places, whether by us or whoever opens it next
	void MapFile::Commit(const std::vector<std::filesystem::path>& written, const std::vector<std::filesystem::path>& gone)
	{
		TextWriter text;
		auto put = [&](std::string_view what, const std::vector<std::filesystem::path>& files) {
			for (const auto& file : files)
			{
				text.Line(what);
				text.Word(file == path_ ? std::string() : TextOf(file.filename()));
			}
		};
		put("write", written);
		put("remove", gone);
		text.Line("end");
		WriteFile(folder_ / "saving.new", text.Take());
		MoveFileOver(folder_ / "saving.new", folder_ / "saving");
		Finish();
	}

	void MapFile::Finish()
	{
		const auto list = folder_ / "saving";
		std::error_code error;
		if (!std::filesystem::exists(list, error))
			return;
		const auto lines = ReadFile(list);
		TextReader text(lines);
		std::vector<std::pair<bool, std::filesystem::path>> steps;
		while (text.At(0))
		{
			auto what = text.Word();
			const bool write = what == "write";
			if (what == "end")
				break;
			std::string name(text.Word());
			text.Next();
			if (name.find_first_of("/\\:") != std::string::npos)
				text.Fail("not a file of the map's");
			steps.emplace_back(write, name.empty() ? path_ : folder_ / "objects" / name);
		}
		Parallel(steps.size(), [&](std::size_t i) {
			const auto& [write, file] = steps[i];
			std::error_code ignored;
			if (!write)
				std::filesystem::remove(file, ignored);
			// moved already when it was stopped after that
			else if (auto unfinished = With(file, Unfinished); std::filesystem::exists(unfinished, ignored))
				MoveFileOver(unfinished, file);
		});
		std::filesystem::remove(folder_ / "autosave", error);
		std::filesystem::remove(list, error);
	}

	bool MapFile::Record(const Edit& edit)
	{
		try
		{
			std::filesystem::create_directories(folder_);
			TextWriter text;
			std::vector<std::string> names;
			text.Line("edit");
			text.Word(edit.name);
			for (const auto& change : edit.changes)
			{
				if (change.after)
					continue;
				text.Line("gone");
				text.Word(change.before->id.Text());
			}
			for (const auto& change : edit.changes)
			{
				if (change.after)
					WriteObject(text, *change.after, blocks_, names, texts_);
			}
			loose_.insert(names.begin(), names.end());
			auto lines = text.Take();
			RecordHeader header;
			header.size = static_cast<std::uint32_t>(lines.size());
			auto name = Blocks::NameOf(std::as_bytes(std::span(lines)));
			std::memcpy(header.name, name.data(), sizeof(header.name));
			std::ofstream file(folder_ / "autosave", std::ios::binary | std::ios::app);
			file.write(reinterpret_cast<const char*>(&header), sizeof(header));
			file.write(lines.data(), static_cast<std::streamsize>(lines.size()));
			file.flush();
			return file.good();
		}
		catch (const std::exception&)
		{
			return false;
		}
	}

	std::expected<MapFile::Opened, std::string> MapFile::Open(const std::filesystem::path& path)
	{
		try
		{
			Opened opened;
			opened.file = std::make_unique<MapFile>(path);
			opened.file->Finish();
			opened.file->Load(opened);
			opened.file->Recover(opened);
			return opened;
		}
		catch (const std::exception& error)
		{
			return std::unexpected(error.what());
		}
	}

	void MapFile::Load(Opened& opened)
	{
		std::size_t parts = 0;
		{
			const auto lines = ReadFile(path_);
			TextReader text(lines);
			if (text.Done() || text.Word() != "gmxmap")
				text.Fail("not a GMX map");
			if (text.Number<int>() > 1)
				text.Fail("from a newer GMX");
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
		auto read = [&](std::size_t part, const std::filesystem::path& file, bool ours) {
			const auto lines = ReadFile(file);
			try
			{
				TextReader text(lines);
				Id last;
				while (!text.Done())
				{
					auto object = std::make_shared<const Object>(ReadObject(text, blocks_, names_[part]));
					const auto bucket = Table::BucketOf(object->id);
					if (ours && bucket / buckets == part && object->id > last)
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
			catch (const std::exception& error)
			{
				throw std::runtime_error(std::format("{}, {}", TextOf(file), error.what()));
			}
		};
		Parallel(parts, [&](std::size_t part) {
			std::error_code error;
			if (auto file = FileOf(part, bits_); std::filesystem::exists(file, error))
				read(part, file, true);
		});

		opened.objects = Table(std::move(table));
		std::ranges::sort(strays, {}, [](const ObjectPtr& object) { return object->id; });
		for (auto& object : strays)
		{
			const auto id = object->id;
			if (opened.objects.Find(id))
				opened.warnings.push_back(std::format("object {} is there twice, one was left out", id.Text()));
			else
				opened.objects.Put(std::move(object));
			stale[Table::BucketOf(id) / buckets] = true;
		}
		for (std::size_t part = 0; part < parts; ++part)
			stale_[part] = stale[part];
		saved_ = opened.objects;
		settings_ = opened.settings;
		exists_ = true;
	}

	void MapFile::Recover(Opened& opened)
	{
		std::error_code error;
		if (!std::filesystem::exists(folder_ / "autosave", error))
			return;
		const auto bytes = ReadFile(folder_ / "autosave");
		for (std::size_t at = 0; at + sizeof(RecordHeader) <= bytes.size();)
		{
			RecordHeader header, right;
			std::memcpy(&header, bytes.data() + at, sizeof(header));
			at += sizeof(header);
			if (std::memcmp(header.magic, right.magic, sizeof(right.magic)) || header.size > bytes.size() - at)
				break;
			std::string_view lines(bytes.data() + at, header.size);
			at += header.size;
			// cut short by what stopped the editor
			if (Blocks::NameOf(std::as_bytes(std::span(lines))) != std::string_view(header.name, sizeof(header.name)))
				break;
			try
			{
				Recovered edit;
				std::vector<std::string> names;
				TextReader text(lines);
				if (text.Word() != "edit")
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
				opened.unsaved.push_back(std::move(edit));
			}
			catch (const std::exception& problem)
			{
				opened.warnings.push_back(std::format("autosave ends early: {}", problem.what()));
				break;
			}
		}
	}
}

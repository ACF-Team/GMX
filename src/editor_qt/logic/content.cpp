#include "editor_qt/logic/content.h"

#include "editor/files.h"
#include "editor/game_materials.h"
#include "editor/ogg.h"
#include "editor_qt/logic/settings.h"

#include <algorithm>
#include <set>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr const char* GameFgd = "garrysmod.fgd";
		constexpr const char* GmxFgd = "gmx.fgd";

		/// Sorted, so it's the same each time
		std::vector<fs::path> In(const fs::path& folder, bool folders)
		{
			std::vector<fs::path> found;
			std::error_code error;
			for (fs::directory_iterator at(folder, fs::directory_options::skip_permission_denied, error), end; !error && at != end; at.increment(error))
			{
				std::error_code unknown;
				if (at->is_directory(unknown) == folders)
					found.push_back(at->path());
			}
			std::ranges::sort(found);
			return found;
		}

		std::optional<std::string> TextIn(const fs::path& path)
		{
			try
			{
				return ReadFile(path);
			}
			catch (const FileProblem&)
			{
				return std::nullopt;
			}
		}
	}

	Content::Worker::Worker()
		: thread_([this](std::stop_token stop) {
			  std::unique_lock lock(mutex_);
			  while (wake_.wait(lock, stop, [this] { return !jobs_.empty(); }))
			  {
				  const auto job = std::move(jobs_.front());
				  jobs_.erase(jobs_.begin());
				  working_ = true;
				  lock.unlock();
				  job(stop);
				  lock.lock();
				  working_ = false;
			  }
		  })
	{
	}

	void Content::Worker::Do(std::function<void(std::stop_token)> job)
	{
		std::scoped_lock lock(mutex_);
		jobs_.push_back(std::move(job));
		wake_.notify_one();
	}

	bool Content::Worker::Busy() const
	{
		std::scoped_lock lock(mutex_);
		return working_ || !jobs_.empty();
	}

	Content::Content(Places places, std::function<void()> arrived) : places_(std::move(places)), arrived_(std::move(arrived)) {}

	std::vector<Editor::Fgd> Content::FindFgds() const
	{
		std::vector<Editor::Fgd> found;
		std::error_code error;
		if (const auto path = places_.game / "bin" / GameFgd; fs::exists(path, error))
			found.push_back({GameFgd, "Garry's Mod", true, path});
		found.push_back({GmxFgd, "GMX", true, {}});
		for (const auto& addon : In(places_.game / "garrysmod/addons", true))
		{
			auto folders = In(addon, true);
			folders.insert(folders.begin(), addon);
			for (const auto& folder : folders)
			{
				for (const auto& file : In(folder, false))
				{
					if (Lowered(SlashedOf(file.extension())) == ".fgd")
						found.push_back({SlashedOf(file.lexically_relative(addon.parent_path())), SlashedOf(addon.filename()), true, file});
				}
			}
		}
		return found;
	}

	void Content::WriteLog(const std::vector<std::string>& lines) const
	{
		if (places_.kept.empty())
			return;
		std::string all;
		for (const auto& line : lines)
			all += line + "\n";
		try
		{
			MakeFolder(places_.kept);
			WriteFile(places_.kept / "fgds.log", all);
		}
		catch (const FileProblem&)
		{
		}
	}

	void Content::Arrive(std::shared_ptr<const GameFiles> files)
	{
		Found found;
		const auto list = [&](std::string_view folder, std::initializer_list<std::string_view> ends, bool whole) {
			std::vector<std::string> names;
			const auto [first, last] = files->Under(folder);
			for (auto i = first; i < last; ++i)
			{
				const auto name = files->Name(i);
				for (const auto end : ends)
				{
					if (name.ends_with(end))
						names.emplace_back(name.substr(folder.size(), name.size() - folder.size() - (whole ? 0 : end.size())));
				}
			}
			return names;
		};
		const auto shared = [](std::vector<std::string> names) { return std::make_shared<const std::vector<std::string>>(std::move(names)); };
		found.materials = shared(list("materials/", {".vmt"}, false));
		found.models = shared(list("models/", {".mdl"}, true));
		found.scripts = ReadGameSounds(*files);
		auto sounds = list("sound/", {".wav", ".mp3", ".ogg"}, true);
		for (const auto& [name, file] : found.scripts)
			sounds.push_back(name);
		std::ranges::sort(sounds);
		found.sounds = shared(std::move(sounds));
		found.files = std::move(files);
		{
			std::scoped_lock lock(mutex_);
			found_ = std::move(found);
		}
		arrived_();
	}

	void Content::FindFiles(const std::stop_token& stop)
	{
		const auto list = places_.kept.empty() ? fs::path() : places_.kept / "files";
		// the last ones, at once
		const auto before = list.empty() ? nullptr : GameFiles::Load(list);
		if (before)
			Arrive(before);
		const auto places = PlacesOf(places_.game);
		const auto files = GameFiles::Find(places, before.get(), stop);
		if (!files)
			return;
		known_ = places;
		own_ = files;
		if (!before || !files->Same(*before))
		{
			Arrive(files);
			if (!list.empty())
				files->Save(list);
		}
		if (!map_.empty())
			AddMap(map_, stop);
	}

	void Content::AddMap(const fs::path& bsp, const std::stop_token& stop)
	{
		const bool had = !map_.empty();
		map_ = bsp;
		if (!own_ || (!had && bsp.empty()))
			return;
		auto places = known_;
		if (!bsp.empty())
			places.insert(places.begin(), {bsp, GamePlace::Kind::Map});
		if (auto files = bsp.empty() ? own_ : GameFiles::Find(places, own_.get(), stop))
			Arrive(std::move(files));
	}

	void Content::UseMap(const fs::path& bsp)
	{
		fileWork_.Do([this, bsp](const std::stop_token& stop) { AddMap(bsp, stop); });
	}

	void Content::Find()
	{
		fileWork_.Do([this](const std::stop_token& stop) { FindFiles(stop); });
		fgdWork_.Do([this](std::stop_token) {
			auto fgds = FindFgds();
			{
				std::scoped_lock lock(mutex_);
				fgds_ = std::move(fgds);
			}
			arrived_();
		});
	}

	void Content::ReadFgds(const std::vector<Editor::Fgd>& fgds)
	{
		fgdWork_.Do([this, fgds](std::stop_token stop) {
			Fgd read;
			// an addon that includes the game's doesn't put back what others changed
			std::set<fs::path> had;
			for (const auto& fgd : fgds)
			{
				if (!fgd.on || stop.stop_requested())
					continue;
				const auto path = !fgd.path.empty() ? fgd.path : PathOf(fgd.file);
				had.insert(path.lexically_normal());
				const auto text = fgd.file == GmxFgd ? places_.gmxFgd : TextIn(path).value_or("");
				read.Read(fgd.file, text, [&](std::string_view name) -> std::optional<std::string> {
					// beside it, or the game's
					for (const auto& folder : {path.parent_path(), places_.game / "bin"})
					{
						const auto beside = (folder / PathOf(name)).lexically_normal();
						if (had.contains(beside))
							return "";
						if (auto included = TextIn(beside))
						{
							had.insert(beside);
							return included;
						}
					}
					return std::nullopt;
				});
			}
			WriteLog(read.Log());
			{
				std::scoped_lock lock(mutex_);
				classes_ = std::move(read);
			}
			arrived_();
		});
	}

	void Content::Take(Editor& editor, const Store& store)
	{
		std::unique_lock lock(mutex_);
		auto fgds = std::exchange(fgds_, {});
		auto classes = std::exchange(classes_, {});
		auto found = std::exchange(found_, {});
		lock.unlock();
		if (fgds)
		{
			editor.fgds = std::move(*fgds);
			TakeFgds(editor, store);
			ReadFgds(editor.fgds);
		}
		if (classes)
		{
			editor.entities = {};
			std::vector<std::string> names;
			for (const auto& each : classes->Classes())
			{
				if (each.kind != FgdClass::Kind::Base)
					editor.entities.Add(InfoOf(each));
			}
			for (const auto& [name, info] : editor.entities.All())
				names.push_back(name);
			editor.libraries[2].Set(std::move(names));
		}
		if (found)
		{
			files_ = std::move(found->files);
			sizes_.clear();
			scripts_.swap(found->scripts);
			editor.libraries[0].items.swap(found->materials);
			editor.libraries[1].items.swap(found->models);
			editor.libraries[3].items.swap(found->sounds);
			// letting go of so many names takes a while
			fileWork_.Do([old = std::make_shared<Found>(std::move(*found))](std::stop_token) mutable { old.reset(); });
		}
		if (classes || found)
			editor.Tell(Editor::What::Content);
	}

	std::string Content::SoundFileOf(const std::string& sound) const
	{
		const auto script = scripts_.find(sound);
		return script != scripts_.end() ? script->second : SoundFile(sound);
	}

	void Content::ReadSound(const std::string& sound, std::function<void(std::shared_ptr<const Sound>)> done)
	{
		if (!files_)
			return;
		soundWork_.Do([files = files_, file = SoundFileOf(sound), done = std::move(done)](const std::stop_token& stop) {
			auto bytes = files->Read("sound/" + file);
			Sound read{{}, file.substr(file.rfind('.') + 1)};
			if (bytes && read.type == "ogg")
			{
				bytes = WavOfOgg(*bytes, stop);
				read.type = "wav";
			}
			if (!bytes)
				return;
			read.bytes = std::move(*bytes);
			done(std::make_shared<const Sound>(std::move(read)));
		});
	}

	std::pair<int, int> Content::SizeOf(const std::string& material)
	{
		if (!files_)
			return {0, 0};
		const auto [size, fresh] = sizes_.try_emplace(material);
		if (fresh)
			size->second = MaterialSize(*files_, material);
		return size->second;
	}
}

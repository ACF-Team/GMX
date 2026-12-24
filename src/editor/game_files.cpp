#include "editor/game_files.h"

#include "editor/files.h"
#include "editor/parallel.h"

#include "gmx/world/vmt.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <type_traits>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		namespace fs = std::filesystem;

		/// The rest has nothing for a map
		constexpr std::string_view Listed[] = {"materials/", "models/", "sound/", "scripts/", "particles/"};
		constexpr std::uint16_t InDirectory = 0x7fff;
		constexpr std::uint32_t Magic = 0x46584d47, Version = 1;
		constexpr std::size_t LongestName = 1024;

		std::uint64_t TimeOf(const fs::file_time_type& time) { return static_cast<std::uint64_t>(time.time_since_epoch().count()); }

		/// Reads from a file's bytes, and only as far as they go
		class Bytes
		{
		public:
			explicit Bytes(std::string_view bytes) : bytes_(bytes) {}

			template <class T>
				requires std::is_trivially_copyable_v<T>
			T Take()
			{
				T value{};
				if (Has(sizeof(T)))
					std::memcpy(&value, bytes_.data() + at_, sizeof(T));
				at_ += sizeof(T);
				return value;
			}
			/// Up to a 0
			std::string_view Text()
			{
				const auto end = at_ < bytes_.size() ? bytes_.find('\0', at_) : bytes_.npos;
				if (end == bytes_.npos)
				{
					at_ = bytes_.size() + 1;
					return {};
				}
				const auto text = bytes_.substr(at_, end - at_);
				at_ = end + 1;
				return text;
			}
			std::string_view Take(std::size_t count)
			{
				const auto part = Has(count) ? bytes_.substr(at_, count) : std::string_view();
				Skip(count);
				return part;
			}
			void Skip(std::size_t count) { at_ = Has(count) ? at_ + count : bytes_.size() + 1; }
			bool Has(std::size_t count) const { return Right() && count <= bytes_.size() - at_; }
			/// Whether it never went past the end
			bool Right() const { return at_ <= bytes_.size(); }
			std::size_t Where() const { return at_; }

		private:
			std::string_view bytes_;
			std::size_t at_ = 0;
		};

		bool ReadAt(std::ifstream& file, std::uint64_t at, char* to, std::size_t count)
		{
			file.clear();
			file.seekg(static_cast<std::streamoff>(at));
			file.read(to, static_cast<std::streamsize>(count));
			return static_cast<std::size_t>(file.gcount()) == count;
		}

		/// Quick, and different when a file was cut short or mixed up
		std::uint64_t SumOf(std::string_view bytes)
		{
			std::uint64_t sum = bytes.size();
			for (std::size_t at = 0; at < bytes.size(); at += 8)
			{
				std::uint64_t word = 0;
				std::memcpy(&word, bytes.data() + at, std::min<std::size_t>(8, bytes.size() - at));
				sum = (sum ^ word) * 0x9e3779b97f4a7c15u;
				sum ^= sum >> 29;
			}
			return sum;
		}

		void Put(std::string& out, const auto& value) { out.append(reinterpret_cast<const char*>(&value), sizeof(value)); }
		void PutText(std::string& out, std::string_view text)
		{
			Put(out, static_cast<std::uint64_t>(text.size()));
			out += text;
		}
		template <class T>
		void PutAll(std::string& out, const std::vector<T>& all)
		{
			PutText(out, {reinterpret_cast<const char*>(all.data()), all.size() * sizeof(T)});
		}
		std::string_view TakeText(Bytes& in) { return in.Take(static_cast<std::size_t>(in.Take<std::uint64_t>())); }
		template <class T>
		std::vector<T> TakeAll(Bytes& in)
		{
			const auto bytes = TakeText(in);
			std::vector<T> all(bytes.size() / sizeof(T));
			if (!all.empty())
				std::memcpy(all.data(), bytes.data(), all.size() * sizeof(T));
			return all;
		}
	}

	void GameFiles::Add(Pack& pack, std::string_view name, Entry entry)
	{
		const auto lower = world::Normalized(name);
		if (name.size() > LongestName || pack.names.size() > UINT32_MAX - 2 * LongestName || std::ranges::none_of(Listed, [&](std::string_view each) { return lower.starts_with(each); }))
			return;
		entry.name = static_cast<std::uint32_t>(pack.names.size());
		entry.nameSize = static_cast<std::uint16_t>(name.size());
		pack.names += lower;
		if (pack.place.kind == GamePlace::Kind::Folder && lower != name)
		{
			pack.names += name;
			entry.part = 1;
		}
		pack.entries.push_back(entry);
	}

	bool GameFiles::OpenFolder(Pack& pack, const std::stop_token& stop)
	{
		const auto root = SlashedOf(pack.place.path / "").size();
		// "Materials" too, where that's another folder
		std::vector<fs::path> folders;
		std::error_code none;
		for (fs::directory_iterator at(pack.place.path, none), end; !none && at != end; at.increment(none))
		{
			if (std::ranges::contains(Listed, world::Normalized(SlashedOf(at->path().filename())) + "/"))
				folders.push_back(at->path());
		}
		std::ranges::sort(folders);
		for (const auto& from : folders)
		{
			std::error_code error;
			for (fs::recursive_directory_iterator at(from, fs::directory_options::skip_permission_denied, error), end; !error && at != end; at.increment(error))
			{
				if (stop.stop_requested())
					return false;
				std::error_code unknown;
				if (!at->is_regular_file(unknown))
					continue;
				Entry entry;
				entry.size = at->file_size(unknown);
				entry.at = TimeOf(at->last_write_time(unknown));
				Add(pack, SlashedOf(at->path()).substr(root), entry);
			}
		}
		return true;
	}

	bool GameFiles::OpenVpk(Pack& pack)
	{
		std::ifstream file(pack.place.path, std::ios::binary);
		std::uint32_t header[3] = {};
		constexpr std::uint32_t signature = 0x55aa1234;
		if (!ReadAt(file, 0, reinterpret_cast<char*>(header), sizeof(header)) || header[0] != signature || (header[1] != 1 && header[1] != 2) || header[2] > pack.size)
			return false;
		const std::size_t start = header[1] == 1 ? 12 : 28;
		std::string tree(header[2], '\0');
		if (!ReadAt(file, start, tree.data(), tree.size()))
			return false;
		Bytes in(tree);
		for (std::string name; in.Has(2);)
		{
			const auto type = in.Text();
			if (type.empty())
				break;
			while (in.Right())
			{
				const auto place = in.Text();
				if (place.empty())
					break;
				while (in.Right())
				{
					const auto own = in.Text();
					if (own.empty())
						break;
					in.Skip(4);
					Entry entry;
					entry.headSize = in.Take<std::uint16_t>();
					entry.part = in.Take<std::uint16_t>();
					entry.at = in.Take<std::uint32_t>();
					entry.size = in.Take<std::uint32_t>();
					in.Skip(2);
					entry.head = static_cast<std::uint32_t>(start + in.Where());
					in.Skip(entry.headSize);
					if (entry.part == InDirectory)
						entry.at += start + tree.size();
					if (!in.Right())
						break;
					name.clear();
					// a space stands for nothing
					if (place != " ")
						name.append(place) += '/';
					name += own;
					if (type != " ")
						(name += '.') += type;
					Add(pack, name, entry);
				}
			}
		}
		return true;
	}

	bool GameFiles::OpenGma(Pack& pack)
	{
		std::ifstream file(pack.place.path, std::ios::binary);
		std::string bytes;
		// its list is at the start, as long as it is
		for (std::size_t size = 1 << 16;; size *= 8)
		{
			size = static_cast<std::size_t>(std::min<std::uint64_t>(size, pack.size));
			const auto had = bytes.size();
			bytes.resize(size);
			if (!ReadAt(file, had, bytes.data() + had, size - had))
				return false;
			Bytes in(bytes);
			if (in.Take(4) != "GMAD")
				return false;
			const auto version = in.Take<std::uint8_t>();
			in.Skip(16);
			while (version > 1 && !in.Text().empty())
				;
			const auto title = in.Text();
			in.Text();
			in.Text();
			in.Skip(4);
			pack.entries.clear();
			pack.names.clear();
			std::uint64_t at = 0;
			while (in.Take<std::uint32_t>() != 0 && in.Right())
			{
				const auto name = in.Text();
				Entry entry;
				entry.part = InDirectory;
				entry.at = at;
				entry.size = in.Take<std::uint64_t>();
				in.Skip(4);
				if (!in.Right() || entry.size > pack.size - at)
					break;
				at += entry.size;
				Add(pack, name, entry);
			}
			if (in.Right())
			{
				if (!title.empty())
					pack.place.addon = title;
				for (auto& entry : pack.entries)
					entry.at += in.Where();
				return true;
			}
			if (size == pack.size)
				return false;
		}
	}

	bool GameFiles::OpenMap(Pack& pack)
	{
		std::ifstream file(pack.place.path, std::ios::binary);
		// dheader_t's lump 40 is a zip
		constexpr std::size_t lump = 8 + 40 * 16;
		std::string header(lump + 8, '\0');
		if (!ReadAt(file, 0, header.data(), header.size()) || !header.starts_with("VBSP"))
			return false;
		Bytes at(std::string_view(header).substr(lump));
		const std::uint64_t start = at.Take<std::uint32_t>(), size = at.Take<std::uint32_t>();
		constexpr std::size_t endSize = 22, longestComment = 0xffff;
		if (start + size > pack.size || size < endSize)
			return false;
		std::string end(static_cast<std::size_t>(std::min<std::uint64_t>(size, endSize + longestComment)), '\0');
		if (!ReadAt(file, start + size - end.size(), end.data(), end.size()))
			return false;
		const auto last = end.rfind("PK\x05\x06");
		if (last == end.npos || end.size() - last < endSize)
			return false;
		Bytes tail(std::string_view(end).substr(last + 12));
		const std::uint64_t listSize = tail.Take<std::uint32_t>(), listAt = tail.Take<std::uint32_t>();
		if (listAt + listSize > size)
			return false;
		std::string list(static_cast<std::size_t>(listSize), '\0');
		if (!ReadAt(file, start + listAt, list.data(), list.size()))
			return false;
		Bytes in(list);
		while (in.Take(4) == "PK\x01\x02")
		{
			in.Skip(6);
			const auto method = in.Take<std::uint16_t>();
			in.Skip(8);
			Entry entry;
			entry.part = InDirectory;
			entry.size = in.Take<std::uint32_t>();
			in.Skip(4);
			const std::size_t name = in.Take<std::uint16_t>(), more = in.Take<std::uint16_t>(), comment = in.Take<std::uint16_t>();
			in.Skip(8);
			const std::uint64_t local = in.Take<std::uint32_t>();
			const auto text = in.Take(name);
			in.Skip(more + comment);
			// a compiler makes those under maps itself
			char sizes[4] = {};
			if (!in.Right() || method != 0 || world::Normalized(text).starts_with("materials/maps/") || !ReadAt(file, start + local + 26, sizes, sizeof(sizes)))
				continue;
			Bytes lengths({sizes, sizeof(sizes)});
			const std::uint64_t before = lengths.Take<std::uint16_t>();
			entry.at = start + local + 30 + before + lengths.Take<std::uint16_t>();
			if (entry.at + entry.size <= start + size)
				Add(pack, text, entry);
		}
		return true;
	}

	GameFiles::PackPtr GameFiles::Open(const GamePlace& place, const std::stop_token& stop)
	{
		auto pack = std::make_shared<Pack>();
		pack->place = place;
		std::error_code error;
		if (place.kind != GamePlace::Kind::Folder)
		{
			pack->size = fs::file_size(place.path, error);
			pack->time = TimeOf(fs::last_write_time(place.path, error));
		}
		const auto open = [&] {
			switch (place.kind)
			{
			case GamePlace::Kind::Folder:
				return OpenFolder(*pack, stop);
			case GamePlace::Kind::Vpk:
				return OpenVpk(*pack);
			case GamePlace::Kind::Gma:
				return OpenGma(*pack);
			case GamePlace::Kind::Map:
				return OpenMap(*pack);
			}
			return false;
		};
		if (error || !open())
		{
			pack->entries.clear();
			pack->names.clear();
		}
		std::ranges::stable_sort(pack->entries, {}, [&](const Entry& entry) { return NameIn(*pack, entry); });
		pack->entries.shrink_to_fit();
		pack->names.shrink_to_fit();
		return pack;
	}

	std::shared_ptr<const GameFiles> GameFiles::Find(std::span<const GamePlace> places, const GameFiles* before, std::stop_token stop)
	{
		auto files = std::make_shared<GameFiles>();
		files->packs_.resize(places.size());
		std::map<fs::path, PackPtr> known;
		for (const auto& pack : before ? before->packs_ : std::vector<PackPtr>())
			known.emplace(pack->place.path, pack);
		Parallel(places.size(), [&](std::size_t i) {
			if (stop.stop_requested())
				return;
			const auto found = known.find(places[i].path);
			auto was = found != known.end() && found->second->place.kind == places[i].kind ? found->second : nullptr;
			std::error_code error;
			if (was && was->place.kind != GamePlace::Kind::Folder && fs::file_size(places[i].path, error) == was->size && TimeOf(fs::last_write_time(places[i].path, error)) == was->time)
			{
				files->packs_[i] = std::move(was);
				return;
			}
			auto now = Open(places[i], stop);
			const bool same = was && now->names == was->names && now->entries.size() == was->entries.size() &&
				std::equal(now->entries.begin(), now->entries.end(), was->entries.begin(), [](const Entry& a, const Entry& b) { return a.name == b.name && a.at == b.at && a.size == b.size; });
			files->packs_[i] = same ? std::move(was) : std::move(now);
		});
		if (stop.stop_requested())
			return nullptr;
		if (before && files->packs_ == before->packs_)
			files->sorted_ = before->sorted_;
		else
			files->Sort();
		return files;
	}

	void GameFiles::Sort()
	{
		sorted_.clear();
		// a run for each pack, joined two by two
		std::vector<std::size_t> starts{0};
		for (std::uint32_t pack = 0; pack < packs_.size(); ++pack)
		{
			for (std::uint32_t entry = 0; entry < packs_[pack]->entries.size(); ++entry)
				sorted_.push_back({pack, entry});
			starts.push_back(sorted_.size());
		}
		auto name = [&](const Place& place) { return NameIn(*packs_[place.pack], packs_[place.pack]->entries[place.entry]); };
		while (starts.size() > 2)
		{
			Parallel((starts.size() - 1) / 2, [&](std::size_t i) {
				const auto at = [&](std::size_t start) { return sorted_.begin() + static_cast<std::ptrdiff_t>(starts[start]); };
				std::inplace_merge(at(2 * i), at(2 * i + 1), at(2 * i + 2), [&](const Place& a, const Place& b) { return name(a) < name(b); });
			});
			std::vector<std::size_t> joined;
			for (std::size_t i = 0; i < starts.size(); i += 2)
				joined.push_back(starts[i]);
			if (joined.back() != sorted_.size())
				joined.push_back(sorted_.size());
			starts = std::move(joined);
		}
		// the first pack's of each name
		const auto rest = std::ranges::unique(sorted_, {}, name);
		sorted_.erase(rest.begin(), rest.end());
		sorted_.shrink_to_fit();
	}

	std::shared_ptr<const GameFiles> GameFiles::Load(const fs::path& path)
	{
		std::string bytes;
		try
		{
			bytes = ReadFile(path);
		}
		catch (const FileProblem&)
		{
			return nullptr;
		}
		std::uint64_t sum = 0;
		if (bytes.size() < sizeof(sum))
			return nullptr;
		const auto rest = std::string_view(bytes).substr(0, bytes.size() - sizeof(sum));
		std::memcpy(&sum, rest.data() + rest.size(), sizeof(sum));
		Bytes in(rest);
		if (in.Take<std::uint32_t>() != Magic || in.Take<std::uint32_t>() != Version || sum != SumOf(rest))
			return nullptr;
		auto files = std::make_shared<GameFiles>();
		for (auto count = in.Take<std::uint64_t>(); count > 0 && in.Right(); --count)
		{
			auto pack = std::make_shared<Pack>();
			pack->place.path = PathOf(TakeText(in));
			pack->place.kind = in.Take<GamePlace::Kind>();
			pack->place.addon = TakeText(in);
			pack->size = in.Take<std::uint64_t>();
			pack->time = in.Take<std::uint64_t>();
			pack->names = TakeText(in);
			pack->entries = TakeAll<Entry>(in);
			files->packs_.push_back(std::move(pack));
		}
		files->sorted_ = TakeAll<Place>(in);
		return in.Right() ? files : nullptr;
	}

	bool GameFiles::Save(const fs::path& path) const
	{
		std::string out;
		Put(out, Magic);
		Put(out, Version);
		Put(out, static_cast<std::uint64_t>(packs_.size()));
		for (const auto& pack : packs_)
		{
			PutText(out, SlashedOf(pack->place.path));
			Put(out, pack->place.kind);
			PutText(out, pack->place.addon);
			Put(out, pack->size);
			Put(out, pack->time);
			PutText(out, pack->names);
			PutAll(out, pack->entries);
		}
		PutAll(out, sorted_);
		Put(out, SumOf(out));
		try
		{
			auto part = path;
			part += ".part";
			MakeFolder(path.parent_path());
			WriteFile(part, out);
			MoveFileOver(part, path);
			return true;
		}
		catch (const FileProblem&)
		{
			return false;
		}
	}

	std::string_view GameFiles::Name(std::size_t file) const
	{
		return NameIn(*packs_[sorted_[file].pack], At(file));
	}

	std::pair<std::size_t, std::size_t> GameFiles::Under(std::string_view start) const
	{
		auto name = [this](const Place& place) { return Name(static_cast<std::size_t>(&place - sorted_.data())); };
		const auto first = std::ranges::lower_bound(sorted_, start, {}, name);
		const auto last = std::partition_point(first, sorted_.end(), [&](const Place& place) { return name(place).starts_with(start); });
		return {static_cast<std::size_t>(first - sorted_.begin()), static_cast<std::size_t>(last - sorted_.begin())};
	}

	std::optional<std::size_t> GameFiles::Find(std::string_view name) const
	{
		const auto file = Under(name).first;
		return file < sorted_.size() && Name(file) == name ? std::optional(file) : std::nullopt;
	}

	std::optional<std::vector<std::uint8_t>> GameFiles::Read(std::string_view name, std::size_t most) const
	{
		const auto file = Find(name);
		return file ? Read(*file, most) : std::nullopt;
	}

	std::optional<std::vector<std::uint8_t>> GameFiles::Read(std::size_t file, std::size_t most) const
	{
		const auto& pack = *packs_[sorted_[file].pack];
		const auto& entry = At(file);
		const bool folder = pack.place.kind == GamePlace::Kind::Folder;
		auto path = pack.place.path;
		if (folder)
			path /= PathOf(std::string_view(pack.names).substr(entry.name + (entry.part ? entry.nameSize : 0), entry.nameSize));
		std::vector<std::uint8_t> bytes(std::min<std::size_t>(most, SizeOf(file)));
		auto* to = reinterpret_cast<char*>(bytes.data());
		const auto head = std::min<std::size_t>(entry.headSize, bytes.size());
		if (head > 0)
		{
			std::ifstream in(path, std::ios::binary);
			if (!ReadAt(in, entry.head, to, head))
				return std::nullopt;
		}
		if (head == bytes.size())
			return bytes;
		if (pack.place.kind == GamePlace::Kind::Vpk && entry.part != InDirectory)
		{
			// garrysmod_dir.vpk's are in garrysmod_000.vpk and on
			auto name = SlashedOf(path.filename());
			name.resize(name.size() - std::string_view("dir.vpk").size());
			const auto number = std::to_string(entry.part);
			path.replace_filename(PathOf(name + std::string(3 - std::min<std::size_t>(3, number.size()), '0') + number + ".vpk"));
		}
		std::ifstream in(path, std::ios::binary);
		if (!ReadAt(in, folder ? 0 : entry.at, to + head, bytes.size() - head))
			return std::nullopt;
		return bytes;
	}

	std::size_t GameFiles::SizeOf(std::size_t file) const
	{
		const auto& entry = At(file);
		return static_cast<std::size_t>(entry.headSize + entry.size);
	}

	std::uint64_t GameFiles::StampOf(std::size_t file) const
	{
		const auto& pack = *packs_[sorted_[file].pack];
		const auto& entry = At(file);
		std::string all = SlashedOf(pack.place.path);
		for (const auto number : {pack.size, pack.time, entry.at, entry.size, static_cast<std::uint64_t>(entry.head)})
			Put(all, number);
		return SumOf(all);
	}

	const GamePlace& GameFiles::PlaceOf(std::size_t file) const
	{
		return packs_[sorted_[file].pack]->place;
	}

	bool GameFiles::Same(const GameFiles& other) const
	{
		return packs_ == other.packs_;
	}
}

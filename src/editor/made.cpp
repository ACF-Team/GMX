#include "editor/made.h"

#include "editor/blocks.h"
#include "editor/files.h"
#include "editor/object_text.h"
#include "editor/parallel.h"

#include "hammer/hammermesh.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <ranges>
#include <unordered_set>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		/// The map's own id for something WriteForPrograms wrote
		constexpr std::string_view OwnId = "gmxid";
		constexpr std::string_view OwnIdKey = "editor/gmxid";
		constexpr std::string_view TagKey = "editor/tag";
		/// What OpenStreetMap ways a road is of
		constexpr std::string_view WaysKey = "editor/osmways";
		constexpr std::array Tags{std::string_view("generated="), std::string_view("sign=")};

		struct Header
		{
			std::array<char, 8> magic{'g', 'm', 'x', 'm', 'a', 'd', 'e', '1'};
			std::uint64_t count = 0;
		};
		struct Record
		{
			std::uint64_t id = 0;
			std::uint64_t hash = 0;
		};

		std::filesystem::path FolderOf(std::filesystem::path map) { return map.replace_extension(); }

		std::uint64_t HashOf(std::string_view text, std::uint64_t hash = 0xcbf29ce484222325ull)
		{
			for (; text.size() >= 8; text.remove_prefix(8))
			{
				std::uint64_t word;
				std::memcpy(&word, text.data(), sizeof(word));
				hash = (hash ^ word) * 0x9e3779b97f4a7c15ull;
				hash ^= hash >> 32;
			}
			for (char c : text)
				hash = (hash ^ static_cast<std::uint8_t>(c)) * 0x100000001b3ull;
			return hash ^ (hash >> 29);
		}

		bool IsFolder(const Object& object) { return !object.entity && std::holds_alternative<std::monostate>(object.shape); }

		const std::string* SettingOf(const Object& object, std::string_view key)
		{
			if (object.settings)
			{
				for (const auto& [name, value] : *object.settings)
				{
					if (name == key)
						return &value.Str();
				}
			}
			return nullptr;
		}

		/// The object of a table a setting's value names
		const ObjectPtr& Named(const Table& objects, const SharedText& value)
		{
			static const ObjectPtr none;
			if (value.size() != 16)
				return none;
			const auto id = Id::Parse(value.Str());
			return id ? objects.Find(*id) : none;
		}

		template <class Fn>
		void EachBucket(const Table& objects, Fn&& fn)
		{
			ForEach(Table::BucketCount, 16, Threads::All, [&](std::size_t bucket) { fn(bucket, objects.At(bucket)); });
		}

		/// What's in objects as a number each. Its own id isn't in it, and others it names are by what's in them
		class Contents
		{
		public:
			Contents(const Table& objects, const std::filesystem::path& map) : objects_(objects), blocks_(FolderOf(map) / "data")
			{
				std::mutex mutex;
				std::unordered_set<Id> named;
				EachBucket(objects, [&](std::size_t, const Table::Bucket& bucket) {
					std::unordered_set<Id> here;
					for (const auto& object : bucket)
					{
						if (object->settings)
						{
							for (const auto& [key, value] : *object->settings)
							{
								if (const auto& other = Named(objects, value))
									here.insert(other->id);
							}
						}
						if (object->folder)
							here.insert(object->folder);
					}
					std::scoped_lock lock(mutex);
					named.insert(here.begin(), here.end());
				});
				ShapeTexts texts;
				for (const auto id : named)
				{
					if (const auto& object = objects.Find(id))
						named_.emplace(id, IsFolder(*object) ? HashOf(PathOf(*object)) : Hash(*object, texts, false));
				}
			}

			std::uint64_t Of(const Object& object, ShapeTexts& texts) const { return Hash(object, texts, true); }

			/// Its name after those of the folders it's in
			std::string PathOf(const Object& folder) const
			{
				std::string path = folder.name;
				const Object* at = &folder;
				for (int deep = 0; at->folder && deep < 64; ++deep)
				{
					const auto& over = objects_.Find(at->folder);
					if (!over)
						break;
					at = over.get();
					path = at->name.Str() + '\n' + path;
				}
				return path;
			}

		private:
			std::uint64_t Hash(const Object& object, ShapeTexts& texts, bool follow) const
			{
				auto plain = object;
				plain.id = Id{1};
				plain.folder = {};
				plain.hidden = false;
				if (object.settings)
				{
					auto settings = std::make_shared<Settings>(*object.settings);
					std::erase_if(*settings, [](const auto& setting) { return setting.first == OwnIdKey; });
					if (follow)
					{
						for (auto& [key, value] : *settings)
						{
							const auto id = value.size() == 16 ? Id::Parse(value.Str()) : std::nullopt;
							if (const auto found = id ? named_.find(*id) : named_.end(); found != named_.end())
								value = std::format("{:x}", found->second);
						}
					}
					plain.settings = settings->empty() ? nullptr : std::move(settings);
				}
				TextWriter text;
				std::vector<std::string> names;
				WriteObject(text, plain, blocks_, names, texts);
				auto hash = HashOf(text.View());
				if (const auto found = follow && object.folder ? named_.find(object.folder) : named_.end(); found != named_.end())
					hash ^= found->second * 0x9e3779b97f4a7c15ull;
				return hash;
			}

			const Table& objects_;
			Blocks blocks_;
			std::unordered_map<Id, std::uint64_t> named_;
		};

		/// A VMF's text
		class Vmf
		{
		public:
			void Begin(std::string_view name)
			{
				Tabs();
				(text_ += name) += '\n';
				Tabs();
				text_ += "{\n";
				++depth_;
			}
			void End()
			{
				--depth_;
				Tabs();
				text_ += "}\n";
			}
			void Key(std::string_view key, std::string_view value)
			{
				Tabs();
				((((text_ += '"') += key) += "\" \"") += value) += "\"\n";
			}
			void Three(std::string_view key, const math::Vector3d& at) { Key(key, std::format("{} {} {}", at.x, at.y, at.z)); }

			/// Settings named by the chunks they're in, a/b/c, as ImportMap makes them
			void Put(const Settings& settings)
			{
				std::vector<std::string> in;
				auto to = [&](const std::vector<std::string>& path) {
					std::size_t same = 0;
					while (same < in.size() && same < path.size() && in[same] == path[same])
						++same;
					while (in.size() > same)
						End(), in.pop_back();
					while (in.size() < path.size())
					{
						in.push_back(path[in.size()]);
						// one of several of its name
						Begin(std::string_view(in.back()).substr(0, in.back().find('#')));
					}
				};
				for (const auto& [name, value] : settings)
				{
					std::vector<std::string> path;
					std::string_view left = name;
					for (std::size_t at; (at = left.find('/')) != std::string_view::npos; left.remove_prefix(at + 1))
						path.emplace_back(left.substr(0, at));
					to(path);
					if (!left.empty())
						Key(left, value);
				}
				to({});
			}
			void Put(const Section& section)
			{
				Begin(section.name);
				Put(section.values);
				for (const auto& inner : section.sections)
					Put(inner);
				End();
			}

			std::string Take() { return std::move(text_); }

		private:
			void Tabs() { text_.append(depth_, '\t'); }

			std::string text_;
			std::size_t depth_ = 0;
		};

		hammermesh::HeightTile TileOf(const HeightTile& tile)
		{
			hammermesh::HeightTile out;
			out.x = tile.x;
			out.y = tile.y;
			out.channel = tile.channel;
			out.values.resize(tile.Size());
			for (std::size_t i = 0; i < out.values.size(); ++i)
				out.values[i] = tile[i];
			return out;
		}

		bool SameTiles(const std::vector<HeightTilePtr>& a, const std::vector<HeightTilePtr>& b)
		{
			if (a.size() != b.size())
				return false;
			auto order = [](const std::vector<HeightTilePtr>& tiles) {
				std::vector<const HeightTile*> sorted;
				for (const auto& tile : tiles)
					sorted.push_back(tile.get());
				std::ranges::sort(sorted, {}, [](const HeightTile* tile) { return std::tuple(tile->channel, tile->y, tile->x); });
				return sorted;
			};
			return std::ranges::equal(order(a), order(b), [](const HeightTile* x, const HeightTile* y) {
				if (x->channel != y->channel || x->x != y->x || x->y != y->y || x->Size() != y->Size())
					return false;
				for (std::size_t i = 0; i < x->Size(); ++i)
				{
					if ((*x)[i] != (*y)[i])
						return false;
				}
				return true;
			});
		}

		bool IsTagged(const Object& object)
		{
			return object.settings && std::ranges::any_of(*object.settings, [](const auto& setting) {
				const auto& [key, value] = setting;
				return (key == WaysKey && !value.Str().empty()) || (key == TagKey && std::ranges::any_of(Tags, [&](std::string_view start) { return value.Str().starts_with(start); }));
			});
		}

		std::unordered_map<Id, std::uint64_t> HashesOf(const Table& objects, const Contents& contents, const auto& wanted)
		{
			std::vector<std::vector<Record>> parts(Table::BucketCount);
			EachBucket(objects, [&](std::size_t number, const Table::Bucket& bucket) {
				ShapeTexts texts;
				for (const auto& object : bucket)
				{
					if (!IsFolder(*object) && wanted(*object))
						parts[number].push_back({object->id.value, contents.Of(*object, texts)});
				}
			});
			std::unordered_map<Id, std::uint64_t> out;
			std::size_t count = 0;
			for (const auto& part : parts)
				count += part.size();
			out.reserve(count);
			for (const auto& part : parts)
			{
				for (const auto& [id, hash] : part)
					out.emplace(Id{id}, hash);
			}
			return out;
		}
	}

	Made Made::Read(const std::filesystem::path& map)
	{
		Made made;
		std::ifstream file(FolderOf(map) / "made", std::ios::binary);
		Header header, right;
		if (!file.read(reinterpret_cast<char*>(&header), sizeof(header)) || header.magic != right.magic)
			return made;
		std::vector<Record> records(static_cast<std::size_t>(std::min<std::uint64_t>(header.count, 1ull << 32)));
		if (!file.read(reinterpret_cast<char*>(records.data()), static_cast<std::streamsize>(records.size() * sizeof(Record))))
			return made;
		made.objects.reserve(records.size());
		for (const auto& record : records)
			made.objects.emplace(Id{record.id}, record.hash);
		return made;
	}

	std::expected<void, std::string> Made::Write(const std::filesystem::path& map) const
	{
		std::vector<Record> records;
		records.reserve(objects.size());
		for (const auto& [id, hash] : objects)
			records.push_back({id.value, hash});
		std::ranges::sort(records, {}, &Record::id);
		const Header header{.count = records.size()};
		const auto path = FolderOf(map) / "made";
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file.write(reinterpret_cast<const char*>(&header), sizeof(header));
		file.write(reinterpret_cast<const char*>(records.data()), static_cast<std::streamsize>(records.size() * sizeof(Record)));
		if (!file.flush())
			return std::unexpected("made can't be written");
		return {};
	}

	Made MadeNow(const Table& objects, const std::filesystem::path& map, bool everything)
	{
		const Contents contents(objects, map);
		return Made{HashesOf(objects, contents, [&](const Object& object) { return everything || IsTagged(object); })};
	}

	std::expected<void, std::string> WriteForPrograms(const Table& objects, const Section& settings, const std::filesystem::path& vmf)
	{
		std::vector<ObjectPtr> grounds, airs, folders;
		objects.ForEach([&](const ObjectPtr& object) {
			if (std::holds_alternative<HeightmapPtr>(object->shape))
				grounds.push_back(object);
			else if (IsFolder(*object))
				folders.push_back(object);
			else if (object->entity && (object->entity->classname.Str().starts_with("gmx_atmosphere") || object->entity->classname == "gmx_space" || object->entity->classname == "gmx_map"))
				airs.push_back(object);
		});
		auto order = [](const ObjectPtr& object) {
			const auto* text = SettingOf(*object, "order");
			return text ? std::atoi(text->c_str()) : 0;
		};
		std::ranges::sort(grounds, [&](const ObjectPtr& a, const ObjectPtr& b) { return std::pair(order(a), a->id) < std::pair(order(b), b->id); });
		std::ranges::sort(folders, {}, [](const ObjectPtr& folder) { return std::pair(folder->name.Str(), folder->id); });

		int id = 1;
		std::vector<hammermesh::Heightmap> heightmaps;
		Vmf text;
		std::unordered_map<Id, std::vector<const Object*>> inside;
		for (const auto& folder : folders)
			inside[objects.Find(folder->folder) ? folder->folder : Id{}].push_back(folder.get());
		int group = 0;
		auto put = [&](auto& self, Id over) -> void {
			const auto found = inside.find(over);
			if (found == inside.end())
				return;
			for (const auto* folder : found->second)
			{
				text.Begin("visgroup");
				text.Key("name", folder->name);
				text.Key("visgroupid", std::to_string(++group));
				text.Key("color", "220 220 220");
				self(self, folder->id);
				text.End();
			}
		};
		text.Begin("visgroups");
		put(put, {});
		text.End();
		for (const auto& section : settings.sections)
		{
			if (section.name != "world")
				text.Put(section);
		}
		text.Begin("world");
		const auto world = std::ranges::find(settings.sections, std::string_view("world"), [](const Section& section) { return std::string_view(section.name); });
		if (world != settings.sections.end())
		{
			text.Put(world->values);
			for (const auto& inner : world->sections)
				text.Put(inner);
		}
		for (const auto& object : grounds)
		{
			const auto& ground = *std::get<HeightmapPtr>(object->shape);
			hammermesh::Heightmap out;
			out.id = ++id;
			out.grid = ground.grid;
			for (const auto& tile : ground.result)
				out.baked.push_back(TileOf(*tile));
			text.Begin("heightmap");
			text.Key("id", std::to_string(id));
			text.Three("origin", object->placement.origin);
			text.Three("angles", object->placement.angles);
			// what's in the editor's own chunk goes with the id
			Settings own;
			if (object->settings)
			{
				for (const auto& setting : *object->settings)
				{
					if (!setting.first.Str().starts_with("editor/"))
						own.push_back(setting);
				}
			}
			text.Put(own);
			text.Begin("editor");
			text.Key(OwnId, object->id.Text());
			text.End();
			text.End();
			heightmaps.push_back(std::move(out));
		}
		text.End();
		for (const auto& air : airs)
		{
			text.Begin("entity");
			text.Key("id", std::to_string(++id));
			text.Key("classname", air->entity->classname);
			text.Put(air->entity->settings);
			text.Three("origin", air->placement.origin);
			text.Begin("editor");
			text.Key(OwnId, air->id.Text());
			text.End();
			text.End();
		}

		auto write = [](const std::filesystem::path& path, std::span<const char> bytes) {
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
			return static_cast<bool>(file.flush());
		};
		const auto map = text.Take();
		const auto shapes = hammermesh::Write({}, {}, heightmaps);
		auto meshes = vmf;
		meshes.replace_extension(".meshes");
		if (!write(vmf, map) || !write(meshes, {reinterpret_cast<const char*>(shapes.data()), shapes.size()}))
			return std::unexpected(vmf.filename().string() + " can't be written");
		return {};
	}

	Merged MergeMade(const Table& objects, const Section& settings, const Made& before, ImportedMap&& made, const std::filesystem::path& map)
	{
		Merged out{objects, settings};
		const Contents ours(objects, map), theirs(made.objects, map);

		// what a program was only shown comes back with the map's own id
		std::unordered_map<Id, Id> ids;
		std::unordered_set<Id> shown;
		std::unordered_map<std::string, Id> folders;
		objects.ForEach([&](const ObjectPtr& object) {
			if (IsFolder(*object))
				folders.emplace(ours.PathOf(*object), object->id);
		});
		std::vector<ObjectPtr> newFolders;
		made.objects.ForEach([&](const ObjectPtr& object) {
			if (IsFolder(*object))
			{
				if (const auto [found, fresh] = folders.emplace(theirs.PathOf(*object), object->id); !fresh)
					ids.emplace(object->id, found->second);
				else
					newFolders.push_back(object);
				return;
			}
			const auto* own = SettingOf(*object, OwnIdKey);
			const auto id = own ? Id::Parse(*own) : std::nullopt;
			// one of another map's, or gone by now, is as new
			if (!id || !objects.Find(*id))
				return;
			ids.emplace(object->id, *id);
			const auto& was = objects.Find(*id);
			shown.insert(*id);
			const auto* from = std::get_if<HeightmapPtr>(&was->shape);
			const auto* to = std::get_if<HeightmapPtr>(&object->shape);
			if (!from || !to || SameTiles((*from)->result, (*to)->result))
				return;
			auto ground = std::make_shared<Heightmap>(**from);
			ground->result = (*to)->result;
			auto changed = std::make_shared<Object>(*was);
			changed->shape = HeightmapPtr(std::move(ground));
			out.objects.Put(std::move(changed));
		});

		// what's as a program left it goes. What isn't stays, and isn't made again
		const auto now = HashesOf(objects, ours, [&](const Object& object) { return before.objects.contains(object.id); });
		std::unordered_map<std::uint64_t, std::size_t> kept;
		std::unordered_set<Id> gone;
		for (const auto& [id, hash] : before.objects)
		{
			if (shown.contains(id))
			{
				out.made.objects.emplace(id, hash);
				continue;
			}
			const auto found = now.find(id);
			if (found == now.end())
				++kept[hash], ++out.deleted;
			else if (found->second != hash)
				++kept[hash], ++out.changed;
			else
				gone.insert(id);
		}

		const auto fresh = HashesOf(made.objects, theirs, [&](const Object& object) { return !ids.contains(object.id); });
		std::vector<Id> order;
		order.reserve(fresh.size());
		for (const auto& [id, hash] : fresh)
			order.push_back(id);
		std::ranges::sort(order);
		// what's made just as it was the last time stays the very same
		std::unordered_map<std::uint64_t, std::vector<Id>> had;
		for (const auto id : gone)
			had[now.at(id)].push_back(id);
		for (auto& [hash, same] : had)
			std::ranges::sort(same, std::greater());
		std::vector<Id> others;
		for (const auto id : order)
		{
			const auto hash = fresh.at(id);
			if (const auto skip = kept.find(hash); skip != kept.end() && skip->second)
			{
				--skip->second;
				out.made.objects.emplace(id, hash);
			}
			else if (const auto found = had.find(hash); found != had.end() && !found->second.empty())
			{
				const auto same = found->second.back();
				found->second.pop_back();
				gone.erase(same);
				ids.emplace(id, same);
				out.made.objects.emplace(same, hash);
				++out.same;
			}
			else
				others.push_back(id);
		}
		// what people's things name stays with them
		std::unordered_set<Id> named;
		std::mutex mutex;
		EachBucket(objects, [&](std::size_t, const Table::Bucket& bucket) {
			for (const auto& object : bucket)
			{
				if (!object->settings || before.objects.contains(object->id))
					continue;
				for (const auto& [key, value] : *object->settings)
				{
					if (const auto& other = Named(objects, value); other && gone.contains(other->id))
					{
						std::scoped_lock lock(mutex);
						named.insert(other->id);
					}
				}
			}
		});
		for (const auto id : named)
		{
			gone.erase(id);
			out.made.objects.emplace(id, now.at(id));
		}

		std::vector<ObjectPtr> puts;
		for (const auto id : others)
		{
			const auto hash = fresh.at(id);
			const auto has = gone.contains(id) ? ObjectPtr() : objects.Find(id);
			const auto& put = made.objects.Find(id);
			// two grounds in one place help nobody: the one people changed stays
			if (has && std::holds_alternative<HeightmapPtr>(has->shape) && std::holds_alternative<HeightmapPtr>(put->shape))
			{
				out.made.objects.emplace(id, hash);
				continue;
			}
			auto to = id;
			if (has)
				ids.emplace(id, to = Id::New());
			puts.push_back(put);
			out.made.objects.emplace(to, hash);
		}
		out.put = puts.size();
		out.gone = gone.size();

		auto renamed = [&](const ObjectPtr& object) {
			auto find = [&](Id id) {
				const auto found = ids.find(id);
				return found != ids.end() ? found->second : id;
			};
			auto copy = std::make_shared<Object>(*object);
			copy->id = find(object->id);
			copy->folder = find(object->folder);
			if (object->settings)
			{
				std::shared_ptr<Settings> changed;
				for (std::size_t i = 0; i < object->settings->size(); ++i)
				{
					const auto& value = (*object->settings)[i].second;
					const auto id = value.size() == 16 ? Id::Parse(value.Str()) : std::nullopt;
					if (!id || find(*id) == *id)
						continue;
					if (!changed)
						changed = std::make_shared<Settings>(*object->settings);
					(*changed)[i].second = find(*id).Text();
				}
				if (changed)
					copy->settings = std::move(changed);
			}
			return ObjectPtr(std::move(copy));
		};
		std::vector<Id> goes(gone.begin(), gone.end());
		const ObjectPtr none;
		out.objects.Change(goes.size(), [&](std::size_t i) { return goes[i]; }, [&](std::size_t) -> const ObjectPtr& { return none; });
		for (const auto& folder : newFolders)
			out.objects.Put(renamed(folder));
		ForEach(puts.size(), 256, Threads::All, [&](std::size_t i) { puts[i] = renamed(puts[i]); });
		out.objects.Change(puts.size(), [&](std::size_t i) { return puts[i]->id; }, [&](std::size_t i) -> const ObjectPtr& { return puts[i]; });

		// new keys of the world's
		auto worldOf = [](Section& section) {
			const auto found = std::ranges::find(section.sections, std::string_view("world"), [](const Section& each) { return std::string_view(each.name); });
			return found != section.sections.end() ? &*found : nullptr;
		};
		if (auto *to = worldOf(out.settings), *from = worldOf(made.settings); to && from)
		{
			for (const auto& [key, value] : from->values)
			{
				if (std::ranges::none_of(to->values, [&](const auto& has) { return has.first == key; }))
					to->values.emplace_back(key, value);
			}
		}
		return out;
	}
}

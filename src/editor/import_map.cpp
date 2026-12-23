#include "editor/import_map.h"

#include "editor/files.h"
#include "editor/import_shape.h"
#include "editor/import_text.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>

namespace gmx::editor
{
	namespace
	{
		using math::Vector3d;

		/// Each has a region's files in memory
		constexpr std::size_t MostThreads = 8;

		/// What an old id is of. Ids are only unique among their own kind
		enum class Kind : std::uint8_t
		{
			Folder,
			Solid,
			Entity,
			Mesh,
			Curve,
			Heightmap,
			Group,
			/// A brush's side, a face of a mesh here
			Side,
		};
		constexpr std::size_t KindCount = 8;
		constexpr std::string_view KindNames[KindCount] = {"visgroup", "solid", "entity", "mesh", "curve", "heightmap", "group", "side"};

		constexpr std::uint64_t Mix(std::uint64_t value)
		{
			value += 0x9e3779b97f4a7c15ull;
			value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
			value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
			return value ^ (value >> 31);
		}

		constexpr std::uint64_t HashOf(std::string_view text)
		{
			std::uint64_t hash = 0xcbf29ce484222325ull;
			for (char c : text)
				hash = (hash ^ static_cast<std::uint8_t>(c)) * 0x100000001b3ull;
			return hash;
		}

		/// again tells apart objects that had the same id
		Id IdOf(Kind kind, std::uint64_t region, std::int64_t old, std::uint32_t again)
		{
			auto hash = Mix(Mix(Mix(region) + static_cast<std::uint64_t>(kind)) + static_cast<std::uint64_t>(old));
			if (again)
				hash = Mix(hash + again);
			return {hash ? hash : 1};
		}

		/// Warnings of a kind counted, with the first thing each was about
		class Notes
		{
		public:
			void Add(std::string_view what, std::string_view which)
			{
				auto place = notes_.find(what);
				if (place == notes_.end())
					place = notes_.emplace(what, Note{0, std::string(which)}).first;
				++place->second.count;
			}
			void Add(std::string_view what, std::int64_t which) { Add(what, std::to_string(which)); }

			void Put(const std::string& file, std::vector<std::string>& out) const
			{
				for (const auto& [what, note] : notes_)
				{
					auto line = file + ": " + what + ": " + note.first;
					if (note.count > 1)
						line += " and " + std::to_string(note.count - 1) + " more";
					out.push_back(std::move(line));
				}
			}

		private:
			struct Note
			{
				std::size_t count = 0;
				std::string first;
			};
			std::map<std::string, Note, std::less<>> notes_;
		};

		/// Where a key's text is that names something by its old id
		struct Reference
		{
			enum class Place : std::uint8_t
			{
				Settings,
				Entity,
				Layer,
			};
			Kind kind = Kind::Folder;
			Place place = Place::Settings;
			std::uint32_t layer = 0;
			std::uint32_t setting = 0;
			std::uint32_t object = 0;
		};

		struct SideFaces
		{
			std::int64_t side = 0;
			Id object;
			BrushMesh::Faces faces;
		};

		/// The old ids in a file
		struct Known
		{
			std::array<std::vector<std::int64_t>, KindCount> ids;
			std::vector<SideFaces> sides;

			bool Has(Kind kind, std::int64_t id) const { return std::ranges::binary_search(ids[static_cast<std::size_t>(kind)], id); }
			const SideFaces* Side(std::int64_t id) const
			{
				const auto place = std::ranges::lower_bound(sides, id, {}, &SideFaces::side);
				return place != sides.end() && place->side == id ? &*place : nullptr;
			}
		};

		/// A VMF and the .meshes beside it, the map's own or a region's, and what came out of them
		struct Part
		{
			std::string name;
			/// Of a region's name, 0 for the map's own
			std::uint64_t region = 0;
			std::filesystem::path textPath, meshesPath;
			std::uint64_t size = 0;

			Known known;
			std::vector<std::shared_ptr<Object>> objects;
			std::vector<Reference> references;
			Section rest;
			std::vector<Leftover> leftovers;
			Notes notes;
		};

		std::int64_t OldId(const vmf::Items& items, vmf::Range range, std::string_view key = "id")
		{
			std::int64_t id = 0;
			bool found = false;
			vmf::ForEach(items, range, [&](std::size_t i) {
				if (!found && !items[i].IsChunk() && vmf::Same(items[i].name, key))
					id = vmf::Whole(items[i].value), found = true;
			});
			return id;
		}

		std::optional<Kind> KindOf(std::string_view chunk)
		{
			for (auto kind : {Kind::Curve, Kind::Entity, Kind::Solid, Kind::Mesh, Kind::Heightmap})
			{
				if (vmf::Same(chunk, KindNames[static_cast<std::size_t>(kind)]))
					return kind;
			}
			return std::nullopt;
		}

		void CollectIds(const vmf::Items& items, Known& known)
		{
			for (std::size_t i = 0; i < items.size(); ++i)
			{
				if (!items[i].IsChunk())
					continue;
				auto kind = KindOf(items[i].name);
				if (vmf::Same(items[i].name, "group"))
					kind = Kind::Group;
				if (vmf::Same(items[i].name, "visgroup"))
					known.ids[static_cast<std::size_t>(Kind::Folder)].push_back(OldId(items, vmf::Inside(items, i), "visgroupid"));
				else if (kind)
					known.ids[static_cast<std::size_t>(*kind)].push_back(OldId(items, vmf::Inside(items, i)));
			}
			for (auto& ids : known.ids)
				std::ranges::sort(ids);
		}

		/// The new id's text for an old one in a key. Nothing when it isn't known
		std::optional<std::string> NewText(Kind kind, std::int64_t old, const Part& part)
		{
			if (kind == Kind::Side)
			{
				const auto* side = part.known.Side(old);
				if (!side)
					return std::nullopt;
				auto text = side->object.Text() + ":" + std::to_string(side->faces.first);
				if (side->faces.count > 1)
					text += "-" + std::to_string(side->faces.first + side->faces.count - 1);
				return text;
			}
			if (!part.known.Has(kind, old))
				return std::nullopt;
			return IdOf(kind, part.region, old, 0).Text();
		}

		/// What the settings being read belong to
		enum class In
		{
			Other,
			Curve,
			Entity,
			Layer,
			Modifier,
			Editor,
		};

		/// What a key names by its old id, if it does
		std::optional<Kind> ReferenceOf(In in, std::string_view key)
		{
			struct Key
			{
				In in;
				std::string_view key;
				Kind kind;
			};
			static constexpr Key keys[] = {
				{In::Curve, "bevelobject", Kind::Curve},
				{In::Curve, "taperobject", Kind::Curve},
				{In::Entity, "sides", Kind::Side},
				{In::Entity, "sides2", Kind::Side},
				{In::Layer, "curve", Kind::Curve},
				{In::Layer, "mesh", Kind::Mesh},
				{In::Layer, "visgroup", Kind::Folder},
				{In::Modifier, "fitcurve", Kind::Curve},
				{In::Modifier, "curveobject", Kind::Curve},
				{In::Modifier, "offsetobject", Kind::Entity},
				{In::Modifier, "mirrorobject", Kind::Entity},
				{In::Modifier, "startcap", Kind::Mesh},
				{In::Modifier, "endcap", Kind::Mesh},
				{In::Modifier, "target", Kind::Mesh},
				{In::Modifier, "visgroup", Kind::Folder},
				{In::Editor, "groupid", Kind::Group},
				{In::Editor, "visgroupid", Kind::Folder},
			};
			if (in == In::Other)
				return std::nullopt;
			for (const auto& known : keys)
			{
				if (known.in == in && vmf::Same(known.key, key))
					return known.kind;
			}
			return std::nullopt;
		}

		/// Names a chunk among others of its name: side, side#2, side#3
		class Names
		{
		public:
			std::string Of(std::string_view name)
			{
				const auto had = std::ranges::find_if(counts_, [&](const auto& count) { return vmf::Same(count.first, name); });
				if (had == counts_.end())
				{
					counts_.push_back({name, 1});
					return std::string(name);
				}
				return std::string(name) + "#" + std::to_string(++had->second);
			}

		private:
			std::vector<std::pair<std::string_view, int>> counts_;
		};

		std::size_t HashOf(const Settings& settings)
		{
			std::size_t hash = settings.size();
			for (const auto& [key, value] : settings)
				hash = static_cast<std::size_t>(Mix(Mix(hash + std::hash<SharedText>()(key)) + std::hash<SharedText>()(value)));
			return hash;
		}
		std::size_t HashOf(const Entity& entity) { return HashOf(entity.settings) + std::hash<SharedText>()(entity.classname) + entity.outputs.size(); }

		/// Gives the same one back for what's the same
		template <class T>
		class Shared
		{
		public:
			std::shared_ptr<const T> Of(T&& value)
			{
				auto& same = had_[HashOf(value)];
				for (const auto& other : same)
				{
					if (*other == value)
						return other;
				}
				same.push_back(std::make_shared<const T>(std::move(value)));
				return same.back();
			}

		private:
			std::unordered_map<std::size_t, std::vector<std::shared_ptr<const T>>> had_;
		};

		/// A .meshes file's objects of a kind, taken by their id
		template <class T>
		class ById
		{
		public:
			explicit ById(std::vector<T> all) : all_(std::move(all)), used_(all_.size(), false) {}

			/// The next one with an id. Its place, or nothing
			std::optional<std::size_t> Take(std::int64_t id)
			{
				// they're mostly in the VMF's order
				if (next_ < all_.size() && all_[next_].id == id && !used_[next_])
				{
					used_[next_] = true;
					return next_++;
				}
				if (order_.size() != all_.size())
				{
					for (std::size_t i = 0; i < all_.size(); ++i)
						order_.push_back(i);
					std::ranges::stable_sort(order_, {}, [&](std::size_t i) { return all_[i].id; });
				}
				for (auto place = std::ranges::lower_bound(order_, id, {}, [&](std::size_t i) { return static_cast<std::int64_t>(all_[i].id); });
					 place != order_.end() && all_[*place].id == id; ++place)
				{
					if (used_[*place])
						continue;
					used_[*place] = true;
					next_ = *place + 1;
					return *place;
				}
				return std::nullopt;
			}

			std::optional<std::size_t> TakeAny()
			{
				for (; next_ < all_.size(); ++next_)
				{
					if (!used_[next_])
					{
						used_[next_] = true;
						return next_;
					}
				}
				return std::nullopt;
			}
			void Again() { next_ = 0; }

			T& operator[](std::size_t i) { return all_[i]; }
			std::size_t Size() const { return all_.size(); }

		private:
			std::vector<T> all_;
			std::vector<bool> used_;
			std::vector<std::size_t> order_;
			std::size_t next_ = 0;
		};

		using Bytes = std::span<const std::uint8_t>;

		/// A chunk inside one of a .meshes file's objects
		struct RawChunk
		{
			Kind kind = Kind::Mesh;
			/// Among the file's objects of its kind
			std::size_t object = 0;
			std::uint32_t tag = 0;
			Bytes bytes;
		};

		std::string TagText(std::uint32_t tag)
		{
			std::string text;
			for (int i = 0; i < 4; ++i)
				text += static_cast<char>((tag >> (8 * i)) & 255);
			return text;
		}

		Bytes BytesOf(std::string_view text) { return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}; }

		/// Steps through a chunk's own chunks. False at the end, or where one runs past it
		bool NextChunk(Bytes& rest, std::uint32_t& tag, Bytes& contents)
		{
			std::uint32_t length = 0;
			if (rest.size() < 8)
				return false;
			std::memcpy(&tag, rest.data(), 4);
			std::memcpy(&length, rest.data() + 4, 4);
			if (length > rest.size() - 8)
				return false;
			contents = rest.subspan(8, length);
			rest = rest.subspan(8 + length);
			return true;
		}

		template <class T>
		bool Get(Bytes& bytes, T& value)
		{
			if (bytes.size() < sizeof(T))
				return false;
			std::memcpy(&value, bytes.data(), sizeof(T));
			bytes = bytes.subspan(sizeof(T));
			return true;
		}

		/// Whether zstd's data unpacks to a size, and could: it never packs more than a whole block into four bytes
		bool Unpacks(Bytes packed, std::uint64_t size)
		{
			return size == 0 || (ZSTD_getFrameContentSize(packed.data(), packed.size()) == size && size / (128 << 10) <= packed.size() / 4);
		}

		/// hammermesh::Read makes room for what a chunk says it holds. This looks whether it can hold that
		bool Sized(std::uint32_t tag, Bytes bytes, const hammermesh::HeightGrid& grid)
		{
			if (tag == hammermesh::AttributeTag)
			{
				hammermesh::AttributeHeader header{};
				if (!Get(bytes, header) || bytes.size() < header.nameLength)
					return false;
				return Unpacks(bytes.subspan(header.nameLength), std::uint64_t(header.count) * header.elementSize);
			}
			if (tag == hammermesh::BuildingsTag || tag == hammermesh::FoliageTag)
			{
				std::uint32_t names = 0;
				std::uint64_t size = 0;
				hammermesh::BuildingsHeader buildings{};
				hammermesh::FoliageHeader foliage{};
				if (tag == hammermesh::BuildingsTag ? !Get(bytes, buildings) : !Get(bytes, foliage))
					return false;
				names = tag == hammermesh::BuildingsTag ? buildings.styles : foliage.kinds;
				size = tag == hammermesh::BuildingsTag ? std::uint64_t(buildings.faces) * sizeof(hammermesh::BuildingFace) :
					std::uint64_t(foliage.points) * sizeof(hammermesh::FoliagePoint);
				for (std::uint32_t n = 0; n < names; ++n)
				{
					std::uint32_t length = 0;
					if (!Get(bytes, length) || bytes.size() < length)
						return false;
					bytes = bytes.subspan(length);
				}
				return Unpacks(bytes, size);
			}
			if (tag == hammermesh::TileTag)
			{
				hammermesh::TileHeader header{};
				std::uint32_t width = 0, height = 0;
				if (!Get(bytes, header))
					return false;
				hammermesh::TileSize(grid, header.x, header.y, width, height);
				return Unpacks(bytes, std::uint64_t(width) * height * 2);
			}
			return true;
		}

		/// Each object's chunks, looked over before they're read
		std::expected<std::vector<RawChunk>, std::string> LookOver(Bytes file)
		{
			std::vector<RawChunk> chunks;
			std::array<std::size_t, KindCount> counts{};
			if (file.size() < sizeof(hammermesh::FileHeader))
				return std::unexpected("it isn't a meshes file");
			file = file.subspan(sizeof(hammermesh::FileHeader));
			std::uint32_t tag = 0;
			Bytes contents;
			while (NextChunk(file, tag, contents))
			{
				std::optional<Kind> kind;
				if (tag == hammermesh::MeshTag)
					kind = Kind::Mesh;
				else if (tag == hammermesh::CurveTag)
					kind = Kind::Curve;
				else if (tag == hammermesh::HeightmapTag)
					kind = Kind::Heightmap;
				if (!kind)
				{
					chunks.push_back({Kind::Side, 0, tag, contents});
					continue;
				}
				const auto object = counts[static_cast<std::size_t>(*kind)]++;
				if (contents.size() < 8)
					return std::unexpected("an object is cut short");
				contents = contents.subspan(8);
				std::uint32_t inner = 0;
				Bytes bytes;
				hammermesh::HeightGrid grid{};
				while (NextChunk(contents, inner, bytes))
				{
					bool good = Sized(inner, bytes, grid);
					if (inner == hammermesh::GridTag && *kind == Kind::Heightmap)
					{
						auto rest = bytes;
						good = Get(rest, grid);
					}
					// what holds chunks of its own
					if (inner == hammermesh::CollisionTag || inner == hammermesh::BakedTag || inner == hammermesh::LayerTag)
					{
						auto rest = inner == hammermesh::LayerTag && bytes.size() >= 4 ? bytes.subspan(4) : bytes;
						std::uint32_t deeper = 0;
						Bytes held;
						while (NextChunk(rest, deeper, held))
							good &= Sized(deeper, held, grid);
					}
					if (!good)
						return std::unexpected("a " + TagText(inner) + " chunk is malformed");
					chunks.push_back({*kind, object, inner, bytes});
				}
			}
			return chunks;
		}

		/// Whether objects have all of a chunk
		bool IsRead(const RawChunk& chunk)
		{
			using namespace hammermesh;
			const auto tag = chunk.tag;
			if (chunk.kind == Kind::Curve)
				return tag == MaterialsTag || tag == SplinesTag || tag == PointsTag || tag == SettingsTag || tag == BuiltTag || tag == LightingTag || tag == VisGroupsTag;
			if (chunk.kind == Kind::Heightmap)
				return tag == GridTag || tag == LayerTag || tag == BakedTag;
			if (chunk.kind != Kind::Mesh)
				return false;
			if (tag == AttributeTag)
			{
				static constexpr std::string_view names[] = {"position", ".edge_verts", ".face_offsets", ".corner_vert", ".corner_edge", "Color", "blend", ".hide_vert",
					"material_index", "mapping", "lightmap_scale", "smoothing", ".hide_poly", "UVMap"};
				auto bytes = chunk.bytes;
				AttributeHeader header{};
				Get(bytes, header);
				const std::string_view name(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(header.nameLength, bytes.size()));
				return header.kind == KindVertexGroup || (header.kind == KindArray && std::ranges::contains(names, name));
			}
			return tag == MaterialsTag || tag == SizesTag || tag == DefaultMappingTag || tag == VerticesTag || tag == FacesTag || tag == CornersTag || tag == VertexGroupsTag;
		}

		HeightTilePtr Numbered(hammermesh::HeightTile& tile)
		{
			auto made = std::make_shared<const HeightTile>(HeightTile::Of(tile.x, tile.y, tile.channel, tile.values));
			std::vector<float>().swap(tile.values);
			return made;
		}

		/// Turns a part's text and geometry into objects
		class PartReader
		{
		public:
			PartReader(Part& part, const Part& main, const vmf::Items& items) : part_(part), main_(main), items_(items) {}

			std::expected<void, std::string> ReadMeshes(Bytes bytes);
			void ReadText();

		private:
			Id NewId(Kind kind, std::int64_t old) { return IdOf(kind, part_.region, old, again_[static_cast<std::uint64_t>(old) * KindCount + static_cast<std::uint64_t>(kind)]++); }

			void Objects(vmf::Range range, bool hidden, Section& rest);
			/// What isn't a visgroup goes in rest
			void Folders(vmf::Range range, Id parent, Section& rest);
			void AddFolder(std::size_t chunk, Id parent);
			Section SectionOf(std::size_t chunk);

			std::string Converted(In in, std::string_view key, std::string_view value, Reference::Place place, std::size_t setting);
			void Flatten(vmf::Range range, const std::string& path, In in, Settings& out, Reference::Place place = Reference::Place::Settings);
			void FlattenChunk(std::size_t chunk, const std::string& path, Settings& out, Reference::Place place = Reference::Place::Settings);
			void Editor(std::size_t chunk, Object& object, Settings& settings);
			void SolidRest(std::size_t chunk, const std::string& path, const std::optional<BrushMesh::Solid>& solid, Id object, Settings& out);

			void AddSolid(std::size_t chunk, bool hidden);
			void AddEntity(std::size_t chunk, bool hidden);
			void AddMesh(std::optional<std::size_t> chunk, std::optional<std::size_t> geometry, bool hidden);
			void AddCurve(std::optional<std::size_t> chunk, std::optional<std::size_t> geometry, bool hidden);
			void AddHeightmap(std::optional<std::size_t> chunk, std::optional<std::size_t> geometry, bool hidden);
			void Leave(Kind kind, std::size_t geometry, Id object, bool keepBaked);
			void AddObject(Object&& object, Settings&& settings, std::optional<Entity>&& entity = std::nullopt);

			Part& part_;
			const Part& main_;
			const vmf::Items& items_;
			std::unordered_map<std::uint64_t, std::uint32_t> again_;
			// of the object being read
			std::vector<Reference> references_;
			Id inEntity_;

			Shared<Settings> settings_;
			Shared<Entity> entities_;

			ById<hammermesh::Mesh> meshes_{{}};
			ById<hammermesh::Curve> curves_{{}};
			ById<hammermesh::Heightmap> heightmaps_{{}};
			std::map<std::pair<Kind, std::size_t>, std::vector<Leftover>> leftovers_;
		};

		std::expected<void, std::string> PartReader::ReadMeshes(Bytes bytes)
		{
			auto chunks = LookOver(bytes);
			if (!chunks)
				return std::unexpected(chunks.error());
			std::vector<hammermesh::Mesh> meshes;
			std::vector<hammermesh::Curve> curves;
			std::vector<hammermesh::Heightmap> heightmaps;
			std::string error;
			if (!hammermesh::Read(bytes.data(), bytes.size(), meshes, curves, heightmaps, &error))
				return std::unexpected(error);
			for (const auto& chunk : *chunks)
			{
				bool read = IsRead(chunk);
				if (chunk.kind == Kind::Mesh)
				{
					// these are an object's shape in place of a mesh, or something made from one
					const auto& mesh = meshes[chunk.object];
					read |= chunk.tag == hammermesh::BuildingsTag || ((chunk.tag == hammermesh::FoliageTag || chunk.tag == hammermesh::InstancingTag) && mesh.data.positions.empty());
				}
				if (read)
					continue;
				Leftover leftover{{}, TagText(chunk.tag), {chunk.bytes.begin(), chunk.bytes.end()}};
				if (chunk.kind == Kind::Side)
					part_.leftovers.push_back(std::move(leftover));
				else
					leftovers_[{chunk.kind, chunk.object}].push_back(std::move(leftover));
			}
			meshes_ = ById(std::move(meshes));
			curves_ = ById(std::move(curves));
			heightmaps_ = ById(std::move(heightmaps));
			return {};
		}

		void PartReader::ReadText()
		{
			Section rest;
			const bool isMain = &part_ == &main_;
			vmf::ForEach(items_, vmf::AllOf(items_), [&](std::size_t i) {
				const auto& item = items_[i];
				if (item.IsChunk() && vmf::Same(item.name, "visgroups") && isMain)
				{
					Section left{std::string(item.name), {}, {}};
					Folders(vmf::Inside(items_, i), {}, left);
					if (!left.values.empty() || !left.sections.empty())
						rest.sections.push_back(std::move(left));
				}
				else if (item.IsChunk() && vmf::Same(item.name, isMain ? "world" : "region"))
				{
					Section inside{std::string(item.name), {}, {}};
					Objects(vmf::Inside(items_, i), false, inside);
					if (isMain || !inside.values.empty() || !inside.sections.empty())
						rest.sections.push_back(std::move(inside));
				}
				else
					Objects({i, item.IsChunk() ? item.end : i + 1}, false, rest);
			});

			// geometry the text has nothing about is compiled all the same
			meshes_.Again();
			while (auto left = meshes_.TakeAny())
				AddMesh(std::nullopt, left, false);
			curves_.Again();
			while (auto left = curves_.TakeAny())
				AddCurve(std::nullopt, left, false);
			heightmaps_.Again();
			while (auto left = heightmaps_.TakeAny())
				AddHeightmap(std::nullopt, left, false);

			std::ranges::stable_sort(part_.known.sides, {}, &SideFaces::side);
			part_.rest = std::move(rest);
		}

		void PartReader::Objects(vmf::Range range, bool hidden, Section& rest)
		{
			vmf::ForEach(items_, range, [&](std::size_t i) {
				const auto& item = items_[i];
				if (!item.IsChunk())
				{
					rest.values.emplace_back(item.name, item.value);
					return;
				}
				const auto kind = KindOf(item.name);
				if (kind == Kind::Solid)
					AddSolid(i, hidden);
				else if (kind == Kind::Entity)
					AddEntity(i, hidden);
				else if (kind == Kind::Mesh)
					AddMesh(i, meshes_.Take(OldId(items_, vmf::Inside(items_, i))), hidden);
				else if (kind == Kind::Curve)
					AddCurve(i, curves_.Take(OldId(items_, vmf::Inside(items_, i))), hidden);
				else if (kind == Kind::Heightmap)
					AddHeightmap(i, heightmaps_.Take(OldId(items_, vmf::Inside(items_, i))), hidden);
				else if (vmf::Same(item.name, "hidden"))
				{
					Section inside{std::string(item.name), {}, {}};
					Objects(vmf::Inside(items_, i), true, inside);
					if (!inside.values.empty() || !inside.sections.empty())
						rest.sections.push_back(std::move(inside));
				}
				else
					rest.sections.push_back(SectionOf(i));
			});
		}

		void PartReader::Folders(vmf::Range range, Id parent, Section& rest)
		{
			vmf::ForEach(items_, range, [&](std::size_t i) {
				const auto& item = items_[i];
				if (!item.IsChunk())
				{
					rest.values.emplace_back(item.name, item.value);
					return;
				}
				if (vmf::Same(item.name, "visgroup"))
					AddFolder(i, parent);
				else
					rest.sections.push_back(SectionOf(i));
			});
		}

		void PartReader::AddFolder(std::size_t chunk, Id parent)
		{
			const auto inside = vmf::Inside(items_, chunk);
			Object folder;
			folder.id = NewId(Kind::Folder, OldId(items_, inside, "visgroupid"));
			folder.folder = parent;
			Settings settings;
			Names names;
			std::vector<std::size_t> within;
			bool named = false, numbered = false;
			vmf::ForEach(items_, inside, [&](std::size_t i) {
				const auto& [name, value, end] = items_[i];
				if (items_[i].IsChunk() && vmf::Same(name, "visgroup"))
					within.push_back(i);
				else if (items_[i].IsChunk())
					FlattenChunk(i, names.Of(name), settings);
				else if (!named && vmf::Same(name, "name"))
					folder.name = value, named = true;
				else if (!numbered && vmf::Same(name, "visgroupid"))
					numbered = true;
				else
					settings.emplace_back(name, value);
			});
			const auto id = folder.id;
			AddObject(std::move(folder), std::move(settings));
			for (auto i : within)
				AddFolder(i, id);
		}

		Section PartReader::SectionOf(std::size_t chunk)
		{
			Section section{std::string(items_[chunk].name), {}, {}};
			const bool group = vmf::Same(items_[chunk].name, "group");
			vmf::ForEach(items_, vmf::Inside(items_, chunk), [&](std::size_t i) {
				const auto& [name, value, end] = items_[i];
				if (items_[i].IsChunk())
				{
					section.sections.push_back(SectionOf(i));
					return;
				}
				// a group of objects, which have its id as theirs
				std::optional<std::string> converted;
				if (group && vmf::Same(name, "id"))
					converted = NewText(Kind::Group, vmf::Whole(value), part_);
				else if (vmf::Same(section.name, "editor") && vmf::Same(name, "groupid"))
					converted = NewText(Kind::Group, vmf::Whole(value), part_);
				else if (vmf::Same(section.name, "editor") && vmf::Same(name, "visgroupid"))
					converted = NewText(Kind::Folder, vmf::Whole(value), main_);
				section.values.emplace_back(name, converted ? std::move(*converted) : std::string(value));
			});
			return section;
		}

		std::string PartReader::Converted(In in, std::string_view key, std::string_view value, Reference::Place place, std::size_t setting)
		{
			const auto kind = ReferenceOf(in, key);
			if (!kind || (*kind != Kind::Side && vmf::Whole(value) <= 0))
				return std::string(value);
			// sides come later than what names them, so all of those wait
			if (*kind != Kind::Side)
			{
				for (const auto* part : {static_cast<const Part*>(&part_), &main_})
				{
					if (auto text = NewText(*kind, vmf::Whole(value), *part))
						return std::move(*text);
				}
			}
			references_.push_back({*kind, place, 0, static_cast<std::uint32_t>(setting), 0});
			return std::string(value);
		}

		void PartReader::Flatten(vmf::Range range, const std::string& path, In in, Settings& out, Reference::Place place)
		{
			Names names;
			vmf::ForEach(items_, range, [&](std::size_t i) {
				const auto& [name, value, end] = items_[i];
				if (items_[i].IsChunk())
				{
					FlattenChunk(i, path + names.Of(name), out, place);
					return;
				}
				auto text = Converted(in, name, value, place, out.size());
				out.emplace_back(path + std::string(name), std::move(text));
			});
		}

		void PartReader::FlattenChunk(std::size_t chunk, const std::string& path, Settings& out, Reference::Place place)
		{
			const auto inside = vmf::Inside(items_, chunk);
			// an empty one has only its name
			if (inside.first == inside.last)
				out.emplace_back(path + "/", "");
			const auto& name = items_[chunk].name;
			Flatten(inside, path + "/", vmf::Same(name, "modifier") ? In::Modifier : vmf::Same(name, "editor") ? In::Editor : In::Other, out, place);
		}

		void PartReader::Editor(std::size_t chunk, Object& object, Settings& settings)
		{
			Names names;
			bool any = false;
			vmf::ForEach(items_, vmf::Inside(items_, chunk), [&](std::size_t i) {
				const auto& [name, value, end] = items_[i];
				any = true;
				if (items_[i].IsChunk())
					FlattenChunk(i, "editor/" + names.Of(name), settings);
				else if (vmf::Same(name, "visgroupid"))
				{
					const auto old = vmf::Whole(value);
					if (!main_.known.Has(Kind::Folder, old))
					{
						if (old > 0)
							part_.notes.Add("visgroups that aren't there", old);
						settings.emplace_back("editor/visgroupid", value);
						return;
					}
					const auto id = IdOf(Kind::Folder, main_.region, old, 0);
					if (!object.folder)
						object.folder = id;
					else
						settings.emplace_back("folder", id.Text());
				}
				else if ((vmf::Same(name, "visgroupshown") || vmf::Same(name, "visgroupautoshown")) && (value == "0" || value == "1"))
					object.hidden |= value == "0";
				else
				{
					auto text = Converted(In::Editor, name, value, Reference::Place::Settings, settings.size());
					settings.emplace_back("editor/" + std::string(name), std::move(text));
				}
			});
			if (!any)
				settings.emplace_back("editor/", "");
		}

		void PartReader::AddObject(Object&& object, Settings&& settings, std::optional<Entity>&& entity)
		{
			if (inEntity_)
				settings.emplace_back("entity", inEntity_.Text());
			bool settingsWait = false, entityWaits = false;
			for (auto& reference : references_)
			{
				settingsWait |= reference.place == Reference::Place::Settings;
				entityWaits |= reference.place == Reference::Place::Entity;
				reference.object = static_cast<std::uint32_t>(part_.objects.size());
				part_.references.push_back(reference);
			}
			references_.clear();
			if (!settings.empty())
			{
				settings.shrink_to_fit();
				object.settings = settingsWait ? std::make_shared<const Settings>(std::move(settings)) : settings_.Of(std::move(settings));
			}
			if (entity)
			{
				entity->settings.shrink_to_fit();
				entity->outputs.shrink_to_fit();
				object.entity = entityWaits ? std::make_shared<const Entity>(std::move(*entity)) : entities_.Of(std::move(*entity));
			}
			part_.objects.push_back(std::make_shared<Object>(std::move(object)));
		}

		// What a solid has that isn't in its mesh
		void PartReader::SolidRest(std::size_t chunk, const std::string& path, const std::optional<BrushMesh::Solid>& solid, Id object, Settings& out)
		{
			Names names;
			std::size_t side = 0;
			vmf::ForEach(items_, vmf::Inside(items_, chunk), [&](std::size_t i) {
				const auto& [name, value, end] = items_[i];
				if (!items_[i].IsChunk())
				{
					if (!vmf::Same(name, "id"))
						out.emplace_back(path + std::string(name), value);
					return;
				}
				if (!vmf::Same(name, "side"))
				{
					// its own object has read its editor chunk
					if (!path.empty() || !vmf::Same(name, "editor"))
						FlattenChunk(i, path + names.Of(name), out);
					return;
				}
				const auto called = path + names.Of(name) + "/";
				const auto faces = solid ? solid->sides[side] : BrushMesh::Faces{};
				++side;
				if (!faces.count)
				{
					Flatten(vmf::Inside(items_, i), called, In::Other, out);
					return;
				}
				if (const auto old = OldId(items_, vmf::Inside(items_, i)))
					part_.known.sides.push_back({old, object, faces});
				Names inside;
				vmf::ForEach(items_, vmf::Inside(items_, i), [&](std::size_t k) {
					const auto& key = items_[k];
					if (InBrushMesh(key.name, false))
						return;
					if (!key.IsChunk())
						out.emplace_back(called + std::string(key.name), key.value);
					else if (!vmf::Same(key.name, "dispinfo") || !solid->displaced)
						FlattenChunk(k, called + inside.Of(key.name), out);
					else
					{
						const auto info = called + inside.Of(key.name) + "/";
						Names deeper;
						vmf::ForEach(items_, vmf::Inside(items_, k), [&](std::size_t d) {
							if (InBrushMesh(items_[d].name, true))
								return;
							if (items_[d].IsChunk())
								FlattenChunk(d, info + deeper.Of(items_[d].name), out);
							else
								out.emplace_back(info + std::string(items_[d].name), items_[d].value);
						});
					}
				});
			});
			if (!solid)
				part_.notes.Add("solids whose sides don't close, kept as settings", OldId(items_, vmf::Inside(items_, chunk)));
			else if (!solid->closed)
				part_.notes.Add("solids with gaps in their mesh", OldId(items_, vmf::Inside(items_, chunk)));
		}

		void PartReader::AddSolid(std::size_t chunk, bool hidden)
		{
			const auto inside = vmf::Inside(items_, chunk);
			Object object;
			object.id = NewId(Kind::Solid, OldId(items_, inside));
			object.hidden = hidden;
			Settings settings;
			BrushMesh mesh;
			const auto solid = mesh.Add(items_, inside);
			vmf::ForEach(items_, inside, [&](std::size_t i) {
				if (items_[i].IsChunk() && vmf::Same(items_[i].name, "editor"))
					Editor(i, object, settings);
			});
			SolidRest(chunk, "", solid, object.id, settings);
			if (solid)
			{
				object.placement.origin = mesh.Origin();
				object.shape = std::make_shared<const hammermesh::MeshData>(mesh.Take(object.placement.origin));
			}
			AddObject(std::move(object), std::move(settings));
		}

		// target, input, parameter, delay and times. Nothing for a text that wouldn't come out the same again
		std::optional<Output> ReadOutput(std::string_view name, std::string_view value)
		{
			const char between = value.find('\x1b') != value.npos ? '\x1b' : ',';
			std::vector<std::string_view> fields;
			for (std::size_t at = 0;;)
			{
				const auto next = value.find(between, at);
				fields.push_back(value.substr(at, next == value.npos ? next : next - at));
				if (next == value.npos)
					break;
				at = next + 1;
			}
			if (fields.size() < 5)
				return std::nullopt;
			Output output;
			output.name = name;
			output.target = fields[0];
			output.input = fields[1];
			// a parameter with commas in it
			const auto* from = fields[2].data();
			const auto& last = fields[fields.size() - 3];
			output.parameter = std::string_view(from, last.data() + last.size());
			double delay[1] = {};
			const auto times = fields.back();
			const auto [end, error] = std::from_chars(times.data(), times.data() + times.size(), output.times);
			if (!vmf::OnlyNumbers(fields[fields.size() - 2], delay) || error != std::errc() || end != times.data() + times.size())
				return std::nullopt;
			output.delay = delay[0];
			return output;
		}

		void PartReader::AddEntity(std::size_t chunk, bool hidden)
		{
			const auto inside = vmf::Inside(items_, chunk);
			Object object;
			object.id = NewId(Kind::Entity, OldId(items_, inside));
			object.hidden = hidden;
			Entity entity;
			Settings settings;
			BrushMesh mesh;
			std::optional<Vector3d> origin;
			bool numbered = false, classed = false, turned = false, solids = false;

			std::vector<std::size_t> others;
			const auto addSolid = [&](std::size_t solid, const std::string& path) {
				const auto added = mesh.Add(items_, vmf::Inside(items_, solid));
				SolidRest(solid, path + "/", added, object.id, settings);
				solids = true;
			};
			vmf::ForEach(items_, inside, [&](std::size_t i) { solids |= items_[i].IsChunk() && (vmf::Same(items_[i].name, "solid") || vmf::Same(items_[i].name, "hidden")); });
			const bool brushes = solids;
			Names names;
			vmf::ForEach(items_, inside, [&](std::size_t i) {
				const auto& [name, value, end] = items_[i];
				if (!items_[i].IsChunk())
				{
					double at[3] = {};
					if (!numbered && vmf::Same(name, "id"))
						numbered = true;
					else if (!classed && vmf::Same(name, "classname"))
						entity.classname = value, classed = true;
					else if (!origin && vmf::Same(name, "origin") && vmf::OnlyNumbers(value, at))
						origin = Vector3d(at[0], at[1], at[2]);
					// brushes stand in the map as they are, their entity's angles don't turn them
					else if (!turned && !brushes && vmf::Same(name, "angles") && vmf::OnlyNumbers(value, at))
						object.placement.angles = {at[0], at[1], at[2]}, turned = true;
					else
					{
						auto text = Converted(In::Entity, name, value, Reference::Place::Entity, entity.settings.size());
						entity.settings.emplace_back(name, std::move(text));
					}
					return;
				}
				if (vmf::Same(name, "editor"))
					Editor(i, object, settings);
				else if (vmf::Same(name, "connections"))
				{
					const auto path = names.Of(name);
					vmf::ForEach(items_, vmf::Inside(items_, i), [&](std::size_t k) {
						const auto& connection = items_[k];
						if (connection.IsChunk())
							FlattenChunk(k, path + "/" + std::string(connection.name), settings);
						else if (auto output = ReadOutput(connection.name, connection.value))
							entity.outputs.push_back(std::move(*output));
						else
						{
							part_.notes.Add("outputs that can't be read, kept as settings", connection.value.substr(0, 200));
							settings.emplace_back(path + "/" + std::string(connection.name), connection.value);
						}
					});
				}
				else if (vmf::Same(name, "solid"))
					addSolid(i, names.Of(name));
				else if (vmf::Same(name, "hidden"))
				{
					vmf::ForEach(items_, vmf::Inside(items_, i), [&](std::size_t k) {
						if (items_[k].IsChunk() && vmf::Same(items_[k].name, "solid"))
						{
							const auto path = names.Of("solid");
							addSolid(k, path);
							settings.emplace_back(path + "/hidden", "1");
						}
						else if (items_[k].IsChunk() && KindOf(items_[k].name))
							others.push_back(k);
						else if (items_[k].IsChunk())
							FlattenChunk(k, "hidden/" + std::string(items_[k].name), settings);
						else
							settings.emplace_back("hidden/" + std::string(items_[k].name), items_[k].value);
					});
				}
				else if (KindOf(name))
					others.push_back(i);
				else
					FlattenChunk(i, names.Of(name), settings);
			});
			if (!origin)
				settings.emplace_back("noorigin", "1");
			if (!mesh.Empty())
			{
				object.placement.origin = origin ? *origin : mesh.OriginBrush() ? *mesh.OriginBrush() : mesh.Origin();
				object.shape = std::make_shared<const hammermesh::MeshData>(mesh.Take(object.placement.origin));
			}
			else if (origin)
				object.placement.origin = *origin;
			const auto id = object.id;
			AddObject(std::move(object), std::move(settings), std::move(entity));

			// objects of their own that say whose they are
			const auto outer = std::exchange(inEntity_, id);
			for (auto other : others)
			{
				Section none;
				Objects({other, items_[other].end}, hidden, none);
			}
			inEntity_ = outer;
		}

		void PartReader::AddMesh(std::optional<std::size_t> chunk, std::optional<std::size_t> geometry, bool hidden)
		{
			const auto old = chunk ? OldId(items_, vmf::Inside(items_, *chunk)) : meshes_[*geometry].id;
			Object object;
			object.id = NewId(Kind::Mesh, old);
			object.hidden = hidden;
			Settings settings;
			bool collision = false, modified = false;
			if (chunk)
			{
				bool numbered = false;
				Names names;
				vmf::ForEach(items_, vmf::Inside(items_, *chunk), [&](std::size_t i) {
					const auto& [name, value, end] = items_[i];
					collision |= vmf::Same(name, "collision");
					modified |= vmf::Same(name, "modifiers");
					if (items_[i].IsChunk() && vmf::Same(name, "editor"))
						Editor(i, object, settings);
					else if (items_[i].IsChunk())
						FlattenChunk(i, names.Of(name), settings);
					else if (!numbered && vmf::Same(name, "id"))
						numbered = true;
					else
						settings.emplace_back(name, value);
				});
			}
			if (!geometry)
				part_.notes.Add("meshes the .meshes file doesn't have", old);
			else
			{
				auto& mesh = meshes_[*geometry];
				if (!collision && mesh.collision != hammermesh::CollisionFull)
					settings.emplace_back("collision", mesh.collision == hammermesh::CollisionNone ? "none" : "simplified");
				if (mesh.hasBuildings)
				{
					object.placement.origin = MiddleOf(mesh.data);
					MoveTo(mesh.data, object.placement.origin);
					mesh.data.edges.clear();
					mesh.data.cornerEdges.clear();
					object.shape = std::make_shared<const Buildings>(Buildings{std::move(mesh.data), std::move(mesh.buildings)});
				}
				else if (mesh.hasFoliage && mesh.data.positions.empty())
				{
					// its points are floats from there already
					auto& at = mesh.foliage.origin;
					object.placement.origin = {at[0], at[1], at[2]};
					std::fill_n(at, 3, 0.0);
					object.shape = std::make_shared<const hammermesh::MeshFoliage>(std::move(mesh.foliage));
				}
				else if (mesh.hasInstancing && mesh.data.positions.empty())
				{
					object.placement.origin = MiddleOf(mesh.instancing);
					for (auto& copy : mesh.instancing.instances)
					{
						for (int axis = 0; axis < 3; ++axis)
							copy.origin[axis] -= object.placement.origin[axis];
					}
					object.shape = std::make_shared<const hammermesh::MeshInstancing>(std::move(mesh.instancing));
				}
				else
				{
					object.placement.origin = MiddleOf(mesh.data);
					MoveTo(mesh.data, object.placement.origin);
					object.shape = std::make_shared<const hammermesh::MeshData>(std::move(mesh.data));
				}
				Leave(Kind::Mesh, *geometry, object.id, !chunk || modified);
				mesh = {};
			}
			AddObject(std::move(object), std::move(settings));
		}

		// What the file has for an object and its shape hasn't. Baked geometry is made from the object's settings, and
		// only kept where modifiers are part of that
		void PartReader::Leave(Kind kind, std::size_t geometry, Id object, bool keepBaked)
		{
			const auto left = leftovers_.find({kind, geometry});
			if (left == leftovers_.end())
				return;
			for (auto& leftover : left->second)
			{
				if (!keepBaked && leftover.tag == "BAKD")
					continue;
				leftover.object = object;
				part_.leftovers.push_back(std::move(leftover));
			}
			leftovers_.erase(left);
		}

		void PartReader::AddCurve(std::optional<std::size_t> chunk, std::optional<std::size_t> geometry, bool hidden)
		{
			const auto old = chunk ? OldId(items_, vmf::Inside(items_, *chunk)) : curves_[*geometry].id;
			Object object;
			object.id = NewId(Kind::Curve, old);
			object.hidden = hidden;
			Settings settings;
			bool modified = false;
			if (chunk)
			{
				settings.reserve(items_[*chunk].end - *chunk);
				bool numbered = false;
				Names names;
				vmf::ForEach(items_, vmf::Inside(items_, *chunk), [&](std::size_t i) {
					const auto& [name, value, end] = items_[i];
					modified |= vmf::Same(name, "modifiers");
					if (items_[i].IsChunk() && vmf::Same(name, "editor"))
						Editor(i, object, settings);
					else if (items_[i].IsChunk())
						FlattenChunk(i, names.Of(name), settings);
					else if (!numbered && vmf::Same(name, "id"))
						numbered = true;
					else
					{
						auto text = Converted(In::Curve, name, value, Reference::Place::Settings, settings.size());
						settings.emplace_back(name, std::move(text));
					}
				});
			}
			if (!geometry)
				part_.notes.Add("curves the .meshes file doesn't have", old);
			else
			{
				auto& curve = curves_[*geometry];
				const auto find = [&](std::string_view key) { return std::ranges::find_if(settings, [&](const auto& setting) { return vmf::Same(setting.first, key); }); };
				if (curve.collision == hammermesh::CollisionNone && find("collision") == settings.end())
					settings.emplace_back("collision", "none");
				// the file has its settings as well, the ones it's compiled from
				for (const auto& [key, value] : curve.settings)
				{
					const auto had = find(key);
					if (had == settings.end())
					{
						auto text = Converted(In::Curve, key, value, Reference::Place::Settings, settings.size());
						settings.emplace_back(key, std::move(text));
					}
					else if (had->second != value && !ReferenceOf(In::Curve, key))
					{
						part_.notes.Add("curves whose settings aren't those in the .meshes file, kept as meshes/ settings", old);
						settings.emplace_back("meshes/" + key, value);
					}
				}
				if (curve.lighting != hammermesh::CurveLightingAuto && find("lighting") == settings.end())
					settings.emplace_back("lighting", std::to_string(curve.lighting));
				if (!chunk)
				{
					for (auto folder : curve.visgroups)
					{
						if (!main_.known.Has(Kind::Folder, folder))
							continue;
						const auto id = IdOf(Kind::Folder, main_.region, folder, 0);
						if (!object.folder)
							object.folder = id;
						else
							settings.emplace_back("folder", id.Text());
					}
				}
				object.placement.origin = MiddleOf(curve.data);
				const auto& origin = object.placement.origin;
				for (auto& point : curve.data.points)
				{
					for (auto* at : {point.position, point.handles[0], point.handles[1]})
					{
						for (int axis = 0; axis < 3; ++axis)
							at[axis] -= origin[axis];
					}
				}
				object.shape = std::make_shared<const Curve>(std::move(curve.data));
				Leave(Kind::Curve, *geometry, object.id, !chunk || modified);
				curve = {};
			}
			AddObject(std::move(object), std::move(settings));
		}

		void PartReader::AddHeightmap(std::optional<std::size_t> chunk, std::optional<std::size_t> geometry, bool hidden)
		{
			const auto old = chunk ? OldId(items_, vmf::Inside(items_, *chunk)) : heightmaps_[*geometry].id;
			Object object;
			object.id = NewId(Kind::Heightmap, old);
			object.hidden = hidden;
			Settings settings;
			Heightmap heightmap;
			std::vector<std::int64_t> layerIds;
			if (chunk)
			{
				bool numbered = false, placed = false, turned = false;
				Names names;
				vmf::ForEach(items_, vmf::Inside(items_, *chunk), [&](std::size_t i) {
					const auto& [name, value, end] = items_[i];
					double at[3] = {};
					if (items_[i].IsChunk() && vmf::Same(name, "editor"))
						Editor(i, object, settings);
					else if (items_[i].IsChunk() && vmf::Same(name, "layer"))
					{
						const auto before = references_.size();
						auto& layer = heightmap.layers.emplace_back();
						Flatten(vmf::Inside(items_, i), "", In::Layer, layer.settings, Reference::Place::Layer);
						for (auto r = before; r < references_.size(); ++r)
							references_[r].layer = static_cast<std::uint32_t>(heightmap.layers.size() - 1);
						layerIds.push_back(OldId(items_, vmf::Inside(items_, i)));
					}
					else if (items_[i].IsChunk())
						FlattenChunk(i, names.Of(name), settings);
					else if (!numbered && vmf::Same(name, "id"))
						numbered = true;
					else if (!placed && vmf::Same(name, "origin") && vmf::OnlyNumbers(value, at))
						object.placement.origin = {at[0], at[1], at[2]}, placed = true;
					else if (!turned && vmf::Same(name, "angles") && vmf::OnlyNumbers(value, at))
						object.placement.angles = {at[0], at[1], at[2]}, turned = true;
					else
						settings.emplace_back(name, value);
				});
			}
			if (!geometry)
				part_.notes.Add("heightmaps the .meshes file doesn't have", old);
			else
			{
				auto& data = heightmaps_[*geometry];
				heightmap.grid = data.grid;
				for (auto& tile : data.baked)
					heightmap.result.push_back(Numbered(tile));
				for (auto& stored : data.layers)
				{
					auto place = std::ranges::find(layerIds, stored.id);
					if (place == layerIds.end())
					{
						heightmap.layers.push_back({{{"id", std::to_string(stored.id)}}, {}});
						layerIds.push_back(stored.id);
						place = layerIds.end() - 1;
					}
					auto& tiles = heightmap.layers[static_cast<std::size_t>(place - layerIds.begin())].tiles;
					if (stored.sameAsBaked)
						std::ranges::copy_if(heightmap.result, std::back_inserter(tiles), [](const HeightTilePtr& tile) { return tile->channel == hammermesh::ChannelHeight; });
					for (auto& tile : stored.tiles)
					{
						auto made = Numbered(tile);
						const auto same = std::ranges::find_if(heightmap.result, [&](const HeightTilePtr& other) { return *other == *made; });
						tiles.push_back(same != heightmap.result.end() ? *same : std::move(made));
					}
				}
				Leave(Kind::Heightmap, *geometry, object.id, true);
				data = {};
			}
			object.shape = std::make_shared<const Heightmap>(std::move(heightmap));
			AddObject(std::move(object), std::move(settings));
		}

		/// Puts new ids in the keys that had to wait for every file's ids
		class Resolver
		{
		public:
			explicit Resolver(std::vector<Part>& parts) : parts_(parts) {}

			void Resolve(Part& part)
			{
				for (const auto& reference : part.references)
				{
					auto& object = *part.objects[reference.object];
					if (reference.place == Reference::Place::Settings)
					{
						auto settings = *object.settings;
						Resolve(part, reference.kind, settings[reference.setting].second);
						object.settings = std::make_shared<const Settings>(std::move(settings));
					}
					else if (reference.place == Reference::Place::Entity)
					{
						auto entity = *object.entity;
						Resolve(part, reference.kind, entity.settings[reference.setting].second);
						object.entity = std::make_shared<const Entity>(std::move(entity));
					}
					else
					{
						auto heightmap = *std::get<HeightmapPtr>(object.shape);
						Resolve(part, reference.kind, heightmap.layers[reference.layer].settings[reference.setting].second);
						object.shape = std::make_shared<const Heightmap>(std::move(heightmap));
					}
				}
			}

		private:
			std::optional<std::string> Find(const Part& part, Kind kind, std::int64_t old)
			{
				if (auto text = NewText(kind, old, part))
					return text;
				const auto [place, added] = found_.try_emplace(static_cast<std::uint64_t>(old) * KindCount + static_cast<std::uint64_t>(kind));
				for (std::size_t i = 0; added && !place->second && i < parts_.size(); ++i)
					place->second = NewText(kind, old, parts_[i]);
				return place->second;
			}

			void Resolve(Part& part, Kind kind, SharedText& value)
			{
				std::string out;
				std::string_view rest = value;
				while (!rest.empty())
				{
					// a side list has several, with spaces between
					const auto length = std::min(kind == Kind::Side ? rest.find(' ') : rest.npos, rest.size());
					const auto one = rest.substr(0, length);
					const auto old = vmf::Whole(one);
					const auto text = old > 0 ? Find(part, kind, old) : std::nullopt;
					if (text)
						out += *text;
					else
					{
						out += one;
						if (old > 0)
							part.notes.Add("names of a " + std::string(KindNames[static_cast<std::size_t>(kind)]) + " that isn't there", old);
					}
					rest.remove_prefix(length);
					for (; !rest.empty() && rest[0] == ' '; rest.remove_prefix(1))
						out += ' ';
				}
				value = out;
			}

			std::vector<Part>& parts_;
			std::unordered_map<std::uint64_t, std::optional<std::string>> found_;
		};

		std::unexpected<std::string> FileError(const std::filesystem::path& path, const std::string& why)
		{
			return std::unexpected(TextOf(path.filename()) + ": " + why);
		}

		ImportedMap Finish(std::vector<Part>& parts)
		{
			ImportedMap map;
			std::vector<std::vector<std::shared_ptr<Object>>> buckets(Table::BucketCount);
			Resolver resolver(parts);
			for (auto& part : parts)
				resolver.Resolve(part);
			for (auto& part : parts)
			{
				for (auto& object : part.objects)
					buckets[Table::BucketOf(object->id)].push_back(std::move(object));
				part.objects = {};
				if (&part == &parts[0])
					map.settings = std::move(part.rest);
				else
				{
					for (auto& section : part.rest.sections)
					{
						section.values.insert(section.values.begin(), {"name", part.name});
						map.settings.sections.push_back(std::move(section));
					}
					if (!part.rest.values.empty())
					{
						part.rest.values.insert(part.rest.values.begin(), {"name", part.name});
						map.settings.sections.push_back({"region", std::move(part.rest.values), {}});
					}
				}
				std::ranges::move(part.leftovers, std::back_inserter(map.leftovers));
				part.notes.Put(part.name, map.warnings);
			}
			for (auto& bucket : buckets)
			{
				std::ranges::sort(bucket, {}, [](const std::shared_ptr<Object>& object) { return object->id; });
				// ids whose hashes came out the same
				for (std::size_t i = 1; i < bucket.size(); ++i)
				{
					if (bucket[i]->id <= bucket[i - 1]->id)
						bucket[i]->id.value = bucket[i - 1]->id.value + 1;
				}
			}
			std::vector<Table::Bucket> table;
			table.reserve(buckets.size());
			for (auto& bucket : buckets)
			{
				table.emplace_back(bucket.begin(), bucket.end());
				bucket = {};
			}
			map.objects = Table(std::move(table));
			return map;
		}

		std::expected<void, std::string> ReadPart(Part& part, const Part& main, const vmf::Items& items, std::optional<std::string> meshes)
		{
			PartReader reader(part, main, items);
			if (meshes)
			{
				if (auto read = reader.ReadMeshes(BytesOf(*meshes)); !read)
					return FileError(part.meshesPath, read.error());
				meshes.reset();
			}
			reader.ReadText();
			return {};
		}

		bool HasWorld(const vmf::Items& items)
		{
			bool has = false;
			vmf::ForEach(items, vmf::AllOf(items), [&](std::size_t i) { has |= items[i].IsChunk() && vmf::Same(items[i].name, "world"); });
			return has;
		}

		bool NeedsMeshes(const Known& known)
		{
			return std::ranges::any_of(std::array{Kind::Mesh, Kind::Curve, Kind::Heightmap}, [&](Kind kind) { return !known.ids[static_cast<std::size_t>(kind)].empty(); });
		}

		// Allocating what a broken file asks for can throw
		template <class Fn>
		auto Guarded(Fn&& fn) -> decltype(fn())
		{
			try
			{
				return fn();
			}
			catch (const std::exception& error)
			{
				return std::unexpected(std::string(error.what()));
			}
		}
	}

	std::expected<ImportedMap, std::string> ImportMap(std::string_view text, std::span<const std::uint8_t> meshes)
	{
		return Guarded([&]() -> std::expected<ImportedMap, std::string> {
			std::vector<Part> parts(1);
			parts[0].name = "map";
			const auto items = vmf::Read(text);
			if (!items)
				return std::unexpected(items.error());
			if (!HasWorld(*items))
				return std::unexpected("it has no world");
			CollectIds(*items, parts[0].known);
			std::optional<std::string> bytes;
			if (!meshes.empty())
				bytes.emplace(reinterpret_cast<const char*>(meshes.data()), meshes.size());
			parts[0].meshesPath = "map.meshes";
			if (auto read = ReadPart(parts[0], parts[0], *items, std::move(bytes)); !read)
				return std::unexpected(read.error());
			return Finish(parts);
		});
	}

	std::expected<ImportedMap, std::string> ImportMap(const std::filesystem::path& path, const ImportProgress& progress)
	{
		return Guarded([&]() -> std::expected<ImportedMap, std::string> {
			std::vector<Part> parts(1);
			parts[0].textPath = path;
			parts[0].meshesPath = std::filesystem::path(path).replace_extension(".meshes");
			std::error_code error;
			auto regions = std::filesystem::path(path).replace_extension();
			regions += "_regions";
			std::map<std::string, Part> byName;
			for (const auto& entry : std::filesystem::directory_iterator(regions, error))
			{
				const auto extension = entry.path().extension();
				if (extension != ".vmf" && extension != ".meshes")
					continue;
				auto& part = byName[TextOf(entry.path().stem())];
				(extension == ".vmf" ? part.textPath : part.meshesPath) = entry.path();
			}
			for (auto& [name, part] : byName)
			{
				part.name = name;
				part.region = HashOf(name);
				parts.push_back(std::move(part));
			}
			parts[0].name = TextOf(path.stem());
			if (!std::filesystem::exists(parts[0].meshesPath, error))
				parts[0].meshesPath.clear();
			std::uint64_t total = 0;
			for (auto& part : parts)
			{
				for (const auto* file : {&part.textPath, &part.meshesPath})
				{
					if (!file->empty())
					{
						const auto size = std::filesystem::file_size(*file, error);
						part.size += error ? 0 : size;
					}
				}
				total += part.size;
			}

			// the map's own ids are known before anything else is read
			const auto mainText = ReadFile(path);
			const auto mainItems = vmf::Read(mainText);
			if (!mainItems)
				return FileError(path, mainItems.error());
			if (!HasWorld(*mainItems))
				return FileError(path, "it has no world");
			CollectIds(*mainItems, parts[0].known);

			const auto read = [&](Part& part) -> std::expected<void, std::string> {
				const bool isMain = &part == &parts[0];
				std::optional<std::string> meshes;
				std::string text;
				vmf::Items items;
				if (!isMain && !part.textPath.empty())
				{
					text = ReadFile(part.textPath);
					auto parsed = vmf::Read(text);
					if (!parsed)
						return FileError(part.textPath, parsed.error());
					items = std::move(*parsed);
					CollectIds(items, part.known);
				}
				if (!part.meshesPath.empty())
					meshes = ReadFile(part.meshesPath);
				else if (NeedsMeshes(part.known))
					return FileError(part.textPath, "its .meshes file isn't there");
				return ReadPart(part, parts[0], isMain ? *mainItems : items, std::move(meshes));
			};

			// the biggest first, so none is left for one thread at the end
			std::vector<std::size_t> order(parts.size());
			for (std::size_t i = 0; i < order.size(); ++i)
				order[i] = i;
			std::ranges::stable_sort(order, std::ranges::greater(), [&](std::size_t i) { return parts[i].size; });
			std::atomic<std::size_t> next = 0;
			std::atomic<bool> stop = false;
			std::mutex lock;
			std::optional<std::string> failure;
			std::uint64_t done = 0;
			const auto work = [&] {
				for (auto i = next++; i < order.size() && !stop; i = next++)
				{
					auto& part = parts[order[i]];
					const auto result = Guarded([&]() -> std::expected<void, std::string> { return read(part); });
					const std::scoped_lock hold(lock);
					done += part.size;
					if (!result && !failure)
						failure = result.error();
					else if (!failure && progress && !progress(done, total))
						failure = "stopped";
					if (failure)
						stop = true;
				}
			};
			{
				std::vector<std::jthread> threads;
				const auto count = std::min<std::size_t>({std::max(1u, std::thread::hardware_concurrency()), MostThreads, parts.size()});
				for (std::size_t t = 1; t < count; ++t)
					threads.emplace_back(work);
				work();
			}
			if (failure)
				return std::unexpected(*failure);
			return Finish(parts);
		});
	}
}

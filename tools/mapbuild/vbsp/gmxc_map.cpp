#include "gmxc_map.h"

#include "gmxc_convex.h"

#include "editor/files.h"
#include "editor/map_file.h"
#include "editor/packing.h"
#include "editor/runs.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <map>
#include <mutex>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace gmxc
{
	using namespace gmx::editor;
	using gmx::math::Matrix3x4d;
	using gmx::math::Vector3d;
	using hammermesh::MeshData;

	namespace
	{
		/// Objects are in order of the square they're in, then of their place in it
		constexpr double OrderSquare = 16384.0;

		bool Same(std::string_view a, std::string_view b)
		{
			const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
			return std::ranges::equal(a, b, {}, lower, lower);
		}

		const std::string* Value(const Settings& settings, std::string_view key)
		{
			const auto place = std::ranges::find_if(settings, [&](const auto& setting) { return Same(setting.first.Str(), key); });
			return place != settings.end() ? &place->second.Str() : nullptr;
		}
		const std::string* Value(const Object& object, std::string_view key) { return object.settings ? Value(*object.settings, key) : nullptr; }

		template <class T>
		T Number(const std::string* text, T usual)
		{
			if (!text)
				return usual;
			T value = usual;
			const auto* from = text->data();
			std::from_chars(from, from + text->size(), value);
			return value;
		}

		/// As many as there are of them in a text, with spaces between. The rest stay as they were
		void Numbers(std::string_view text, std::initializer_list<double*> values)
		{
			const auto* at = text.data();
			const auto* end = at + text.size();
			for (auto* value : values)
			{
				while (at != end && *at == ' ')
					++at;
				at = std::from_chars(at, end, *value).ptr;
			}
		}

		/// Without an exponent
		std::string TextOf(double value)
		{
			char text[400];
			return {text, std::to_chars(text, std::end(text), value + 0.0, std::chars_format::fixed).ptr};
		}
		std::string TextOf(const Vector3d& v) { return TextOf(v.x) + " " + TextOf(v.y) + " " + TextOf(v.z); }

		Matrix3x4d MatrixOf(const Placement& placement)
		{
			const double pitch = placement.angles.x * std::numbers::pi / 180.0, yaw = placement.angles.y * std::numbers::pi / 180.0,
				roll = placement.angles.z * std::numbers::pi / 180.0;
			const double sp = std::sin(pitch), cp = std::cos(pitch), sy = std::sin(yaw), cy = std::cos(yaw), sr = std::sin(roll), cr = std::cos(roll);
			Matrix3x4d m;
			m.SetColumn(0, Vector3d(cp * cy, cp * sy, -sp) * placement.scale.x);
			m.SetColumn(1, Vector3d(sp * sr * cy - cr * sy, sp * sr * sy + cr * cy, sr * cp) * placement.scale.y);
			m.SetColumn(2, Vector3d(sp * cr * cy + sr * sy, sp * cr * sy - sr * cy, cr * cp) * placement.scale.z);
			m.SetOrigin(placement.origin);
			return m;
		}
		bool OnlyMoved(const Placement& placement) { return placement.angles == Vector3d() && placement.scale == Vector3d(1.0, 1.0, 1.0); }
		double SizeOf(const Placement& placement) { return std::cbrt(std::abs(placement.scale.x * placement.scale.y * placement.scale.z)); }

		/// MatrixAngles of the forward and left columns and up's z
		Vector3d AnglesOf(const Vector3d& forward, const Vector3d& left, double upZ)
		{
			const auto degrees = [](double y, double x) { return std::atan2(y, x) * 180.0 / std::numbers::pi; };
			const double flat = std::hypot(forward.x, forward.y);
			if (flat > 0.001)
				return {degrees(-forward.z, flat), degrees(forward.y, forward.x), degrees(left.z, upZ)};
			return {degrees(-forward.z, flat), degrees(-left.x, left.y), 0.0};
		}

		/// Whether its numbers can be in a map
		bool Usable(const Object& object)
		{
			// GMX's world is 2^33 units each way
			constexpr double Farthest = 8589934592.0;
			const auto fits = [](double value) { return std::abs(value) <= Farthest; };
			const auto& placement = object.placement;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				if (!fits(placement.origin[axis]) || !fits(placement.angles[axis]) || !(std::abs(placement.scale[axis]) >= 1e-6 && std::abs(placement.scale[axis]) <= 1e6))
					return false;
			}
			const auto points = [&](const MeshData& mesh) {
				for (std::size_t page = 0; page < mesh.positions.PageCount(); ++page)
				{
					std::size_t count = 0;
					const auto* at = mesh.positions.Page(page, count);
					if (!std::all_of(at, at + count, [&](const hammermesh::Double3& p) { return fits(p.x) && fits(p.y) && fits(p.z); }))
						return false;
				}
				return true;
			};
			return std::visit(
				[&]<class T>(const T& data) {
					if constexpr (!std::is_same_v<T, std::monostate>)
					{
						if (!data)
							return true;
						if constexpr (std::is_same_v<T, MeshPtr>)
							return points(*data);
						else if constexpr (std::is_same_v<T, BuildingsPtr>)
							return points(data->outlines);
						else if constexpr (std::is_same_v<T, CurvePtr>)
						{
							for (std::size_t i = 0; i < data->points.size(); ++i)
							{
								const auto point = data->points[i];
								for (const auto* at : {point.position, point.handles[0], point.handles[1]})
								{
									if (!fits(at[0]) || !fits(at[1]) || !fits(at[2]))
										return false;
								}
								if (!fits(point.radius) || !fits(point.tilt))
									return false;
							}
							return std::ranges::all_of(data->splines, [](const auto& spline) { return spline.resolution <= 1024; });
						}
						else if constexpr (std::is_same_v<T, HeightmapPtr>)
						{
							const auto& grid = data->grid;
							return grid.pointsX >= 2 && grid.pointsY >= 2 && std::uint64_t(grid.pointsX) * grid.pointsY <= std::uint64_t(1) << 31 &&
								std::ranges::all_of(data->result, [&](const HeightTilePtr& tile) { return fits(tile->base) && fits(tile->step * 65535.0f); });
						}
						else if constexpr (std::is_same_v<T, PlantsPtr>)
							return std::ranges::all_of(data->points, [&](const auto& point) { return fits(point.position[0]) && fits(point.position[1]) && fits(point.position[2]) && fits(point.height); });
						else
							return std::ranges::all_of(data->instances, [&](const auto& copy) { return fits(copy.origin[0]) && fits(copy.origin[1]) && fits(copy.origin[2]) && fits(copy.scale); });
					}
					else
						return true;
				},
				object.shape);
		}

		/// As an entity lump can have it
		std::string LumpText(std::string text)
		{
			std::ranges::replace(text, '"', '\'');
			std::ranges::replace_if(text, [](char c) { return c == '\n' || c == '\r'; }, ' ');
			return text;
		}

		struct Hash
		{
			std::uint64_t value = 0xcbf29ce484222325ull;

			void Add(const void* data, std::size_t size)
			{
				const auto* bytes = static_cast<const std::uint8_t*>(data);
				for (std::size_t i = 0; i < size; ++i)
					value = (value ^ bytes[i]) * 0x100000001b3ull;
			}
			void Add(std::string_view text)
			{
				Add(text.data(), text.size());
				Add("", 1);
			}
			template <class T>
				requires std::is_arithmetic_v<T>
			void Add(T number)
			{
				Add(&number, sizeof(number));
			}
			void Add(const Vector3d& v)
			{
				for (double part : {v.x, v.y, v.z})
					Add(part + 0.0);
			}
			template <class T>
			void Add(const hammermesh::Array<T>& array)
			{
				for (std::size_t page = 0; page < array.PageCount(); ++page)
				{
					std::size_t count = 0;
					const T* values = array.Page(page, count);
					Add(values, count * sizeof(T));
				}
			}
			void Add(const MeshData& mesh)
			{
				for (const auto& material : mesh.materials)
					Add(material);
				Add(mesh.positions);
				Add(mesh.faceSize);
				Add(mesh.cornerVerts);
				Add(mesh.faceMaterials);
				Add(mesh.lightmapScales);
				Add(mesh.colours);
				Add(mesh.blends);
				Add(mesh.uvs);
				Add(&mesh.defaultMapping, sizeof(mesh.defaultMapping));
				Add(mesh.faceMappings);
			}
		};

		/// Numbered chunks in a settings' name: side#3/contents is 3 and contents
		std::optional<std::pair<int, std::string_view>> Chunk(std::string_view key, std::string_view name)
		{
			const auto end = key.find('/');
			if (end == key.npos || end < name.size() || !Same(key.substr(0, name.size()), name))
				return std::nullopt;
			int number = 1;
			if (end > name.size())
			{
				const auto* from = key.data() + name.size();
				if (*from != '#' || std::from_chars(from + 1, key.data() + end, number).ptr != key.data() + end)
					return std::nullopt;
			}
			return std::pair{number, key.substr(end + 1)};
		}

		/// What an imported brush has besides its faces
		struct SolidKeys
		{
			/// By side, from 1
			std::map<int, MapKeys> sides;
			std::map<int, int> powers;
			bool hidden = false;

			void Add(std::string_view key, const std::string& value)
			{
				if (Same(key, "hidden"))
					hidden = value == "1";
				const auto side = Chunk(key, "side");
				if (!side)
					return;
				if (const auto info = Chunk(side->second, "dispinfo"); info && Same(info->second, "power"))
					powers[side->first] = Number(&value, 0);
				if (side->second.find('/') == std::string_view::npos && !Same(side->second, "id"))
					sides[side->first].emplace_back(side->second, value);
			}
			/// Whether a side has its plane here, as it has no face
			bool Faceless(int side) const
			{
				const auto place = sides.find(side);
				return place != sides.end() && std::ranges::any_of(place->second, [](const auto& key) { return Same(key.first, "plane"); });
			}
			bool Whole() const
			{
				return sides.size() >= 4 && std::ranges::all_of(sides, [&](const auto& side) { return Faceless(side.first); });
			}
			MapBrush Brush() const
			{
				MapBrush brush;
				for (const auto& [number, keys] : sides)
				{
					auto& side = brush.sides.emplace_back();
					side.keys = keys;
					side.onlyKeys = true;
				}
				return brush;
			}
			/// To the sides that have faces, in order
			void Give(MapBrush& brush) const
			{
				if (sides.empty())
					return;
				int number = 1;
				for (auto& side : brush.sides)
				{
					while (Faceless(number))
						++number;
					if (const auto place = sides.find(number); place != sides.end())
						side.keys = place->second;
					++number;
				}
			}
		};

		struct Face
		{
			Id object;
			std::uint32_t face = 0;
			auto operator<=>(const Face&) const = default;
		};

		/// 0123456789abcdef:4 or :0-31, one after another with spaces between
		template <class Fn>
		void ForEachFace(std::string_view text, Fn&& fn)
		{
			while (!text.empty())
			{
				const auto end = std::min(text.find(' '), text.size());
				const auto one = text.substr(0, end);
				text.remove_prefix(std::min(end + 1, text.size()));
				const auto colon = one.find(':');
				const auto id = colon != one.npos ? Id::Parse(one.substr(0, colon)) : std::nullopt;
				if (!id)
					continue;
				std::uint32_t first = 0;
				const auto* last = one.data() + one.size();
				auto [at, error] = std::from_chars(one.data() + colon + 1, last, first);
				if (error != std::errc())
					continue;
				std::uint32_t to = first;
				if (at != last && *at == '-')
					std::from_chars(at + 1, last, to);
				for (auto face = first; face <= to && face - first < 4096; ++face)
					fn(Face{*id, face});
			}
		}
		bool NamesFaces(std::string_view key) { return Same(key, "sides") || Same(key, "sides2"); }

		/// A curve that's tied to Source's entity for water that moves. What it's of is gmxbsp's to look at
		bool MovesLiquid(const Object& object) { return object.entity && Same(object.entity->classname.Str(), "func_water_analog"); }

		class Source : public MapSource
		{
		public:
			Source(MapFile::Opened opened, bool meshes);

			const MapKeys& World() const override { return world_; }
			MapFiles ReadPacked(const std::string& game) const override;
			std::size_t EntityCount() const override { return entities_.size(); }
			const std::string& EntityClass(std::size_t i) const override { return entities_[i] ? entities_[i]->entity->classname.Str() : none_; }
			MapEntity TakeEntity(std::size_t i) override;
			std::size_t SolidCount() const override { return solids_.size(); }
			MapSolid TakeSolid(std::size_t i) override;
			std::vector<hammermesh::Mesh> TakePlaced() override;
			std::vector<hammermesh::Curve> TakeCurves() override;
			std::vector<MapHeightmap> TakeHeightmaps() override;
			std::vector<std::string> Warnings() const override;

		private:
			/// Of a kind, counted, with the place of the lowest
			void Note(std::string_view what, const Object& object);
			void NoteModifiers(const Object& object);

			bool Hidden(const Object& object);
			std::uint64_t ContentHash(const Object& object, bool names) const;
			void Sort(std::vector<ObjectPtr>& objects) const;
			void NameFaces();
			void NumberEntities();

			std::vector<MapBrush> EntityBrushes(const Object& object, const MeshData& mesh);
			bool AddDisplacements(const Object& object, const MeshData& mesh, const Matrix3x4d& matrix, const SolidKeys& keys, MapSolid& out) const;
			void NumberSides(const Object& object, const FaceList& faces, MapBrush& brush) const;

			const std::string none_;
			MapKeys world_;
			std::vector<std::string> packed_;
			std::vector<std::string> warnings_;
			std::vector<ObjectPtr> entities_, solids_, placed_, curves_, heightmaps_;
			std::unordered_set<Id> hiddenCurves_;
			std::unordered_map<Id, bool> hiddenFolders_;
			/// What settings name, by where and what it is
			std::unordered_map<Id, std::uint64_t> named_;
			/// The brush sides something names, from 1
			std::map<Face, int> sides_;
			/// By entity
			std::vector<int> hammerIds_;

			struct Counted
			{
				std::size_t count = 0;
				std::tuple<double, double, double> first;
				std::string name;
			};
			mutable std::mutex mutex_;
			std::map<std::string, Counted, std::less<>> notes_;
		};

		void Source::Note(std::string_view what, const Object& object)
		{
			const std::scoped_lock lock(mutex_);
			auto place = notes_.find(what);
			if (place == notes_.end())
				place = notes_.emplace(what, Counted()).first;
			auto& note = place->second;
			const auto& at = object.placement.origin;
			if (const std::tuple here(at.x, at.y, at.z); !note.count++ || here < note.first)
				note.first = here, note.name = object.name;
		}

		std::vector<std::string> Source::Warnings() const
		{
			auto lines = warnings_;
			for (const auto& [what, note] : notes_)
			{
				const auto [x, y, z] = note.first;
				auto line = std::format("{}: {}{}at {:.0f} {:.0f} {:.0f}", what, note.name, note.name.empty() ? "" : " ", x, y, z);
				if (note.count > 1)
					line += std::format(" and {} more", note.count - 1);
				lines.push_back(std::move(line));
			}
			return lines;
		}

		MapFiles Source::ReadPacked(const std::string& game) const
		{
			MapFiles out;
			if (packed_.empty())
				return out;
			const auto files = GameFiles::Find(PlacesOf(PathOf(game)));
			auto found = FindFilesToPack(*files, packed_);
			for (const auto file : found.files)
			{
				if (auto bytes = files->Read(file))
					out.files.emplace_back(files->Name(file), std::move(*bytes));
				else
					found.missing.emplace_back(files->Name(file));
			}
			for (const auto& name : found.missing)
				out.warnings.push_back(std::format("{} isn't there to pack", name));
			for (const auto file : found.others)
				out.warnings.push_back(std::format("{} is {}'s, not packed", files->Name(file), SlashedOf(files->PlaceOf(file).path.parent_path().filename())));
			return out;
		}

		void Source::NoteModifiers(const Object& object)
		{
			if (object.settings && std::ranges::any_of(*object.settings, [](const auto& setting) { return setting.first.Str().starts_with("modifiers/modifier"); }))
				Note("modifiers aren't applied", object);
		}

		bool Source::Hidden(const Object& object)
		{
			// a folder in itself ends somewhere
			return object.hidden || (object.folder && hiddenFolders_[object.folder]);
		}

		Source::Source(MapFile::Opened opened, bool meshes)
		{
			warnings_ = std::move(opened.warnings);
			packed_ = PackedIn(opened.settings);
			for (const auto& section : opened.settings.sections)
			{
				if (!Same(section.name.Str(), "world"))
					continue;
				for (const auto& [key, value] : section.values)
					world_.emplace_back(LumpText(key.Str()), LumpText(value.Str()));
			}

			std::vector<ObjectPtr> all;
			all.reserve(opened.objects.Size());
			opened.objects.ForEach([&](const ObjectPtr& object) { all.push_back(object); });
			std::vector<char> good(all.size());
			ForEach(all.size(), 256, Threads::All, [&](std::size_t i) {
				good[i] = Usable(*all[i]);
				if (!good[i])
					Note("objects with places or sizes no map has are left out", *all[i]);
			});

			// folders, each hidden when one it's in is
			std::unordered_map<Id, const Object*> folders;
			opened.objects.ForEach([&](const ObjectPtr& object) {
				if (std::holds_alternative<std::monostate>(object->shape) && !object->entity)
					folders[object->id] = object.get();
			});
			for (const auto& [id, folder] : folders)
			{
				bool hidden = false;
				const auto* at = folder;
				for (std::size_t depth = 0; at && !hidden && depth <= folders.size(); ++depth)
				{
					hidden = at->hidden;
					const auto next = at->folder ? folders.find(at->folder) : folders.end();
					at = next != folders.end() ? next->second : nullptr;
				}
				hiddenFolders_[id] = hidden;
			}

			std::size_t hidden = 0;
			std::unordered_set<Id> named;
			std::size_t next = 0;
			opened.objects.ForEach([&](const ObjectPtr& object) {
				if (!good[next++])
					return;
				const bool isCurve = std::holds_alternative<CurvePtr>(object->shape);
				const bool isHidden = Hidden(*object);
				if (isCurve)
				{
					curves_.push_back(object);
					if (!isHidden && MovesLiquid(*object))
						entities_.push_back(object);
					if (isHidden)
						hiddenCurves_.insert(object->id), ++hidden;
					else if (object->settings)
					{
						for (std::string_view key : {"bevelobject", "taperobject"})
						{
							if (const auto* value = Value(*object, key))
							{
								if (const auto id = Id::Parse(*value))
									named.insert(*id);
							}
						}
					}
					return;
				}
				const bool isSolid = std::holds_alternative<MeshPtr>(object->shape);
				const bool isFolder = std::holds_alternative<std::monostate>(object->shape) && !object->entity;
				// a brush whose sides didn't close
				const bool isLoose = isFolder && Value(*object, "side/plane");
				if (isFolder && !isLoose)
					return;
				if (isHidden)
				{
					++hidden;
					return;
				}
				if (std::holds_alternative<HeightmapPtr>(object->shape))
					heightmaps_.push_back(object);
				else if (object->entity && !(isSolid && Same(object->entity->classname.Str(), "func_detail")))
					entities_.push_back(object);
				else if (isSolid || isLoose || object->entity)
				{
					if (meshes || !IsPlainMesh(*object))
						solids_.push_back(object);
				}
				else
					placed_.push_back(object);
			});
			if (hidden)
				warnings_.push_back(std::format("{} hidden objects left out", hidden));
			// without meshes only the ground roads moved is wanted
			if (!meshes && std::ranges::none_of(curves_, [&](const ObjectPtr& curve) { return ShapesGround(*curve) && !hiddenCurves_.contains(curve->id); }))
				heightmaps_.clear();
			std::erase_if(curves_, [&](const ObjectPtr& curve) { return hiddenCurves_.contains(curve->id) && !named.contains(curve->id); });
			for (const auto& id : named)
				named_[id] = 0;
			for (auto& [id, hash] : named_)
			{
				if (const auto& object = opened.objects.Find(id))
				{
					Hash place;
					place.Add(object->placement.origin);
					place.Add(ContentHash(*object, false));
					hash = place.value;
				}
			}
			all.clear();
			opened.objects = Table();
			for (auto* objects : {&entities_, &solids_, &placed_, &curves_, &heightmaps_})
				Sort(*objects);
			NameFaces();
			NumberEntities();
		}

		// Of what it compiles to and nothing else. What it names is hashed as what that is, or left out without names
		std::uint64_t Source::ContentHash(const Object& object, bool names) const
		{
			Hash hash;
			hash.Add(object.placement.angles);
			hash.Add(object.placement.scale);
			const auto add = [&](const Settings& settings) {
				for (const auto& [key, value] : settings)
				{
					const auto& name = key.Str();
					if (name.starts_with("editor/") || name == "folder" || name == "entity" || NamesFaces(name))
						continue;
					hash.Add(name);
					const auto id = value.size() == 16 ? Id::Parse(value) : std::nullopt;
					const auto named = id ? named_.find(*id) : named_.end();
					if (named == named_.end())
						hash.Add(value.Str());
					else if (names)
						hash.Add(named->second);
				}
			};
			if (object.entity)
			{
				hash.Add(object.entity->classname.Str());
				add(object.entity->settings);
				for (const auto& output : object.entity->outputs)
				{
					for (const auto& text : {output.name, output.target, output.input, output.parameter})
						hash.Add(text.Str());
					hash.Add(output.delay);
					hash.Add(output.times);
				}
			}
			if (object.settings)
				add(*object.settings);
			std::visit(
				[&]<class T>(const T& data) {
					if constexpr (!std::is_same_v<T, std::monostate>)
					{
						if (!data)
							return;
						if constexpr (std::is_same_v<T, MeshPtr>)
							hash.Add(*data);
						else if constexpr (std::is_same_v<T, CurvePtr>)
						{
							for (const auto& material : data->materials)
								hash.Add(material.Str());
							hash.Add(data->splines.data(), data->splines.size() * sizeof(data->splines[0]));
							for (const auto& point : data->points.ToVector())
								hash.Add(&point, sizeof(point));
						}
						else if constexpr (std::is_same_v<T, HeightmapPtr>)
						{
							for (const auto& tile : data->result)
							{
								for (auto number : {tile->x, tile->y, std::uint32_t(tile->channel)})
									hash.Add(number);
								hash.Add(tile->base);
								hash.Add(tile->step);
								hash.Add(tile->numbers.data(), tile->numbers.size() * sizeof(tile->numbers[0]));
							}
						}
						else if constexpr (std::is_same_v<T, BuildingsPtr>)
						{
							hash.Add(data->outlines);
							for (const auto& style : data->values.styles)
								hash.Add(style);
							hash.Add(data->values.faces.data(), data->values.faces.size() * sizeof(data->values.faces[0]));
						}
						else if constexpr (std::is_same_v<T, PlantsPtr>)
						{
							for (const auto& kind : data->kinds)
								hash.Add(kind);
							hash.Add(data->points.data(), data->points.size() * sizeof(data->points[0]));
						}
						else
						{
							hash.Add(data->model);
							hash.Add(data->skin);
							hash.Add(data->instances.data(), data->instances.size() * sizeof(data->instances[0]));
						}
					}
				},
				object.shape);
			return hash.value;
		}

		void Source::Sort(std::vector<ObjectPtr>& objects) const
		{
			struct Entry
			{
				double cellX, cellY;
				Vector3d at;
				std::uint64_t hash;
				std::size_t index;

				auto Place() const { return std::tuple(cellY, cellX, at.y, at.x, at.z); }
			};
			std::vector<Entry> entries(objects.size());
			for (std::size_t i = 0; i < objects.size(); ++i)
			{
				const auto& at = objects[i]->placement.origin;
				entries[i] = {std::floor(at.x / OrderSquare), std::floor(at.y / OrderSquare), at, 0, i};
			}
			// in runs, then two and two together
			const auto before = [](const Entry& a, const Entry& b) { return a.Place() < b.Place(); };
			std::size_t run = std::max<std::size_t>(entries.size() / 32 + 1, 4096);
			const auto runs = [&](auto&& fn) {
				Parallel((entries.size() + run - 1) / run, [&](std::size_t r) {
					const auto first = entries.begin() + static_cast<std::ptrdiff_t>(r * run);
					fn(first, first + static_cast<std::ptrdiff_t>(std::min(run, entries.size() - r * run)));
				});
			};
			runs([&](auto first, auto last) { std::sort(first, last, before); });
			while (run < entries.size())
			{
				const auto half = static_cast<std::ptrdiff_t>(run);
				run *= 2;
				runs([&](auto first, auto last) { std::inplace_merge(first, first + std::min(half, last - first), last, before); });
			}
			// things in the same place by what they are
			for (std::size_t first = 0; first < entries.size();)
			{
				auto last = first + 1;
				while (last < entries.size() && entries[last].Place() == entries[first].Place())
					++last;
				if (last > first + 1)
				{
					const std::span same(entries.data() + first, last - first);
					ForEach(same.size(), 16, Threads::All, [&](std::size_t i) { same[i].hash = ContentHash(*objects[same[i].index], true); });
					std::ranges::sort(same, {}, &Entry::hash);
				}
				first = last;
			}
			std::vector<ObjectPtr> sorted(objects.size());
			for (std::size_t i = 0; i < entries.size(); ++i)
				sorted[i] = std::move(objects[entries[i].index]);
			objects = std::move(sorted);
		}

		void Source::NameFaces()
		{
			for (const auto& object : entities_)
			{
				for (const auto& [key, value] : object->entity->settings)
				{
					if (NamesFaces(key.Str()))
						ForEachFace(value, [&](const Face& face) { sides_.emplace(face, static_cast<int>(sides_.size()) + 1); });
				}
			}
		}

		// From what an entity is and where, which stays the same while others come and go
		void Source::NumberEntities()
		{
			std::unordered_set<int> used;
			for (const auto& object : entities_)
			{
				Hash hash;
				hash.Add(object->entity->classname.Str());
				hash.Add(object->placement.origin);
				if (const auto* name = Value(object->entity->settings, "targetname"))
					hash.Add(*name);
				auto id = static_cast<int>((hash.value ^ (hash.value >> 32)) & 0x3fffffff) + 1;
				while (!used.insert(id).second)
					++id;
				hammerIds_.push_back(id);
			}
		}

		void Source::NumberSides(const Object& object, const FaceList& faces, MapBrush& brush) const
		{
			for (std::size_t i = 0; i < brush.sides.size() && i < faces.size() && !sides_.empty(); ++i)
			{
				if (const auto place = sides_.find({object.id, faces[i]}); place != sides_.end())
					brush.sides[i].id = place->second;
			}
		}

		std::vector<MapBrush> Source::EntityBrushes(const Object& object, const MeshData& mesh)
		{
			std::map<int, SolidKeys> solids;
			if (object.settings)
			{
				for (const auto& [key, value] : *object.settings)
				{
					if (const auto solid = Chunk(key.Str(), "solid"))
						solids[solid->first].Add(solid->second, value);
				}
			}
			std::vector<MapBrush> brushes;
			const auto matrix = MatrixOf(object.placement);
			int number = 1;
			const auto whole = [&] {
				for (auto place = solids.find(number); place != solids.end() && place->second.Whole(); place = solids.find(++number))
				{
					if (!place->second.hidden)
						brushes.push_back(place->second.Brush());
				}
			};
			for (const auto& part : PartsOf(mesh))
			{
				whole();
				const auto keys = solids.find(number++);
				if (keys != solids.end() && keys->second.hidden)
					continue;
				FaceList faces;
				auto brush = BrushOf(mesh, part, matrix, faces);
				if (!brush)
				{
					Note(std::format("parts of a {} with dents or gaps are left out", object.entity->classname.Str()), object);
					continue;
				}
				if (keys != solids.end())
					keys->second.Give(*brush);
				NumberSides(object, faces, *brush);
				brushes.push_back(std::move(*brush));
			}
			whole();
			return brushes;
		}

		MapEntity Source::TakeEntity(std::size_t i)
		{
			const auto object = std::exchange(entities_[i], nullptr);
			const auto& from = *object->entity;
			MapEntity entity;
			entity.classname = from.classname;
			auto& keys = entity.keys;
			keys.reserve(from.settings.size() + 4);
			keys.emplace_back("id", std::to_string(hammerIds_[i]));
			keys.emplace_back("classname", from.classname);
			for (const auto& [key, value] : from.settings)
			{
				if (!NamesFaces(key.Str()))
				{
					keys.emplace_back(key.Str(), value.Str());
					continue;
				}
				std::string sides;
				ForEachFace(value, [&](const Face& face) { sides += (sides.empty() ? "" : " ") + std::to_string(sides_.at(face)); });
				keys.emplace_back(key.Str(), std::move(sides));
			}
			const auto& placement = object->placement;
			const auto* mesh = std::get_if<MeshPtr>(&object->shape);
			if (mesh && *mesh)
				entity.brushes = EntityBrushes(*object, **mesh);
			else if (object->settings && Value(*object, "solid/side/plane"))
				entity.brushes = EntityBrushes(*object, {});
			else
			{
				// a brush's are in its sides
				if (placement.angles != Vector3d())
					keys.emplace_back("angles", TextOf(placement.angles));
				if (const double size = SizeOf(placement); size != 1.0 && !Value(from.settings, "modelscale"))
					keys.emplace_back("modelscale", TextOf(size));
				if (const auto curve = std::ranges::find(curves_, object); curve != curves_.end())
					keys.emplace_back("gmx_liquid", std::to_string(curve - curves_.begin() + 1));
				else if (!std::holds_alternative<std::monostate>(object->shape))
					Note(std::format("a {} can only have a mesh", entity.classname), *object);
			}
			if (!Value(*object, "noorigin"))
				keys.emplace_back("origin", TextOf(placement.origin));

			for (const auto& output : from.outputs)
			{
				const bool commas = std::ranges::any_of(std::array{output.target, output.input, output.parameter}, [](const SharedText& text) { return text.Str().contains(','); });
				const char between = commas ? '\x1b' : ',';
				entity.outputs.emplace_back(output.name.Str(),
					std::format("{}{}{}{}{}{}{}{}{}", output.target.Str(), between, output.input.Str(), between, output.parameter.Str(), between, TextOf(output.delay), between, output.times));
			}
			// ones an import couldn't read
			if (object->settings)
			{
				for (const auto& [key, value] : *object->settings)
				{
					if (const auto output = Chunk(key.Str(), "connections"); output && !output->second.empty() && !output->second.contains('/'))
						entity.outputs.emplace_back(output->second, value.Str());
				}
			}
			for (auto* list : {&entity.keys, &entity.outputs})
			{
				for (auto& [key, value] : *list)
					key = LumpText(std::move(key)), value = LumpText(std::move(value));
			}
			return entity;
		}

		// A displaced brush is all its displacements, one after another
		bool Source::AddDisplacements(const Object& object, const MeshData& mesh, const Matrix3x4d& matrix, const SolidKeys& keys, MapSolid& out) const
		{
			std::size_t vertices = 0, faces = 0;
			for (const auto& [side, power] : keys.powers)
			{
				if (power < 1 || power > 4)
					return false;
				vertices += ((std::size_t(1) << power) + 1) * ((std::size_t(1) << power) + 1);
				faces += std::size_t(2) << (2 * power);
			}
			if (!vertices || vertices != mesh.VertexCount() || faces != mesh.FaceCount() || object.entity)
				return false;
			std::uint32_t vertex = 0, face = 0;
			for (const auto& [side, power] : keys.powers)
			{
				auto& made = out.displacements.emplace_back();
				const std::uint32_t across = (1u << power) + 1, count = across * across, faceCount = 2u << (2 * power);
				made.power = power;
				const auto material = mesh.Material(face);
				made.material = material < mesh.materials.size() ? mesh.materials[material] : "tools/toolsnodraw";
				made.lightmapScale = mesh.LightmapScale(face) > 0 ? mesh.LightmapScale(face) : hammermesh::DefaultLightmapScale;
				for (int k = 0; k < 2; ++k)
				{
					const auto* axis = k ? mesh.Mapping(face).vAxis : mesh.Mapping(face).uAxis;
					const auto turned = VectorRotate({axis[0], axis[1], axis[2]}, matrix);
					std::copy_n(std::array{turned.x, turned.y, turned.z}.begin(), 3, made.axes[k]);
				}
				made.points.resize(count);
				made.texels.resize(count);
				made.alphas.resize(count);
				for (std::uint32_t v = 0; v < count; ++v)
				{
					const auto& at = mesh.positions[vertex + v];
					const auto point = VectorTransform({at.x, at.y, at.z}, matrix);
					made.points[v] = {point.x, point.y, point.z};
					made.alphas[v] = mesh.Colour(vertex + v).v[3];
				}
				for (std::uint32_t f = face; f < face + faceCount; ++f)
				{
					for (auto c = mesh.FaceStart(f); c < mesh.FaceStart(f) + mesh.FaceSize(f); ++c)
					{
						const auto v = mesh.cornerVerts[c] - vertex;
						if (v < count)
							made.texels[v] = {mesh.Uv(c).u, mesh.Uv(c).v};
					}
				}
				vertex += count;
				face += faceCount;
			}
			return true;
		}

		/// Where a mesh's instancing puts its model: on each vertex, upright or with its up along the vertex's normal, or on
		/// each face, its up along the face's normal and its forward along the face's first edge
		std::optional<hammermesh::MeshInstancing> InstancingOf(const Object& object, const MeshData& mesh)
		{
			const auto* mode = Value(object, "instancing");
			const auto* model = Value(object, "instancemodel");
			const bool faces = mode && Same(*mode, "faces");
			if (!mode || (!faces && !Same(*mode, "vertices")) || !model || model->empty())
				return std::nullopt;
			hammermesh::MeshInstancing out;
			out.model = *model;
			out.skin = Number(Value(object, "instanceskin"), 0);
			out.solid = Number(Value(object, "instancesolid"), 1) != 0;
			out.shadows = Number(Value(object, "instanceshadows"), 1) != 0;
			const bool align = Number(Value(object, "instancealign"), 0) != 0;
			double scale = 1.0, fadeMin = out.fadeMin, fadeMax = out.fadeMax;
			if (const auto* text = Value(object, "instancescalefade"))
				Numbers(*text, {&scale, &fadeMin, &fadeMax});
			out.fadeMin = static_cast<float>(fadeMin);
			out.fadeMax = static_cast<float>(fadeMax);

			const auto corner = [&](std::uint32_t f, std::uint32_t k) {
				const auto& at = mesh.positions[mesh.cornerVerts[mesh.FaceStart(f) + k]];
				return Vector3d(at.x, at.y, at.z);
			};
			const auto normal = [&](std::uint32_t f) {
				Vector3d n;
				const auto count = mesh.FaceSize(f);
				for (std::uint32_t k = 0; k < count; ++k)
				{
					const auto a = corner(f, k), b = corner(f, (k + 1) % count);
					n -= Vector3d((a.y - b.y) * (a.z + b.z), (a.z - b.z) * (a.x + b.x), (a.x - b.x) * (a.y + b.y));
				}
				return n;
			};
			const auto add = [&](const Vector3d& origin, Vector3d up, const Vector3d& along) {
				const double length = Length(up);
				up = length > 1e-12 ? up / length : Vector3d(0.0, 0.0, 1.0);
				auto forward = along - up * Dot(along, up);
				if (Length(forward) < 1e-9)
					forward = Vector3d(0.0, 1.0, 0.0) - up * up.y;
				forward /= Length(forward);
				const auto left = Cross(up, forward);
				const auto angles = AnglesOf(forward, left, left.y * forward.x - left.x * forward.y);
				out.instances.push_back({{origin.x, origin.y, origin.z}, {static_cast<float>(angles.x), static_cast<float>(angles.y), static_cast<float>(angles.z)}, static_cast<float>(scale)});
			};
			if (faces)
			{
				for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
				{
					const auto count = mesh.FaceSize(f);
					if (count < 3 || mesh.FaceHidden(f))
						continue;
					Vector3d middle;
					for (std::uint32_t k = 0; k < count; ++k)
						middle += corner(f, k);
					add(middle * (1.0 / count), normal(f), corner(f, 1) - corner(f, 0));
				}
				return out;
			}
			std::vector<Vector3d> normals(mesh.VertexCount(), align ? Vector3d() : Vector3d(0.0, 0.0, 1.0));
			for (std::uint32_t f = 0; align && f < mesh.FaceCount(); ++f)
			{
				const auto n = normal(f);
				for (std::uint32_t k = 0; k < mesh.FaceSize(f); ++k)
					normals[mesh.cornerVerts[mesh.FaceStart(f) + k]] += n;
			}
			for (std::uint32_t v = 0; v < mesh.VertexCount(); ++v)
			{
				if (!mesh.VertexHidden(v))
					add({mesh.positions[v].x, mesh.positions[v].y, mesh.positions[v].z}, normals[v], {1.0, 0.0, 0.0});
			}
			return out;
		}

		void PlaceInstances(hammermesh::MeshInstancing& copies, const Placement& placement)
		{
			const auto matrix = MatrixOf(placement);
			auto turned = placement;
			turned.scale = {1.0, 1.0, 1.0};
			const auto turn = MatrixOf(turned);
			for (auto& copy : copies.instances)
			{
				const auto at = VectorTransform({copy.origin[0], copy.origin[1], copy.origin[2]}, matrix);
				std::copy_n(std::array{at.x, at.y, at.z}.begin(), 3, copy.origin);
				if (placement.angles != Vector3d())
				{
					Placement own;
					own.angles = {copy.angles[0], copy.angles[1], copy.angles[2]};
					const auto basis = MatrixOf(own);
					const auto angles = AnglesOf(VectorRotate(basis.Column(0), turn), VectorRotate(basis.Column(1), turn), VectorRotate(basis.Column(2), turn).z);
					for (std::size_t axis = 0; axis < 3; ++axis)
						copy.angles[axis] = static_cast<float>(angles[axis]);
				}
				copy.scale *= static_cast<float>(SizeOf(placement));
			}
		}

		MapSolid Source::TakeSolid(std::size_t i)
		{
			const auto object = std::exchange(solids_[i], nullptr);
			MapSolid out;
			SolidKeys keys;
			if (object->settings)
			{
				for (const auto& [key, value] : *object->settings)
					keys.Add(key.Str(), value);
			}
			const auto* shape = std::get_if<MeshPtr>(&object->shape);
			if (!shape || !*shape)
			{
				if (keys.Whole())
					out.brushes.push_back(keys.Brush());
				return out;
			}
			const auto& mesh = **shape;
			const auto matrix = MatrixOf(object->placement);
			NoteModifiers(*object);
			if (auto copies = InstancingOf(*object, mesh))
			{
				PlaceInstances(*copies, object->placement);
				auto& made = out.meshes.emplace_back().mesh;
				made.instancing = std::move(*copies);
				made.hasInstancing = true;
				return out;
			}
			if (!keys.powers.empty() && AddDisplacements(*object, mesh, matrix, keys, out))
				return out;

			const auto addMesh = [&](MeshData data, std::uint32_t collision) -> hammermesh::Mesh& {
				auto& made = out.meshes.emplace_back();
				made.mesh.data = std::move(data);
				made.mesh.collision = collision;
				std::memcpy(made.matrix, matrix.m, sizeof(made.matrix));
				return made.mesh;
			};
			const bool detail = object->entity != nullptr;
			if (const auto* collision = detail ? nullptr : Value(*object, "collision"))
			{
				if (Same(*collision, "none"))
					addMesh(mesh, hammermesh::CollisionNone);
				else if (Same(*collision, "simplified"))
					addMesh(mesh, hammermesh::CollisionSimplified).collisionMesh = HullOf(mesh);
				else
					addMesh(mesh, hammermesh::CollisionFull);
				return out;
			}

			// without a collision of its own set, what a brush can be is one
			const auto parts = PartsOf(mesh);
			FaceList drawn, solid, faces;
			for (const auto& part : parts)
			{
				auto brush = BrushOf(mesh, part, matrix, faces);
				if (!brush)
				{
					solid.insert(solid.end(), part.begin(), part.end());
					continue;
				}
				if (!brush->drawn)
					drawn.insert(drawn.end(), part.begin(), part.end());
				brush->detail = detail;
				if (parts.size() == 1)
					keys.Give(*brush);
				NumberSides(*object, faces, *brush);
				out.brushes.push_back(std::move(*brush));
			}
			for (const auto& [list, collision] : {std::pair{&solid, hammermesh::CollisionFull}, std::pair{&drawn, hammermesh::CollisionNone}})
			{
				if (!list->empty())
					addMesh(list->size() == mesh.FaceCount() ? mesh : FacesOf(mesh, *list), collision);
			}
			return out;
		}

		std::vector<hammermesh::Mesh> Source::TakePlaced()
		{
			std::vector<hammermesh::Mesh> meshes(placed_.size());
			ForEach(placed_.size(), 1, Threads::All, [&](std::size_t i) {
				const auto object = std::exchange(placed_[i], nullptr);
				const auto& placement = object->placement;
				const auto matrix = MatrixOf(placement);
				auto& mesh = meshes[i];
				if (const auto* buildings = std::get_if<BuildingsPtr>(&object->shape); buildings && *buildings)
				{
					mesh.data = (*buildings)->outlines;
					for (std::size_t v = 0; v < mesh.data.positions.size(); ++v)
					{
						auto& at = mesh.data.positions.Write(v);
						const auto to = VectorTransform({at.x, at.y, at.z}, matrix);
						at = {to.x, to.y, to.z};
					}
					mesh.buildings = (*buildings)->values;
					for (auto& face : mesh.buildings.faces)
						face.height *= static_cast<float>(placement.scale.z);
					mesh.hasBuildings = true;
				}
				else if (const auto* plants = std::get_if<PlantsPtr>(&object->shape); plants && *plants)
				{
					mesh.foliage = **plants;
					mesh.hasFoliage = true;
					auto& origin = mesh.foliage.origin;
					// a mesh's plants are around its origin already
					const auto at = VectorTransform({origin[0], origin[1], origin[2]}, matrix);
					std::copy_n(std::array{at.x, at.y, at.z}.begin(), 3, origin);
					if (!OnlyMoved(placement))
					{
						const auto turn = static_cast<std::uint16_t>(std::lround(placement.angles.y * 65536.0 / 360.0) & 0xffff);
						for (auto& point : mesh.foliage.points)
						{
							const auto to = VectorRotate({point.position[0], point.position[1], point.position[2]}, matrix);
							for (std::size_t axis = 0; axis < 3; ++axis)
								point.position[axis] = static_cast<float>(to[axis]);
							point.height *= static_cast<float>(placement.scale.z);
							point.turn = static_cast<std::uint16_t>(point.turn + turn);
						}
					}
				}
				else if (const auto* copies = std::get_if<CopiesPtr>(&object->shape); copies && *copies)
				{
					mesh.instancing = **copies;
					mesh.hasInstancing = true;
					PlaceInstances(mesh.instancing, placement);
				}
			});
			placed_.clear();
			return meshes;
		}

		std::vector<hammermesh::Curve> Source::TakeCurves()
		{
			std::unordered_map<Id, int> numbers;
			for (std::size_t i = 0; i < curves_.size(); ++i)
				numbers[curves_[i]->id] = static_cast<int>(i) + 1;
			std::vector<hammermesh::Curve> curves(curves_.size());
			ForEach(curves_.size(), 64, Threads::All, [&](std::size_t i) {
				const auto object = std::exchange(curves_[i], nullptr);
				auto& curve = curves[i];
				curve.id = static_cast<int>(i) + 1;
				curve.hasSettings = true;
				if (const auto& data = std::get<CurvePtr>(object->shape))
					curve.data = data->Data();
				const auto& placement = object->placement;
				const auto matrix = MatrixOf(placement);
				const auto size = static_cast<float>(SizeOf(placement));
				for (auto& point : curve.data.points)
				{
					for (auto* at : {point.position, point.handles[0], point.handles[1]})
					{
						const auto to = VectorTransform({at[0], at[1], at[2]}, matrix);
						std::copy_n(std::array{to.x, to.y, to.z}.begin(), 3, at);
					}
					point.radius *= size;
				}
				// one that's hidden is only there for those that name it
				if (!object->settings || hiddenCurves_.contains(object->id))
					return;
				NoteModifiers(*object);
				for (const auto& [key, value] : *object->settings)
				{
					const auto& name = key.Str();
					if (name.contains('/') || name == "folder" || name == "entity")
						continue;
					if (Same(name, "collision"))
						curve.collision = Same(value.Str(), "none") ? hammermesh::CollisionNone : hammermesh::CollisionFull;
					else if (Same(name, "lighting"))
						curve.lighting = static_cast<std::uint32_t>(std::clamp(Number(&value.Str(), 0), 0, 2));
					if (!Same(name, "bevelobject") && !Same(name, "taperobject"))
					{
						curve.settings.emplace_back(name, value.Str());
						continue;
					}
					const auto id = Id::Parse(value);
					const auto place = id ? numbers.find(*id) : numbers.end();
					if (place != numbers.end())
						curve.settings.emplace_back(name, std::to_string(place->second));
					else if (id)
						Note(std::format("curves whose {} isn't there", Same(name, "bevelobject") ? "profile" : "taper"), *object);
				}
			});
			curves_.clear();
			return curves;
		}

		std::vector<MapHeightmap> Source::TakeHeightmaps()
		{
			std::vector<MapHeightmap> out;
			for (auto& each : heightmaps_)
			{
				const auto object = std::exchange(each, nullptr);
				const auto& heightmap = std::get<HeightmapPtr>(object->shape);
				if (!heightmap)
					continue;
				auto& made = out.emplace_back();
				made.heights.id = static_cast<int>(out.size());
				made.keys.emplace_back("id", std::to_string(made.heights.id));
				made.keys.emplace_back("origin", TextOf(object->placement.origin));
				made.keys.emplace_back("angles", TextOf(object->placement.angles));
				const auto& scale = object->placement.scale;
				if (object->settings)
				{
					for (const auto& [key, value] : *object->settings)
					{
						if (key.Str().contains('/') || key == "folder" || key == "entity")
							continue;
						auto text = value.Str();
						if (key == "size" && (scale.x != 1.0 || scale.y != 1.0))
						{
							double x = 0.0, y = 0.0;
							Numbers(text, {&x, &y});
							text = TextOf(x * scale.x) + " " + TextOf(y * scale.y);
						}
						made.keys.emplace_back(key.Str(), std::move(text));
					}
				}
				for (const auto& layer : heightmap->layers)
				{
					auto& keys = made.layers.emplace_back();
					for (const auto& [key, value] : layer.settings)
						keys.emplace_back(key.Str(), value.Str());
				}
				made.heights.grid = heightmap->grid;
				made.heights.baked.resize(heightmap->result.size());
				ForEach(heightmap->result.size(), 1, Threads::All, [&](std::size_t t) {
					const auto& from = *heightmap->result[t];
					auto& tile = made.heights.baked[t];
					tile.x = from.x;
					tile.y = from.y;
					tile.channel = from.channel;
					tile.values.resize(from.Size());
					const float by = from.channel == hammermesh::ChannelHeight ? static_cast<float>(scale.z) : 1.0f;
					for (std::size_t p = 0; p < from.Size(); ++p)
						tile.values[p] = from[p] * by;
				});
				if (heightmap->result.empty() && std::ranges::any_of(heightmap->layers, [](const HeightLayer& layer) { return !layer.tiles.empty(); }))
					Note("heightmaps whose layers aren't put together are flat", *object);
			}
			heightmaps_.clear();
			return out;
		}
	}

	std::unique_ptr<MapSource> MapSource::Open(const std::string& path, std::string& error, bool meshes)
	{
		// files are named from the map's folder on
		const std::filesystem::path file(path);
		const auto name = gmx::editor::TextOf(file.filename());
		const auto fail = [&](std::string why) {
			const auto folder = gmx::editor::TextOf(file.parent_path());
			for (std::size_t at = 0; !folder.empty() && (at = why.find(folder)) != why.npos;)
				why.erase(at, std::min(folder.size() + 1, why.size() - at));
			error = why.starts_with("line ") ? name + ", " + why : std::move(why);
			return nullptr;
		};
		try
		{
			auto opened = MapFile::Open(file);
			if (!opened)
				return fail(opened.error());
			// it has the objects as well
			opened->file.reset();
			return std::make_unique<Source>(std::move(*opened), meshes);
		}
		catch (const std::exception& problem)
		{
			return fail(problem.what());
		}
	}
}

#include "editor/object_text.h"

#include "editor/parallel.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace gmx::editor
{
	namespace
	{
		using namespace hammermesh;
		using editor::HeightTile;

		// The numbers of an array's elements. fn takes each by reference
		template <class Fn, class T>
			requires std::is_arithmetic_v<std::remove_const_t<T>>
		void Numbers(T& value, Fn&& fn) { fn(value); }
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, Double3> { fn(v.x), fn(v.y), fn(v.z); }
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, Float2> { fn(v.u), fn(v.v); }
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, Byte4> { for (auto& x : v.v) fn(x); }
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, EdgeVerts> { fn(v.a), fn(v.b); }
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, FaceMapping>
		{
			fn(v.mapping);
			for (auto& x : v.uAxis) fn(x);
			for (auto& x : v.vAxis) fn(x);
			for (auto& x : v.scale) fn(x);
			fn(v.rotation);
		}
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, Spline>
		{
			fn(v.pointFirst), fn(v.pointCount), fn(v.type), fn(v.flags), fn(v.material), fn(v.resolution);
		}
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, CurvePoint>
		{
			for (auto& x : v.position) fn(x);
			for (auto& handle : v.handles)
				for (auto& x : handle) fn(x);
			fn(v.radius), fn(v.tilt), fn(v.flags), fn(v.handleTypes[0]), fn(v.handleTypes[1]);
		}
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, BuildingFace>
		{
			fn(v.height), fn(v.style), fn(v.roof), fn(v.seed);
		}
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, FoliagePoint>
		{
			for (auto& x : v.position) fn(x);
			fn(v.height), fn(v.kind), fn(v.turn);
		}
		template <class Fn>
		void Numbers(auto& v, Fn&& fn) requires std::same_as<std::remove_cvref_t<decltype(v)>, MeshInstance>
		{
			for (auto& x : v.origin) fn(x);
			for (auto& x : v.angles) fn(x);
			fn(v.scale);
		}

		// what most of an element's bytes are numbers of
		template <class T>
		constexpr std::size_t PlaneOf()
		{
			if constexpr (std::is_arithmetic_v<T>)
				return sizeof(T);
			else if constexpr (std::same_as<T, Double3>)
				return 8;
			else if constexpr (std::same_as<T, Byte4>)
				return 1;
			else
				return 4;
		}

		// what one counts as to be read by people: most points are only their place
		template <class T>
		constexpr std::size_t SizeOf()
		{
			return std::same_as<T, CurvePoint> ? 24 : sizeof(T);
		}

		constexpr std::size_t PageSize = Array<float>::PageSize;
		// whole pages, so a change in one leaves the blocks of the rest as they are
		template <class T>
		constexpr std::size_t PerBlock = PageSize * std::max<std::size_t>(1, (std::size_t(1) << 20) / (PageSize * sizeof(T)));

		template <class List>
		using ElementOf = std::remove_cvref_t<decltype(std::declval<const List&>()[0])>;

		class Writer
		{
		public:
			Writer(TextWriter& text, const Blocks& blocks, std::vector<std::string>& names) : text_(text), blocks_(blocks), names_(names) {}

			// An array's line. A small one's elements follow it, a line each. After "packed" they're all in one word, and
			// after "blocks" it's their names that follow
			template <class List>
			void Put(std::string_view name, const List& list)
			{
				using T = ElementOf<List>;
				static_assert(std::is_trivially_copyable_v<T>);
				const std::size_t count = list.size();
				if (!count)
					return;
				text_.Line(name);
				text_.Number(count);
				if (count * sizeof(T) > TextArrayBytes)
				{
					PutBlocks(list);
					return;
				}
				if (count * SizeOf<T>() > LineArrayBytes)
				{
					text_.Word("packed").Word(Pack(list));
					return;
				}
				text_.In();
				if constexpr (std::is_arithmetic_v<T>)
				{
					for (std::size_t i = 0; i < count; ++i)
					{
						if (i % 16)
							text_.Number(list[i]);
						else
							text_.LineOf(list[i]);
					}
				}
				else
				{
					for (std::size_t i = 0; i < count; ++i)
					{
						if constexpr (std::same_as<T, CurvePoint>)
							PutPoint(list[i]);
						else
						{
							bool first = true;
							Numbers(list[i], [&](const auto& number) {
								if (first)
									text_.LineOf(number);
								else
									text_.Number(number);
								first = false;
							});
						}
					}
				}
				text_.Out();
			}

			template <class Text>
				requires std::convertible_to<const Text&, std::string_view>
			void Put(std::string_view name, const std::vector<Text>& list)
			{
				if (list.empty())
					return;
				text_.Line(name);
				text_.In();
				for (const auto& item : list)
					text_.LineOf(std::string_view(item));
				text_.Out();
			}

			template <class List>
			void PutBlocks(const List& list)
			{
				using T = ElementOf<List>;
				constexpr auto Per = PerBlock<T>;
				std::vector<std::string> names((list.size() + Per - 1) / Per);
				Parallel(names.size(), [&](std::size_t b) {
					const auto first = b * Per, count = std::min(Per, list.size() - first);
					if constexpr (requires { list.data(); })
						names[b] = blocks_.Store(std::as_bytes(std::span(list.data() + first, count)), PlaneOf<T>());
					else
					{
						thread_local std::vector<T> flat;
						flat.clear();
						for (std::size_t page = first / PageSize; flat.size() < count; ++page)
						{
							std::size_t inPage = 0;
							const T* values = list.Page(page, inPage);
							flat.insert(flat.end(), values, values + inPage);
						}
						names[b] = blocks_.Store(std::as_bytes(std::span<const T>(flat)), PlaneOf<T>());
					}
				});
				text_.Word("blocks");
				text_.In();
				for (auto& name : names)
				{
					text_.Line(name);
					names_.push_back(std::move(name));
				}
				text_.Out();
			}

			TextWriter& Text() { return text_; }
			const Blocks& Store() const { return blocks_; }
			std::vector<std::string>& Names() { return names_; }

		private:
			template <class List>
			static std::string Pack(const List& list)
			{
				using T = ElementOf<List>;
				if constexpr (requires { list.data(); })
					return PackText(std::as_bytes(std::span(list)), PlaneOf<T>());
				else
				{
					auto flat = list.ToVector();
					return PackText(std::as_bytes(std::span<const T>(flat)), PlaneOf<T>());
				}
			}

			// its place alone when the rest is as most have it, and its handles only when they aren't on it
			void PutPoint(const CurvePoint& point)
			{
				for (int i = 0; i < 3; ++i)
				{
					if (i)
						text_.Number(point.position[i]);
					else
						text_.LineOf(point.position[i]);
				}
				const auto plain = PlainPoint({point.position[0], point.position[1], point.position[2]});
				const bool handles = std::memcmp(point.handles, plain.handles, sizeof(point.handles)) != 0;
				auto rest = point;
				std::memcpy(rest.handles, plain.handles, sizeof(rest.handles));
				if (!handles && !std::memcmp(&rest, &plain, sizeof(rest)))
					return;
				text_.Number(point.radius).Number(point.tilt).Number(point.flags).Number(point.handleTypes[0]).Number(point.handleTypes[1]);
				if (!handles)
					return;
				for (const auto& handle : point.handles)
				{
					for (double x : handle)
						text_.Number(x);
				}
			}

			TextWriter& text_;
			const Blocks& blocks_;
			std::vector<std::string>& names_;
		};

		class Reader
		{
		public:
			Reader(TextReader& text, const Blocks& blocks, std::vector<std::string>& names) : text_(text), blocks_(blocks), names_(names) {}

			// the array whose line text is at, its name read already
			template <class T>
			std::vector<T> Get()
			{
				static_assert(std::is_trivially_copyable_v<T>);
				const auto depth = text_.Depth();
				const auto count = text_.Number<std::size_t>();
				if (text_.More())
				{
					auto how = text_.Word();
					if (how == "blocks")
						return GetBlocks<T>(count, depth);
					if (how != "packed" || count > TextArrayBytes / sizeof(T))
						text_.Fail("too much on the line");
					std::vector<T> list(count);
					if (!UnpackText(text_.Word(), std::as_writable_bytes(std::span(list))))
						text_.Fail("what's packed here is broken");
					text_.Next();
					return list;
				}
				// a broken count doesn't get to take the memory
				if (count * sizeof(T) > (std::size_t(1) << 30))
					text_.Fail("too many");
				text_.Next();
				std::vector<T> list(count);
				if constexpr (std::is_arithmetic_v<T>)
				{
					for (std::size_t i = 0; i < count; ++i)
					{
						if (!text_.At(depth + 1))
							text_.Fail("some are missing");
						list[i] = text_.Number<T>();
						if (!text_.More())
							text_.Next();
					}
				}
				else
				{
					for (auto& element : list)
					{
						if (!text_.At(depth + 1))
							text_.Fail("some are missing");
						if constexpr (std::same_as<T, CurvePoint>)
							element = GetPoint();
						else
							Numbers(element, [&]<class N>(N& number) { number = text_.Number<N>(); });
						text_.Next();
					}
				}
				return list;
			}

			template <class T>
			std::vector<T> GetBlocks(std::size_t count, std::size_t depth)
			{
				constexpr auto Per = PerBlock<T>;
				if (count > (std::size_t(1) << 40) / sizeof(T))
					text_.Fail("too many");
				text_.Next();
				std::vector<std::string> names;
				while (text_.At(depth + 1))
				{
					names.emplace_back(text_.Word());
					text_.Next();
				}
				if (names.size() != (count + Per - 1) / Per)
					text_.Fail("some blocks are missing");
				// so many are really there before memory for them is taken
				for (const auto& name : names)
				{
					if (!Blocks::IsName(name))
						text_.Fail("not a block's name");
				}
				if (!names.empty() && blocks_.SizeOf(names.back()) != (count - (names.size() - 1) * Per) * sizeof(T))
					text_.Fail("a block of another size");
				std::vector<T> list(count);
				Parallel(names.size(), [&](std::size_t b) {
					blocks_.Load(names[b], std::as_writable_bytes(std::span(list).subspan(b * Per, std::min(Per, count - b * Per))));
				});
				names_.insert(names_.end(), names.begin(), names.end());
				return list;
			}

			std::vector<std::string> GetNames()
			{
				const auto depth = text_.Depth();
				text_.Next();
				std::vector<std::string> list;
				while (text_.At(depth + 1))
				{
					list.emplace_back(text_.Word());
					text_.Next();
				}
				return list;
			}

			template <class T>
			void Get(Array<T>& array) { array.assign(Get<T>()); }
			template <class T>
			void Get(std::vector<T>& list) { list = Get<T>(); }
			void Get(std::vector<std::string>& list) { list = GetNames(); }

			TextReader& Text() { return text_; }
			const Blocks& Store() const { return blocks_; }
			std::vector<std::string>& Names() { return names_; }

		private:
			CurvePoint GetPoint()
			{
				double position[3];
				for (double& x : position)
					x = text_.Number<double>();
				auto point = PlainPoint({position[0], position[1], position[2]});
				if (!text_.More())
					return point;
				point.radius = text_.Number<float>();
				point.tilt = text_.Number<float>();
				point.flags = text_.Number<std::uint8_t>();
				for (auto& type : point.handleTypes)
					type = text_.Number<std::uint8_t>();
				if (!text_.More())
					return point;
				for (auto& handle : point.handles)
				{
					for (double& x : handle)
						x = text_.Number<double>();
				}
				return point;
			}

			TextReader& text_;
			const Blocks& blocks_;
			std::vector<std::string>& names_;
		};

		void PutMapping(TextWriter& text, const FaceMapping& mapping)
		{
			text.Line("mapping");
			Numbers(mapping, [&](const auto& number) { text.Number(number); });
		}

		bool Same(const FaceMapping& a, const FaceMapping& b) { return a == b; }

		// without what an editor keeps in one, which another thread may be putting there
		MeshData Arrays(const MeshData& mesh)
		{
			MeshData copy;
			copy.materials = mesh.materials;
			copy.positions = mesh.positions;
			copy.edges = mesh.edges;
			copy.faceFirst = mesh.faceFirst;
			copy.faceSize = mesh.faceSize;
			copy.cornerVerts = mesh.cornerVerts;
			copy.cornerEdges = mesh.cornerEdges;
			copy.colours = mesh.colours;
			copy.blends = mesh.blends;
			copy.hiddenVertices = mesh.hiddenVertices;
			copy.faceMaterials = mesh.faceMaterials;
			copy.faceMappings = mesh.faceMappings;
			copy.lightmapScales = mesh.lightmapScales;
			copy.smoothingGroups = mesh.smoothingGroups;
			copy.hiddenFaces = mesh.hiddenFaces;
			copy.uvs = mesh.uvs;
			copy.groups = mesh.groups;
			copy.defaultMapping = mesh.defaultMapping;
			return copy;
		}

		/// Two vertices for each edge no face has, in order
		std::vector<std::uint32_t> LooseEdges(const MeshData& mesh)
		{
			std::vector<std::uint32_t> loose;
			// buildings have none of their edges
			if (mesh.edges.empty() || mesh.cornerEdges.size() != mesh.cornerVerts.size())
				return loose;
			std::vector<bool> used(mesh.EdgeCount());
			for (std::uint32_t f = 0; f < mesh.FaceCount(); ++f)
			{
				for (auto c = mesh.FaceStart(f); c < mesh.FaceStart(f) + mesh.FaceSize(f); ++c)
					used[mesh.cornerEdges[c]] = true;
			}
			std::vector<std::pair<std::uint32_t, std::uint32_t>> found;
			for (std::uint32_t e = 0; e < mesh.EdgeCount(); ++e)
			{
				if (!used[e])
					found.emplace_back(mesh.edges[e].a, mesh.edges[e].b);
			}
			std::ranges::sort(found);
			for (const auto& [a, b] : found)
				loose.insert(loose.end(), {a, b});
			return loose;
		}

		/// After those the faces have, which are in order
		void AddLooseEdges(const TextReader& text, MeshData& data, std::vector<hammermesh::EdgeVerts> loose)
		{
			const auto pair = [](const hammermesh::EdgeVerts& edge) { return std::pair(edge.a, edge.b); };
			for (auto& edge : loose)
			{
				if (edge.a == edge.b || std::max(edge.a, edge.b) >= data.VertexCount())
					text.Fail("a mesh over this has an edge between vertices it doesn't have");
				edge = {std::min(edge.a, edge.b), std::max(edge.a, edge.b)};
			}
			std::ranges::sort(loose, {}, pair);
			const auto again = std::ranges::unique(loose, {}, pair);
			loose.erase(again.begin(), again.end());
			const auto made = data.EdgeCount();
			for (const auto& edge : loose)
			{
				std::uint32_t low = 0, high = made;
				while (low < high)
				{
					const auto middle = low + (high - low) / 2;
					if (pair(data.edges[middle]) < pair(edge))
						low = middle + 1;
					else
						high = middle;
				}
				if (low == made || pair(data.edges[low]) != pair(edge))
					data.edges.push_back(edge);
			}
		}

		void PutMesh(Writer& out, const MeshData& original)
		{
			const MeshData* mesh = &original;
			MeshData ordered;
			if (!CornersInOrder(original))
			{
				ordered = Arrays(original);
				CompactCorners(ordered);
				RebuildEdges(ordered);
				mesh = &ordered;
			}
			const auto& data = *mesh;
			auto& text = out.Text();
			out.Put("materials", data.materials);
			if (!Same(data.defaultMapping, MeshData{}.defaultMapping))
				PutMapping(text, data.defaultMapping);
			out.Put("vertices", data.positions);
			// small: a line of vertices a face. The edges are made again from the corners
			if (data.CornerCount() * sizeof(std::uint32_t) <= LineArrayBytes && data.FaceCount() * sizeof(std::uint32_t) <= LineArrayBytes)
			{
				if (data.FaceCount())
				{
					text.Line("faces");
					text.Number(data.FaceCount());
					text.In();
					std::uint32_t corner = 0;
					for (std::uint32_t f = 0; f < data.FaceCount(); ++f)
					{
						for (std::uint32_t k = 0; k < data.faceSize[f]; ++k, ++corner)
						{
							if (k)
								text.Number(data.cornerVerts[corner]);
							else
								text.LineOf(data.cornerVerts[corner]);
						}
						// one without corners still has its line
						if (!data.faceSize[f])
							text.LineOf(std::string_view());
					}
					text.Out();
				}
			}
			else
			{
				out.Put("facesizes", data.faceSize);
				out.Put("corners", data.cornerVerts);
			}
			hammermesh::Array<std::uint32_t> loose;
			loose.assign(LooseEdges(original));
			out.Put("edges", loose);
			out.Put("colors", data.colours);
			out.Put("blends", data.blends);
			out.Put("hiddenvertices", data.hiddenVertices);
			out.Put("facematerials", data.faceMaterials);
			out.Put("mappings", data.faceMappings);
			out.Put("lightmapscales", data.lightmapScales);
			out.Put("smoothing", data.smoothingGroups);
			out.Put("hiddenfaces", data.hiddenFaces);
			out.Put("uvs", data.uvs);
			for (const auto& group : data.groups)
			{
				text.Line("group");
				text.Word(group.name);
				text.In();
				out.Put("weights", group.weights);
				text.Out();
			}
		}

		// one of a mesh's lines. False for another's
		bool GetMeshLine(Reader& in, std::string_view word, MeshData& data)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			if (word == "materials")
				in.Get(data.materials);
			else if (word == "mapping")
			{
				Numbers(data.defaultMapping, [&]<class N>(N& number) { number = text.Number<N>(); });
				text.Next();
			}
			else if (word == "vertices")
				in.Get(data.positions);
			else if (word == "faces")
			{
				const auto count = text.Number<std::uint32_t>();
				text.Next();
				std::vector<std::uint32_t> first, size, corners;
				while (text.At(depth + 1))
				{
					first.push_back(static_cast<std::uint32_t>(corners.size()));
					while (text.More())
					{
						// "" for a face without corners
						if (corners.size() == first.back() && !text.Starts('"'))
							corners.push_back(text.Number<std::uint32_t>());
						else if (corners.size() == first.back())
							(void)text.Word();
						else
							corners.push_back(text.Number<std::uint32_t>());
					}
					size.push_back(static_cast<std::uint32_t>(corners.size()) - first.back());
					text.Next();
				}
				if (size.size() != count)
					text.Fail("some faces are missing");
				data.faceFirst.assign(first);
				data.faceSize.assign(size);
				data.cornerVerts.assign(corners);
			}
			else if (word == "facesizes")
			{
				auto sizes = in.Get<std::uint32_t>();
				std::vector<std::uint32_t> first(sizes.size());
				std::uint32_t at = 0;
				for (std::size_t f = 0; f < sizes.size(); ++f)
				{
					first[f] = at;
					at += sizes[f];
				}
				data.faceSize.assign(sizes);
				data.faceFirst.assign(first);
			}
			else if (word == "corners")
				in.Get(data.cornerVerts);
			else if (word == "edges")
			{
				// only the loose ones, until FinishMesh makes the others
				const auto ends = in.Get<std::uint32_t>();
				if (ends.size() % 2)
					text.Fail("half an edge is missing");
				std::vector<hammermesh::EdgeVerts> loose(ends.size() / 2);
				for (std::size_t e = 0; e < loose.size(); ++e)
					loose[e] = {ends[e * 2], ends[e * 2 + 1]};
				data.edges.assign(loose);
			}
			else if (word == "colors")
				in.Get(data.colours);
			else if (word == "blends")
				in.Get(data.blends);
			else if (word == "hiddenvertices")
				in.Get(data.hiddenVertices);
			else if (word == "facematerials")
				in.Get(data.faceMaterials);
			else if (word == "mappings")
				in.Get(data.faceMappings);
			else if (word == "lightmapscales")
				in.Get(data.lightmapScales);
			else if (word == "smoothing")
				in.Get(data.smoothingGroups);
			else if (word == "hiddenfaces")
				in.Get(data.hiddenFaces);
			else if (word == "uvs")
				in.Get(data.uvs);
			else if (word == "group")
			{
				auto& group = data.groups.emplace_back();
				group.name = text.Word();
				text.Next();
				while (text.At(depth + 1))
				{
					if (text.Word() != "weights")
						text.Fail("not something a group has");
					in.Get(group.weights);
				}
			}
			else
				return false;
			return true;
		}

		// everything points at something that's there, and what's by vertex, face or corner has one each
		void FinishMesh(const TextReader& text, MeshData& data, bool edges)
		{
			const std::size_t vertices = data.VertexCount(), faces = data.FaceCount(), corners = data.CornerCount();
			std::size_t sum = 0;
			for (std::uint32_t f = 0; f < faces; ++f)
				sum += data.faceSize[f];
			auto fits = [](const auto& array, std::size_t count) { return array.empty() || array.size() == count; };
			bool good = data.faceSize.size() == faces && sum == corners && fits(data.colours, vertices) && fits(data.blends, vertices) &&
				fits(data.hiddenVertices, vertices) && fits(data.faceMaterials, faces) && fits(data.faceMappings, faces) && fits(data.lightmapScales, faces) &&
				fits(data.smoothingGroups, faces) && fits(data.hiddenFaces, faces) && fits(data.uvs, corners);
			for (const auto& group : data.groups)
				good = good && fits(group.weights, vertices);
			for (std::size_t c = 0; good && c < corners; ++c)
				good = data.cornerVerts[c] < vertices;
			if (!good)
				text.Fail("a mesh over this doesn't fit together");
			auto loose = data.edges.ToVector();
			data.edges.clear();
			if (!edges)
				return;
			RebuildEdges(data);
			AddLooseEdges(text, data, std::move(loose));
		}

		constexpr std::size_t TilesPerBlock = 16;

		// A line a tile, and its numbers in a block with those of the ones near it
		void PutTiles(Writer& out, std::string_view name, const std::vector<HeightTilePtr>& tiles)
		{
			if (tiles.empty())
				return;
			auto& text = out.Text();
			std::vector<std::string> names((tiles.size() + TilesPerBlock - 1) / TilesPerBlock);
			Parallel(names.size(), [&](std::size_t b) {
				thread_local std::vector<std::uint16_t> numbers;
				numbers.clear();
				for (std::size_t i = b * TilesPerBlock; i < std::min(tiles.size(), (b + 1) * TilesPerBlock); ++i)
					numbers.insert(numbers.end(), tiles[i]->numbers.begin(), tiles[i]->numbers.end());
				names[b] = out.Store().Store(std::as_bytes(std::span(numbers)), sizeof(std::uint16_t));
			});
			text.Line(name);
			text.Number(tiles.size());
			text.In();
			for (const auto& tile : tiles)
			{
				text.LineOf(tile->x);
				text.Number(tile->y).Number(tile->channel).Number(tile->base).Number(tile->step);
			}
			for (const auto& block : names)
				text.Line(block);
			text.Out();
			out.Names().insert(out.Names().end(), names.begin(), names.end());
		}

		std::vector<HeightTilePtr> GetTiles(Reader& in, const HeightGrid& grid)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			const auto count = text.Number<std::size_t>();
			text.Next();
			std::vector<std::shared_ptr<HeightTile>> tiles;
			std::vector<std::string> names;
			std::vector<std::size_t> sizes;
			while (text.At(depth + 1))
			{
				if (tiles.size() < count)
				{
					auto& tile = *tiles.emplace_back(std::make_shared<HeightTile>());
					tile.x = text.Number<std::uint32_t>();
					tile.y = text.Number<std::uint32_t>();
					tile.channel = text.Number<std::uint16_t>();
					tile.base = text.Number<float>();
					tile.step = text.Number<float>();
					std::uint32_t width = 0, height = 0;
					TileSize(grid, tile.x, tile.y, width, height);
					if (!width || !height || std::size_t(width) * height > (std::size_t(1) << 26))
						text.Fail("a tile that isn't on the heightmap");
					sizes.push_back(std::size_t(width) * height);
				}
				else
					names.emplace_back(text.Word());
				text.Next();
			}
			if (tiles.size() != count || names.size() != (count + TilesPerBlock - 1) / TilesPerBlock)
				text.Fail("some of a heightmap is missing");
			Parallel(names.size(), [&](std::size_t b) {
				const auto first = b * TilesPerBlock, end = std::min(count, first + TilesPerBlock);
				std::size_t all = 0;
				for (std::size_t i = first; i < end; ++i)
					all += sizes[i];
				if (!Blocks::IsName(names[b]) || in.Store().SizeOf(names[b]) != all * sizeof(std::uint16_t))
					throw std::runtime_error("a heightmap's block isn't as big as it should be");
				thread_local std::vector<std::uint16_t> numbers;
				numbers.resize(all);
				in.Store().Load(names[b], std::as_writable_bytes(std::span(numbers)));
				auto at = numbers.begin();
				for (std::size_t i = first; i < end; ++i)
				{
					const auto next = at + static_cast<std::ptrdiff_t>(sizes[i]);
					tiles[i]->numbers.assign(at, next);
					at = next;
				}
			});
			in.Names().insert(in.Names().end(), names.begin(), names.end());
			return {tiles.begin(), tiles.end()};
		}

		void PutSettings(TextWriter& text, const Settings& settings)
		{
			for (const auto& [key, value] : settings)
			{
				text.LineOf(key.Str());
				text.Word(value);
			}
		}

		// the lines in the one text is at, which it goes past
		Settings GetSettings(TextReader& text)
		{
			const auto depth = text.Depth();
			text.Next();
			Settings settings;
			while (text.At(depth + 1))
			{
				auto& [key, value] = settings.emplace_back();
				key = text.Word();
				value = text.Word();
				text.Next();
			}
			return settings;
		}

		void PutShape(Writer& out, const MeshPtr& mesh)
		{
			out.Text().Line("mesh");
			out.Text().In();
			PutMesh(out, *mesh);
			out.Text().Out();
		}

		void PutShape(Writer& out, const CurvePtr& curve)
		{
			out.Text().Line("curve");
			out.Text().In();
			out.Put("materials", curve->materials);
			out.Put("splines", curve->splines);
			out.Put("points", curve->points.ToVector());
			out.Text().Out();
		}

		void PutShape(Writer& out, const HeightmapPtr& heightmap)
		{
			auto& text = out.Text();
			text.Line("heightmap");
			text.In();
			text.Line("grid");
			text.Number(heightmap->grid.pointsX).Number(heightmap->grid.pointsY).Number(heightmap->grid.tilePoints);
			for (const auto& layer : heightmap->layers)
			{
				text.Line("layer");
				text.In();
				text.Line("settings");
				text.In();
				PutSettings(text, layer.settings);
				text.Out();
				PutTiles(out, "tiles", layer.tiles);
				text.Out();
			}
			PutTiles(out, "result", heightmap->result);
			text.Out();
		}

		void PutShape(Writer& out, const BuildingsPtr& buildings)
		{
			out.Text().Line("buildings");
			out.Text().In();
			out.Put("styles", buildings->values.styles);
			out.Put("values", buildings->values.faces);
			PutMesh(out, buildings->outlines);
			out.Text().Out();
		}

		void PutShape(Writer& out, const PlantsPtr& plants)
		{
			auto& text = out.Text();
			text.Line("plants");
			text.In();
			text.Line("corner");
			for (double x : plants->origin)
				text.Number(x);
			out.Put("kinds", plants->kinds);
			out.Put("points", plants->points);
			text.Out();
		}

		void PutShape(Writer& out, const CopiesPtr& copies)
		{
			auto& text = out.Text();
			text.Line("copies");
			text.Word(copies->model);
			text.In();
			text.Line("skin");
			text.Number(copies->skin);
			text.Line("solid");
			text.Number(copies->solid);
			text.Line("shadows");
			text.Number(copies->shadows);
			text.Line("fade");
			text.Number(copies->fadeMin).Number(copies->fadeMax);
			out.Put("places", copies->instances);
			text.Out();
		}

		MeshPtr GetMesh(Reader& in)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			text.Next();
			auto mesh = std::make_shared<MeshData>();
			while (text.At(depth + 1))
			{
				if (!GetMeshLine(in, text.Word(), *mesh))
					text.Fail("not something a mesh has");
			}
			FinishMesh(text, *mesh, true);
			return mesh;
		}

		CurvePtr GetCurve(Reader& in)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			text.Next();
			auto curve = std::make_shared<Curve>();
			while (text.At(depth + 1))
			{
				auto word = text.Word();
				if (word == "materials")
				{
					const auto names = in.GetNames();
					curve->materials.assign(names.begin(), names.end());
				}
				else if (word == "splines")
					in.Get(curve->splines);
				else if (word == "points")
					curve->points = CurvePoints(in.Get<CurvePoint>());
				else
					text.Fail("not something a curve has");
			}
			for (const auto& spline : curve->splines)
			{
				if (spline.pointFirst > curve->points.size() || spline.pointCount > curve->points.size() - spline.pointFirst)
					text.Fail("a curve over this doesn't fit together");
			}
			return curve;
		}

		HeightmapPtr GetHeightmap(Reader& in)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			text.Next();
			auto heightmap = std::make_shared<Heightmap>();
			while (text.At(depth + 1))
			{
				auto word = text.Word();
				if (word == "grid")
				{
					heightmap->grid.pointsX = text.Number<std::uint32_t>();
					heightmap->grid.pointsY = text.Number<std::uint32_t>();
					heightmap->grid.tilePoints = text.Number<std::uint32_t>();
					text.Next();
				}
				else if (word == "layer")
				{
					auto& layer = heightmap->layers.emplace_back();
					text.Next();
					while (text.At(depth + 2))
					{
						word = text.Word();
						if (word == "settings")
							layer.settings = GetSettings(text);
						else if (word == "tiles")
							layer.tiles = GetTiles(in, heightmap->grid);
						else
							text.Fail("not something a layer has");
					}
				}
				else if (word == "result")
					heightmap->result = GetTiles(in, heightmap->grid);
				else
					text.Fail("not something a heightmap has");
			}
			return heightmap;
		}

		BuildingsPtr GetBuildings(Reader& in)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			text.Next();
			auto buildings = std::make_shared<Buildings>();
			while (text.At(depth + 1))
			{
				auto word = text.Word();
				if (word == "styles")
					in.Get(buildings->values.styles);
				else if (word == "values")
					in.Get(buildings->values.faces);
				else if (!GetMeshLine(in, word, buildings->outlines))
					text.Fail("not something buildings have");
			}
			FinishMesh(text, buildings->outlines, false);
			if (buildings->values.faces.size() != buildings->outlines.FaceCount())
				text.Fail("buildings over this don't fit together");
			for (const auto& face : buildings->values.faces)
			{
				if (face.style >= buildings->values.styles.size())
					text.Fail("a building over this has no style");
			}
			return buildings;
		}

		PlantsPtr GetPlants(Reader& in)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			text.Next();
			auto plants = std::make_shared<MeshFoliage>();
			while (text.At(depth + 1))
			{
				auto word = text.Word();
				if (word == "corner")
				{
					for (double& x : plants->origin)
						x = text.Number<double>();
					text.Next();
				}
				else if (word == "kinds")
					in.Get(plants->kinds);
				else if (word == "points")
					in.Get(plants->points);
				else
					text.Fail("not something plants have");
			}
			for (const auto& point : plants->points)
			{
				if (point.kind >= plants->kinds.size())
					text.Fail("a plant over this has no kind");
			}
			return plants;
		}

		CopiesPtr GetCopies(Reader& in)
		{
			auto& text = in.Text();
			const auto depth = text.Depth();
			auto copies = std::make_shared<MeshInstancing>();
			copies->model = text.Word();
			text.Next();
			while (text.At(depth + 1))
			{
				auto word = text.Word();
				if (word == "places")
				{
					in.Get(copies->instances);
					continue;
				}
				if (word == "skin")
					copies->skin = text.Number<std::int32_t>();
				else if (word == "solid")
					copies->solid = text.Number<bool>();
				else if (word == "shadows")
					copies->shadows = text.Number<bool>();
				else if (word == "fade")
				{
					copies->fadeMin = text.Number<float>();
					copies->fadeMax = text.Number<float>();
				}
				else
					text.Fail("not something copies have");
				text.Next();
			}
			return copies;
		}

		void PutVector(TextWriter& text, std::string_view name, const math::Vector3d& v)
		{
			text.Line(name);
			text.Number(v.x).Number(v.y).Number(v.z);
		}

		math::Vector3d GetVector(TextReader& text)
		{
			auto x = text.Number<double>(), y = text.Number<double>(), z = text.Number<double>();
			text.Next();
			return {x, y, z};
		}

		std::shared_ptr<const Entity> GetEntity(TextReader& text)
		{
			const auto depth = text.Depth();
			auto entity = std::make_shared<Entity>();
			entity->classname = text.Word();
			text.Next();
			while (text.At(depth + 1))
			{
				std::string key(text.Word());
				// a key of that name is in quotes
				if (key == "output" && !text.Quoted())
				{
					auto& output = entity->outputs.emplace_back();
					output.name = text.Word();
					output.target = text.Word();
					output.input = text.Word();
					if (text.More())
						output.parameter = text.Word();
					if (text.More())
						output.delay = text.Number<double>();
					if (text.More())
						output.times = text.Number<int>();
				}
				else
				{
					auto& setting = entity->settings.emplace_back();
					setting.first = key;
					setting.second = text.Word();
				}
				text.Next();
			}
			return entity;
		}

		void PutEntity(TextWriter& text, const Entity& entity)
		{
			text.Line("entity");
			text.Word(entity.classname);
			text.In();
			for (const auto& [key, value] : entity.settings)
			{
				if (key == "output")
					text.LineOf(key.Str());
				else
					text.Line(key);
				text.Word(value);
			}
			for (const auto& output : entity.outputs)
			{
				text.Line("output");
				text.Word(output.name).Word(output.target).Word(output.input);
				const bool times = output.times != -1, delay = times || output.delay != 0.0;
				if (delay || !output.parameter.empty())
					text.Word(output.parameter);
				if (delay)
					text.Number(output.delay);
				if (times)
					text.Number(output.times);
			}
			text.Out();
		}
	}

	std::shared_ptr<const ShapeTexts::Kept> ShapeTexts::Find(const void* shape) const
	{
		std::scoped_lock lock(mutex_);
		auto place = texts_.find(shape);
		return place == texts_.end() ? nullptr : place->second;
	}

	void ShapeTexts::Keep(std::shared_ptr<const Kept> text)
	{
		std::scoped_lock lock(mutex_);
		auto* shape = text->shape.get();
		texts_.insert_or_assign(shape, std::move(text));
	}

	void ShapeTexts::Trim()
	{
		std::scoped_lock lock(mutex_);
		std::erase_if(texts_, [](const auto& text) { return text.second->shape.use_count() == 1; });
	}

	void WriteObject(TextWriter& text, const Object& object, const Blocks& blocks, std::vector<std::string>& names, ShapeTexts& texts)
	{
		text.Line("object");
		text.Word(object.id.Text());
		text.In();
		if (!object.name.empty())
		{
			text.Line("name");
			text.Word(object.name);
		}
		if (object.folder)
		{
			text.Line("folder");
			text.Word(object.folder.Text());
		}
		const Placement none;
		if (object.placement.origin != none.origin)
			PutVector(text, "origin", object.placement.origin);
		if (object.placement.angles != none.angles)
			PutVector(text, "angles", object.placement.angles);
		if (object.placement.scale != none.scale)
			PutVector(text, "scale", object.placement.scale);
		if (object.hidden)
			text.Line("hidden");
		if (object.locked)
			text.Line("locked");
		if (object.settings)
		{
			text.Line("settings");
			text.In();
			PutSettings(text, *object.settings);
			text.Out();
		}
		if (object.entity)
			PutEntity(text, *object.entity);
		std::visit([&]<class T>(const T& shape) {
			if constexpr (!std::is_same_v<T, std::monostate>)
			{
				if (!shape)
					return;
				// its blocks go when a save has no object with them, and undo can bring it back
				if (auto kept = texts.Find(shape.get()); kept && std::ranges::all_of(kept->names, [&](const auto& name) { return blocks.Has(name); }))
				{
					text.Append(kept->text);
					names.insert(names.end(), kept->names.begin(), kept->names.end());
					return;
				}
				ShapeTexts::Kept made{shape, {}, {}};
				TextWriter own;
				own.In();
				Writer out(own, blocks, made.names);
				PutShape(out, shape);
				made.text = own.Take();
				text.Append(made.text);
				names.insert(names.end(), made.names.begin(), made.names.end());
				if (!made.names.empty())
					texts.Keep(std::make_shared<const ShapeTexts::Kept>(std::move(made)));
			}
		}, object.shape);
		text.Out();
	}

	Object ReadObject(TextReader& text, const Blocks& blocks, std::vector<std::string>& names)
	{
		const auto depth = text.Depth();
		if (text.Word() != "object")
			text.Fail("not an object");
		Object object;
		auto id = Id::Parse(text.Word());
		if (!id)
			text.Fail("not an id");
		object.id = *id;
		text.Next();
		Reader in(text, blocks, names);
		while (text.At(depth + 1))
		{
			auto word = text.Word();
			if (word == "name")
			{
				object.name = text.Word();
				text.Next();
			}
			else if (word == "folder")
			{
				auto folder = Id::Parse(text.Word());
				if (!folder)
					text.Fail("not an id");
				object.folder = *folder;
				text.Next();
			}
			else if (word == "origin")
				object.placement.origin = GetVector(text);
			else if (word == "angles")
				object.placement.angles = GetVector(text);
			else if (word == "scale")
				object.placement.scale = GetVector(text);
			else if (word == "hidden")
			{
				object.hidden = true;
				text.Next();
			}
			else if (word == "locked")
			{
				object.locked = true;
				text.Next();
			}
			else if (word == "settings")
				object.settings = std::make_shared<const Settings>(GetSettings(text));
			else if (word == "entity")
				object.entity = GetEntity(text);
			else if (word == "mesh")
				object.shape = GetMesh(in);
			else if (word == "curve")
				object.shape = GetCurve(in);
			else if (word == "heightmap")
				object.shape = GetHeightmap(in);
			else if (word == "buildings")
				object.shape = GetBuildings(in);
			else if (word == "plants")
				object.shape = GetPlants(in);
			else if (word == "copies")
				object.shape = GetCopies(in);
			else
				text.Fail("not something an object has");
		}
		return object;
	}

	void WriteSection(TextWriter& text, const Section& section)
	{
		PutSettings(text, section.values);
		for (const auto& inner : section.sections)
		{
			text.Line("section");
			text.Word(inner.name);
			text.In();
			WriteSection(text, inner);
			text.Out();
		}
	}

	Section ReadSection(TextReader& text, std::size_t depth)
	{
		Section section;
		while (text.At(depth))
		{
			std::string key(text.Word());
			// keys are in quotes
			const bool inner = key == "section" && !text.Quoted();
			std::string value(text.Word());
			text.Next();
			if (inner)
			{
				section.sections.push_back(ReadSection(text, depth + 1));
				section.sections.back().name = value;
			}
			else
				section.values.emplace_back(key, value);
		}
		return section;
	}
}

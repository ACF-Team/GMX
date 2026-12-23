#include "editor/edit_mesh.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>
#include <unordered_map>
#include <unordered_set>

namespace gmx::editor
{
	using detail::Flat;
	using hammermesh::Array;
	using hammermesh::Byte4;
	using hammermesh::Float2;
	using hammermesh::MeshData;
	using math::Vector3d;

	namespace
	{
		constexpr std::uint32_t None = EditMesh::None;
		constexpr std::size_t Run = 8192;

		/// Items by what they belong to, each one's in order
		struct Groups
		{
			// where each one's start, and the end
			Flat<std::uint32_t> first;
			Flat<std::uint32_t> items;

			std::span<const std::uint32_t> Of(std::size_t i) const { return {&items[0] + first[i], &items[0] + first[i + 1]}; }
		};

		/// owner(item) under count, or None
		template <class Owner>
		Groups GroupBy(std::size_t count, std::size_t items, Threads threads, Owner&& owner)
		{
			Groups groups;
			groups.first.Resize(count + 1);
			auto& first = groups.first;
			std::memset(&first[0], 0, (count + 1) * sizeof(std::uint32_t));
			const bool shared = threads == Threads::All && items > Run;
			ForEach(items, Run, threads, [&](std::size_t i) {
				const auto o = owner(i);
				if (o == None)
					return;
				if (shared)
					std::atomic_ref(first[o]).fetch_add(1, std::memory_order_relaxed);
				else
					++first[o];
			});
			std::uint32_t total = 0;
			for (std::size_t o = 0; o <= count; ++o)
				first[o] = total += first[o];
			groups.items.Resize(std::max<std::size_t>(total, 1));
			ForEach(items, Run, threads, [&](std::size_t i) {
				const auto o = owner(i);
				if (o == None)
					return;
				const auto place = shared ? std::atomic_ref(first[o]).fetch_sub(1, std::memory_order_relaxed) - 1 : --first[o];
				groups.items[place] = static_cast<std::uint32_t>(i);
			});
			ForEach(count, Run, threads, [&](std::size_t o) {
				const auto begin = &groups.items[0] + first[o], end = &groups.items[0] + first[o + 1];
				if (end - begin > 1)
					std::sort(begin, end);
			});
			return groups;
		}

		// values may be changed
		bool Distinct(std::vector<std::uint32_t>& values)
		{
			if (values.size() <= 16)
			{
				for (std::size_t i = 1; i < values.size(); ++i)
				{
					for (std::size_t j = 0; j < i; ++j)
					{
						if (values[i] == values[j])
							return false;
					}
				}
				return true;
			}
			std::ranges::sort(values);
			return std::ranges::adjacent_find(values) == values.end();
		}
		bool Distinct(std::span<const std::uint32_t> values)
		{
			std::vector<std::uint32_t> copy(values.begin(), values.end());
			return Distinct(copy);
		}

		void Tidy(std::vector<std::uint32_t>& values)
		{
			std::ranges::sort(values);
			values.erase(std::ranges::unique(values).begin(), values.end());
		}

		bool Has(const std::vector<std::uint32_t>& sorted, std::uint32_t value) { return std::ranges::binary_search(sorted, value); }

		template <class T>
		void Push(Array<T>& array, std::uint32_t like, const T& fallback)
		{
			if (array.empty())
				return;
			const T value = like == None ? fallback : array[like];
			array.push_back(value);
		}
		template <class T>
		void Copy(Array<T>& array, std::uint32_t from, std::uint32_t to)
		{
			if (array.empty())
				return;
			const T value = array[from];
			array.Set(to, value);
		}
		template <class T>
		void Fit(Array<T>& array, std::size_t count, const T& fallback)
		{
			if (!array.empty() && array.size() != count)
				array.resize(count, fallback);
		}

		std::uint8_t ToByte(double value) { return static_cast<std::uint8_t>(std::clamp(value + 0.5, 0.0, 255.0)); }

		/// An array of these values, with the pages of the one before that are the same
		template <class T, class Fn>
		Array<T> Made(const Array<T>& before, std::size_t count, Threads threads, Fn&& value)
		{
			auto array = before;
			array.resize(count);
			ForEach(array.PageCount(), 1, threads, [&](std::size_t page) {
				std::size_t size;
				const auto* old = std::as_const(array).Page(page, size);
				const std::size_t start = page << Array<T>::PageBits;
				Flat<T> values;
				values.Resize(size);
				for (std::size_t i = 0; i < size; ++i)
					values[i] = value(start + i);
				if (std::memcmp(old, &values[0], size * sizeof(T)))
					std::memcpy(&array.Write(start), &values[0], size * sizeof(T));
			});
			return array;
		}

		struct Moves
		{
			// from, to
			std::vector<std::pair<std::uint32_t, std::uint32_t>> all;
			std::size_t count = 0;
		};

		/// The last ones into the places of those that are gone
		Moves FillHoles(const Flat<std::uint8_t>& flags, std::size_t count, EditMesh::IndexMap& map)
		{
			Moves moves;
			moves.count = count;
			if (count == flags.Size())
				return moves;
			map.toNew.resize(flags.Size());
			map.toOld.resize(count);
			std::uint32_t hole = 0;
			for (std::uint32_t i = 0; i < flags.Size(); ++i)
			{
				if (!flags[i])
					map.toNew[i] = None;
				else if (i < count)
				{
					map.toNew[i] = i;
					map.toOld[i] = i;
				}
				else
				{
					while (flags[hole])
						++hole;
					map.toNew[i] = hole;
					map.toOld[hole] = i;
					moves.all.push_back({i, hole++});
				}
			}
			return moves;
		}
		template <class T>
		Array<T> Moved(const Array<T>& array, const Moves& moves)
		{
			auto moved = array;
			if (array.empty())
				return moved;
			moved.resize(moves.count);
			for (const auto& [from, to] : moves.all)
				moved.Set(to, array[from]);
			return moved;
		}
	}

	// Links

	void EditMesh::LinkEdge(std::uint32_t e, int end)
	{
		auto& edge = edges_[e];
		const auto v = edge.vertices[end], first = vertices_[v];
		if (first == None)
		{
			edge.next[end] = edge.previous[end] = e;
			vertices_[v] = e;
			return;
		}
		auto& after = edges_[first];
		const int afterEnd = after.End(v);
		const auto last = after.previous[afterEnd];
		edge.next[end] = first;
		edge.previous[end] = last;
		edges_[last].next[edges_[last].End(v)] = e;
		after.previous[afterEnd] = e;
	}

	void EditMesh::UnlinkEdge(std::uint32_t e, int end)
	{
		const auto& edge = edges_[e];
		const auto v = edge.vertices[end], next = edge.next[end], previous = edge.previous[end];
		if (next == e)
		{
			vertices_[v] = None;
			return;
		}
		edges_[previous].next[edges_[previous].End(v)] = next;
		edges_[next].previous[edges_[next].End(v)] = previous;
		if (vertices_[v] == e)
			vertices_[v] = next;
	}

	void EditMesh::LinkLoop(std::uint32_t l, std::uint32_t e)
	{
		auto& loop = loops_[l];
		loop.edge = e;
		const auto first = edges_[e].loop;
		if (first == None)
		{
			loop.radialNext = loop.radialPrevious = l;
			edges_[e].loop = l;
			return;
		}
		const auto last = loops_[first].radialPrevious;
		loop.radialNext = first;
		loop.radialPrevious = last;
		loops_[last].radialNext = l;
		loops_[first].radialPrevious = l;
	}

	void EditMesh::UnlinkLoop(std::uint32_t l)
	{
		const auto& loop = loops_[l];
		auto& edge = edges_[loop.edge];
		if (loop.radialNext == l)
		{
			edge.loop = None;
			return;
		}
		loops_[loop.radialPrevious].radialNext = loop.radialNext;
		loops_[loop.radialNext].radialPrevious = loop.radialPrevious;
		if (edge.loop == l)
			edge.loop = loop.radialNext;
	}

	void EditMesh::MoveLoops(std::uint32_t from, std::uint32_t to)
	{
		while (edges_[from].loop != None)
		{
			const auto l = edges_[from].loop;
			UnlinkLoop(l);
			LinkLoop(l, to);
		}
	}

	void EditMesh::MoveEdge(std::uint32_t e, std::uint32_t from, std::uint32_t to)
	{
		same_ = false;
		const int end = edges_[e].End(from);
		UnlinkEdge(e, end);
		edges_[e].vertices[end] = to;
		LinkEdge(e, end);
	}

	std::uint32_t EditMesh::NewLoop(std::uint32_t v, std::uint32_t f, const Float2& uv)
	{
		same_ = false;
		const auto l = LoopEnd();
		loops_.Add({v, None, f, l, l, l, l});
		++loopCount_;
		if (!data_.uvs.empty())
			data_.uvs.push_back(uv);
		else
			SetUv(l, uv);
		return l;
	}

	std::uint32_t EditMesh::NewFace(std::uint32_t like)
	{
		same_ = false;
		const auto f = FaceEnd();
		faces_.Add({None, 0});
		faceFlags_.Add(static_cast<std::uint8_t>(Live | (like == None ? 0 : faceFlags_[like] & Selected)));
		++faceCount_;
		Push(data_.faceMaterials, like, 0u);
		Push(data_.faceMappings, like, data_.defaultMapping);
		Push(data_.lightmapScales, like, hammermesh::DefaultLightmapScale);
		Push(data_.smoothingGroups, like, 0u);
		Push(data_.hiddenFaces, like, std::uint8_t(0));
		return f;
	}

	void EditMesh::DropEdge(std::uint32_t e)
	{
		same_ = false;
		UnlinkEdge(e, 0);
		UnlinkEdge(e, 1);
		edgeFlags_[e] = 0;
		--edgeCount_;
	}

	void EditMesh::DropVertex(std::uint32_t v)
	{
		same_ = false;
		vertexFlags_[v] = 0;
		--vertexCount_;
	}

	void EditMesh::DropLoop(std::uint32_t l)
	{
		same_ = false;
		UnlinkLoop(l);
		loops_[l].face = None;
		--loopCount_;
	}

	void EditMesh::DropLoops(std::uint32_t f)
	{
		auto l = faces_[f].loop;
		for (std::uint32_t i = 0; i < faces_[f].size; ++i, l = loops_[l].next)
			DropLoop(l);
		faces_[f] = {None, 0};
	}

	void EditMesh::DropFace(std::uint32_t f)
	{
		same_ = false;
		faceFlags_[f] = 0;
		--faceCount_;
	}

	void EditMesh::DropLoose(std::uint32_t v)
	{
		if (HasVertex(v) && vertices_[v] == None)
			DropVertex(v);
	}

	void EditMesh::FillFace(std::uint32_t f, std::span<const std::uint32_t> vertices, std::span<const Float2> uvs)
	{
		const auto size = static_cast<std::uint32_t>(vertices.size()), first = LoopEnd();
		for (std::uint32_t i = 0; i < size; ++i)
		{
			const auto l = NewLoop(vertices[i], f, uvs[i]);
			loops_[l].next = i + 1 < size ? l + 1 : first;
			loops_[l].previous = i ? l - 1 : first + size - 1;
			LinkLoop(l, AddEdge(vertices[i], vertices[(i + 1) % size]));
		}
		faces_[f] = {first, size};
	}

	// From and to a MeshData

	EditMesh EditMesh::From(const MeshData& mesh, Threads threads)
	{
		EditMesh out;
		out.last_ = mesh;
		out.data_ = mesh;
		auto& data = out.data_;
		data.edges.clear();
		data.faceFirst.clear();
		data.faceSize.clear();
		data.cornerVerts.clear();
		data.cornerEdges.clear();
		data.lookups.reset();
		data.tree.reset();
		const std::uint32_t vertexCount = mesh.VertexCount(), faceCount = mesh.FaceCount(), cornerCount = mesh.CornerCount();
		Fit(data.colours, vertexCount, hammermesh::DefaultColour);
		Fit(data.blends, vertexCount, Byte4{});
		Fit(data.hiddenVertices, vertexCount, std::uint8_t(0));
		for (auto& group : data.groups)
			Fit(group.weights, vertexCount, 0.0f);
		Fit(data.faceMaterials, faceCount, 0u);
		Fit(data.faceMappings, faceCount, data.defaultMapping);
		Fit(data.lightmapScales, faceCount, hammermesh::DefaultLightmapScale);
		Fit(data.smoothingGroups, faceCount, 0u);
		Fit(data.hiddenFaces, faceCount, std::uint8_t(0));
		Fit(data.uvs, cornerCount, Float2{});

		auto room = [](std::size_t count) { return count + count / 8; };
		out.vertices_.Reserve(room(vertexCount));
		out.vertices_.Resize(vertexCount);
		out.vertexFlags_.Reserve(room(vertexCount));
		out.vertexFlags_.Resize(vertexCount);
		out.faces_.Reserve(room(faceCount));
		out.faces_.Resize(faceCount);
		out.faceFlags_.Reserve(room(faceCount));
		out.faceFlags_.Resize(faceCount);
		out.loops_.Reserve(room(cornerCount));
		out.loops_.Resize(cornerCount);
		auto& loops = out.loops_;
		if (vertexCount)
			std::memset(&out.vertexFlags_[0], Live, vertexCount);
		out.vertexCount_ = vertexCount;

		// faces that can be here
		std::atomic<bool> ordered = mesh.faceSize.size() >= faceCount;
		if (ordered)
		{
			ForEach(faceCount, Run, threads, [&](std::size_t f) {
				if (f && std::uint64_t(mesh.faceFirst[f - 1]) + mesh.faceSize[f - 1] > mesh.faceFirst[f])
					ordered.store(false, std::memory_order_relaxed);
			});
		}
		ForEach(faceCount, Run, threads, [&](std::size_t f) {
			const std::uint32_t first = mesh.faceFirst[f], size = f < mesh.faceSize.size() ? mesh.faceSize[f] : 0;
			bool good = size >= 3 && std::uint64_t(first) + size <= cornerCount;
			for (std::uint32_t c = first; good && c < first + size; ++c)
			{
				const auto v = mesh.cornerVerts[c];
				good = v < vertexCount;
				if (size <= 16)
				{
					for (std::uint32_t other = first; good && other < c; ++other)
						good = mesh.cornerVerts[other] != v;
				}
			}
			if (good && size > 16)
			{
				std::vector<std::uint32_t> vertices(size);
				for (std::uint32_t k = 0; k < size; ++k)
					vertices[k] = mesh.cornerVerts[first + k];
				good = Distinct(vertices);
			}
			out.faceFlags_[f] = good ? Live : 0;
			out.faces_[f] = good ? Face{first, size} : Face{None, 0};
		});
		if (!ordered)
		{
			// a corner only goes to one face
			std::vector<bool> used(cornerCount);
			for (std::uint32_t f = 0; f < faceCount; ++f)
			{
				const auto [first, size] = out.faces_[f];
				bool good = true;
				for (std::uint32_t k = 0; k < size && good; ++k)
					good = !used[first + k];
				if (!good)
				{
					out.faceFlags_[f] = 0;
					out.faces_[f] = {None, 0};
					continue;
				}
				for (std::uint32_t k = 0; k < size; ++k)
					used[first + k] = true;
			}
		}
		for (std::uint32_t f = 0; f < faceCount; ++f)
		{
			out.faceCount_ += out.faceFlags_[f];
			out.loopCount_ += out.faces_[f].size;
		}
		out.leftOut_ = faceCount - out.faceCount_;
		if (out.loopCount_ != cornerCount)
			ForEach(cornerCount, Run, threads, [&](std::size_t l) { loops[l].face = None; });
		std::atomic<bool> edgesFit = mesh.cornerEdges.size() == cornerCount;
		const auto givenEdges = mesh.EdgeCount();
		ForEach(faceCount, Run, threads, [&](std::size_t f) {
			const auto [first, size] = out.faces_[f];
			for (std::uint32_t k = 0; k < size; ++k)
			{
				const std::uint32_t l = first + k, next = k + 1 < size ? l + 1 : first;
				const auto v = mesh.cornerVerts[l];
				std::uint32_t e = None;
				if (edgesFit.load(std::memory_order_relaxed))
				{
					e = mesh.cornerEdges[l];
					const auto w = mesh.cornerVerts[next];
					const auto ends = e < givenEdges ? mesh.edges[e] : hammermesh::EdgeVerts{None, None};
					if (!(ends.a == v && ends.b == w) && !(ends.a == w && ends.b == v))
						edgesFit.store(false, std::memory_order_relaxed);
				}
				loops[l] = {v, e, static_cast<std::uint32_t>(f), next, k ? l - 1 : first + size - 1, l, l};
			}
		});

		auto& edges = out.edges_;
		auto setEdges = [&](std::size_t count, auto&& ends) {
			edges.Reserve(room(count));
			edges.Resize(count);
			ForEach(count, Run, threads, [&](std::size_t e) {
				const hammermesh::EdgeVerts pair = ends(e);
				const auto i = static_cast<std::uint32_t>(e);
				edges[e] = {{pair.a, pair.b}, {i, i}, {i, i}, None};
			});
		};
		// each vertex's edges in a ring, false when two are the same
		auto linkEdges = [&] {
			const auto around = GroupBy(vertexCount, edges.Size() * 2, threads, [&](std::size_t i) { return edges[i / 2].vertices[i & 1]; });
			std::atomic<bool> good = true;
			ForEach(vertexCount, Run, threads, [&](std::size_t v) {
				const auto ends = around.Of(v);
				out.vertices_[v] = ends.empty() ? None : ends[0] / 2;
				for (std::size_t i = 0; i < ends.size(); ++i)
				{
					const auto next = ends[i + 1 < ends.size() ? i + 1 : 0];
					edges[ends[i] / 2].next[ends[i] & 1] = next / 2;
					edges[next / 2].previous[next & 1] = ends[i] / 2;
				}
				auto other = [&](std::uint32_t end) { return edges[end / 2].vertices[!(end & 1)]; };
				bool same = false;
				if (ends.size() <= 16)
				{
					for (std::size_t i = 1; i < ends.size(); ++i)
					{
						for (std::size_t j = 0; j < i; ++j)
							same |= other(ends[i]) == other(ends[j]);
					}
				}
				else
				{
					std::vector<std::uint32_t> others;
					for (auto end : ends)
						others.push_back(other(end));
					same = !Distinct(others);
				}
				if (same)
					good.store(false, std::memory_order_relaxed);
			});
			return good.load();
		};
		if (edgesFit)
		{
			ForEach(givenEdges, Run, threads, [&](std::size_t e) {
				const auto& pair = mesh.edges[e];
				if (pair.a == pair.b || pair.a >= vertexCount || pair.b >= vertexCount)
					edgesFit.store(false, std::memory_order_relaxed);
			});
		}
		if (edgesFit)
		{
			setEdges(givenEdges, [&](std::size_t e) { return mesh.edges[e]; });
			if (!linkEdges())
				edgesFit = false;
		}
		out.same_ = edgesFit;
		if (!edgesFit)
		{
			// those given that are right, then the corners' that aren't there yet
			auto pairOf = [&](std::uint32_t i) {
				if (i < givenEdges)
					return mesh.edges[i];
				const auto& loop = loops[i - givenEdges];
				return loop.face == None ? hammermesh::EdgeVerts{None, None} : hammermesh::EdgeVerts{loop.vertex, loops[loop.next].vertex};
			};
			const auto byLower = GroupBy(vertexCount, std::size_t(givenEdges) + cornerCount, threads, [&](std::size_t i) {
				const auto [a, b] = pairOf(static_cast<std::uint32_t>(i));
				return a == b || a >= vertexCount || b >= vertexCount ? None : std::min(a, b);
			});
			// the first with the same vertices
			Flat<std::uint32_t> firsts;
			firsts.Resize(std::size_t(givenEdges) + cornerCount);
			for (std::size_t i = 0; i < firsts.Size(); ++i)
				firsts[i] = None;
			ForEach(vertexCount, Run, threads, [&](std::size_t v) {
				std::vector<std::pair<std::uint32_t, std::uint32_t>> others;
				for (auto i : byLower.Of(v))
				{
					const auto [a, b] = pairOf(i);
					others.push_back({std::max(a, b), i});
				}
				std::ranges::sort(others);
				for (std::size_t i = 0, start = 0; i < others.size(); ++i)
				{
					if (others[i].first != others[start].first)
						start = i;
					firsts[others[i].second] = others[start].second;
				}
			});
			std::vector<hammermesh::EdgeVerts> pairs;
			Flat<std::uint32_t> numbers;
			numbers.Resize(firsts.Size());
			for (std::uint32_t i = 0; i < firsts.Size(); ++i)
			{
				if (firsts[i] != i)
					continue;
				numbers[i] = static_cast<std::uint32_t>(pairs.size());
				pairs.push_back(pairOf(i));
			}
			for (std::uint32_t l = 0; l < cornerCount; ++l)
			{
				if (loops[l].face != None)
					loops[l].edge = numbers[firsts[givenEdges + l]];
			}
			setEdges(pairs.size(), [&](std::size_t e) { return pairs[e]; });
			linkEdges();
		}
		out.edgeCount_ = out.EdgeEnd();
		out.edgeFlags_.Reserve(room(edges.Size()));
		out.edgeFlags_.Resize(edges.Size());
		if (edges.Size())
			std::memset(&out.edgeFlags_[0], Live, edges.Size());

		const auto along = GroupBy(edges.Size(), cornerCount, threads, [&](std::size_t l) { return loops[l].face == None ? None : loops[l].edge; });
		ForEach(edges.Size(), Run, threads, [&](std::size_t e) {
			const auto its = along.Of(e);
			if (its.empty())
				return;
			edges[e].loop = its[0];
			for (std::size_t i = 0; i < its.size(); ++i)
			{
				const auto next = its[i + 1 < its.size() ? i + 1 : 0];
				loops[its[i]].radialNext = next;
				loops[next].radialPrevious = its[i];
			}
		});
		return out;
	}

	MeshData EditMesh::To(Maps* maps, Corners corners, Threads threads)
	{
		Maps own;
		auto& map = maps ? *maps : own;
		map = {};
		MeshData out = data_;
		if (same_)
		{
			out.edges = last_.edges;
			out.faceFirst = last_.faceFirst;
			out.faceSize = last_.faceSize;
			out.cornerVerts = last_.cornerVerts;
			out.cornerEdges = last_.cornerEdges;
			out.lookups = last_.lookups;
			out.tree = last_.tree;
			last_ = out;
			return out;
		}

		const auto vertexMoves = FillHoles(vertexFlags_, vertexCount_, map.vertices);
		const auto edgeMoves = FillHoles(edgeFlags_, edgeCount_, map.edges);
		const auto faceMoves = FillHoles(faceFlags_, faceCount_, map.faces);
		out.positions = Moved(data_.positions, vertexMoves);
		out.colours = Moved(data_.colours, vertexMoves);
		out.blends = Moved(data_.blends, vertexMoves);
		out.hiddenVertices = Moved(data_.hiddenVertices, vertexMoves);
		for (std::size_t g = 0; g < out.groups.size(); ++g)
			out.groups[g].weights = Moved(data_.groups[g].weights, vertexMoves);
		out.faceMaterials = Moved(data_.faceMaterials, faceMoves);
		out.faceMappings = Moved(data_.faceMappings, faceMoves);
		out.lightmapScales = Moved(data_.lightmapScales, faceMoves);
		out.smoothingGroups = Moved(data_.smoothingGroups, faceMoves);
		out.hiddenFaces = Moved(data_.hiddenFaces, faceMoves);

		out.edges = Made(last_.edges, edgeCount_, threads, [&](std::size_t e) {
			const auto& edge = edges_[map.edges.Old(static_cast<std::uint32_t>(e))];
			const auto a = map.vertices.New(edge.vertices[0]), b = map.vertices.New(edge.vertices[1]);
			return hammermesh::EdgeVerts{std::min(a, b), std::max(a, b)};
		});
		out.faceSize = Made(last_.faceSize, faceCount_, threads, [&](std::size_t f) { return faces_[map.faces.Old(static_cast<std::uint32_t>(f))].size; });

		// where each face's corners go
		Flat<std::uint32_t> first;
		first.Resize(faceCount_);
		std::size_t cornerCount = 0;
		std::vector<std::pair<std::uint32_t, std::uint32_t>> cornerMoves;
		bool kept = corners == Corners::Kept;
		if (kept)
		{
			std::vector<std::uint32_t> scattered;
			std::vector<std::uint8_t> whole(faceCount_);
			ForEach(faceCount_, Run, threads, [&](std::size_t f) {
				const auto& face = faces_[map.faces.Old(static_cast<std::uint32_t>(f))];
				first[f] = face.loop;
				bool together = face.loop + face.size <= LoopEnd();
				for (std::uint32_t k = 1; together && k < face.size; ++k)
					together = loops_[face.loop + k - 1].next == face.loop + k;
				whole[f] = together;
			});
			for (std::uint32_t f = 0; f < faceCount_; ++f)
			{
				if (whole[f])
					cornerCount = std::max<std::size_t>(cornerCount, first[f] + faces_[map.faces.Old(f)].size);
				else
					scattered.push_back(f);
			}
			for (auto f : scattered)
			{
				const auto& face = faces_[map.faces.Old(f)];
				first[f] = static_cast<std::uint32_t>(cornerCount);
				auto l = face.loop;
				for (std::uint32_t k = 0; k < face.size; ++k, l = loops_[l].next)
					cornerMoves.push_back({l, static_cast<std::uint32_t>(cornerCount++)});
			}
			// too many unused ones
			kept = cornerCount <= loopCount_ + loopCount_ / 4 + 256;
		}
		if (!kept)
		{
			cornerCount = 0;
			for (std::uint32_t f = 0; f < faceCount_; ++f)
			{
				first[f] = static_cast<std::uint32_t>(cornerCount);
				cornerCount += faces_[map.faces.Old(f)].size;
			}
		}
		Flat<std::uint32_t> loopOf;
		loopOf.Resize(cornerCount);
		if (kept && cornerCount != loopCount_)
			ForEach(cornerCount, Run, threads, [&](std::size_t c) { loopOf[c] = None; });
		std::atomic<bool> moved = cornerCount != LoopEnd();
		ForEach(faceCount_, Run, threads, [&](std::size_t f) {
			const auto& face = faces_[map.faces.Old(static_cast<std::uint32_t>(f))];
			auto l = face.loop;
			for (std::uint32_t k = 0; k < face.size; ++k, l = loops_[l].next)
			{
				loopOf[first[f] + k] = l;
				if (l != first[f] + k)
					moved.store(true, std::memory_order_relaxed);
			}
		});
		out.faceFirst = Made(last_.faceFirst, faceCount_, threads, [&](std::size_t f) { return first[f]; });
		out.cornerVerts = Made(last_.cornerVerts, cornerCount, threads, [&](std::size_t c) {
			return loopOf[c] == None ? 0u : map.vertices.New(loops_[loopOf[c]].vertex);
		});
		out.cornerEdges = Made(last_.cornerEdges, cornerCount, threads, [&](std::size_t c) {
			return loopOf[c] == None ? 0u : map.edges.New(loops_[loopOf[c]].edge);
		});
		if (!data_.uvs.empty() && moved)
		{
			if (kept)
			{
				out.uvs.resize(cornerCount);
				for (const auto& [from, to] : cornerMoves)
					out.uvs.Set(to, data_.uvs[from]);
			}
			else
				out.uvs = Made(last_.uvs, cornerCount, threads, [&](std::size_t c) { return data_.uvs[loopOf[c]]; });
		}
		if (maps && moved)
		{
			auto& toNew = map.corners.toNew;
			auto& toOld = map.corners.toOld;
			toOld.resize(cornerCount);
			toNew.assign(LoopEnd(), None);
			ForEach(cornerCount, Run, threads, [&](std::size_t c) {
				toOld[c] = loopOf[c];
				if (loopOf[c] != None)
					toNew[loopOf[c]] = static_cast<std::uint32_t>(c);
			});
		}
		last_ = out;
		return out;
	}

	EditMesh::Maps EditMesh::Compact(Threads threads)
	{
		Maps maps;
		if (same_)
			return maps;
		const auto mesh = To(&maps, Corners::InOrder, threads);
		auto next = From(mesh, threads);
		auto carry = [&](Flat<std::uint8_t>& to, const Flat<std::uint8_t>& from, const IndexMap& map) {
			ForEach(to.Size(), Run, threads, [&](std::size_t i) { to[i] = from[map.Old(static_cast<std::uint32_t>(i))]; });
		};
		carry(next.vertexFlags_, vertexFlags_, maps.vertices);
		carry(next.edgeFlags_, edgeFlags_, maps.edges);
		carry(next.faceFlags_, faceFlags_, maps.faces);
		*this = std::move(next);
		return maps;
	}

	// Queries

	std::uint32_t EditMesh::VertexEdgeCount(std::uint32_t v, std::uint32_t most) const
	{
		std::uint32_t count = 0;
		for (auto edges = VertexEdges(v).begin(); count < most && edges != std::default_sentinel; ++edges)
			++count;
		return count;
	}

	std::uint32_t EditMesh::VertexFaceCount(std::uint32_t v, std::uint32_t most) const
	{
		std::uint32_t count = 0;
		for (auto loops = VertexLoops(v).begin(); count < most && loops != std::default_sentinel; ++loops)
			++count;
		return count;
	}

	std::uint32_t EditMesh::EdgeFaceCount(std::uint32_t e, std::uint32_t most) const
	{
		std::uint32_t count = 0;
		for (auto loops = EdgeLoops(e).begin(); count < most && loops != std::default_sentinel; ++loops)
			++count;
		return count;
	}

	std::uint32_t EditMesh::FindEdge(std::uint32_t a, std::uint32_t b) const
	{
		if (a == b || !HasVertex(a) || !HasVertex(b) || vertices_[a] == None || vertices_[b] == None)
			return None;
		// both at once, done with the one that has fewer
		const auto firstA = vertices_[a], firstB = vertices_[b];
		for (auto atA = firstA, atB = firstB;;)
		{
			if (OtherVertex(atA, a) == b)
				return atA;
			if (OtherVertex(atB, b) == a)
				return atB;
			atA = NextEdge(atA, a);
			atB = NextEdge(atB, b);
			if (atA == firstA || atB == firstB)
				return None;
		}
	}

	std::uint32_t EditMesh::FindFace(std::span<const std::uint32_t> vertices, std::uint32_t except) const
	{
		if (vertices.size() < 3)
			return None;
		const auto e = FindEdge(vertices[0], vertices[1]);
		if (e == None)
			return None;
		std::uint32_t found = None;
		for (auto l : EdgeLoops(e))
		{
			const auto f = loops_[l].face;
			if (f == except || f >= found || faces_[f].size != vertices.size())
				continue;
			const auto link = loops_[l].vertex == vertices[0] ? &Loop::next : &Loop::previous;
			auto at = loops_[l].vertex == vertices[0] ? l : loops_[l].next;
			bool same = true;
			for (std::size_t i = 0; i < vertices.size() && same; ++i, at = loops_[at].*link)
				same = loops_[at].vertex == vertices[i];
			if (same)
				found = f;
		}
		return found;
	}

	std::uint32_t EditMesh::FindLoop(std::uint32_t f, std::uint32_t v) const
	{
		for (auto l : FaceLoops(f))
		{
			if (loops_[l].vertex == v)
				return l;
		}
		return None;
	}

	std::uint32_t EditMesh::OppositeEdge(std::uint32_t f, std::uint32_t e) const
	{
		if (faces_[f].size != 4)
			return None;
		for (auto l : FaceLoops(f))
		{
			if (loops_[l].edge == e)
				return loops_[loops_[loops_[l].next].next].edge;
		}
		return None;
	}

	bool EditMesh::IsManifold(std::uint32_t e) const
	{
		const auto l = edges_[e].loop;
		return l != None && loops_[l].radialNext != l && loops_[loops_[l].radialNext].radialNext == l;
	}

	bool EditMesh::IsContinuous(std::uint32_t e) const
	{
		const auto l = edges_[e].loop;
		return IsManifold(e) && loops_[l].vertex != loops_[loops_[l].radialNext].vertex;
	}

	bool EditMesh::IsVertexBoundary(std::uint32_t v) const
	{
		return std::ranges::any_of(VertexEdges(v), [&](std::uint32_t e) { return IsBoundary(e); });
	}

	bool EditMesh::IsVertexManifold(std::uint32_t v) const
	{
		// from an end of the fan when there is one
		std::uint32_t edges = 0, ends = 0, start = vertices_[v];
		for (auto e : VertexEdges(v))
		{
			++edges;
			if (IsBoundary(e))
			{
				start = e;
				++ends;
			}
			else if (!IsManifold(e))
				return false;
		}
		if (!edges || (ends != 0 && ends != 2))
			return false;
		std::uint32_t passed = 1;
		auto l = edges_[start].loop;
		for (;;)
		{
			l = AcrossCorner(l, v);
			const auto e = loops_[l].edge;
			if (e == start)
				break;
			++passed;
			if (IsBoundary(e))
				break;
			l = loops_[l].radialNext;
		}
		return passed == edges;
	}

	std::uint32_t EditMesh::AcrossCorner(std::uint32_t l, std::uint32_t v) const { return loops_[l].vertex == v ? loops_[l].previous : loops_[l].next; }

	std::vector<std::uint32_t> EditMesh::WalkEdgeLoop(std::uint32_t e) const
	{
		if (!HasEdge(e))
			return {};
		std::unordered_set<std::uint32_t> seen{e};
		if (IsWire(e))
		{
			std::vector<std::uint32_t> all{e};
			for (std::size_t i = 0; i < all.size(); ++i)
			{
				for (auto v : edges_[all[i]].vertices)
				{
					for (auto next : VertexEdges(v))
					{
						if (IsWire(next) && !EdgeHidden(next) && seen.insert(next).second)
							all.push_back(next);
					}
				}
			}
			return all;
		}

		auto edgesWithFaces = [&](std::uint32_t v) { return std::ranges::count_if(VertexEdges(v), [&](std::uint32_t at) { return !IsWire(at); }); };
		const bool boundary = IsBoundary(e);
		// a face with many vertices that the loop goes round, with three faces at each
		std::uint32_t hub = None;
		if (!boundary)
		{
			auto isThree = [&](std::uint32_t v) { return edgesWithFaces(v) == 3 && VertexFaceCount(v, 4) == 3; };
			if (isThree(edges_[e].vertices[0]) || isThree(edges_[e].vertices[1]))
			{
				for (auto f : EdgeFaces(e))
				{
					if (faces_[f].size > 4 && (hub == None || faces_[f].size > faces_[hub].size))
						hub = f;
				}
			}
		}
		auto next = [&](std::uint32_t at, std::uint32_t v) -> std::uint32_t {
			if (hub != None)
			{
				if (edgesWithFaces(v) != 3)
					return None;
				const auto l = FindLoop(hub, v);
				if (l == None)
					return None;
				const auto other = loops_[l].edge == at ? loops_[loops_[l].previous].edge : loops_[l].edge;
				return IsBoundary(other) ? None : other;
			}
			auto l = edges_[at].loop;
			if (boundary)
			{
				// round the fan to its other end
				for (;;)
				{
					l = AcrossCorner(l, v);
					if (IsBoundary(loops_[l].edge))
						return loops_[l].edge;
					if (!IsManifold(loops_[l].edge) || loops_[l].edge == at)
						return None;
					l = loops_[l].radialNext;
				}
			}
			const auto count = edgesWithFaces(v);
			if (count != 4 && count != 2)
				return None;
			for (std::ptrdiff_t i = 0; i < count / 2; ++i)
			{
				l = AcrossCorner(l, v);
				if (!IsManifold(loops_[l].edge))
					return None;
				l = loops_[l].radialNext;
			}
			return loops_[l].edge;
		};
		auto walk = [&](std::uint32_t v) {
			std::vector<std::uint32_t> found;
			for (auto at = e;;)
			{
				at = next(at, v);
				if (at == None || EdgeHidden(at) || !seen.insert(at).second)
					return found;
				found.push_back(at);
				v = OtherVertex(at, v);
			}
		};
		auto edges = walk(edges_[e].vertices[0]);
		std::ranges::reverse(edges);
		edges.push_back(e);
		const auto after = walk(edges_[e].vertices[1]);
		edges.insert(edges.end(), after.begin(), after.end());
		return edges;
	}

	std::vector<std::uint32_t> EditMesh::WalkEdgeRing(std::uint32_t e, std::vector<std::uint32_t>* faces, bool quads) const
	{
		if (faces)
			faces->clear();
		if (!HasEdge(e))
			return {};
		if (!IsBoundary(e) && !IsManifold(e))
			return {e};
		std::unordered_set<std::uint32_t> seen{e};
		bool closed = false;
		std::vector<std::uint32_t> edges, between;
		auto walk = [&](std::uint32_t l) {
			for (;;)
			{
				const auto f = loops_[l].face, size = faces_[f].size;
				if (size % 2 || (quads && size != 4) || FaceHidden(f))
					return;
				for (std::uint32_t i = 0; i < size / 2; ++i)
					l = loops_[l].next;
				const auto next = loops_[l].edge;
				if ((!IsBoundary(next) && !IsManifold(next)) || EdgeHidden(next))
					return;
				if (next == e)
				{
					closed = true;
					between.push_back(f);
					return;
				}
				if (!seen.insert(next).second)
					return;
				between.push_back(f);
				edges.push_back(next);
				if (IsBoundary(next))
					return;
				l = loops_[l].radialNext;
			}
		};
		const auto first = edges_[e].loop;
		if (loops_[first].radialNext != first)
			walk(loops_[first].radialNext);
		std::ranges::reverse(edges);
		if (!closed)
			std::ranges::reverse(between);
		else
			std::ranges::reverse(between.begin(), between.end() - 1);
		edges.push_back(e);
		if (!closed)
			walk(first);
		if (faces)
			*faces = std::move(between);
		return edges;
	}

	std::vector<std::uint32_t> EditMesh::Linked(std::span<const std::uint32_t> vertices) const
	{
		std::vector<bool> seen(VertexEnd());
		std::vector<std::uint32_t> linked;
		auto add = [&](std::uint32_t v) {
			if (!seen[v])
			{
				seen[v] = true;
				linked.push_back(v);
			}
		};
		for (auto v : vertices)
		{
			if (HasVertex(v))
				add(v);
		}
		for (std::size_t i = 0; i < linked.size(); ++i)
		{
			const auto v = linked[i];
			for (auto e : VertexEdges(v))
				add(OtherVertex(e, v));
		}
		return linked;
	}

	std::uint32_t EditMesh::Parts(std::vector<std::uint32_t>& ofVertices) const
	{
		ofVertices.assign(VertexEnd(), None);
		std::uint32_t count = 0;
		std::vector<std::uint32_t> left;
		for (auto start : Vertices())
		{
			if (ofVertices[start] != None)
				continue;
			ofVertices[start] = count;
			left.push_back(start);
			while (!left.empty())
			{
				const auto v = left.back();
				left.pop_back();
				for (auto e : VertexEdges(v))
				{
					const auto other = OtherVertex(e, v);
					if (ofVertices[other] == None)
					{
						ofVertices[other] = count;
						left.push_back(other);
					}
				}
			}
			++count;
		}
		return count;
	}

	// As long as twice its area
	Vector3d EditMesh::AreaNormal(std::uint32_t f) const
	{
		const auto start = faces_[f].loop;
		if (start == None)
			return {};
		const auto origin = Position(loops_[start].vertex);
		Vector3d normal, last;
		for (auto l = loops_[start].next; l != start; l = loops_[l].next)
		{
			const auto point = Position(loops_[l].vertex) - origin;
			// clockwise seen from the front
			normal += math::Cross(point, last);
			last = point;
		}
		return normal;
	}

	namespace
	{
		Vector3d Unit(const Vector3d& v)
		{
			const double length = math::Length(v);
			return length > 0.0 && std::isfinite(length) ? v / length : Vector3d();
		}
	}

	Vector3d EditMesh::FaceNormal(std::uint32_t f) const { return Unit(AreaNormal(f)); }
	double EditMesh::FaceArea(std::uint32_t f) const { return math::Length(AreaNormal(f)) * 0.5; }

	Vector3d EditMesh::FaceCentre(std::uint32_t f) const
	{
		Vector3d sum;
		if (!faces_[f].size)
			return sum;
		const auto origin = Position(loops_[faces_[f].loop].vertex);
		for (auto v : FaceVertices(f))
			sum += Position(v) - origin;
		return origin + sum / faces_[f].size;
	}

	Vector3d EditMesh::VertexNormal(std::uint32_t v) const
	{
		Vector3d sum;
		const auto at = Position(v);
		for (auto l : VertexLoops(v))
		{
			const auto a = Position(loops_[loops_[l].previous].vertex) - at, b = Position(loops_[loops_[l].next].vertex) - at;
			sum += FaceNormal(loops_[l].face) * std::atan2(math::Length(math::Cross(a, b)), math::Dot(a, b));
		}
		return Unit(sum);
	}

	std::optional<double> EditMesh::EdgeFaceAngle(std::uint32_t e) const
	{
		if (!IsManifold(e))
			return std::nullopt;
		const auto l = edges_[e].loop;
		const auto a = FaceNormal(loops_[l].face), b = FaceNormal(loops_[loops_[l].radialNext].face);
		const auto across = math::Cross(a, b);
		const double angle = std::atan2(math::Length(across), math::Dot(a, b));
		const auto along = Position(loops_[loops_[l].next].vertex) - Position(loops_[l].vertex);
		return math::Dot(across, along) > 0.0 ? -angle : angle;
	}

	void EditMesh::Triangulate(std::uint32_t f, std::vector<std::uint32_t>& loops) const
	{
		std::vector<std::uint32_t> corners;
		for (auto l : FaceLoops(f))
			corners.push_back(l);
		hammermesh::TriangulatePolygon(
			static_cast<std::uint32_t>(corners.size()), [&](std::uint32_t k) { return &data_.positions[loops_[corners[k]].vertex].x; }, loops);
		for (auto& l : loops)
			l = corners[l];
	}

	// Attributes

	std::uint32_t EditMesh::AddMaterial(const std::string& name)
	{
		auto& materials = data_.materials;
		const auto found = std::ranges::find(materials, name);
		if (found == materials.end())
		{
			materials.push_back(name);
			return static_cast<std::uint32_t>(materials.size() - 1);
		}
		return static_cast<std::uint32_t>(found - materials.begin());
	}

	void EditMesh::SelectNone()
	{
		for (auto* flags : {&vertexFlags_, &edgeFlags_, &faceFlags_})
		{
			for (std::size_t i = 0; i < flags->Size(); ++i)
				(*flags)[i] &= Live;
		}
	}

	void EditMesh::SelectAll()
	{
		for (auto* flags : {&vertexFlags_, &edgeFlags_, &faceFlags_})
		{
			for (std::size_t i = 0; i < flags->Size(); ++i)
			{
				if ((*flags)[i] & Live)
					(*flags)[i] |= Selected;
			}
		}
	}

	void EditMesh::FlushSelection(SelectMode mode)
	{
		auto each = [](Flat<std::uint8_t>& flags, auto&& selected) {
			ForEach(flags.Size(), Run, Threads::All, [&](std::size_t i) {
				if (flags[i] & Live)
					Set(flags[i], selected(static_cast<std::uint32_t>(i)));
			});
		};
		auto edges = [&] {
			each(edgeFlags_, [&](std::uint32_t e) { return VertexSelected(edges_[e].vertices[0]) && VertexSelected(edges_[e].vertices[1]) && !EdgeHidden(e); });
		};
		auto vertices = [&] {
			each(vertexFlags_, [&](std::uint32_t v) { return std::ranges::any_of(VertexEdges(v), [&](std::uint32_t e) { return EdgeSelected(e); }); });
		};
		switch (mode)
		{
		case SelectMode::Vertices:
			edges();
			each(faceFlags_, [&](std::uint32_t f) { return !FaceHidden(f) && std::ranges::all_of(FaceVertices(f), [&](std::uint32_t v) { return VertexSelected(v); }); });
			break;
		case SelectMode::Edges:
			vertices();
			each(faceFlags_, [&](std::uint32_t f) { return !FaceHidden(f) && std::ranges::all_of(FaceEdges(f), [&](std::uint32_t e) { return EdgeSelected(e); }); });
			break;
		case SelectMode::Faces:
			each(edgeFlags_, [&](std::uint32_t e) { return std::ranges::any_of(EdgeFaces(e), [&](std::uint32_t f) { return FaceSelected(f); }); });
			vertices();
			break;
		}
	}

	void EditMesh::Weights(std::uint32_t f, const Vector3d& point, std::vector<Weighted>& loops) const
	{
		loops.clear();
		std::vector<Vector3d> corners;
		for (auto l : FaceLoops(f))
		{
			loops.push_back({l, 0.0});
			corners.push_back(Position(loops_[l].vertex));
		}
		std::vector<double> weights(loops.size());
		Weights(corners, FaceNormal(f), point, weights);
		for (std::size_t i = 0; i < loops.size(); ++i)
			loops[i].weight = weights[i];
	}

	void EditMesh::Weights(std::span<const Vector3d> corners, const Vector3d& normal, const Vector3d& point, std::span<double> weights)
	{
		const std::size_t count = corners.size();
		if (count < 3)
			return;
		// from the point, on the face's plane
		std::array<Vector3d, 16> few;
		std::vector<Vector3d> many;
		if (count > few.size())
			many.resize(count);
		const auto arms = std::span(many.empty() ? few.data() : many.data(), count);
		double size = 0.0;
		for (std::size_t i = 0; i < count; ++i)
		{
			arms[i] = corners[i] - point;
			arms[i] -= normal * math::Dot(arms[i], normal);
			size = std::max(size, math::Length(arms[i]));
		}

		// the nearest place on an edge
		std::size_t nearest = 0;
		double nearestT = 0.0, nearestDistance = std::numeric_limits<double>::infinity();
		for (std::size_t i = 0; i < count; ++i)
		{
			const auto& a = arms[i];
			const auto along = arms[(i + 1) % count] - a;
			const double length = math::LengthSqr(along), t = length > 0.0 ? std::clamp(-math::Dot(a, along) / length, 0.0, 1.0) : 0.0;
			const double distance = math::LengthSqr(a + along * t);
			if (distance < nearestDistance)
			{
				nearest = i;
				nearestT = t;
				nearestDistance = distance;
			}
		}
		auto onEdge = [&] {
			std::ranges::fill(weights, 0.0);
			weights[nearest] = 1.0 - nearestT;
			weights[(nearest + 1) % count] = nearestT;
		};
		if (normal == Vector3d() || !(std::sqrt(nearestDistance) > size * 1e-10))
			return onEdge();

		// the tangent of half the angle each edge is seen under
		auto half = [&](std::size_t i) {
			const auto &a = arms[i], &b = arms[(i + 1) % count];
			const double lengths = math::Length(a) * math::Length(b), dot = math::Dot(a, b), cross = math::Dot(math::Cross(b, a), normal);
			return dot > 0.0 ? cross / (lengths + dot) : (lengths - dot) / cross;
		};
		double sum = 0.0, all = 0.0, before = half(count - 1);
		for (std::size_t i = 0; i < count; ++i)
		{
			const double after = half(i);
			weights[i] = (before + after) / math::Length(arms[i]);
			sum += weights[i];
			all += std::abs(weights[i]);
			before = after;
		}
		if (!(std::abs(sum) > all * 1e-9) || !std::isfinite(sum))
			return onEdge();
		for (auto& weight : weights)
			weight /= sum;
	}

	Float2 EditMesh::UvAt(std::uint32_t f, const Vector3d& point) const
	{
		if (data_.uvs.empty())
			return {};
		std::vector<Weighted> loops;
		Weights(f, point, loops);
		double u = 0.0, v = 0.0;
		for (const auto& [l, weight] : loops)
		{
			const auto uv = data_.uvs[l];
			u += uv.u * weight;
			v += uv.v * weight;
		}
		return {static_cast<float>(u), static_cast<float>(v)};
	}

	void EditMesh::MixVertex(std::uint32_t v, std::span<const Weighted> vertices)
	{
		auto mix = [&](auto&& get) {
			std::array<double, 4> sums{};
			for (const auto& [from, weight] : vertices)
			{
				const Byte4 bytes = get(from);
				for (int i = 0; i < 4; ++i)
					sums[i] += bytes.v[i] * weight;
			}
			return Byte4{{ToByte(sums[0]), ToByte(sums[1]), ToByte(sums[2]), ToByte(sums[3])}};
		};
		if (!data_.colours.empty())
			SetColour(v, mix([&](std::uint32_t from) { return data_.colours[from]; }));
		if (!data_.blends.empty())
			SetBlend(v, mix([&](std::uint32_t from) { return data_.blends[from]; }));
		for (auto& group : data_.groups)
		{
			if (group.weights.empty())
				continue;
			double sum = 0.0;
			for (const auto& [from, weight] : vertices)
				sum += group.weights[from] * weight;
			group.weights.Set(v, static_cast<float>(std::clamp(sum, 0.0, 1.0)));
		}
	}

	void EditMesh::MixVertexIn(std::uint32_t v, std::uint32_t f)
	{
		std::vector<Weighted> corners;
		Weights(f, Position(v), corners);
		for (auto& corner : corners)
			corner.index = loops_[corner.index].vertex;
		if (!corners.empty())
			MixVertex(v, corners);
	}

	void EditMesh::CopyVertex(std::uint32_t from, std::uint32_t to)
	{
		Copy(data_.colours, from, to);
		Copy(data_.blends, from, to);
		Copy(data_.hiddenVertices, from, to);
		for (auto& group : data_.groups)
			Copy(group.weights, from, to);
		Set(vertexFlags_[to], VertexSelected(from));
	}

	void EditMesh::CopyFace(std::uint32_t from, std::uint32_t to)
	{
		Copy(data_.faceMaterials, from, to);
		Copy(data_.faceMappings, from, to);
		Copy(data_.lightmapScales, from, to);
		Copy(data_.smoothingGroups, from, to);
		Copy(data_.hiddenFaces, from, to);
		Set(faceFlags_[to], FaceSelected(from));
	}

	// Adding and removing

	std::uint32_t EditMesh::AddVertex(const Vector3d& position, std::uint32_t like)
	{
		same_ = false;
		if (!HasVertex(like))
			like = None;
		const auto v = VertexEnd();
		vertices_.Add(None);
		vertexFlags_.Add(static_cast<std::uint8_t>(Live | (like == None ? 0 : vertexFlags_[like] & Selected)));
		++vertexCount_;
		data_.positions.push_back({position.x, position.y, position.z});
		Push(data_.colours, like, hammermesh::DefaultColour);
		Push(data_.blends, like, Byte4{});
		Push(data_.hiddenVertices, like, std::uint8_t(0));
		for (auto& group : data_.groups)
			Push(group.weights, like, 0.0f);
		return v;
	}

	std::uint32_t EditMesh::AddEdge(std::uint32_t a, std::uint32_t b, std::uint32_t like)
	{
		if (a == b || !HasVertex(a) || !HasVertex(b))
			return None;
		if (const auto found = FindEdge(a, b); found != None)
			return found;
		same_ = false;
		const auto e = EdgeEnd();
		edgeFlags_.Add(static_cast<std::uint8_t>(Live | (HasEdge(like) ? edgeFlags_[like] & (Selected | Marked) : 0)));
		edges_.Add({{a, b}, {e, e}, {e, e}, None});
		++edgeCount_;
		LinkEdge(e, 0);
		LinkEdge(e, 1);
		return e;
	}

	std::uint32_t EditMesh::AddFace(std::span<const std::uint32_t> vertices, std::uint32_t like, std::span<const std::uint32_t> uvs)
	{
		if (vertices.size() < 3 || !Distinct(vertices) || !std::ranges::all_of(vertices, [&](std::uint32_t v) { return HasVertex(v); }))
			return None;
		std::vector<Float2> values(vertices.size(), Float2{});
		for (std::size_t i = 0; i < std::min(uvs.size(), values.size()); ++i)
		{
			if (HasLoop(uvs[i]))
				values[i] = Uv(uvs[i]);
		}
		const auto f = NewFace(HasFace(like) ? like : None);
		FillFace(f, vertices, values);
		return f;
	}

	void EditMesh::RemoveFace(std::uint32_t f)
	{
		if (!HasFace(f))
			return;
		DropLoops(f);
		DropFace(f);
	}

	void EditMesh::RemoveEdge(std::uint32_t e)
	{
		if (!HasEdge(e))
			return;
		while (edges_[e].loop != None)
			RemoveFace(loops_[edges_[e].loop].face);
		DropEdge(e);
	}

	void EditMesh::RemoveVertex(std::uint32_t v)
	{
		if (!HasVertex(v))
			return;
		while (vertices_[v] != None)
			RemoveEdge(vertices_[v]);
		DropVertex(v);
	}

	void EditMesh::Remove(const Elements& what, Removal removal)
	{
		std::vector<std::uint32_t> vertices, edges;
		switch (removal)
		{
		case Removal::Vertices:
			for (auto v : what.vertices)
				RemoveVertex(v);
			break;
		case Removal::Edges:
			for (auto e : what.edges)
			{
				if (HasEdge(e))
					vertices.insert(vertices.end(), {edges_[e].vertices[0], edges_[e].vertices[1]});
				RemoveEdge(e);
			}
			break;
		case Removal::Faces:
			for (auto f : what.faces)
			{
				if (!HasFace(f))
					continue;
				for (auto l : FaceLoops(f))
				{
					vertices.push_back(loops_[l].vertex);
					edges.push_back(loops_[l].edge);
				}
				RemoveFace(f);
			}
			for (auto e : edges)
			{
				if (HasEdge(e) && IsWire(e))
					DropEdge(e);
			}
			break;
		case Removal::OnlyEdgesAndFaces:
			for (auto e : what.edges)
				RemoveEdge(e);
			[[fallthrough]];
		case Removal::OnlyFaces:
			for (auto f : what.faces)
				RemoveFace(f);
			break;
		}
		for (auto v : vertices)
			DropLoose(v);
	}

	// Cutting

	EditMesh::EdgeSplit EditMesh::SplitEdge(std::uint32_t e, std::uint32_t from, double t)
	{
		if (!HasEdge(e) || (edges_[e].vertices[0] != from && edges_[e].vertices[1] != from))
			return {};
		t = t > 0.0 ? std::min(t, 1.0) : 0.0;
		const auto to = OtherVertex(e, from);
		const auto a = Position(from), b = Position(to);
		const auto v = AddVertex({std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)});
		const std::array<Weighted, 2> ends{{{from, 1.0 - t}, {to, t}}};
		MixVertex(v, ends);
		if (EdgeHidden(e))
			SetVertexHidden(v, true);
		SelectVertex(v, EdgeSelected(e));

		const auto rest = AddEdge(v, to, e);
		const auto faces = EdgeFaceCount(e);
		MoveEdge(e, to, v);
		auto l = edges_[e].loop;
		for (std::uint32_t i = 0; i < faces; ++i)
		{
			const auto along = loops_[l].radialNext, next = loops_[l].next, f = loops_[l].face;
			const bool forward = loops_[l].vertex == from;
			const auto start = Uv(l), end = Uv(next);
			const double s = forward ? t : 1.0 - t;
			const auto added = NewLoop(v, f, {static_cast<float>(std::lerp(double(start.u), double(end.u), s)), static_cast<float>(std::lerp(double(start.v), double(end.v), s))});
			loops_[added].previous = l;
			loops_[added].next = next;
			loops_[l].next = added;
			loops_[next].previous = added;
			++faces_[f].size;
			if (forward)
				LinkLoop(added, rest);
			else
			{
				UnlinkLoop(l);
				LinkLoop(l, rest);
				LinkLoop(added, e);
			}
			l = along;
		}
		return {v, rest};
	}

	EditMesh::FaceSplit EditMesh::SplitFace(std::uint32_t a, std::uint32_t b, std::span<const std::uint32_t> between)
	{
		if (a == b || !HasLoop(a) || !HasLoop(b) || loops_[a].face != loops_[b].face)
			return {};
		if (between.empty() && (loops_[a].next == b || loops_[b].next == a))
			return {};
		const auto f = loops_[a].face;
		if (!Distinct(between))
			return {};
		std::vector<Float2> uvs;
		for (auto v : between)
		{
			if (!HasVertex(v) || FindLoop(f, v) != None)
				return {};
			uvs.push_back(UvAt(f, Position(v)));
		}

		std::vector<std::uint32_t> path{loops_[a].vertex};
		path.insert(path.end(), between.begin(), between.end());
		path.push_back(loops_[b].vertex);
		std::vector<std::uint32_t> edges;
		for (std::size_t i = 0; i + 1 < path.size(); ++i)
			edges.push_back(AddEdge(path[i], path[i + 1]));

		const auto cut = NewFace(f);
		std::uint32_t moved = 0;
		bool firstMoved = false;
		for (auto l = a; l != b; l = loops_[l].next)
		{
			loops_[l].face = cut;
			firstMoved |= l == faces_[f].loop;
			++moved;
		}
		const auto beforeA = loops_[a].previous, beforeB = loops_[b].previous;
		auto join = [&](std::uint32_t l, std::uint32_t next) {
			loops_[l].next = next;
			loops_[next].previous = l;
		};
		// the face's side, from a to b
		auto last = beforeA;
		std::uint32_t atA = None;
		for (std::size_t i = 0; i + 1 < path.size(); ++i)
		{
			const auto l = NewLoop(path[i], f, i ? uvs[i - 1] : Uv(a));
			LinkLoop(l, edges[i]);
			join(last, l);
			last = l;
			if (i == 0)
				atA = l;
		}
		join(last, b);
		// and back
		last = beforeB;
		for (std::size_t i = path.size() - 1; i > 0; --i)
		{
			const auto l = NewLoop(path[i], cut, i + 1 < path.size() ? uvs[i - 1] : Uv(b));
			LinkLoop(l, edges[i - 1]);
			join(last, l);
			last = l;
		}
		join(last, a);

		const auto added = static_cast<std::uint32_t>(path.size() - 1);
		faces_[cut] = {a, moved + added};
		faces_[f].size += added - moved;
		if (firstMoved)
			faces_[f].loop = atA;
		return {cut, edges[0]};
	}

	namespace
	{
		struct Flat2
		{
			double x, y;
		};

		// Above 0 when c is left of a to b
		double Turn(const Flat2& a, const Flat2& b, const Flat2& c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

		// The edges of a face and the cuts in it, on its plane, for finding the parts they make. The face is on the left of its
		// outline's edges, which are the first
		class FaceCuts
		{
		public:
			struct Line
			{
				std::uint32_t a, b;
			};

			std::vector<Flat2> points;
			std::vector<Line> lines;
			std::uint32_t outline = 0;
			double least = 0.0;

			bool Prune()
			{
				std::vector<std::uint32_t> ends(points.size());
				for (const auto& line : lines)
				{
					++ends[line.a];
					++ends[line.b];
				}
				for (bool changed = true; changed;)
				{
					changed = false;
					for (std::size_t i = outline; i < lines.size();)
					{
						if (ends[lines[i].a] > 1 && ends[lines[i].b] > 1)
						{
							++i;
							continue;
						}
						--ends[lines[i].a];
						--ends[lines[i].b];
						lines[i] = lines.back();
						lines.pop_back();
						changed = true;
					}
				}
				return lines.size() > outline;
			}

			/// Every closed cut joined to the outline by an edge, those that can't be left out
			void JoinIslands()
			{
				for (;;)
				{
					const auto main = Reached(0);
					std::vector<std::uint32_t> in, out;
					for (std::uint32_t p = 0; p < points.size(); ++p)
					{
						if (main[p])
							in.push_back(p);
						else if (std::ranges::any_of(lines, [&](const Line& line) { return line.a == p || line.b == p; }))
							out.push_back(p);
					}
					if (out.empty())
						return;
					const auto bridge = Shortest(in, out, [](std::uint32_t, std::uint32_t) { return true; });
					if (!bridge)
					{
						std::erase_if(lines, [&](const Line& line) { return !main[line.a]; });
						return;
					}
					lines.push_back(*bridge);
				}
			}

			/// The parts as rings of points, none of them with a point twice. Empty when that can't be
			std::vector<std::vector<std::uint32_t>> Parts()
			{
				for (std::size_t tries = 0; tries <= points.size(); ++tries)
				{
					auto parts = Trace();
					if (parts.empty())
						return {};
					bool joined = false;
					for (const auto& part : parts)
					{
						const auto extra = Unpinch(part);
						if (extra == Pinch::Stuck)
							return {};
						if (extra == Pinch::Joined)
						{
							joined = true;
							break;
						}
					}
					if (!joined)
						return parts;
				}
				return {};
			}

		private:
			enum class Pinch
			{
				None,
				Joined,
				Stuck,
			};

			std::vector<bool> Reached(std::uint32_t start) const
			{
				std::vector<std::vector<std::uint32_t>> next(points.size());
				for (const auto& line : lines)
				{
					next[line.a].push_back(line.b);
					next[line.b].push_back(line.a);
				}
				std::vector<bool> reached(points.size());
				std::vector<std::uint32_t> left{start};
				reached[start] = true;
				while (!left.empty())
				{
					const auto p = left.back();
					left.pop_back();
					for (auto other : next[p])
					{
						if (!reached[other])
						{
							reached[other] = true;
							left.push_back(other);
						}
					}
				}
				return reached;
			}

			// Nothing between two points
			bool Clear(std::uint32_t a, std::uint32_t b) const
			{
				const auto &pa = points[a], &pb = points[b];
				for (const auto& line : lines)
				{
					const bool atA = line.a == a || line.b == a, atB = line.a == b || line.b == b;
					if (atA && atB)
						return false;
					if (atA || atB)
					{
						// along each other
						const auto shared = atA ? a : b, end = atA ? b : a, other = line.a == shared ? line.b : line.a;
						const auto &s = points[shared], &e = points[end], &o = points[other];
						if (std::abs(Turn(s, e, o)) <= least && (e.x - s.x) * (o.x - s.x) + (e.y - s.y) * (o.y - s.y) > 0.0)
							return false;
						continue;
					}
					const auto &la = points[line.a], &lb = points[line.b];
					const double a1 = Turn(pa, pb, la), a2 = Turn(pa, pb, lb), b1 = Turn(la, lb, pa), b2 = Turn(la, lb, pb);
					if ((a1 > least && a2 > least) || (a1 < -least && a2 < -least) || (b1 > least && b2 > least) || (b1 < -least && b2 < -least))
						continue;
					return false;
				}
				return true;
			}

			template <class Fn>
			std::optional<Line> Shortest(const std::vector<std::uint32_t>& from, const std::vector<std::uint32_t>& to, Fn&& allowed) const
			{
				std::vector<std::pair<double, Line>> all;
				for (auto a : from)
				{
					for (auto b : to)
					{
						const double x = points[b].x - points[a].x, y = points[b].y - points[a].y;
						all.push_back({x * x + y * y, {a, b}});
					}
				}
				std::ranges::sort(all, {}, [](const auto& pair) { return std::tuple(pair.first, pair.second.a, pair.second.b); });
				for (const auto& [length, line] : all)
				{
					if (allowed(line.a, line.b) && Clear(line.a, line.b))
						return line;
				}
				return std::nullopt;
			}

			std::vector<std::vector<std::uint32_t>> Trace() const
			{
				// each line's two ways: 2i from a, 2i + 1 from b
				auto start = [&](std::uint32_t way) { return way & 1 ? lines[way / 2].b : lines[way / 2].a; };
				std::vector<std::vector<std::pair<double, std::uint32_t>>> around(points.size());
				for (std::uint32_t way = 0; way < lines.size() * 2; ++way)
				{
					const auto &a = points[start(way)], &b = points[start(way ^ 1)];
					around[start(way)].push_back({std::atan2(b.y - a.y, b.x - a.x), way});
				}
				std::vector<std::uint32_t> next(lines.size() * 2);
				for (auto& ways : around)
				{
					std::ranges::sort(ways);
					// having come along one, out by the one before it
					for (std::size_t i = 0; i < ways.size(); ++i)
						next[ways[i].second ^ 1] = ways[i ? i - 1 : ways.size() - 1].second;
				}
				std::vector<bool> done(lines.size() * 2);
				// not outside the face
				for (std::uint32_t i = 0; i < outline; ++i)
					done[i * 2 + 1] = true;
				std::vector<std::vector<std::uint32_t>> parts;
				for (const auto& line : lines)
				{
					for (std::uint32_t way = static_cast<std::uint32_t>(&line - lines.data()) * 2, end = way + 2; way < end; ++way)
					{
						if (done[way])
							continue;
						auto& part = parts.emplace_back();
						auto at = way;
						do
						{
							if (done[at])
								return {};
							done[at] = true;
							part.push_back(start(at));
							at = next[at];
						} while (at != way);
						double area = 0.0;
						for (std::size_t i = 1; i + 1 < part.size(); ++i)
							area += Turn(points[part[0]], points[part[i]], points[part[i + 1]]);
						if (part.size() < 3 || area < -least)
							return {};
					}
				}
				// as many as such lines make when none cross
				std::size_t met = 0;
				for (const auto& ways : around)
					met += !ways.empty();
				if (parts.size() + met != lines.size() + 1)
					return {};
				return parts;
			}

			// A part that has a point twice gets an edge between what's on either side of it
			Pinch Unpinch(const std::vector<std::uint32_t>& part)
			{
				std::unordered_map<std::uint32_t, std::size_t> places;
				std::unordered_set<std::uint32_t> twice;
				std::size_t low = 0, high = 0;
				for (std::size_t i = 0; i < part.size(); ++i)
				{
					const auto [place, added] = places.insert({part[i], i});
					if (!added)
					{
						if (twice.empty())
						{
							low = place->second;
							high = i;
						}
						twice.insert(part[i]);
					}
				}
				if (twice.empty())
					return Pinch::None;
				std::vector<std::uint32_t> inner, outer;
				for (std::size_t i = 0; i < part.size(); ++i)
				{
					if (!twice.contains(part[i]))
						(i > low && i < high ? inner : outer).push_back(part[i]);
				}
				auto within = [&](std::uint32_t p, std::uint32_t to) {
					const auto i = places[p];
					const auto &at = points[p], &after = points[part[(i + 1) % part.size()]], &before = points[part[(i + part.size() - 1) % part.size()]], &end = points[to];
					const bool leftOfAfter = Turn(at, after, end) > 0.0, rightOfBefore = Turn(at, before, end) < 0.0;
					return Turn(at, after, before) > 0.0 ? leftOfAfter && rightOfBefore : leftOfAfter || rightOfBefore;
				};
				const auto bridge = Shortest(inner, outer, [&](std::uint32_t a, std::uint32_t b) { return within(a, b) && within(b, a); });
				if (!bridge)
					return Pinch::Stuck;
				lines.push_back(*bridge);
				return Pinch::Joined;
			}
		};
	}

	std::vector<std::uint32_t> EditMesh::CutFace(std::uint32_t f, std::span<const std::uint32_t> edges)
	{
		if (!HasFace(f))
			return {};
		const auto normal = FaceNormal(f);
		if (normal == Vector3d())
			return {};
		auto right = math::Cross(normal, std::abs(normal.z) < 0.7 ? Vector3d(0, 0, 1) : Vector3d(1, 0, 0));
		right = Unit(right);
		// clockwise from the front comes out the other way round
		const auto up = math::Cross(right, normal);
		const auto origin = Position(loops_[faces_[f].loop].vertex);

		FaceCuts cuts;
		std::vector<std::uint32_t> vertices;
		std::unordered_map<std::uint32_t, std::uint32_t> places;
		double size = 0.0;
		auto place = [&](std::uint32_t v) {
			const auto [found, added] = places.insert({v, static_cast<std::uint32_t>(vertices.size())});
			if (added)
			{
				const auto at = Position(v) - origin;
				vertices.push_back(v);
				cuts.points.push_back({math::Dot(at, right), math::Dot(at, up)});
				size = std::max({size, std::abs(cuts.points.back().x), std::abs(cuts.points.back().y)});
			}
			return found->second;
		};
		std::vector<Float2> uvs;
		for (auto l : FaceLoops(f))
		{
			place(loops_[l].vertex);
			uvs.push_back(Uv(l));
		}
		cuts.outline = faces_[f].size;
		for (std::uint32_t i = 0; i < cuts.outline; ++i)
			cuts.lines.push_back({i, (i + 1) % cuts.outline});
		std::vector<std::uint32_t> used(edges.begin(), edges.end());
		Tidy(used);
		for (auto e : used)
		{
			if (!HasEdge(e) || std::ranges::any_of(EdgeFaces(e), [&](std::uint32_t face) { return face == f; }))
				continue;
			const auto a = place(edges_[e].vertices[0]), b = place(edges_[e].vertices[1]);
			cuts.lines.push_back({a, b});
		}
		cuts.least = size * size * 1e-12;
		if (!cuts.Prune())
			return {};
		cuts.JoinIslands();
		const auto parts = cuts.Parts();
		if (parts.size() < 2)
			return {};
		for (std::size_t i = uvs.size(); i < vertices.size(); ++i)
			uvs.push_back(UvAt(f, Position(vertices[i])));

		DropLoops(f);
		std::vector<std::uint32_t> faces;
		for (const auto& part : parts)
		{
			std::vector<std::uint32_t> corners;
			std::vector<Float2> cornerUvs;
			for (auto p : part)
			{
				corners.push_back(vertices[p]);
				cornerUvs.push_back(uvs[p]);
			}
			const auto face = faces.empty() ? f : NewFace(f);
			FillFace(face, corners, cornerUvs);
			faces.push_back(face);
		}
		return faces;
	}

	// Joining

	std::vector<std::uint32_t> EditMesh::Agree(std::span<const std::uint32_t> faces)
	{
		std::vector<std::uint32_t> flipped, left;
		for (auto f : faces)
			faceFlags_[f] |= Marked;
		for (auto start : faces)
		{
			if (!(faceFlags_[start] & Marked))
				continue;
			faceFlags_[start] &= ~Marked;
			left.push_back(start);
			while (!left.empty())
			{
				const auto f = left.back();
				left.pop_back();
				for (auto l : FaceLoops(f))
				{
					if (!IsManifold(loops_[l].edge))
						continue;
					const auto across = loops_[l].radialNext, other = loops_[across].face;
					if (!(faceFlags_[other] & Marked))
						continue;
					faceFlags_[other] &= ~Marked;
					if (loops_[across].vertex == loops_[l].vertex)
					{
						Flip(other);
						flipped.push_back(other);
					}
					left.push_back(other);
				}
			}
		}
		return flipped;
	}

	// Faces that agree on the front made one, the first. Without a vertex on their outline
	std::uint32_t EditMesh::JoinRegion(std::span<const std::uint32_t> faces, std::uint32_t without)
	{
		for (auto f : faces)
			faceFlags_[f] |= Marked;
		auto inside = [&](std::uint32_t l) {
			const auto across = loops_[l].radialNext;
			return across != l && loops_[across].radialNext == l && (faceFlags_[loops_[across].face] & Marked) && loops_[across].vertex != loops_[l].vertex;
		};
		std::size_t all = 0, outside = 0;
		std::uint32_t start = None;
		for (auto f : faces)
		{
			for (auto l : FaceLoops(f))
			{
				++all;
				if (inside(l))
					continue;
				++outside;
				// the first face's first when that's on it
				if (start == None)
					start = l;
			}
		}
		// round the outline
		std::vector<std::uint32_t> loops, vertices;
		bool good = start != None;
		for (auto l = start; good;)
		{
			loops.push_back(l);
			vertices.push_back(loops_[l].vertex);
			l = loops_[l].next;
			for (std::size_t passed = 0; inside(l) && good; ++passed)
			{
				l = loops_[loops_[l].radialNext].next;
				good = passed <= all;
			}
			if (l == start)
				break;
			good = good && loops.size() < outside;
		}
		for (auto f : faces)
			faceFlags_[f] &= ~Marked;
		if (!good || loops.size() != outside || !Distinct(std::span<const std::uint32_t>(vertices)))
			return None;
		const auto gap = std::ranges::find(vertices, without) - vertices.begin();
		const bool gone = gap != std::ssize(vertices);
		if (loops.size() - gone < 3)
			return None;

		std::vector<std::uint32_t> touched, inner;
		auto onOutline = loops;
		std::ranges::sort(onOutline);
		for (auto f : faces)
		{
			for (auto l : FaceLoops(f))
			{
				touched.push_back(loops_[l].vertex);
				if (!Has(onOutline, l))
					inner.push_back(l);
			}
		}
		for (auto l : inner)
		{
			const auto e = loops_[l].edge;
			DropLoop(l);
			if (IsWire(e))
				DropEdge(e);
		}
		if (gone)
		{
			const auto at = loops[gap], before = loops[(gap + loops.size() - 1) % loops.size()];
			const auto from = loops_[before].edge, to = loops_[at].edge;
			const auto e = AddEdge(loops_[before].vertex, vertices[(gap + 1) % vertices.size()], from);
			DropLoop(at);
			UnlinkLoop(before);
			LinkLoop(before, e);
			for (auto old : {from, to})
			{
				if (IsWire(old))
					DropEdge(old);
			}
			loops.erase(loops.begin() + gap);
			vertices.erase(vertices.begin() + gap);
		}
		const auto joined = faces[0];
		for (auto f : faces.subspan(1))
		{
			faces_[f] = {None, 0};
			DropFace(f);
		}
		for (std::size_t i = 0; i < loops.size(); ++i)
		{
			const auto next = loops[(i + 1) % loops.size()];
			loops_[loops[i]].face = joined;
			loops_[loops[i]].next = next;
			loops_[next].previous = loops[i];
		}
		faces_[joined] = {loops[0], static_cast<std::uint32_t>(loops.size())};
		for (auto v : touched)
			DropLoose(v);
		if (const auto same = FindFace(vertices, joined); same != None)
		{
			RemoveFace(joined);
			return same;
		}
		return joined;
	}

	std::uint32_t EditMesh::JoinFaces(std::uint32_t e)
	{
		if (!HasEdge(e) || !IsManifold(e))
			return None;
		const auto l = edges_[e].loop, across = loops_[l].radialNext;
		const std::array faces{loops_[l].face, loops_[across].face};
		const bool turn = !IsContinuous(e);
		if (turn)
			Flip(faces[1]);
		const auto joined = JoinRegion(faces, None);
		if (joined == None && turn)
			Flip(faces[1]);
		return joined;
	}

	std::uint32_t EditMesh::JoinEdges(std::uint32_t v)
	{
		if (!HasVertex(v) || VertexEdgeCount(v, 3) != 2)
			return None;
		const auto kept = vertices_[v], gone = NextEdge(kept, v);
		const auto from = OtherVertex(kept, v), to = OtherVertex(gone, v);
		std::vector<std::uint32_t> loops;
		for (auto l : VertexLoops(v))
			loops.push_back(l);
		for (auto l : loops)
		{
			const auto f = loops_[l].face;
			if (faces_[f].size == 3)
			{
				RemoveFace(f);
				continue;
			}
			const auto before = loops_[l].previous, next = loops_[l].next;
			DropLoop(l);
			if (loops_[before].edge != kept)
			{
				UnlinkLoop(before);
				LinkLoop(before, kept);
			}
			loops_[before].next = next;
			loops_[next].previous = before;
			if (faces_[f].loop == l)
				faces_[f].loop = next;
			--faces_[f].size;
		}
		DropEdge(gone);
		auto result = FindEdge(from, to);
		if (result == None)
		{
			MoveEdge(kept, v, to);
			result = kept;
		}
		else
		{
			MoveLoops(kept, result);
			DropEdge(kept);
		}
		DropVertex(v);
		return result;
	}

	bool EditMesh::DissolveVertex(std::uint32_t v)
	{
		if (!HasVertex(v))
			return false;
		const auto edges = VertexEdgeCount(v, 3);
		if (edges < 2)
		{
			RemoveVertex(v);
			return true;
		}
		if (edges == 2)
			return JoinEdges(v) != None;
		if (!IsVertexManifold(v))
			return false;
		std::vector<std::uint32_t> faces;
		for (auto f : VertexFaces(v))
			faces.push_back(f);
		std::ranges::sort(faces);
		const auto flipped = Agree(faces);
		if (JoinRegion(faces, v) != None)
			return true;
		for (auto f : flipped)
			Flip(f);
		return false;
	}

	// One that has two edges left, unless a triangle would go with it
	void EditMesh::TakeOut(std::uint32_t v)
	{
		if (HasVertex(v) && VertexEdgeCount(v, 3) == 2 && std::ranges::none_of(VertexFaces(v), [&](std::uint32_t f) { return faces_[f].size <= 3; }))
			JoinEdges(v);
	}

	bool EditMesh::DissolveEdge(std::uint32_t e, bool vertices)
	{
		if (!HasEdge(e) || !IsManifold(e))
			return false;
		const auto [a, b] = edges_[e].vertices;
		// two triangles stay a quad
		const bool triangles = std::ranges::all_of(EdgeFaces(e), [&](std::uint32_t f) { return faces_[f].size == 3; });
		if (JoinFaces(e) == None)
			return false;
		if (vertices && !triangles)
		{
			TakeOut(a);
			TakeOut(b);
		}
		return true;
	}

	std::vector<std::uint32_t> EditMesh::DissolveFaces(std::span<const std::uint32_t> faces, bool vertices)
	{
		std::vector<std::vector<std::uint32_t>> parts;
		for (auto f : faces)
		{
			if (HasFace(f))
				faceFlags_[f] |= Marked;
		}
		std::vector<std::uint32_t> all(faces.begin(), faces.end());
		Tidy(all);
		for (auto start : all)
		{
			if (!HasFace(start) || !(faceFlags_[start] & Marked))
				continue;
			auto& part = parts.emplace_back();
			part.push_back(start);
			faceFlags_[start] &= ~Marked;
			for (std::size_t i = 0; i < part.size(); ++i)
			{
				for (auto l : FaceLoops(part[i]))
				{
					const auto other = loops_[loops_[l].radialNext].face;
					if (IsManifold(loops_[l].edge) && (faceFlags_[other] & Marked))
					{
						faceFlags_[other] &= ~Marked;
						part.push_back(other);
					}
				}
			}
		}
		std::vector<std::uint32_t> joined;
		for (const auto& part : parts)
		{
			if (part.size() < 2)
				continue;
			std::vector<std::uint32_t> corners;
			if (vertices)
			{
				for (auto f : part)
				{
					for (auto v : FaceVertices(f))
					{
						if (VertexEdgeCount(v, 3) > 2)
							corners.push_back(v);
					}
				}
				Tidy(corners);
			}
			const auto flipped = Agree(part);
			const auto f = JoinRegion(part, None);
			if (f == None)
			{
				for (auto turned : flipped)
					Flip(turned);
				continue;
			}
			joined.push_back(f);
			for (auto v : corners)
				TakeOut(v);
		}
		return joined;
	}

	bool EditMesh::CollapseEdge(std::uint32_t e, std::uint32_t keep)
	{
		if (!HasEdge(e) || (edges_[e].vertices[0] != keep && edges_[e].vertices[1] != keep))
			return false;
		const std::pair pair{OtherVertex(e, keep), keep};
		Weld({&pair, 1});
		return true;
	}

	void EditMesh::Weld(std::span<const std::pair<std::uint32_t, std::uint32_t>> pairs)
	{
		std::unordered_map<std::uint32_t, std::uint32_t> targets;
		auto target = [&](std::uint32_t v) {
			auto end = v;
			for (auto found = targets.find(end); found != targets.end(); found = targets.find(end))
				end = found->second;
			while (v != end)
				v = std::exchange(targets[v], end);
			return end;
		};
		std::vector<std::uint32_t> moved;
		for (const auto& [from, to] : pairs)
		{
			if (!HasVertex(from) || !HasVertex(to) || targets.contains(from))
				continue;
			const auto end = target(to);
			if (end == from)
				continue;
			targets[from] = end;
			moved.push_back(from);
		}
		if (moved.empty())
			return;

		std::vector<std::uint32_t> faces;
		for (auto v : moved)
		{
			for (auto f : VertexFaces(v))
				faces.push_back(f);
		}
		Tidy(faces);

		// those with a vertex twice are taken apart, and made again when the edges have moved
		struct Part
		{
			std::vector<std::uint32_t> vertices;
			std::vector<Float2> uvs;
		};
		struct Broken
		{
			std::uint32_t face;
			std::vector<Part> parts;
		};
		std::vector<Broken> broken;
		std::vector<std::uint32_t> twins;
		std::vector<std::uint32_t> vertices;
		auto verticesOf = [&](std::uint32_t f) {
			vertices.clear();
			for (auto v : FaceVertices(f))
				vertices.push_back(v);
		};
		for (auto f : faces)
		{
			verticesOf(f);
			if (FindFace(vertices, f) != None)
				twins.push_back(f);
			for (auto& v : vertices)
				v = target(v);
			if (Distinct(std::span<const std::uint32_t>(vertices)))
				continue;
			auto& [face, parts] = broken.emplace_back();
			face = f;
			Part open;
			auto close = [&](std::size_t from) {
				if (open.vertices.size() - from >= 3)
					parts.push_back({{open.vertices.begin() + from, open.vertices.end()}, {open.uvs.begin() + from, open.uvs.end()}});
				open.vertices.resize(from);
				open.uvs.resize(from);
			};
			for (auto l : FaceLoops(f))
			{
				const auto v = target(loops_[l].vertex);
				if (const auto same = std::ranges::find(open.vertices, v); same != open.vertices.end())
					close(same - open.vertices.begin());
				open.vertices.push_back(v);
				open.uvs.push_back(Uv(l));
			}
			close(0);
		}
		for (const auto& [f, parts] : broken)
			DropLoops(f);

		std::vector<std::uint32_t> loops;
		for (auto v : moved)
		{
			const auto to = target(v);
			loops.clear();
			for (auto l : VertexLoops(v))
				loops.push_back(l);
			for (auto l : loops)
				loops_[l].vertex = to;
			while (vertices_[v] != None)
			{
				const auto e = vertices_[v], other = OtherVertex(e, v);
				if (other == to)
				{
					DropEdge(e);
					continue;
				}
				const auto there = FindEdge(to, other);
				if (there == None)
					MoveEdge(e, v, to);
				else
				{
					MoveLoops(e, there);
					DropEdge(e);
				}
			}
			DropVertex(v);
		}
		for (const auto& [f, parts] : broken)
		{
			if (parts.empty())
			{
				DropFace(f);
				continue;
			}
			for (const auto& part : parts)
			{
				const auto face = &part == &parts[0] ? f : NewFace(f);
				if (face != f)
					faces.push_back(face);
				FillFace(face, part.vertices, part.uvs);
			}
		}

		// one that already had another like it keeps it
		std::ranges::sort(faces, std::greater());
		for (auto f : faces)
		{
			if (!HasFace(f) || Has(twins, f))
				continue;
			verticesOf(f);
			if (FindFace(vertices, f) != None)
				RemoveFace(f);
		}
	}

	void EditMesh::Flip(std::uint32_t f)
	{
		if (!HasFace(f))
			return;
		same_ = false;
		std::vector<std::uint32_t> numbers;
		std::vector<Loop> before;
		for (auto l : FaceLoops(f))
		{
			numbers.push_back(l);
			before.push_back(loops_[l]);
		}
		// each takes the place of the one before it round that one's edge
		for (std::size_t i = 0; i < numbers.size(); ++i)
		{
			const auto l = numbers[i];
			const std::size_t from = i ? i - 1 : numbers.size() - 1;
			const auto old = numbers[from];
			const auto& place = before[from];
			auto& loop = loops_[l];
			loop.edge = place.edge;
			loop.next = before[i].previous;
			loop.previous = before[i].next;
			if (place.radialNext == old)
				loop.radialNext = loop.radialPrevious = l;
			else
			{
				loop.radialNext = place.radialNext;
				loop.radialPrevious = place.radialPrevious;
				loops_[place.radialNext].radialPrevious = l;
				loops_[place.radialPrevious].radialNext = l;
			}
			if (edges_[place.edge].loop == old)
				edges_[place.edge].loop = l;
		}
	}

	// Copies and coming apart

	namespace
	{
		/// What each of some numbers in order became
		class Became
		{
		public:
			Became(const std::vector<std::uint32_t>& from, const std::vector<std::uint32_t>& to, std::size_t end) : from_(from), to_(to)
			{
				if (from.size() * 8 < end)
					return;
				all_.assign(end, None);
				for (std::size_t i = 0; i < from.size(); ++i)
					all_[from[i]] = to[i];
			}
			std::uint32_t operator()(std::uint32_t i) const { return all_.empty() ? to_[std::ranges::lower_bound(from_, i) - from_.begin()] : all_[i]; }

		private:
			const std::vector<std::uint32_t>&from_, &to_;
			std::vector<std::uint32_t> all_;
		};
	}

	EditMesh::Copies EditMesh::Duplicate(const Elements& what)
	{
		Copies copies;
		auto& [from, to] = copies;
		std::ranges::copy_if(what.faces, std::back_inserter(from.faces), [&](std::uint32_t f) { return HasFace(f); });
		std::ranges::copy_if(what.edges, std::back_inserter(from.edges), [&](std::uint32_t e) { return HasEdge(e); });
		std::ranges::copy_if(what.vertices, std::back_inserter(from.vertices), [&](std::uint32_t v) { return HasVertex(v); });
		Tidy(from.faces);
		for (auto f : from.faces)
		{
			for (auto e : FaceEdges(f))
				from.edges.push_back(e);
		}
		Tidy(from.edges);
		for (auto e : from.edges)
			from.vertices.insert(from.vertices.end(), {edges_[e].vertices[0], edges_[e].vertices[1]});
		Tidy(from.vertices);

		const auto end = VertexEnd();
		for (auto v : from.vertices)
			to.vertices.push_back(AddVertex(Position(v), v));
		const Became became(from.vertices, to.vertices, end);
		for (auto e : from.edges)
			to.edges.push_back(AddEdge(became(edges_[e].vertices[0]), became(edges_[e].vertices[1]), e));
		std::vector<std::uint32_t> vertices;
		std::vector<Float2> uvs;
		for (auto f : from.faces)
		{
			vertices.clear();
			uvs.clear();
			for (auto l : FaceLoops(f))
			{
				vertices.push_back(became(loops_[l].vertex));
				uvs.push_back(Uv(l));
			}
			const auto copy = NewFace(f);
			FillFace(copy, vertices, uvs);
			to.faces.push_back(copy);
		}
		return copies;
	}

	std::uint32_t EditMesh::DetachLoops(std::uint32_t v, std::span<const std::uint32_t> loops)
	{
		if (!HasVertex(v))
			return None;
		std::vector<std::uint32_t> taken;
		std::ranges::copy_if(loops, std::back_inserter(taken), [&](std::uint32_t l) { return HasLoop(l) && loops_[l].vertex == v; });
		Tidy(taken);
		if (taken.empty() || (taken.size() == VertexFaceCount(v) && std::ranges::none_of(VertexEdges(v), [&](std::uint32_t e) { return IsWire(e); })))
			return None;
		std::vector<std::uint32_t> edges;
		for (auto l : taken)
			edges.insert(edges.end(), {loops_[l].edge, loops_[loops_[l].previous].edge});
		Tidy(edges);

		const auto added = AddVertex(Position(v), v);
		std::vector<std::uint32_t> along;
		for (auto e : edges)
		{
			along.clear();
			bool others = false;
			for (auto l : EdgeLoops(e))
			{
				if (Has(taken, loops_[l].vertex == v ? l : loops_[l].next))
					along.push_back(l);
				else
					others = true;
			}
			if (!others)
			{
				MoveEdge(e, v, added);
				continue;
			}
			const auto own = AddEdge(added, OtherVertex(e, v), e);
			for (auto l : along)
			{
				UnlinkLoop(l);
				LinkLoop(l, own);
			}
		}
		for (auto l : taken)
			loops_[l].vertex = added;
		return added;
	}

	std::vector<std::pair<std::uint32_t, std::uint32_t>> EditMesh::Detach(std::span<const std::uint32_t> faces)
	{
		std::vector<std::uint32_t> vertices;
		for (auto f : faces)
		{
			if (!HasFace(f))
				continue;
			faceFlags_[f] |= Marked;
			for (auto v : FaceVertices(f))
				vertices.push_back(v);
		}
		Tidy(vertices);
		std::vector<std::pair<std::uint32_t, std::uint32_t>> split;
		std::vector<std::uint32_t> loops;
		for (auto v : vertices)
		{
			loops.clear();
			for (auto l : VertexLoops(v))
			{
				if (faceFlags_[loops_[l].face] & Marked)
					loops.push_back(l);
			}
			if (const auto added = DetachLoops(v, loops); added != None)
				split.push_back({v, added});
		}
		for (auto f : faces)
		{
			if (HasFace(f))
				faceFlags_[f] &= ~Marked;
		}
		return split;
	}

	std::vector<std::pair<std::uint32_t, std::uint32_t>> EditMesh::SplitEdges(std::span<const std::uint32_t> edges)
	{
		std::vector<std::uint32_t> vertices;
		for (auto e : edges)
		{
			if (!HasEdge(e))
				continue;
			edgeFlags_[e] |= Marked;
			vertices.insert(vertices.end(), {edges_[e].vertices[0], edges_[e].vertices[1]});
		}
		Tidy(vertices);
		std::vector<std::pair<std::uint32_t, std::uint32_t>> split;
		for (auto v : vertices)
		{
			std::vector<std::uint32_t> loops;
			for (auto l : VertexLoops(v))
				loops.push_back(l);
			std::ranges::sort(loops);
			std::vector<bool> seen(loops.size());
			std::vector<std::vector<std::uint32_t>> fans;
			for (std::size_t start = 0; start < loops.size(); ++start)
			{
				if (seen[start])
					continue;
				seen[start] = true;
				auto& fan = fans.emplace_back(1, loops[start]);
				for (std::size_t i = 0; i < fan.size(); ++i)
				{
					for (auto e : {loops_[fan[i]].edge, loops_[loops_[fan[i]].previous].edge})
					{
						if (edgeFlags_[e] & Marked)
							continue;
						for (auto l : EdgeLoops(e))
						{
							const auto corner = loops_[l].vertex == v ? l : loops_[l].next;
							const auto place = std::ranges::lower_bound(loops, corner) - loops.begin();
							if (!seen[place])
							{
								seen[place] = true;
								fan.push_back(corner);
							}
						}
					}
				}
			}
			for (std::size_t i = 1; i < fans.size(); ++i)
				split.push_back({v, DetachLoops(v, fans[i])});
		}
		for (const auto& [v, added] : split)
			vertices.push_back(added);
		for (auto v : vertices)
		{
			for (auto e : VertexEdges(v))
				edgeFlags_[e] &= ~Marked;
		}
		return split;
	}

	std::string EditMesh::Check() const
	{
		auto at = [](const char* what, std::size_t i) { return std::string(what) + " " + std::to_string(i); };
		if (vertexFlags_.Size() != vertices_.Size() || edgeFlags_.Size() != edges_.Size() || faceFlags_.Size() != faces_.Size())
			return "flags don't match";
		if (data_.positions.size() != vertices_.Size())
			return "positions don't match";
		auto fits = [](const auto& array, std::size_t count) { return array.empty() || array.size() == count; };
		if (!fits(data_.colours, VertexEnd()) || !fits(data_.blends, VertexEnd()) || !fits(data_.hiddenVertices, VertexEnd()) ||
			!std::ranges::all_of(data_.groups, [&](const auto& group) { return fits(group.weights, VertexEnd()); }))
			return "a vertex attribute doesn't match";
		if (!fits(data_.faceMaterials, FaceEnd()) || !fits(data_.faceMappings, FaceEnd()) || !fits(data_.lightmapScales, FaceEnd()) ||
			!fits(data_.smoothingGroups, FaceEnd()) || !fits(data_.hiddenFaces, FaceEnd()))
			return "a face attribute doesn't match";
		if (!fits(data_.uvs, LoopEnd()))
			return "uvs don't match";

		std::uint32_t vertices = 0, edges = 0, faces = 0, loops = 0;
		for (std::uint32_t v = 0; v < VertexEnd(); ++v)
		{
			if (vertexFlags_[v] & ~(Live | Selected))
				return at("a mark left on vertex", v);
			vertices += HasVertex(v);
			if (HasVertex(v) ? vertices_[v] != None && !HasEdge(vertices_[v]) : vertices_[v] != None || vertexFlags_[v])
				return at("a removed edge at vertex", v);
		}
		for (std::uint32_t e = 0; e < EdgeEnd(); ++e)
		{
			if (edgeFlags_[e] & ~(Live | Selected))
				return at("a mark left on edge", e);
			if (!HasEdge(e))
			{
				if (edgeFlags_[e])
					return at("removed but selected edge", e);
				continue;
			}
			++edges;
			const auto& edge = edges_[e];
			if (edge.vertices[0] == edge.vertices[1] || !HasVertex(edge.vertices[0]) || !HasVertex(edge.vertices[1]))
				return at("wrong vertices of edge", e);
			for (int end : {0, 1})
			{
				const auto v = edge.vertices[end], next = edge.next[end], previous = edge.previous[end];
				if (vertices_[v] == None || !HasEdge(next) || !HasEdge(previous))
					return at("wrong links of edge", e);
				const auto &after = edges_[next], &before = edges_[previous];
				if (after.vertices[after.End(v)] != v || after.previous[after.End(v)] != e || before.vertices[before.End(v)] != v || before.next[before.End(v)] != e)
					return at("wrong links of edge", e);
			}
			if (edge.loop != None && (!HasLoop(edge.loop) || loops_[edge.loop].edge != e))
				return at("wrong loop of edge", e);
		}
		for (std::uint32_t l = 0; l < LoopEnd(); ++l)
		{
			if (!HasLoop(l))
				continue;
			++loops;
			const auto& loop = loops_[l];
			if (!HasFace(loop.face) || !HasVertex(loop.vertex) || !HasEdge(loop.edge) || !HasLoop(loop.next) || !HasLoop(loop.previous) ||
				!HasLoop(loop.radialNext) || !HasLoop(loop.radialPrevious))
				return at("something removed at loop", l);
			if (loops_[loop.next].previous != l || loops_[loop.previous].next != l || loops_[loop.next].face != loop.face)
				return at("wrong links in the face of loop", l);
			if (loops_[loop.radialNext].radialPrevious != l || loops_[loop.radialPrevious].radialNext != l || loops_[loop.radialNext].edge != loop.edge)
				return at("wrong links round the edge of loop", l);
			const auto& edge = edges_[loop.edge];
			const auto& next = loops_[loop.next];
			if (!(edge.vertices[0] == loop.vertex && edge.vertices[1] == next.vertex) && !(edge.vertices[1] == loop.vertex && edge.vertices[0] == next.vertex))
				return at("wrong edge of loop", l);
		}
		if (vertices != vertexCount_ || edges != edgeCount_ || loops != loopCount_)
			return "wrong counts";

		// the rings reach everything
		std::vector<std::uint32_t> seen(VertexEnd(), None);
		std::size_t ends = 0, along = 0, around = 0;
		for (auto v : Vertices())
		{
			for (auto e : VertexEdges(v))
			{
				const auto other = OtherVertex(e, v);
				if (seen[other] == v)
					return at("two edges with the same vertices at vertex", v);
				seen[other] = v;
				if (++ends > std::size_t(edges) * 2)
					return at("wrong ring round vertex", v);
			}
		}
		if (ends != std::size_t(edges) * 2)
			return "edges not reached from their vertices";
		for (auto e : Edges())
		{
			for ([[maybe_unused]] auto l : EdgeLoops(e))
			{
				if (++along > loops)
					return at("wrong ring round edge", e);
			}
		}
		if (along != loops)
			return "loops not reached from their edges";
		std::ranges::fill(seen, None);
		for (std::uint32_t f = 0; f < FaceEnd(); ++f)
		{
			if (faceFlags_[f] & ~(Live | Selected))
				return at("a mark left on face", f);
			if (!HasFace(f))
			{
				if (faceFlags_[f] || faces_[f].loop != None)
					return at("something left of face", f);
				continue;
			}
			++faces;
			const auto [first, size] = faces_[f];
			if (size < 3 || !HasLoop(first) || loops_[first].face != f)
				return at("wrong face", f);
			std::uint32_t count = 0;
			for (auto v : FaceVertices(f))
			{
				if (seen[v] == f)
					return at("a vertex twice in face", f);
				seen[v] = f;
				++count;
				if (++around > loops)
					break;
			}
			if (count != size)
				return at("wrong size of face", f);
		}
		if (faces != faceCount_)
			return "wrong counts";
		if (around != loops)
			return "loops not reached from their faces";
		return {};
	}
}

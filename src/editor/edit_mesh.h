#pragma once

#include "editor/runs.h"
#include "gmx/math/vector.h"

#include "hammer/hammermesh.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace gmx::editor
{
	namespace detail
	{
		/// A vector that doesn't fill what it's resized to
		template <class T>
		class Flat
		{
			static_assert(std::is_trivially_copyable_v<T>);

		public:
			Flat() = default;
			Flat(const Flat& other)
			{
				Reserve(other.size_ + other.size_ / 8);
				size_ = other.size_;
				if (size_)
					std::memcpy(values_.get(), other.values_.get(), size_ * sizeof(T));
			}
			Flat(Flat&& other) noexcept : values_(std::move(other.values_)), size_(std::exchange(other.size_, 0)), room_(std::exchange(other.room_, 0)) {}
			Flat& operator=(Flat other) noexcept
			{
				std::swap(values_, other.values_);
				std::swap(size_, other.size_);
				std::swap(room_, other.room_);
				return *this;
			}

			std::size_t Size() const { return size_; }
			T& operator[](std::size_t i) { return values_.get()[i]; }
			const T& operator[](std::size_t i) const { return values_.get()[i]; }

			void Reserve(std::size_t room)
			{
				if (room <= room_)
					return;
				auto* values = static_cast<T*>(std::realloc(values_.get(), room * sizeof(T)));
				if (!values)
					throw std::bad_alloc();
				(void)values_.release();
				values_.reset(values);
				room_ = room;
			}
			void Resize(std::size_t size)
			{
				Reserve(size);
				size_ = size;
			}
			void Add(T value)
			{
				if (size_ == room_)
					Reserve(room_ + room_ / 2 + 16);
				values_.get()[size_++] = value;
			}

		private:
			struct Free
			{
				void operator()(T* values) const { std::free(values); }
			};
			std::unique_ptr<T, Free> values_;
			std::size_t size_ = 0, room_ = 0;
		};
	}

	/// A mesh as Edit Mode's tools change it: each vertex knows its edges, each edge its faces. As Blender's BMesh, a face
	/// is a ring of loops, one a corner, each with its vertex and the edge to the next one's. Vertices, edges, faces and
	/// loops are numbers that stay the same, and aren't given to anything else, until Compact.
	/// Any number of faces can share an edge, and edges and vertices can be loose. Two edges never have the same two
	/// vertices, and a face never has a vertex twice. Two faces can have the same vertices.
	/// A change with numbers that aren't there, or that can't be, does nothing. Reading and setting values doesn't check
	class EditMesh
	{
	public:
		static constexpr std::uint32_t None = 0xFFFFFFFF;

		/// Both ways between two sets of numbers. Empty when they're the same
		struct IndexMap
		{
			std::vector<std::uint32_t> toNew, toOld;

			/// None for what's gone
			std::uint32_t New(std::uint32_t old) const { return toNew.empty() ? old : toNew[old]; }
			std::uint32_t Old(std::uint32_t now) const { return toOld.empty() ? now : toOld[now]; }
		};
		/// From this mesh's (old) to a MeshData's (new)
		struct Maps
		{
			IndexMap vertices, edges, faces;
			/// From loops
			IndexMap corners;
		};
		enum class Corners
		{
			/// One face's after another's
			InOrder,
			/// Where they were when they can be, with unused ones between them, which are None in the maps. Shares more
			Kept,
		};

		EditMesh() = default;
		/// Faces with fewer than 3 vertices, a vertex twice or one that isn't there are left out. Edges it lacks are made
		static EditMesh From(const hammermesh::MeshData& mesh, Threads threads = Threads::All);
		/// Exactly the mesh it came from when nothing changed and it had its edges. The last ones take the places of those
		/// removed, the rest keep their numbers. Shares what's the same with the mesh it came from and the last one it gave
		hammermesh::MeshData To(Maps* maps = nullptr, Corners corners = Corners::InOrder, Threads threads = Threads::All);
		/// Numbers everything as To does, for the next To to be quick
		Maps Compact(Threads threads = Threads::All);
		/// How many faces From left out
		std::uint32_t LeftOut() const { return leftOut_; }

		// How many there are
		std::uint32_t VertexCount() const { return vertexCount_; }
		std::uint32_t EdgeCount() const { return edgeCount_; }
		std::uint32_t FaceCount() const { return faceCount_; }
		std::uint32_t LoopCount() const { return loopCount_; }
		// Every number is under these
		std::uint32_t VertexEnd() const { return static_cast<std::uint32_t>(vertices_.Size()); }
		std::uint32_t EdgeEnd() const { return static_cast<std::uint32_t>(edges_.Size()); }
		std::uint32_t FaceEnd() const { return static_cast<std::uint32_t>(faces_.Size()); }
		std::uint32_t LoopEnd() const { return static_cast<std::uint32_t>(loops_.Size()); }
		bool HasVertex(std::uint32_t v) const { return v < vertices_.Size() && (vertexFlags_[v] & Live); }
		bool HasEdge(std::uint32_t e) const { return e < edges_.Size() && (edgeFlags_[e] & Live); }
		bool HasFace(std::uint32_t f) const { return f < faces_.Size() && (faceFlags_[f] & Live); }
		bool HasLoop(std::uint32_t l) const { return l < loops_.Size() && loops_[l].face != None; }

	private:
		enum Flag : std::uint8_t
		{
			Live = 1,
			Selected = 2,
			// while something's being done
			Marked = 4,
		};
		// Round each end's vertex, the other edges
		struct Edge
		{
			std::uint32_t vertices[2];
			std::uint32_t next[2];
			std::uint32_t previous[2];
			// any of its loops
			std::uint32_t loop;

			int End(std::uint32_t v) const { return vertices[1] == v; }
		};
		struct Loop
		{
			std::uint32_t vertex;
			std::uint32_t edge;
			// None for a removed one
			std::uint32_t face;
			std::uint32_t next, previous;
			// the edge's others
			std::uint32_t radialNext, radialPrevious;
		};
		struct Face
		{
			std::uint32_t loop;
			std::uint32_t size;
		};

		template <class Step>
		class Cycle
		{
		public:
			class Iterator
			{
			public:
				using value_type = std::uint32_t;
				using difference_type = std::ptrdiff_t;

				explicit Iterator(const Step& step) : step_(step) {}
				std::uint32_t operator*() const { return step_.Value(); }
				Iterator& operator++()
				{
					step_.Next();
					return *this;
				}
				Iterator operator++(int)
				{
					auto before = *this;
					step_.Next();
					return before;
				}
				bool operator==(std::default_sentinel_t) const { return step_.at == None; }

			private:
				Step step_;
			};

			explicit Cycle(const Step& step) : step_(step) {}
			Iterator begin() const { return Iterator(step_); }
			std::default_sentinel_t end() const { return {}; }

		private:
			Step step_;
		};
		struct EdgeStep
		{
			const EditMesh* mesh;
			std::uint32_t vertex, first, at;

			std::uint32_t Value() const { return at; }
			void Next()
			{
				at = mesh->NextEdge(at, vertex);
				if (at == first)
					at = None;
			}
		};
		enum class Part
		{
			Loop,
			Vertex,
			Edge,
			Face,
		};
		template <Part part>
		static std::uint32_t PartOf(const EditMesh& mesh, std::uint32_t l)
		{
			if constexpr (part == Part::Loop)
				return l;
			else if constexpr (part == Part::Vertex)
				return mesh.loops_[l].vertex;
			else if constexpr (part == Part::Edge)
				return mesh.loops_[l].edge;
			else
				return mesh.loops_[l].face;
		}
		template <Part part, std::uint32_t Loop::*link>
		struct LoopStep
		{
			const EditMesh* mesh;
			std::uint32_t first, at;

			std::uint32_t Value() const { return PartOf<part>(*mesh, at); }
			void Next()
			{
				at = mesh->loops_[at].*link;
				if (at == first)
					at = None;
			}
		};
		template <Part part>
		struct CornerStep
		{
			const EditMesh* mesh;
			std::uint32_t vertex, firstEdge, edge, at;

			CornerStep(const EditMesh* mesh, std::uint32_t vertex, std::uint32_t edge) : mesh(mesh), vertex(vertex), firstEdge(edge), edge(edge), at(None)
			{
				if (edge != None)
				{
					at = mesh->edges_[edge].loop;
					Settle();
				}
			}
			std::uint32_t Value() const { return PartOf<part>(*mesh, at); }
			void Next()
			{
				Step();
				Settle();
			}

		private:
			void Step()
			{
				at = mesh->loops_[at].radialNext;
				if (at == mesh->edges_[edge].loop)
					at = None;
			}
			// on to one that starts at the vertex
			void Settle()
			{
				for (;;)
				{
					while (at != None && mesh->loops_[at].vertex != vertex)
						Step();
					if (at != None)
						return;
					edge = mesh->NextEdge(edge, vertex);
					if (edge == firstEdge)
						return;
					at = mesh->edges_[edge].loop;
				}
			}
		};
		struct LiveStep
		{
			const detail::Flat<std::uint8_t>* flags;
			std::uint32_t at, end;

			LiveStep(const detail::Flat<std::uint8_t>* flags) : flags(flags), at(0), end(static_cast<std::uint32_t>(flags->Size())) { Settle(); }
			std::uint32_t Value() const { return at; }
			void Next()
			{
				++at;
				Settle();
			}
			void Settle()
			{
				while (at < end && !((*flags)[at] & Live))
					++at;
				if (at >= end)
					at = None;
			}
		};

	public:
		// Every one there is, in order. Those that are added meanwhile aren't in it, removing is fine
		auto Vertices() const { return Cycle(LiveStep(&vertexFlags_)); }
		auto Edges() const { return Cycle(LiveStep(&edgeFlags_)); }
		auto Faces() const { return Cycle(LiveStep(&faceFlags_)); }

		// What's round something that's there. Not for changing the mesh meanwhile
		auto VertexEdges(std::uint32_t v) const { return Cycle(EdgeStep{this, v, vertices_[v], vertices_[v]}); }
		/// Its corner in each of its faces
		auto VertexLoops(std::uint32_t v) const { return Cycle(CornerStep<Part::Loop>(this, v, vertices_[v])); }
		auto VertexFaces(std::uint32_t v) const { return Cycle(CornerStep<Part::Face>(this, v, vertices_[v])); }
		/// The loop along it in each of its faces
		auto EdgeLoops(std::uint32_t e) const { return Cycle(LoopStep<Part::Loop, &Loop::radialNext>{this, edges_[e].loop, edges_[e].loop}); }
		auto EdgeFaces(std::uint32_t e) const { return Cycle(LoopStep<Part::Face, &Loop::radialNext>{this, edges_[e].loop, edges_[e].loop}); }
		// clockwise seen from the front
		auto FaceLoops(std::uint32_t f) const { return Cycle(LoopStep<Part::Loop, &Loop::next>{this, faces_[f].loop, faces_[f].loop}); }
		auto FaceVertices(std::uint32_t f) const { return Cycle(LoopStep<Part::Vertex, &Loop::next>{this, faces_[f].loop, faces_[f].loop}); }
		auto FaceEdges(std::uint32_t f) const { return Cycle(LoopStep<Part::Edge, &Loop::next>{this, faces_[f].loop, faces_[f].loop}); }

		/// None for a loose one
		std::uint32_t VertexEdge(std::uint32_t v) const { return vertices_[v]; }
		std::uint32_t NextEdge(std::uint32_t e, std::uint32_t v) const { return edges_[e].next[edges_[e].End(v)]; }
		std::uint32_t EdgeVertex(std::uint32_t e, int end) const { return edges_[e].vertices[end]; }
		std::uint32_t OtherVertex(std::uint32_t e, std::uint32_t v) const { return edges_[e].vertices[edges_[e].vertices[0] == v]; }
		/// None for one without faces
		std::uint32_t EdgeLoop(std::uint32_t e) const { return edges_[e].loop; }
		std::uint32_t FaceLoop(std::uint32_t f) const { return faces_[f].loop; }
		std::uint32_t FaceSize(std::uint32_t f) const { return faces_[f].size; }
		std::uint32_t LoopVertex(std::uint32_t l) const { return loops_[l].vertex; }
		/// From its vertex to the next one's
		std::uint32_t LoopEdge(std::uint32_t l) const { return loops_[l].edge; }
		std::uint32_t LoopFace(std::uint32_t l) const { return loops_[l].face; }
		std::uint32_t NextLoop(std::uint32_t l) const { return loops_[l].next; }
		std::uint32_t PreviousLoop(std::uint32_t l) const { return loops_[l].previous; }
		/// The edge's next loop, itself when it's the only one
		std::uint32_t RadialLoop(std::uint32_t l) const { return loops_[l].radialNext; }

		// Up to a limit, for not counting them all
		std::uint32_t VertexEdgeCount(std::uint32_t v, std::uint32_t most = None) const;
		std::uint32_t VertexFaceCount(std::uint32_t v, std::uint32_t most = None) const;
		std::uint32_t EdgeFaceCount(std::uint32_t e, std::uint32_t most = None) const;

		/// The edge between two vertices, or None
		std::uint32_t FindEdge(std::uint32_t a, std::uint32_t b) const;
		/// The first face with exactly these vertices round it, either way, or None
		std::uint32_t FindFace(std::span<const std::uint32_t> vertices, std::uint32_t except = None) const;
		/// A vertex's loop in a face, or None
		std::uint32_t FindLoop(std::uint32_t f, std::uint32_t v) const;
		/// The edge across a quad, None in other faces
		std::uint32_t OppositeEdge(std::uint32_t f, std::uint32_t e) const;

		/// No faces
		bool IsWire(std::uint32_t e) const { return edges_[e].loop == None; }
		/// One face
		bool IsBoundary(std::uint32_t e) const { return edges_[e].loop != None && loops_[edges_[e].loop].radialNext == edges_[e].loop; }
		/// Two faces
		bool IsManifold(std::uint32_t e) const;
		/// Two faces that agree which side is the front
		bool IsContinuous(std::uint32_t e) const;
		/// Its faces are in one fan, open or closed, and it has no loose edges
		bool IsVertexManifold(std::uint32_t v) const;
		/// Has an edge with one face
		bool IsVertexBoundary(std::uint32_t v) const;

		/// The edges Alt+click selects, in order, from one end to the other. A loose edge gives all the loose ones joined to it.
		/// Hidden ones stop it
		std::vector<std::uint32_t> WalkEdgeLoop(std::uint32_t e) const;
		/// The edges Ctrl+Alt+click selects, in order, and the faces between them: as many as the edges when it's closed, else
		/// one fewer. Goes through faces with an even number of edges, or only quads
		std::vector<std::uint32_t> WalkEdgeRing(std::uint32_t e, std::vector<std::uint32_t>* faces = nullptr, bool quads = false) const;
		/// Vertices reached along edges from these, these too
		std::vector<std::uint32_t> Linked(std::span<const std::uint32_t> vertices) const;
		/// Which linked part each vertex is in, numbered from 0. None for vertices that aren't there. Returns how many
		std::uint32_t Parts(std::vector<std::uint32_t>& ofVertices) const;

		/// Out of the front, 0 0 0 for a face without an area
		math::Vector3d FaceNormal(std::uint32_t f) const;
		double FaceArea(std::uint32_t f) const;
		/// The middle of its vertices
		math::Vector3d FaceCentre(std::uint32_t f) const;
		/// Its faces' normals by their angles at it. 0 0 0 without any
		math::Vector3d VertexNormal(std::uint32_t v) const;
		/// Between its two faces in radians, 0 when flat, below 0 where they bend inwards. None without exactly two
		std::optional<double> EdgeFaceAngle(std::uint32_t e) const;
		/// Its triangles, 3 loops each, as hammermesh::Triangulate cuts them
		void Triangulate(std::uint32_t f, std::vector<std::uint32_t>& loops) const;

		math::Vector3d Position(std::uint32_t v) const
		{
			const auto& p = data_.positions[v];
			return {p.x, p.y, p.z};
		}
		void SetPosition(std::uint32_t v, const math::Vector3d& position) { data_.positions.Set(v, {position.x, position.y, position.z}); }
		hammermesh::Byte4 Colour(std::uint32_t v) const { return data_.Colour(v); }
		void SetColour(std::uint32_t v, const hammermesh::Byte4& colour) { data_.SetColour(v, colour); }
		hammermesh::Byte4 Blend(std::uint32_t v) const { return data_.Blend(v); }
		void SetBlend(std::uint32_t v, const hammermesh::Byte4& blend) { data_.SetBlend(v, blend); }
		bool VertexHidden(std::uint32_t v) const { return data_.VertexHidden(v); }
		void SetVertexHidden(std::uint32_t v, bool hidden) { data_.SetVertexHidden(v, hidden); }
		/// Either end is
		bool EdgeHidden(std::uint32_t e) const { return VertexHidden(edges_[e].vertices[0]) || VertexHidden(edges_[e].vertices[1]); }
		std::size_t GroupCount() const { return data_.groups.size(); }
		const std::string& GroupName(std::size_t group) const { return data_.groups[group].name; }
		float Weight(std::size_t group, std::uint32_t v) const { return data_.Weight(data_.groups[group], v); }
		void SetWeight(std::size_t group, std::uint32_t v, float weight) { data_.SetWeight(data_.groups[group], v, weight); }

		const std::vector<std::string>& Materials() const { return data_.materials; }
		/// The one it has by that name, or a new one
		std::uint32_t AddMaterial(const std::string& name);
		std::uint32_t Material(std::uint32_t f) const { return data_.Material(f); }
		void SetMaterial(std::uint32_t f, std::uint32_t material) { data_.Put(data_.faceMaterials, FaceEnd(), f, material, 0u); }
		const hammermesh::FaceMapping& Mapping(std::uint32_t f) const { return data_.Mapping(f); }
		void SetMapping(std::uint32_t f, const hammermesh::FaceMapping& mapping) { data_.Put(data_.faceMappings, FaceEnd(), f, mapping, data_.defaultMapping); }
		std::int32_t LightmapScale(std::uint32_t f) const { return data_.LightmapScale(f); }
		void SetLightmapScale(std::uint32_t f, std::int32_t scale)
		{
			data_.Put(data_.lightmapScales, FaceEnd(), f, scale, hammermesh::DefaultLightmapScale);
		}
		std::uint32_t Smoothing(std::uint32_t f) const { return data_.Smoothing(f); }
		void SetSmoothing(std::uint32_t f, std::uint32_t groups) { data_.Put(data_.smoothingGroups, FaceEnd(), f, groups, 0u); }
		bool FaceHidden(std::uint32_t f) const { return data_.FaceHidden(f); }
		void SetFaceHidden(std::uint32_t f, bool hidden) { data_.Put(data_.hiddenFaces, FaceEnd(), f, std::uint8_t(hidden), std::uint8_t(0)); }
		hammermesh::Float2 Uv(std::uint32_t l) const { return data_.Uv(l); }
		void SetUv(std::uint32_t l, const hammermesh::Float2& uv) { data_.Put(data_.uvs, LoopEnd(), l, uv, hammermesh::Float2{}); }

		// Selection isn't in a MeshData. What's made like something is selected as it is
		bool VertexSelected(std::uint32_t v) const { return vertexFlags_[v] & Selected; }
		bool EdgeSelected(std::uint32_t e) const { return edgeFlags_[e] & Selected; }
		bool FaceSelected(std::uint32_t f) const { return faceFlags_[f] & Selected; }
		void SelectVertex(std::uint32_t v, bool selected) { Set(vertexFlags_[v], selected); }
		void SelectEdge(std::uint32_t e, bool selected) { Set(edgeFlags_[e], selected); }
		void SelectFace(std::uint32_t f, bool selected) { Set(faceFlags_[f], selected); }
		void SelectNone();
		void SelectAll();
		enum class SelectMode
		{
			Vertices,
			Edges,
			Faces,
		};
		/// The other kinds' selection made from one's, as Blender's select modes have it
		void FlushSelection(SelectMode mode);

		struct Weighted
		{
			std::uint32_t index;
			double weight;
		};
		/// How much each corner counts at a point in a face, adding up to 1 (mean value coordinates, on the face's plane).
		/// Outside it they carry on. Along the nearest edge for a face without an area
		void Weights(std::uint32_t f, const math::Vector3d& point, std::vector<Weighted>& loops) const;
		/// The same for corners that aren't a face's, one weight each
		static void Weights(std::span<const math::Vector3d> corners, const math::Vector3d& normal, const math::Vector3d& point, std::span<double> weights);
		hammermesh::Float2 UvAt(std::uint32_t f, const math::Vector3d& point) const;
		/// Colour, blend and group weights from several vertices, whose weights add up to 1
		void MixVertex(std::uint32_t v, std::span<const Weighted> vertices);
		/// The same from a face's vertices, at where the vertex is
		void MixVertexIn(std::uint32_t v, std::uint32_t f);
		/// All but the position
		void CopyVertex(std::uint32_t from, std::uint32_t to);
		/// All but its corners' uv
		void CopyFace(std::uint32_t from, std::uint32_t to);

		/// Everything but the position from another
		std::uint32_t AddVertex(const math::Vector3d& position, std::uint32_t like = None);
		/// The one that's there when two vertices have one. None for a vertex with itself
		std::uint32_t AddEdge(std::uint32_t a, std::uint32_t b, std::uint32_t like = None);
		/// With the edges it needs, clockwise seen from the front. Each corner's uv is that of a loop, none given or None for 0 0.
		/// None for fewer than 3 vertices or one twice. Doesn't look whether there's one with these vertices
		std::uint32_t AddFace(std::span<const std::uint32_t> vertices, std::uint32_t like = None, std::span<const std::uint32_t> uvs = {});

		/// Its edges and vertices stay
		void RemoveFace(std::uint32_t f);
		/// With its faces. Its vertices stay
		void RemoveEdge(std::uint32_t e);
		/// With its edges and faces
		void RemoveVertex(std::uint32_t v);

		struct Elements
		{
			std::vector<std::uint32_t> vertices, edges, faces;
		};
		/// Blender's Delete menu
		enum class Removal
		{
			/// The vertices with their edges and faces
			Vertices,
			/// The edges with their faces, and the vertices that leaves loose
			Edges,
			/// The faces, and the edges and vertices that leaves loose
			Faces,
			/// The edges and faces, the edges with their faces
			OnlyEdgesAndFaces,
			OnlyFaces,
		};
		void Remove(const Elements& what, Removal removal);

		struct EdgeSplit
		{
			std::uint32_t vertex = None;
			/// From the new vertex to the far end
			std::uint32_t edge = None;
		};
		/// A new vertex on an edge, t from 0 to 1 of the way from one of its vertices, with everything between that of the ends.
		/// The edge stays between that vertex and the new one. The new one can be right on an end
		EdgeSplit SplitEdge(std::uint32_t e, std::uint32_t from, double t);

		struct FaceSplit
		{
			/// With the corners from a to b
			std::uint32_t face = None;
			/// The first edge from a
			std::uint32_t edge = None;
		};
		/// A face cut in two between two of its loops, along vertices in between when there are some, whose uvs come from
		/// the face. The face keeps the corners from b to a. Uses edges that are there. Nothing for loops of different faces, next to
		/// each other with nothing in between, or when a vertex in between is in the face
		FaceSplit SplitFace(std::uint32_t a, std::uint32_t b, std::span<const std::uint32_t> between = {});
		/// A face cut along loose edges in it, all its parts returned, the face the first. Edges have to end on its vertices or each
		/// other. A closed cut inside gets edges to the outline. Those that end nowhere stay loose. Its loops are new ones.
		/// Nothing when that doesn't divide it, or edges cross or are outside it
		std::vector<std::uint32_t> CutFace(std::uint32_t f, std::span<const std::uint32_t> edges);

		/// An edge's two faces made one, over all the edges in a row they share. The edges go, and vertices that leaves loose.
		/// The second is turned round when they don't agree on the front. Returns the face, the first loop's. When there's one with
		/// the same vertices, that. None when it doesn't have two faces or they'd touch themselves elsewhere
		std::uint32_t JoinFaces(std::uint32_t e);
		/// A vertex with exactly two edges taken out, the edges made one. Triangles there are removed. Returns the edge
		std::uint32_t JoinEdges(std::uint32_t v);
		/// As Blender's, one vertex, edge or lot of faces. False when it can't be, with nothing changed.
		/// A vertex: its faces made one without it. One with two edges as JoinEdges, one with fewer is removed
		bool DissolveVertex(std::uint32_t v);
		/// The edge's faces made one, and its vertices taken out where two edges are left
		bool DissolveEdge(std::uint32_t e, bool vertices = true);
		/// Each part of the faces joined by edges made one face, the faces returned. Parts with holes, or touching themselves,
		/// stay. With vertices, those that come to have two edges are taken out
		std::vector<std::uint32_t> DissolveFaces(std::span<const std::uint32_t> faces, bool vertices = false);

		/// An edge's other vertex put on the one to keep, as Weld does. False for a vertex that isn't its
		bool CollapseEdge(std::uint32_t e, std::uint32_t keep);
		/// Vertices put on others (from, to), over several steps too. The ones they're put on stay where they are. A face that comes
		/// to have a vertex twice is cut there, and parts with fewer than 3 are removed, their edges stay. Edges that
		/// come to be the same are made one, and of changed faces with the same vertices one stays. Of a ring the last pair is left out
		void Weld(std::span<const std::pair<std::uint32_t, std::uint32_t>> pairs);

		/// Turned round, its loops keep their vertices and uvs
		void Flip(std::uint32_t f);

		/// Copies with the edges and vertices they need, joined to each other as these are and to nothing else. Which of
		/// each (from) became which (to), in the same places
		struct Copies
		{
			Elements from, to;
		};
		Copies Duplicate(const Elements& what);
		/// Faces taken off the others, with vertices and edges of their own where they shared them. Returns the vertices that
		/// were shared with their new ones
		std::vector<std::pair<std::uint32_t, std::uint32_t>> Detach(std::span<const std::uint32_t> faces);
		/// Loops of a vertex given a new one, with new edges where an edge has other faces. Returns it, None when they're all there
		/// is at the vertex
		std::uint32_t DetachLoops(std::uint32_t v, std::span<const std::uint32_t> loops);
		/// Faces come apart along these edges, as Blender's Edge Split. An edge opens at an end where the faces round it fall
		/// into parts. Returns the vertices with their new ones
		std::vector<std::pair<std::uint32_t, std::uint32_t>> SplitEdges(std::span<const std::uint32_t> edges);

		/// The first thing that's wrong, empty when all's right. Goes through everything
		std::string Check() const;

	private:
		static void Set(std::uint8_t& flags, bool selected) { flags = static_cast<std::uint8_t>(selected ? flags | Selected : flags & ~Selected); }

		// links only
		void LinkEdge(std::uint32_t e, int end);
		void UnlinkEdge(std::uint32_t e, int end);
		void LinkLoop(std::uint32_t l, std::uint32_t e);
		void UnlinkLoop(std::uint32_t l);
		void MoveLoops(std::uint32_t from, std::uint32_t to);
		void MoveEdge(std::uint32_t e, std::uint32_t from, std::uint32_t to);

		std::uint32_t NewLoop(std::uint32_t v, std::uint32_t f, const hammermesh::Float2& uv);
		std::uint32_t NewFace(std::uint32_t like);
		// what's still on them has to be gone already
		void DropEdge(std::uint32_t e);
		void DropVertex(std::uint32_t v);
		void DropFace(std::uint32_t f);
		void DropLoop(std::uint32_t l);
		void DropLoops(std::uint32_t f);
		void DropLoose(std::uint32_t v);
		void FillFace(std::uint32_t f, std::span<const std::uint32_t> vertices, std::span<const hammermesh::Float2> uvs);
		// the face's other loop with an edge at the vertex
		std::uint32_t AcrossCorner(std::uint32_t l, std::uint32_t v) const;
		math::Vector3d AreaNormal(std::uint32_t f) const;
		// faces turned round to agree with the first, those that were
		std::vector<std::uint32_t> Agree(std::span<const std::uint32_t> faces);
		std::uint32_t JoinRegion(std::span<const std::uint32_t> faces, std::uint32_t without);
		void TakeOut(std::uint32_t v);

		// any of its edges
		detail::Flat<std::uint32_t> vertices_;
		detail::Flat<Edge> edges_;
		detail::Flat<Face> faces_;
		detail::Flat<Loop> loops_;
		detail::Flat<std::uint8_t> vertexFlags_, edgeFlags_, faceFlags_;
		std::uint32_t vertexCount_ = 0, edgeCount_ = 0, faceCount_ = 0, loopCount_ = 0, leftOut_ = 0;
		// Attributes by these numbers, removed ones' still there. Its edges, faces and corners aren't used
		hammermesh::MeshData data_;
		// The mesh it came from or the last one it gave
		hammermesh::MeshData last_;
		// Whether the edges and faces are still those it came from
		bool same_ = false;
	};
}

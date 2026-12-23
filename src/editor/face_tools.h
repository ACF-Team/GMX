#pragma once

#include "editor/edit_mesh.h"
#include "editor/mesh_offsets.h"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace gmx::editor
{
	/// What's selected pulled out of a mesh, with walls to where it was. Made once, then moved as often as needed
	class Extrusion
	{
	public:
		enum class Kind
		{
			/// All that's selected as one: faces, and edges and vertices without them. A sheet on its own becomes a solid
			Region,
			/// Each face on its own
			Faces,
			/// Each selected edge to a face, each vertex to an edge
			Edges,
			Vertices,
			/// Region, but what's closed gets a second shell
			Shell,
		};
		Extrusion(EditMesh mesh, Kind kind);

		/// False when there was nothing to pull out
		bool Any() const { return !moved_.empty(); }
		EditMesh& Mesh() { return mesh_; }
		/// Both from where it was. lock keeps textures where they were on the faces
		void Move(const math::Vector3d& by, bool lock);
		/// Each vertex to another place, by about as much as by
		void Move(const std::function<math::Vector3d(const math::Vector3d&)>& to, const math::Vector3d& by);
		/// Out along its normals
		void Push(double offset, bool even);

	private:
		struct Moved
		{
			std::uint32_t vertex;
			math::Vector3d from;
			/// Out by 1, and by 1 for every face
			math::Vector3d out;
			math::Vector3d even;
		};
		struct Wall
		{
			std::uint32_t face;
			/// In textures_. With own the first one is what's pulled out, not what stays
			std::uint32_t first;
			std::uint32_t count;
			bool own;
		};
		/// Turned round when it goes the other way
		struct Side
		{
			std::vector<std::uint32_t> faces;
			math::Vector3d normal;
			bool flipped = false;
		};
		struct Cap
		{
			std::uint32_t face;
			hammermesh::FaceMapping mapping;
		};

		void Lift(Kind kind);
		void LiftEdges(std::span<const std::uint32_t> edges);
		std::uint32_t TopOf(std::uint32_t v);
		std::uint32_t AddWall(std::span<const std::uint32_t> vertices, std::uint32_t like, std::vector<EdgeTexture> textures, bool own);
		void Orient(double sign, const math::Vector3d& by);
		void Dress();

		EditMesh mesh_;
		std::vector<std::uint8_t> chosen_;
		/// Where a vertex's place at the bottom and the top went, None for itself and for none yet
		std::vector<std::uint32_t> bottom_, top_;
		std::vector<std::uint32_t> caps_;
		std::vector<Cap> mapped_;
		std::vector<Moved> moved_;
		std::vector<Wall> walls_;
		std::vector<EdgeTexture> textures_;
		std::vector<Side> sides_;
	};

	/// Smaller faces inside the selected ones, with a rim round them
	class Inset
	{
	public:
		struct Options
		{
			/// Outside them instead
			bool outset = false;
			bool individual = false;
			/// The mesh's own edges get a rim too
			bool boundary = true;

			bool operator==(const Options&) const = default;
		};
		struct Shape
		{
			double thickness = 0.0;
			double depth = 0.0;
			bool even = true;
			/// Corners go along the edges there are
			bool rail = false;
		};
		Inset(EditMesh mesh, const Options& options);

		bool Any() const { return !walls_.empty(); }
		EditMesh& Mesh() { return mesh_; }
		void Set(const Shape& shape);
		/// The rim in place of the faces
		void SelectRim(bool rim);

	private:
		/// Faces round a vertex that stay together
		struct Fan
		{
			std::uint32_t vertex;
			math::Vector3d from;
			/// By 1: the same width everywhere, straight to the middle, along an edge
			math::Vector3d even, middle, rail;
			std::uint32_t copy;
		};
		struct Corner
		{
			std::uint32_t loop;
			std::uint32_t fan;
			std::uint32_t copy;
		};
		struct Wall
		{
			std::uint32_t face;
			std::uint32_t copy;
			/// The loop it was made from, on what moved
			std::uint32_t loop;
			std::uint32_t fans[2];
			math::Vector3d from, to;
		};
		struct Raised
		{
			std::uint32_t vertex;
			math::Vector3d from;
			math::Vector3d out;
			math::Vector3d even;
			std::uint32_t fan;
		};

		EditMesh mesh_;
		Options options_;
		std::vector<std::uint32_t> inside_;
		std::vector<Fan> fans_;
		std::vector<Corner> corners_;
		std::vector<Wall> walls_;
		std::vector<Raised> raised_;
		std::vector<FaceCopy> copies_;
	};

	enum class QuadCut
	{
		Beauty,
		Fixed,
		Alternate,
		Shortest,
		Longest,
	};
	enum class PolygonCut
	{
		Beauty,
		Clip,
	};
	/// Turns the edges between a flat polygon's triangles until none's smallest angle gets bigger from it. taken says which
	/// two points can't have one
	void Beautify(const std::vector<math::Vector3d>& points, const math::Vector3d& normal, std::vector<std::array<std::uint32_t, 3>>& triangles,
		const std::function<bool(std::uint32_t, std::uint32_t)>& taken);

	// All of these are for what's selected, and false when they changed nothing
	bool Triangulate(EditMesh& mesh, QuadCut quads, PolygonCut polygons);
	struct QuadLimits
	{
		/// In degrees
		double faceAngle = 40.0;
		double shapeAngle = 40.0;
		bool uvs = true;
		bool materials = true;
	};
	bool ToQuads(EditMesh& mesh, const QuadLimits& limits);
	/// A vertex in the middle of each face
	bool Poke(EditMesh& mesh, double offset, bool relative);
	bool FlipFaces(EditMesh& mesh);
	/// Fronts agree with each other and are outside
	bool Recalculate(EditMesh& mesh, bool inside);
	/// To unselected ones too with unselected. How many are gone
	std::size_t MergeByDistance(EditMesh& mesh, double distance, bool unselected);
	/// Vertices no farther than distance from each other made one, the first stays. Those to keep all do
	std::size_t MergeNear(EditMesh& mesh, std::span<const std::uint32_t> vertices, double distance, std::span<const std::uint32_t> keep = {});
	bool DeleteLoose(EditMesh& mesh, bool vertices, bool edges, bool faces);
	/// Edges without a length and faces without an area
	bool DissolveDegenerate(EditMesh& mesh, double distance);

	/// Smooth faces share this smoothing group
	constexpr std::uint32_t SmoothGroup = 1;
	enum class Shade
	{
		/// All in SmoothGroup: smooth where two of them meet
		Smooth,
		/// Each in another group than those next to it
		Flat,
		/// In none: smooth under about 25 degrees
		Auto,
	};
	bool ShadeFaces(EditMesh& mesh, Shade shade);

	/// Nothing selected but these, with their edges and vertices
	void SelectFaces(EditMesh& mesh, std::span<const std::uint32_t> faces);
	std::vector<std::uint32_t> SelectedFaces(const EditMesh& mesh);
}

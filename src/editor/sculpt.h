#pragma once

#include "editor/array_pages.h"
#include "editor/mesh_surface.h"
#include "editor/mesh_tree.h"
#include "editor/object.h"

#include "gmx/math/vector.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gmx::editor
{
	enum class BrushKind
	{
		Draw,
		ClayStrips,
		Inflate,
		Crease,
		Smooth,
		Flatten,
		Grab,
		Mask,
	};
	inline constexpr int BrushKinds = 8;

	enum class Falloff
	{
		Smooth,
		Smoother,
		Sphere,
		Root,
		Sharp,
		Linear,
		Sharper,
		InverseSquare,
		Constant,
	};
	/// 0 at a brush's edge, 1 in its middle
	double FalloffAt(Falloff falloff, double place);

	struct Brush
	{
		BrushKind kind = BrushKind::Draw;
		double strength = 0.5;
		bool subtract = false;
		/// How much each dab smooths after
		double autoSmooth = 0.0;
		Falloff falloff = Falloff::Smooth;
		/// Between dabs, in hundredths of its diameter
		double spacing = 10.0;
		/// How far around its middle it takes the surface's slope from, of its radius
		double around = 0.5;
		/// On the surface as the stroke has made it so far, not as it was before
		bool builds = false;
		/// Weaker the nearer its dabs are to each other
		bool evens = true;
		bool radiusPressure = false;
		bool strengthPressure = true;
		/// Leaves what faces away from the eye
		bool frontFaces = false;
		/// A Mask brush evens the mask out
		bool smoothsMask = false;

		static Brush Of(BrushKind kind);
		/// How big a pen's pressure makes it, of its radius
		double SizeAt(double pressure) const;
		/// How strong each dab is with others this far apart, of its spacing
		double Evenness(double apart) const;
	};

	/// One touch of a brush, in the mesh's own space
	struct Dab
	{
		math::Vector3d at;
		/// Of the face there
		math::Vector3d normal;
		math::Vector3d toEye;
		/// Since the last dab, or for Grab since the first
		math::Vector3d moved;
		/// In the world
		double radius = 1.0;
		double pressure = 1.0;
		double evenness = 1.0;
		/// Adds with a brush that subtracts, and the other way around
		bool invert = false;
	};

	/// The vertex group that has the mask, 1 for what brushes leave alone. Blender's name for it
	inline constexpr const char* MaskGroup = ".sculpt_mask";
	/// Null for none
	const hammermesh::Array<float>* MaskOf(const hammermesh::MeshData& mesh);
	/// Vertices with another mask in one of two meshes with as many
	std::vector<std::uint32_t> ChangedMask(const hammermesh::MeshData& before, const hammermesh::MeshData& after);
	/// What's hidden keeps its mask. Null when there's nothing to clear
	MeshPtr WithoutMask(const MeshPtr& mesh);
	MeshPtr WithMaskInverted(const MeshPtr& mesh);

	/// A mesh being sculpted, with what brushes need to find their way over it. A dab costs what it touches
	class SculptMesh
	{
	public:
		explicit SculptMesh(MeshPtr mesh);

		/// On to another state of it, as after an undo. False when its faces aren't the same
		bool Take(const MeshPtr& mesh);
		/// As it is. What it gave before never changes
		const MeshPtr& Mesh();

		/// The object's. False for one it can't be sculpted with
		bool SetScale(const math::Vector3d& scale);
		/// A stroke starts
		void Begin();
		/// before: as it was when the stroke started
		std::optional<MeshHit> Cast(const Ray& ray, bool before = false);
		/// How the surface around a point faces. None without a vertex there
		std::optional<math::Vector3d> NormalAt(const math::Vector3d& point, double radius, const math::Vector3d& toEye, bool before = false);
		/// mirror: on the other side of the object's origin too, along each axis
		void Do(const Brush& brush, const Dab& dab, const std::array<bool, 3>& mirror = {});

	private:
		// What a dab does in one of the tree's pieces
		struct Part
		{
			std::uint32_t piece = 0;
			std::vector<std::uint32_t> vertices;
			/// From the dab's middle, in the world's size
			std::vector<math::Vector3d> from;
			std::vector<double> factors;
			std::vector<math::Vector3d> moves;
			std::vector<float> masks;
			std::vector<std::uint32_t> fresh, stale;
			double farthest = 0.0;
		};
		struct Plane
		{
			math::Vector3d normal, middle;
		};
		// A dab on one side of the mirrors, all in the world's size but at
		struct Pass
		{
			math::Vector3d at, toEye, moved, normal, middle;
			double radius = 1.0;
			double strength = 0.0;
			bool flipped = false;
		};

		void Reset();
		void MakePieces();
		void FindStill();
		void ReadArrays();
		void RefreshNormals();
		void RefreshTree();
		void MakeNormals(std::span<const std::uint32_t> faces, Threads threads);
		math::Vector3f VertexNormal(std::uint32_t vertex) const;
		math::Vector3d At(std::uint32_t vertex, bool before) const;
		math::Vector3d NormalOf(std::uint32_t vertex, bool before) const;
		math::Vector3d Scaled(const math::Vector3d& v) const { return {v.x * scale_.x, v.y * scale_.y, v.z * scale_.z}; }
		math::Vector3d Unscaled(const math::Vector3d& v) const { return {v.x / scale_.x, v.y / scale_.y, v.z / scale_.z}; }
		std::span<const std::uint32_t> OwnedBy(std::uint32_t piece) const { return {owned_.data() + firstOwned_[piece], firstOwned_[piece + 1] - firstOwned_[piece]}; }

		/// fn(part) on several threads, once it has the vertices within reach
		template <class Fn>
		void Gather(const math::Vector3d& at, double reach, bool before, bool masked, Fn&& fn);
		std::optional<Plane> PlaneAt(const math::Vector3d& at, double radius, const math::Vector3d& toEye, bool before);
		void AddFalloff(Part& part, const Brush& brush, const Pass& pass, bool before) const;
		void AddFront(Part& part, const Brush& brush, const Pass& pass, bool before) const;
		void Work(const Brush& brush, const Pass& pass);
		void Smooth(const Brush& brush, const Pass& pass, double strength);
		void Mask(const Brush& brush, const Pass& pass);
		/// The middle of those beside it, itself when none are
		math::Vector3d Between(std::uint32_t vertex, bool before) const;
		float MaskBetween(std::uint32_t vertex) const;
		template <class Fn>
		void ForNeighbours(std::uint32_t vertex, Fn&& fn) const;
		/// Adds each part's moves
		void Move();
		void Restore();
		void Mark(Part& part, std::uint32_t vertex);
		void Collect();

		MeshPtr mesh_;
		/// The same with what was done since
		hammermesh::MeshData data_;
		bool changed_ = false;
		math::Vector3d scale_{1.0, 1.0, 1.0};
		MeshLinksPtr links_;
		MeshTreePtr tree_;
		/// How far anything went since it was made
		double slack_ = 0.0;

		ArrayPages<hammermesh::Double3> positions_;
		ArrayPages<std::uint32_t> faceFirst_, faceSize_, cornerVerts_;
		ArrayPages<float> mask_;
		std::size_t maskAt_ = 0;

		/// Outward, by face as long as twice its area, by vertex a unit long
		std::vector<math::Vector3f> faceNormals_, normals_;
		std::vector<std::uint32_t> pieceOf_;
		/// Each vertex once, in one of the pieces it's in
		std::vector<std::uint32_t> firstOwned_, owned_;
		/// Those of edges and vertices no face has
		std::unordered_multimap<std::uint32_t, std::uint32_t> loosePieces_;
		/// On an edge with one face
		std::vector<std::uint8_t> boundary_;
		/// Hidden ones. Empty for none
		std::vector<std::uint8_t> still_;

		/// What moved since the normals were made, and the pieces since the tree was
		std::vector<std::uint32_t> stale_;
		std::vector<std::uint8_t> isStale_;
		std::vector<std::uint8_t> stalePieces_;
		bool treeStale_ = false;
		std::vector<std::uint8_t> marksF_, marksV_;

		// as it was when the stroke started
		hammermesh::Array<hammermesh::Double3> beforePositions_;
		ArrayPages<hammermesh::Double3> before_;
		MeshTreePtr beforeTree_;
		std::vector<std::uint32_t> touched_;
		std::vector<std::uint8_t> isTouched_;
		/// Normals that are others since
		std::vector<std::uint32_t> savedAt_;
		std::vector<std::pair<std::uint32_t, math::Vector3f>> saved_;

		std::vector<Part> parts_;
		std::size_t partCount_ = 0;
	};
}

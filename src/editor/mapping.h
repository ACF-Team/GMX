#pragma once

#include "gmx/math/matrix.h"
#include "gmx/math/vector.h"

#include "hammer/hammermesh.h"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

// How textures lie on faces: Hammer's Face Edit Sheet, and the ways between it and uvs

namespace gmx::editor
{
	/// In texels
	struct TextureSize
	{
		double width = 512.0;
		double height = 512.0;
	};
	/// By a material's name
	using TextureSizes = std::function<TextureSize(const std::string& material)>;
	TextureSize SizeFor(const hammermesh::MeshData& mesh, std::uint32_t face, const TextureSizes& sizes);

	/// A face's mapping in the world, as the Face Edit Sheet shows it
	struct FaceTexture
	{
		std::array<math::Vector3d, 2> axes;
		std::array<double, 2> shift{};
		/// Units a texel
		std::array<double, 2> scale{0.25, 0.25};
		/// In degrees
		double rotation = 0.0;

		/// Turned from what it is to so many degrees
		void Turn(double degrees);
		/// In texels
		std::array<double, 2> At(const math::Vector3d& point) const;

		bool operator==(const FaceTexture&) const = default;
	};
	/// matrix goes from the mesh to the world
	FaceTexture TextureOf(const hammermesh::FaceMapping& mapping, const math::Matrix3x4d& matrix, const TextureSize& size);
	hammermesh::FaceMapping MappingOf(const FaceTexture& texture, const math::Matrix3x4d& matrix, const TextureSize& size);

	enum class Alignment
	{
		None,
		World,
		Face,
		Uv,
	};
	/// The axes a face looking along a normal gets
	std::array<math::Vector3d, 2> AxesFor(const math::Vector3d& normal, Alignment alignment);
	/// World when it's both
	Alignment AlignmentOf(const hammermesh::MeshData& mesh, std::uint32_t face, const math::Matrix3x4d& matrix);
	/// Whether its texture lies on the face, which one aligned to the world can too
	bool FacesItself(const hammermesh::MeshData& mesh, std::uint32_t face, const math::Matrix3x4d& matrix);

	/// Faces of a mesh in a map
	struct MappedFaces
	{
		hammermesh::MeshData& mesh;
		std::vector<std::uint32_t> faces;
		math::Matrix3x4d matrix;
	};
	/// To the world's axes or the face's, turned as they were. A texture on uvs stays where it is the first time it's aligned
	/// to the face, and Uv leaves all of them where they are
	void AlignTextures(const MappedFaces& on, Alignment to, const TextureSizes& sizes);
	/// Faces with uvs are left out
	void ChangeTextures(const MappedFaces& on, const TextureSizes& sizes, const std::function<void(FaceTexture&)>& fn);

	enum class Justify
	{
		Left,
		Right,
		Top,
		Bottom,
		Center,
		/// The whole texture once
		Fit,
	};
	/// asOne: to all of them together, else each to its own edges
	void JustifyTextures(std::span<const MappedFaces> on, Justify how, bool asOne, const TextureSizes& sizes);
}

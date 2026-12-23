#pragma once

#include "editor/curve.h"
#include "editor/id.h"
#include "editor/shared_text.h"
#include "gmx/math/vector.h"

#include "hammer/hammermesh.h"

#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <variant>
#include <vector>

namespace gmx::editor
{
	/// Keys and values, in the order they're in
	using Settings = std::vector<std::pair<SharedText, SharedText>>;

	struct Output
	{
		SharedText name;
		SharedText target;
		SharedText input;
		SharedText parameter;
		double delay = 0.0;
		/// How often it fires, -1 for always
		int times = -1;

		bool operator==(const Output&) const = default;
	};

	struct Entity
	{
		SharedText classname;
		Settings settings;
		std::vector<Output> outputs;

		bool operator==(const Entity&) const = default;
	};

	struct Placement
	{
		math::Vector3d origin;
		/// Pitch, yaw and roll in degrees, as entities have them
		math::Vector3d angles;
		math::Vector3d scale{1.0, 1.0, 1.0};

		bool operator==(const Placement&) const = default;
	};

	/// A mesh whose faces are buildings' outlines on the ground. Its edges aren't kept
	struct Buildings
	{
		hammermesh::MeshData outlines;
		hammermesh::MeshBuildings values;
	};

	/// One channel of a square of points, each base + number * step
	struct HeightTile
	{
		std::uint32_t x = 0, y = 0;
		/// hammermesh::TileChannel
		std::uint16_t channel = 0;
		float base = 0.0f, step = 0.0f;
		/// Row by row
		std::vector<std::uint16_t> numbers;

		/// As near to these values as the numbers can be. Values a tile gave come back the same
		static HeightTile Of(std::uint32_t x, std::uint32_t y, std::uint16_t channel, std::span<const float> values);
		std::size_t Size() const { return numbers.size(); }
		float operator[](std::size_t i) const { return base + static_cast<float>(numbers[i]) * step; }

		bool operator==(const HeightTile&) const = default;
	};
	/// Copies of a heightmap share the squares that are the same
	using HeightTilePtr = std::shared_ptr<const HeightTile>;

	struct HeightLayer
	{
		Settings settings;
		/// Only the ones it changes
		std::vector<HeightTilePtr> tiles;
	};

	/// Its size and spacing are its object's settings
	struct Heightmap
	{
		hammermesh::HeightGrid grid{};
		std::vector<HeightLayer> layers;
		/// All its layers put together
		std::vector<HeightTilePtr> result;
	};

	// all of them around their placement's origin
	using MeshPtr = std::shared_ptr<const hammermesh::MeshData>;
	using CurvePtr = std::shared_ptr<const Curve>;
	using HeightmapPtr = std::shared_ptr<const Heightmap>;
	using BuildingsPtr = std::shared_ptr<const Buildings>;
	/// Plants, each standing on its point
	using PlantsPtr = std::shared_ptr<const hammermesh::MeshFoliage>;
	/// Copies of a model
	using CopiesPtr = std::shared_ptr<const hammermesh::MeshInstancing>;
	using Shape = std::variant<std::monostate, MeshPtr, CurvePtr, HeightmapPtr, BuildingsPtr, PlantsPtr, CopiesPtr>;

	/// Something in a map. Never changed once it's in one: a changed copy goes in its place, sharing what's the same
	struct Object
	{
		Id id;
		/// The folder it's in, or none. A folder is an object with nothing else in it
		Id folder;
		SharedText name;
		Placement placement;
		bool hidden = false;
		bool locked = false;
		Shape shape;
		/// Null for an object that isn't one
		std::shared_ptr<const Entity> entity;
		/// Its own, an entity's keys aside. Null for none
		std::shared_ptr<const Settings> settings;
	};
	using ObjectPtr = std::shared_ptr<const Object>;

	/// Whether a mesh is only its own faces, not places for copies of a model or a displacement. An editor draws these
	/// itself, and leaves them out of what it compiles for its views
	bool IsPlainMesh(const Object& object);
	/// A road the compiler brings the ground to. Its chunks of a heightmap are in what's compiled for the views
	bool ShapesGround(const Object& object);

	/// Bytes an object takes that before doesn't have as well. Null before for all of them
	std::size_t Cost(const Object& object, const Object* before);
}

#pragma once

#include "editor/id.h"
#include "gmx/math/vector.h"

#include "hammer/hammermesh.h"

#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace gmx::editor
{
	/// Keys and values, in the order they're in
	using Settings = std::vector<std::pair<std::string, std::string>>;

	struct Output
	{
		std::string name;
		std::string target;
		std::string input;
		std::string parameter;
		double delay = 0.0;
		/// How often it fires, -1 for always
		int times = -1;

		bool operator==(const Output&) const = default;
	};

	struct Entity
	{
		std::string classname;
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

	/// Around its placement's origin
	using MeshPtr = std::shared_ptr<const hammermesh::MeshData>;
	using CurvePtr = std::shared_ptr<const hammermesh::CurveData>;
	using Shape = std::variant<std::monostate, MeshPtr, CurvePtr>;

	/// Something in a map. Never changed once it's in one: a changed copy goes in its place, sharing what's the same
	struct Object
	{
		Id id;
		/// The folder it's in, or none. A folder is an object with nothing else in it
		Id folder;
		std::string name;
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

	/// Bytes an object takes that before doesn't have as well. Null before for all of them
	std::size_t Cost(const Object& object, const Object* before);
}

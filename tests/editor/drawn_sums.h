#pragma once

#include "editor_qt/logic/live_meshes.h"

#include "gmx/math/transform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace gmx::editor
{
	/// Something drawn as numbers added up, to compare whatever pieces it's in
	struct Sum
	{
		std::size_t count = 0;
		/// Each number and its square, and how far off floats can have them
		std::array<double, 18> sums{};
		std::array<double, 18> off{};

		/// The first three are a place, which is off by so much
		void Add(std::span<const double> values, double placeOff)
		{
			++count;
			for (std::size_t i = 0; i < values.size(); ++i)
			{
				const double by = i < 3 ? placeOff : std::abs(values[i]) * 1.0e-5 + 1.0e-5;
				sums[i * 2] += values[i];
				off[i * 2] += by + std::abs(values[i]) * 1.0e-12;
				sums[i * 2 + 1] += values[i] * values[i];
				off[i * 2 + 1] += (2.0 * std::abs(values[i]) + by) * by + values[i] * values[i] * 1.0e-12;
			}
		}
		bool operator==(const Sum& other) const
		{
			if (count != other.count)
				return false;
			for (std::size_t i = 0; i < sums.size(); ++i)
			{
				if (!(std::abs(sums[i] - other.sums[i]) <= (off[i] + other.off[i]) * 2.0))
					return false;
			}
			return true;
		}
	};

	/// Has what LiveMeshes sends as it is
	class SummingTarget final : public MeshTarget
	{
	public:
		int MakePlace(const math::Matrix3x4d& matrix) override
		{
			places_[++last_] = matrix;
			return last_;
		}
		void SetPlace(int place, const math::Matrix3x4d& matrix) override
		{
			Expect(places_.contains(place), "a place that isn't there is moved");
			places_[place] = matrix;
		}
		void FreePlace(int place) override { Expect(places_.erase(place) == 1, "a place is freed twice"); }
		int MakeMesh(int place, const math::Vector3d& corner, const std::string& material, const SurfacePart& part) override
		{
			Expect(places_.contains(place), "a mesh has no place");
			for (const auto index : part.indices)
				Expect(index < part.vertices.size(), "a triangle's vertex isn't there");
			meshes_[++last_] = {place, corner, material, part, {}};
			return last_;
		}
		void FreeMesh(int mesh) override { Expect(meshes_.erase(mesh) == 1, "a mesh is freed twice"); }
		int MakeMarks(int place, const math::Vector3d& corner, MarkKind, MarkLayer layer, std::span<const MeshMark> marks) override
		{
			Expect(places_.contains(place), "marks have no place");
			meshes_[++last_] = {place, corner, "marks " + std::to_string(static_cast<int>(layer)), {}, {marks.begin(), marks.end()}};
			return last_;
		}
		void FreeMarks(int marks) override { Expect(!marks || meshes_.erase(marks) == 1, "marks are freed twice"); }

		/// By material, and by layer and colour
		std::map<std::string, Sum> Sums() const
		{
			std::map<std::string, Sum> sums;
			for (const auto& [id, mesh] : meshes_)
			{
				const auto found = places_.find(mesh.place);
				const auto place = found != places_.end() ? found->second : math::Matrix3x4d::Identity();
				const double size = std::max({Length(place.Column(0)), Length(place.Column(1)), Length(place.Column(2)), 1.0e-9});
				const auto add = [&](Sum& sum, const math::Vector3f& at, std::initializer_list<double> more) {
					const auto world = VectorTransform(mesh.corner + math::Vector3d{at.x, at.y, at.z}, place);
					const double off = std::max({std::abs(at.x), std::abs(at.y), std::abs(at.z)}) * size * 3.0e-7 + Length(world) * 1.0e-12 + 1.0e-7;
					std::array<double, 9> values{world.x, world.y, world.z};
					std::ranges::copy(more, values.begin() + 3);
					for (const double value : values)
						Expect(std::isfinite(value), "a number that isn't one, in " + mesh.name);
					sum.Add(std::span<const double>(values).first(3 + more.size()), off);
				};
				for (const auto index : mesh.part.indices)
				{
					const auto& v = mesh.part.vertices[index];
					add(sums[mesh.name], v.place, {v.normal.x, v.normal.y, v.normal.z, v.texel[0], v.texel[1], static_cast<double>(v.color & 0xffffff)});
				}
				for (const auto& mark : mesh.marks)
					add(sums[mesh.name + " " + std::to_string(mark.color)], mark.place, {});
			}
			return sums;
		}
		bool Empty() const { return places_.empty() && meshes_.empty(); }
		/// The first thing that was, empty for nothing
		const std::string& Wrong() const { return wrong_; }

	private:
		void Expect(bool right, const std::string& what) const
		{
			if (!right && wrong_.empty())
				wrong_ = "drawn: " + what;
		}

		struct Mesh
		{
			int place = 0;
			math::Vector3d corner;
			std::string name;
			SurfacePart part;
			std::vector<MeshMark> marks;
		};
		std::map<int, math::Matrix3x4d> places_;
		std::map<int, Mesh> meshes_;
		int last_ = 0;
		mutable std::string wrong_;
	};
}

#include "editor_qt/logic/make_meshes.h"

#include "editor/bounds.h"
#include "editor/import_shape.h"
#include "editor/runs.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/make_view.h"
#include "editor_qt/logic/numbers.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>

namespace gmx::editor
{
	using hammermesh::MeshData;
	using math::Matrix3x4d;
	using math::Vector3d;

	namespace
	{
		/// How textures' axes change with the places they're over
		class Turn
		{
		public:
			explicit Turn(const Matrix3x4d& matrix) : origin_(matrix.Origin())
			{
				const auto x = matrix.Column(0), y = matrix.Column(1), z = matrix.Column(2);
				size_ = Dot(Cross(x, y), z);
				if (size_ != 0.0)
				{
					rows_[0] = Cross(y, z) / size_;
					rows_[1] = Cross(z, x) / size_;
					rows_[2] = Cross(x, y) / size_;
				}
			}

			bool Mirrors() const { return size_ < 0.0; }

			void Put(hammermesh::FaceMapping& mapping) const
			{
				if (mapping.mapping != hammermesh::BrushMapping || size_ == 0.0)
					return;
				for (const int side : {0, 1})
				{
					auto* axis = side ? mapping.vAxis : mapping.uAxis;
					auto turned = rows_[0] * axis[0] + rows_[1] * axis[1] + rows_[2] * axis[2];
					const double length = Length(turned), scale = mapping.scale[side] != 0.0f ? mapping.scale[side] : 1.0;
					if (!(length > 0.0) || !std::isfinite(length))
						continue;
					// axes keep their length, the scale takes the rest
					const double was = std::sqrt(double(axis[0]) * axis[0] + double(axis[1]) * axis[1] + double(axis[2]) * axis[2]);
					turned *= was / length;
					const double now = scale * was / length;
					const double of[3] = {turned.x, turned.y, turned.z};
					axis[3] = MovedShift(of, axis[3], now, -origin_);
					for (int i = 0; i < 3; ++i)
						axis[i] = static_cast<float>(of[i]) + 0.0f;
					mapping.scale[side] = static_cast<float>(now);
				}
			}

		private:
			Vector3d origin_;
			double size_ = 0.0;
			// of the inverse
			Vector3d rows_[3];
		};

		void TurnRound(MeshData& mesh)
		{
			const bool edges = mesh.cornerEdges.size() == mesh.cornerVerts.size(), uvs = !mesh.uvs.empty();
			const auto swap = [](auto& array, std::uint32_t a, std::uint32_t b) {
				const auto was = array[a];
				array.Set(a, array[b]);
				array.Set(b, was);
			};
			for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
			{
				const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
				for (std::uint32_t k = 0; k < count / 2; ++k)
				{
					swap(mesh.cornerVerts, first + k, first + count - 1 - k);
					if (uvs)
						swap(mesh.uvs, first + k, first + count - 1 - k);
				}
				// the last one's edge stays
				for (std::uint32_t k = 0; edges && 2 * k + 2 < count; ++k)
					swap(mesh.cornerEdges, first + k, first + count - 2 - k);
			}
			mesh.lookups.reset();
		}

		/// Quarter turns come out whole
		Matrix3x4d Cleaned(Matrix3x4d matrix)
		{
			for (int column = 0; column < 3; ++column)
			{
				auto values = matrix.Column(column);
				for (std::size_t i = 0; i < 3; ++i)
				{
					if (const double whole = std::nearbyint(values[i]); std::abs(values[i] - whole) < 1.0e-12)
						values[i] = whole;
				}
				matrix.SetColumn(column, values);
			}
			return matrix;
		}

		/// After count of an array's own values, which may not be there yet
		template <class T>
		void AppendValues(hammermesh::Array<T>& to, std::size_t count, const hammermesh::Array<T>& from, std::size_t added, const T& fallback)
		{
			if (to.empty() && from.empty())
				return;
			to.resize(count, fallback);
			for (std::size_t i = 0; i < added; ++i)
				to.push_back(from.empty() ? fallback : from[i]);
		}

		bool IsMesh(const Object& object)
		{
			const auto* mesh = std::get_if<MeshPtr>(&object.shape);
			return mesh && *mesh;
		}

		constexpr const char* DefaultSolid = "func_detail";

		/// The one the others go into: an entity, or the active one
		ObjectPtr TargetOf(const std::vector<ObjectPtr>& meshes, Id active)
		{
			const auto picked = std::ranges::find(meshes, active, [](const ObjectPtr& object) { return object->id; });
			const auto entity = std::ranges::find_if(meshes, [](const ObjectPtr& object) { return object->entity != nullptr; });
			if (picked != meshes.end() && ((*picked)->entity || entity == meshes.end()))
				return *picked;
			return entity != meshes.end() ? *entity : meshes.front();
		}
	}

	void Transform(MeshData& mesh, const Matrix3x4d& matrix)
	{
		for (std::size_t i = 0; i < mesh.positions.size(); ++i)
		{
			auto& at = mesh.positions.Write(i);
			const auto to = VectorTransform({at.x, at.y, at.z}, matrix);
			at = {to.x, to.y, to.z};
		}
		const Turn turn(matrix);
		turn.Put(mesh.defaultMapping);
		for (std::size_t i = 0; i < mesh.faceMappings.size(); ++i)
			turn.Put(mesh.faceMappings.Write(i));
		mesh.tree.reset();
		if (turn.Mirrors())
			TurnRound(mesh);
	}

	void Append(MeshData& to, const MeshData& from)
	{
		const auto vertices = to.VertexCount(), edges = to.EdgeCount(), faces = to.FaceCount(), corners = to.CornerCount();
		std::vector<std::uint32_t> materials;
		for (const auto& material : from.materials)
		{
			const auto had = std::ranges::find(to.materials, material);
			materials.push_back(static_cast<std::uint32_t>(had - to.materials.begin()));
			if (had == to.materials.end())
				to.materials.push_back(material);
		}
		const auto materialOf = [&](std::uint32_t face) {
			const auto material = from.Material(face);
			return material < materials.size() ? materials[material] : 0u;
		};

		AppendValues(to.colours, vertices, from.colours, from.VertexCount(), hammermesh::DefaultColour);
		AppendValues(to.blends, vertices, from.blends, from.VertexCount(), hammermesh::Byte4{});
		AppendValues(to.hiddenVertices, vertices, from.hiddenVertices, from.VertexCount(), std::uint8_t(0));
		AppendValues(to.lightmapScales, faces, from.lightmapScales, from.FaceCount(), hammermesh::DefaultLightmapScale);
		AppendValues(to.smoothingGroups, faces, from.smoothingGroups, from.FaceCount(), 0u);
		AppendValues(to.hiddenFaces, faces, from.hiddenFaces, from.FaceCount(), std::uint8_t(0));
		AppendValues(to.uvs, corners, from.uvs, from.CornerCount(), hammermesh::Float2{});
		const hammermesh::Array<float> none;
		for (auto& group : to.groups)
		{
			const int theirs = from.FindGroup(group.name);
			AppendValues(group.weights, vertices, theirs < 0 ? none : from.groups[static_cast<std::size_t>(theirs)].weights, from.VertexCount(), 0.0f);
		}
		for (const auto& group : from.groups)
		{
			if (to.FindGroup(group.name) >= 0)
				continue;
			auto& added = to.groups.emplace_back();
			added.name = group.name;
			AppendValues(added.weights, vertices, group.weights, from.VertexCount(), 0.0f);
		}
		bool several = !to.faceMaterials.empty();
		for (std::uint32_t face = 0; face < from.FaceCount() && !several; ++face)
			several = materialOf(face) != 0;
		if (several)
		{
			to.faceMaterials.resize(faces, 0u);
			for (std::uint32_t face = 0; face < from.FaceCount(); ++face)
				to.faceMaterials.push_back(materialOf(face));
		}
		if (faces == 0 && to.faceMappings.empty())
			to.defaultMapping = from.defaultMapping;
		if (!to.faceMappings.empty() || !from.faceMappings.empty() || !(to.defaultMapping == from.defaultMapping))
		{
			to.faceMappings.resize(faces, to.defaultMapping);
			for (std::uint32_t face = 0; face < from.FaceCount(); ++face)
				to.faceMappings.push_back(from.Mapping(face));
		}

		const bool linked = to.cornerEdges.size() == corners && from.cornerEdges.size() == from.CornerCount();
		for (std::size_t i = 0; i < from.positions.size(); ++i)
			to.positions.push_back(from.positions[i]);
		for (std::uint32_t face = 0; face < from.FaceCount(); ++face)
		{
			to.faceFirst.push_back(corners + from.faceFirst[face]);
			to.faceSize.push_back(from.faceSize[face]);
		}
		for (std::size_t i = 0; i < from.cornerVerts.size(); ++i)
			to.cornerVerts.push_back(vertices + from.cornerVerts[i]);
		if (linked)
		{
			for (std::size_t i = 0; i < from.edges.size(); ++i)
				to.edges.push_back({vertices + from.edges[i].a, vertices + from.edges[i].b});
			for (std::size_t i = 0; i < from.cornerEdges.size(); ++i)
				to.cornerEdges.push_back(edges + from.cornerEdges[i]);
		}
		else
			hammermesh::RebuildEdges(to);
		to.lookups.reset();
		to.tree.reset();
	}

	void AppendSelected(Stage& stage, const MeshData& mesh, const MeshData& added)
	{
		auto whole = std::make_shared<MeshData>(mesh);
		Append(*whole, added);
		auto parts = MeshParts::Of(*whole, stage.partsBefore->kind);
		const auto take = [](auto& flags, std::size_t from) { std::fill(flags.begin() + static_cast<std::ptrdiff_t>(from), flags.end(), std::uint8_t(1)); };
		take(parts.vertices, mesh.VertexCount());
		take(parts.edges, mesh.EdgeCount());
		take(parts.faces, mesh.FaceCount());
		parts.Follow(*whole);
		stage.SetMesh(std::move(whole), std::make_shared<const MeshParts>(std::move(parts)));
	}

	MeshPtr Joined(const Object& to, std::span<const ObjectPtr> others)
	{
		auto whole = std::make_shared<MeshData>(*std::get<MeshPtr>(to.shape));
		const auto inverse = InverseOf(to.placement);
		for (const auto& other : others)
		{
			auto added = *std::get<MeshPtr>(other->shape);
			Transform(added, Cleaned(math::ConcatTransforms(inverse, MatrixOf(other->placement))));
			Append(*whole, added);
		}
		return whole;
	}

	std::vector<ObjectPtr> SelectedMeshes(const Editor& editor)
	{
		auto objects = editor.SelectedToChange();
		std::erase_if(objects, [](const ObjectPtr& object) { return !IsMesh(*object); });
		std::ranges::sort(objects, {}, [](const ObjectPtr& object) { return object->id; });
		return objects;
	}

	bool IsSolidClass(std::string_view name)
	{
		return name.starts_with("func_") || name.starts_with("trigger_");
	}

	std::shared_ptr<const Entity> NewEntity(const Editor& editor, std::string_view classname)
	{
		Entity entity;
		entity.classname = std::string(classname);
		if (const auto* info = editor.entities.Find(classname))
		{
			for (const auto& key : info->keys)
			{
				if (!key.fallback.empty() && key.name != "origin" && key.name != "angles" && key.name != "spawnflags")
					entity.settings.emplace_back(key.name, key.fallback);
			}
			std::uint32_t flags = 0;
			for (const auto& flag : info->flags)
				flags |= flag.fallback ? flag.bit : 0;
			if (!info->flags.empty())
				entity.settings.emplace_back("spawnflags", NumberText(flags));
		}
		return std::make_shared<const Entity>(std::move(entity));
	}

	void JoinSelected(Editor& editor)
	{
		auto meshes = SelectedMeshes(editor);
		const auto active = std::ranges::find(meshes, editor.selection.Active(), [](const ObjectPtr& object) { return object->id; });
		if (active == meshes.end() || meshes.size() < 2)
			return;
		const auto to = *active;
		meshes.erase(active);
		editor.Map().Do("Join", [&](Document::Draft& draft) {
			auto object = *to;
			object.shape = Joined(*to, meshes);
			draft.Put(std::move(object));
			for (const auto& other : meshes)
				draft.Remove(other->id);
		});
		editor.Select(to->id, false);
	}

	void ApplySelected(Editor& editor, bool location, bool rotation, bool scale)
	{
		using Key = std::pair<const MeshData*, std::array<double, 12>>;
		std::map<Key, std::size_t> places;
		std::vector<Matrix3x4d> matrices;
		std::vector<MeshPtr> made;
		std::vector<std::pair<ObjectPtr, std::size_t>> each;
		const auto placed = [&](const Object& object) {
			auto placement = object.placement;
			if (location)
				placement.origin = {};
			if (rotation)
				placement.angles = {};
			if (scale)
				placement.scale = {1.0, 1.0, 1.0};
			return placement;
		};
		for (const auto& object : SelectedMeshes(editor))
		{
			const auto to = placed(*object);
			if (to == object->placement)
				continue;
			const auto& mesh = std::get<MeshPtr>(object->shape);
			const auto matrix = Cleaned(math::ConcatTransforms(InverseOf(to), MatrixOf(object->placement)));
			Key key{mesh.get(), {}};
			for (std::size_t i = 0; i < 12; ++i)
				key.second[i] = matrix.Column(static_cast<int>(i / 3))[i % 3];
			const auto [place, fresh] = places.try_emplace(key, made.size());
			if (fresh)
			{
				made.push_back(mesh);
				matrices.push_back(matrix);
			}
			each.emplace_back(object, place->second);
		}
		// copies stay shared
		ForEach(made.size(), 16, Threads::All, [&](std::size_t i) {
			auto mesh = std::make_shared<MeshData>(*made[i]);
			Transform(*mesh, matrices[i]);
			made[i] = std::move(mesh);
		});
		std::vector<Change> changes;
		for (const auto& [object, which] : each)
		{
			auto changed = std::make_shared<Object>(*object);
			changed->placement = placed(*object);
			changed->shape = made[which];
			changes.push_back({object, std::move(changed)});
		}
		editor.Map().Do("Apply", std::move(changes));
	}

	TieOperation::TieOperation(const Editor& editor)
	{
		const auto meshes = SelectedMeshes(editor);
		count_ = meshes.size();
		const auto to = meshes.empty() ? ObjectPtr() : TargetOf(meshes, editor.selection.Active());
		if (to && to->entity)
			class_ = to->entity->classname.Str();
		else
			class_ = IsSolidClass(editor.picked[2]) ? editor.picked[2] : DefaultSolid;
	}

	void TieOperation::Do(Stage& stage, bool)
	{
		const auto& editor = stage.editor;
		auto meshes = SelectedMeshes(editor);
		if (meshes.empty())
			return;
		const auto tie = [&](Object object) {
			auto fresh = NewEntity(editor, class_);
			if (!object.entity)
				object.entity = std::move(fresh);
			else if (object.entity->classname != fresh->classname)
			{
				auto entity = *object.entity;
				entity.classname = fresh->classname;
				for (const auto& setting : fresh->settings)
				{
					if (std::ranges::none_of(entity.settings, [&](const auto& has) { return has.first == setting.first; }))
						entity.settings.push_back(setting);
				}
				object.entity = std::make_shared<const Entity>(std::move(entity));
			}
			stage.draft.Put(std::move(object));
		};
		if (!single_)
		{
			for (const auto& object : meshes)
				tie(*object);
			return;
		}
		const auto to = TargetOf(meshes, stage.before.Active());
		std::erase(meshes, to);
		auto object = *to;
		if (!meshes.empty())
			object.shape = Joined(*to, meshes);
		tie(std::move(object));
		for (const auto& other : meshes)
			stage.draft.Remove(other->id);
		Selection selection;
		selection.Only(to->id);
		stage.SetSelection(std::move(selection));
	}

	std::vector<PropertyRow> TieOperation::Settings(const Editor& editor, Changed changed)
	{
		std::vector<Choice> classes;
		for (const auto& [name, info] : editor.entities.All())
		{
			if (IsSolidClass(name) || name == class_)
				classes.push_back({name, name});
		}
		for (const std::string& name : {std::string(DefaultSolid), class_})
		{
			if (std::ranges::find(classes, name, &Choice::value) == classes.end())
				classes.insert(classes.begin(), {name, name});
		}
		std::vector<PropertyRow> rows;
		rows.push_back(SettingRow("Class", ChoiceSetting(std::move(classes), class_, [this, changed](const std::string& to) {
			class_ = to;
			changed(false);
		})));
		if (count_ > 1)
		{
			Property single;
			single.kind = Property::Kind::Check;
			single.value = single_;
			single.set = [this, changed](const Value& to, bool) {
				single_ = std::get<bool>(to);
				changed(false);
			};
			rows.push_back(SettingRow("Single Entity", std::move(single)));
		}
		return rows;
	}

	void MoveToWorld(Editor& editor)
	{
		std::vector<Change> changes;
		for (const auto& object : SelectedMeshes(editor))
		{
			if (!object->entity)
				continue;
			auto changed = std::make_shared<Object>(*object);
			changed->entity = nullptr;
			changes.push_back({object, std::move(changed)});
		}
		editor.Map().Do("Move to World", std::move(changes));
	}
}

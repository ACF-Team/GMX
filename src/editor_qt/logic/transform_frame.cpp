#include "editor_qt/logic/transform_frame.h"

#include "editor/bounds.h"
#include "editor/mesh_surface.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gmx::editor
{
	using math::Vector3d;

	namespace
	{
		Vector3d PointOf(const hammermesh::MeshData& mesh, std::uint32_t vertex)
		{
			const auto& at = mesh.positions[vertex];
			return {at.x, at.y, at.z};
		}
	}

	AxisSet AxesOf(const Placement& placement)
	{
		const auto matrix = MatrixOf({{}, placement.angles, {1.0, 1.0, 1.0}});
		return {matrix.Column(0), matrix.Column(1), matrix.Column(2)};
	}

	AxisSet AxesOf(const Camera& camera)
	{
		return {camera.Right(), camera.Up(), -camera.Forward()};
	}

	AxisSet NormalOf(const hammermesh::MeshData& mesh, const MeshParts& parts, const Placement& placement)
	{
		const auto matrix = MatrixOf(placement), inverse = InverseOf(placement);
		const double side = Dot(Cross(matrix.Column(0), matrix.Column(1)), matrix.Column(2)) < 0.0 ? -1.0 : 1.0;
		const auto faces = parts.Faces(), edges = parts.Edges(), vertices = parts.Vertices();
		Vector3d normal, along;
		if (!faces.empty())
		{
			for (const auto face : faces)
				normal += FaceNormal(mesh, face);
			// along the longest side of the one picked last
			const auto face = parts.kind == PartKind::Faces && parts.active != MeshParts::None ? parts.active : faces.front();
			const auto first = mesh.FaceStart(face), count = mesh.FaceSize(face);
			double longest = 0.0;
			for (std::uint32_t i = 0; i < count; ++i)
			{
				const auto by = VectorRotate(PointOf(mesh, mesh.cornerVerts[first + (i + 1) % count]) - PointOf(mesh, mesh.cornerVerts[first + i]), matrix);
				if (Length(by) > longest * 1.0001)
				{
					longest = Length(by);
					along = by;
				}
			}
		}
		else
		{
			for (std::uint32_t face = 0; face < mesh.FaceCount(); ++face)
			{
				const auto first = mesh.FaceStart(face);
				for (auto corner = first; corner < first + mesh.FaceSize(face); ++corner)
				{
					if (parts.vertices[mesh.cornerVerts[corner]])
						normal += FaceNormal(mesh, face);
				}
			}
			if (edges.size() == 1 || vertices.size() == 2)
			{
				const auto a = edges.size() == 1 ? mesh.edges[edges[0]].a : vertices[0], b = edges.size() == 1 ? mesh.edges[edges[0]].b : vertices[1];
				along = VectorRotate(PointOf(mesh, b) - PointOf(mesh, a), matrix);
			}
		}
		normal = VectorIRotate(normal, inverse) * side;
		if (Normalize(along) > 0.0 && edges.size() == 1)
			normal -= along * Dot(normal, along);
		if (!(Normalize(normal) > 1e-12))
			normal = Length(along) > 0.0 && std::abs(along.z) > 0.9 ? Vector3d{1, 0, 0} : Vector3d{0, 0, 1};
		along -= normal * Dot(along, normal);
		if (!(Normalize(along) > 1e-6))
			along = std::abs(normal.z) > 0.999 ? math::Normalized(Vector3d{0, 1, 0} - normal * normal.y) : math::Normalized(Cross(normal, Cross(Vector3d{0, 0, 1}, normal)));
		return {Cross(along, normal), along, normal};
	}

	AxisSet AxesFor(const Editor& editor, std::string_view orientation, const Camera* camera)
	{
		if (orientation == orientations::View)
			return camera ? AxesOf(*camera) : WorldAxes;
		if (orientation == orientations::Global)
			return WorldAxes;
		if (editor.mode == Mode::Edit)
		{
			const auto& object = editor.Shown(editor.Editing());
			const auto mesh = editor.EditedMesh();
			const auto parts = editor.Parts();
			if (!object || !mesh)
				return WorldAxes;
			return orientation == orientations::Normal && parts && parts->Fits(*mesh) && !parts->Empty() ? NormalOf(*mesh, *parts, object->placement) : AxesOf(object->placement);
		}
		if (const auto* active = editor.Active(); active && !IsFolder(*active))
			return AxesOf(active->placement);
		const auto some = editor.SomeSelected(1);
		return some.empty() ? WorldAxes : AxesOf(some.front()->placement);
	}

	Box SelectionBox(const Editor& editor, const std::vector<ObjectPtr>& objects)
	{
		if (editor.Parts())
			return editor.SelectedBounds();
		constexpr std::size_t few = 256;
		Box box;
		for (const auto& object : objects)
			box.Add(objects.size() <= few ? BoundsOf(*object, editor.Places().Sizes()) : editor.Places().BoundsOf(object->id));
		return box;
	}

	std::optional<Vector3d> PivotFor(const Editor& editor, std::string_view pivot)
	{
		const auto parts = editor.Parts();
		if (editor.mode == Mode::Edit)
		{
			const auto mesh = editor.EditedMesh();
			if (!parts || !mesh || !parts->Fits(*mesh) || parts->Empty())
				return std::nullopt;
			if (pivot == pivots::Cursor)
				return editor.cursor;
			const auto matrix = MatrixOf(editor.Shown(editor.Editing())->placement);
			if (pivot == pivots::Active && parts->active != MeshParts::None)
			{
				if (parts->kind == PartKind::Vertices)
					return VectorTransform(PointOf(*mesh, parts->active), matrix);
				Vector3d sum;
				std::uint32_t count = 2;
				if (parts->kind == PartKind::Edges)
					sum = PointOf(*mesh, mesh->edges[parts->active].a) + PointOf(*mesh, mesh->edges[parts->active].b);
				else
				{
					count = mesh->FaceSize(parts->active);
					for (std::uint32_t i = 0; i < count; ++i)
						sum += PointOf(*mesh, mesh->cornerVerts[mesh->FaceStart(parts->active) + i]);
				}
				return VectorTransform(sum / count, matrix);
			}
			if (pivot == pivots::Bounds)
				return editor.SelectedBounds().Centre();
			return MedianOf(*mesh, *parts, matrix);
		}
		const auto objects = editor.SelectedToChange();
		if (objects.empty())
			return std::nullopt;
		if (pivot == pivots::Cursor)
			return editor.cursor;
		if (const auto* active = editor.Active(); pivot == pivots::Active && active && !IsFolder(*active))
			return active->placement.origin;
		if (pivot == pivots::Bounds)
		{
			if (const auto box = SelectionBox(editor, objects); !box.Empty())
				return box.Centre();
		}
		Vector3d sum;
		for (const auto& object : objects)
			sum += object->placement.origin / static_cast<double>(objects.size());
		return sum;
	}

	Vector3d MedianOf(const hammermesh::MeshData& mesh, const MeshParts& parts, const math::Matrix3x4d& matrix)
	{
		Vector3d sum;
		std::size_t count = 0;
		for (std::uint32_t v = 0; v < parts.vertices.size(); ++v)
		{
			if (parts.vertices[v])
			{
				sum += PointOf(mesh, v);
				++count;
			}
		}
		return VectorTransform(sum / static_cast<double>(std::max<std::size_t>(count, 1)), matrix);
	}

	Islands IslandsOf(const hammermesh::MeshData& mesh, const MeshParts& parts, const std::vector<std::uint32_t>& vertices, const math::Matrix3x4d& matrix)
	{
		std::vector<std::uint32_t> up(mesh.VertexCount());
		for (std::uint32_t v = 0; v < up.size(); ++v)
			up[v] = v;
		const auto top = [&](std::uint32_t v) {
			while (up[v] != v)
				v = up[v] = up[up[v]];
			return v;
		};
		for (std::uint32_t e = 0; e < parts.edges.size(); ++e)
		{
			if (parts.edges[e])
				up[top(mesh.edges[e].a)] = top(mesh.edges[e].b);
		}
		Islands islands;
		std::vector<std::uint32_t> numbers(mesh.VertexCount(), MeshParts::None), counts;
		for (const auto v : vertices)
		{
			auto& number = numbers[top(v)];
			if (number == MeshParts::None)
			{
				number = static_cast<std::uint32_t>(counts.size());
				counts.push_back(0);
				islands.middles.emplace_back();
			}
			islands.of.push_back(number);
			islands.middles[number] += PointOf(mesh, v);
			++counts[number];
		}
		for (std::size_t i = 0; i < counts.size(); ++i)
			islands.middles[i] = VectorTransform(islands.middles[i] / counts[i], matrix);
		return islands;
	}

	std::optional<TransformFrame> KeptFrame::Of(const Editor& editor, const ViewState& view) const
	{
		Key key{&editor.Map(), editor.Map().State(), editor.selection.Version(), editor.Parts(), editor.orientation, editor.pivot, editor.cursor};
		if (key != key_)
		{
			key_ = std::move(key);
			frame_.reset();
			if (const auto pivot = PivotFor(editor, editor.pivot))
				frame_ = TransformFrame{*pivot, AxesFor(editor, editor.orientation, nullptr)};
		}
		auto frame = frame_;
		if (frame && editor.orientation == orientations::View)
			frame->axes = AxesOf(view.camera);
		return frame;
	}
}

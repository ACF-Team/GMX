#include "editor_qt/logic/live_meshes.h"

#include "editor/bounds.h"
#include "editor/runs.h"
#include "editor/sculpt.h"
#include "gmx/math/transform.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace gmx::editor
{
	using hammermesh::MeshData;
	using math::Vector3d;

	namespace
	{
		constexpr const char* NoMaterial = "tools/toolsnodraw";
		/// Edges, past which what's selected is shown by its box
		constexpr std::uint32_t MostOutlined = 20000;
		constexpr std::size_t MostOutlines = 400000;
		/// How dark all of the mask is
		constexpr float MaskDark = 160.0f;

		const hammermesh::MeshData* MeshOf(const Object& object)
		{
			const auto* mesh = std::get_if<MeshPtr>(&object.shape);
			return mesh ? mesh->get() : nullptr;
		}

		const std::string& MaterialOf(const MeshData& mesh, std::uint32_t material)
		{
			static const std::string none = NoMaterial;
			return material < mesh.materials.size() && !mesh.materials[material].empty() ? mesh.materials[material] : none;
		}

		Vector3d PointOf(const MeshData& mesh, std::uint32_t vertex)
		{
			const auto& at = mesh.positions[vertex];
			return {at.x, at.y, at.z};
		}

		std::vector<std::uint32_t> AllFaces(const MeshData& mesh)
		{
			std::vector<std::uint32_t> faces(mesh.FaceCount());
			for (std::uint32_t f = 0; f < faces.size(); ++f)
				faces[f] = f;
			return faces;
		}

		void AddEdges(const MeshData& mesh, const math::Matrix3x4d& matrix, const Vector3d& corner, ShapeColor color, std::vector<MeshMark>& out)
		{
			for (std::uint32_t e = 0; e < mesh.EdgeCount(); ++e)
			{
				for (const auto vertex : {mesh.edges[e].a, mesh.edges[e].b})
					out.push_back({(VectorTransform(PointOf(mesh, vertex), matrix) - corner).ToFloat(), color});
			}
		}
	}

	LiveMeshes::LiveMeshes(const Editor& editor, MeshTarget& target) : editor_(editor), target_(target)
	{
		world_ = target_.MakePlace(math::Matrix3x4d::Identity());
		carry_ = target_.MakePlace(math::Matrix3x4d::Identity());
	}

	LiveMeshes::~LiveMeshes()
	{
		Clear();
		target_.FreePlace(world_);
		target_.FreePlace(carry_);
	}

	void LiveMeshes::SetColors(const MarkColors& colors)
	{
		if (colors_ == colors)
			return;
		colors_ = colors;
		all_ = true;
	}

	void LiveMeshes::Free(std::vector<int>& meshes)
	{
		for (int mesh : meshes)
			target_.FreeMesh(mesh);
		meshes.clear();
	}

	void LiveMeshes::FreePiece(Piece& piece, bool surfaces)
	{
		if (surfaces)
			Free(piece.meshes);
		for (int marks : piece.marks)
			target_.FreeMarks(marks);
		piece.marks.clear();
	}

	void LiveMeshes::Clear()
	{
		heights_.Clear();
		for (auto& [key, cell] : cells_)
		{
			Free(cell.meshes);
			target_.FreeMarks(cell.wires);
		}
		cells_.clear();
		where_.clear();
		while (!bigs_.empty())
			Take(bigs_.begin()->first);
		for (int marks : outlines_)
			target_.FreeMarks(marks);
		outlines_.clear();
		outlined_.clear();
		carried_.clear();
	}

	void LiveMeshes::Take(Id id)
	{
		if (const auto found = bigs_.find(id); found != bigs_.end())
		{
			for (auto& piece : found->second.pieces)
				FreePiece(piece, true);
			for (int wires : found->second.wires)
				target_.FreeMarks(wires);
			target_.FreePlace(found->second.place);
			bigs_.erase(found);
		}
		if (const auto found = where_.find(id); found != where_.end())
		{
			if (auto* cell = found->second)
			{
				std::erase(cell->objects, id);
				cell->dirty = true;
			}
			where_.erase(found);
		}
	}

	math::Matrix3x4d LiveMeshes::CarriedBy(Id id) const
	{
		return carried_.contains(id) ? editor_.Carried().value_or(math::Matrix3x4d::Identity()) : math::Matrix3x4d::Identity();
	}

	void LiveMeshes::Place(const ObjectPtr& object)
	{
		const auto& mesh = *MeshOf(*object);
		const bool edited = editor_.mode != Mode::Object && editor_.Editing() == object->id;
		if (mesh.FaceCount() > Small || edited)
		{
			if (const auto found = where_.find(object->id); found != where_.end() && found->second)
				Take(object->id);
			bigs_.try_emplace(object->id);
			where_[object->id] = nullptr;
			return;
		}
		// one that stays where it is only has its cell made again
		const auto at = object->placement.origin / CellSize;
		const CellKey key{{std::llround(at.x), std::llround(at.y), std::llround(at.z)}, carried_.contains(object->id)};
		auto& cell = cells_[key];
		cell.at = key.first;
		cell.carried = key.second;
		cell.dirty = true;
		const auto found = where_.find(object->id);
		if (found != where_.end() && found->second == &cell)
			return;
		if (found != where_.end())
			Take(object->id);
		cell.objects.push_back(object->id);
		where_[object->id] = &cell;
	}

	void LiveMeshes::Touch(Id id)
	{
		heights_.Touch(id);
		const auto& object = editor_.Shown(id);
		const bool edited = editor_.mode != Mode::Object && editor_.Editing() == id;
		if (object && IsPlainMesh(*object) && !editor_.IsHidden(*object) && (edited || !IsTrigger(*object)))
			Place(object);
		else
			Take(id);
	}

	void LiveMeshes::Update(bool wires)
	{
		auto changes = editor_.TakeShownChanges();
		all_ = all_ || changes.all;
		if (wires && !wires_)
			all_ = true;
		wires_ = wires_ || wires;
		if (all_)
		{
			Clear();
			editor_.Map().Objects().ForEach([&](const ObjectPtr& object) {
				if (MeshOf(*object))
					changed_.insert(object->id);
			});
			// shapes a big map has are in the one compiled beside it
			if (editor_.ObjectCount() > Editor::MostLive)
				changed_.clear();
			// heightmaps too, but any part of one can change
			editor_.Map().Objects().ForEach([&](const ObjectPtr& object) {
				if (std::holds_alternative<HeightmapPtr>(object->shape))
					changed_.insert(object->id);
			});
			for (const auto id : changes.touched)
				changed_.insert(id);
			// an operation's own aren't in the map yet
			for (const auto& object : editor_.Added())
				changed_.insert(object->id);
			all_ = false;
			selection_ = true;
		}
		changed_.insert(changes.ids.begin(), changes.ids.end());
		selection_ = selection_ || changes.selection || !changed_.empty();

		// what's dragged is on its own, and only its place changes on the way
		const auto by = editor_.Carried();
		if (by.has_value() == carried_.empty())
		{
			std::unordered_set<Id> carried;
			if (by)
			{
				for (const auto& object : editor_.CarriedObjects())
					carried.insert(object->id);
			}
			for (const auto id : carried_)
				changed_.insert(id);
			for (const auto id : carried)
				changed_.insert(id);
			carried_ = std::move(carried);
			selection_ = true;
		}
		target_.SetPlace(carry_, by.value_or(math::Matrix3x4d::Identity()));

		for (const auto id : changed_)
			Touch(id);
		changed_.clear();
		MakeCells(wires_);
		for (auto& [id, big] : bigs_)
			UpdateBig(id, big, editor_.Shown(id), wires_);
		heights_.Update(wires_, colors_);
		if (selection_)
			MakeOutlines();
		selection_ = false;
	}

	void LiveMeshes::MakeCells(bool wires)
	{
		std::vector<Cell*> dirty;
		for (auto& [key, cell] : cells_)
		{
			if (cell.dirty)
				dirty.push_back(&cell);
		}
		std::vector<Made> made(dirty.size());
		ForEach(dirty.size(), 1, dirty.size() > 1 ? Threads::All : Threads::One, [&](std::size_t i) {
			const auto& cell = *dirty[i];
			const Vector3d corner{static_cast<double>(cell.at[0]) * CellSize, static_cast<double>(cell.at[1]) * CellSize, static_cast<double>(cell.at[2]) * CellSize};
			// the one being filled for each material
			std::map<std::string, std::size_t, std::less<>> filling;
			for (const auto id : cell.objects)
			{
				const auto& object = *editor_.Shown(id);
				const auto& mesh = *MeshOf(object);
				const auto matrix = MatrixOf(object.placement);
				const MeshLinks links(mesh, Threads::One);
				for (auto& part : SurfaceOf(mesh, links, AllFaces(mesh), corner, &matrix))
				{
					const auto& material = MaterialOf(mesh, part.material);
					auto [place, fresh] = filling.try_emplace(material, made[i].parts.size());
					if (!fresh && made[i].parts[place->second].second.vertices.size() + part.vertices.size() > 65536)
					{
						place->second = made[i].parts.size();
						fresh = true;
					}
					if (fresh)
						made[i].parts.emplace_back(material, SurfacePart{});
					auto& into = made[i].parts[place->second].second;
					const auto base = static_cast<std::uint32_t>(into.vertices.size());
					into.vertices.insert(into.vertices.end(), part.vertices.begin(), part.vertices.end());
					for (const auto index : part.indices)
						into.indices.push_back(base + index);
				}
				if (wires)
					AddEdges(mesh, matrix, corner, colors_.wire, made[i].wires);
			}
		});
		for (std::size_t i = 0; i < dirty.size(); ++i)
		{
			auto& cell = *dirty[i];
			const Vector3d corner{static_cast<double>(cell.at[0]) * CellSize, static_cast<double>(cell.at[1]) * CellSize, static_cast<double>(cell.at[2]) * CellSize};
			const int place = cell.carried ? carry_ : world_;
			Free(cell.meshes);
			target_.FreeMarks(std::exchange(cell.wires, 0));
			for (const auto& [material, part] : made[i].parts)
				cell.meshes.push_back(target_.MakeMesh(place, corner, material, part));
			if (!made[i].wires.empty())
				cell.wires = target_.MakeMarks(place, corner, MarkKind::Lines, MarkLayer::Wire, made[i].wires);
			cell.dirty = false;
		}
		std::erase_if(cells_, [](const auto& each) { return each.second.objects.empty(); });
	}

	void LiveMeshes::UpdateBig(Id id, Big& big, const ObjectPtr& object, bool wires)
	{
		const auto& mesh = std::get<MeshPtr>(object->shape);
		const auto matrix = math::ConcatTransforms(CarriedBy(id), MatrixOf(object->placement));
		if (!big.place)
			big.place = target_.MakePlace(matrix);
		else
			target_.SetPlace(big.place, matrix);
		const bool edited = editor_.mode != Mode::Object && editor_.Editing() == id;
		const auto parts = edited ? editor_.Parts() : nullptr;
		const bool sculpted = edited && editor_.mode == Mode::Sculpt, wired = sculpted && wires;
		const bool mirrored = Dot(Cross(matrix.Column(0), matrix.Column(1)), matrix.Column(2)) < 0.0;
		if (big.mesh == mesh && big.parts == parts && big.edited == edited && big.sculpted == sculpted && big.wired == wired && big.mirrored == mirrored)
			return;
		const auto links = LinksOf(*mesh, big.links);
		const bool same = links == big.links && !big.pieces.empty();
		std::vector<std::uint8_t> surfaces, marks;
		if (!same)
		{
			for (auto& piece : big.pieces)
				FreePiece(piece, true);
			big.pieces.clear();
			big.pieceOf.assign(mesh->FaceCount(), 0);
			const auto tree = TreeOf(*mesh);
			for (const auto& piece : tree->Boxes().Pieces())
			{
				Piece made;
				for (const auto item : piece->items)
				{
					if (item < mesh->FaceCount())
					{
						big.pieceOf[item] = static_cast<std::uint32_t>(big.pieces.size());
						made.faces.push_back(item);
					}
				}
				big.pieces.push_back(std::move(made));
			}
			// for edges and vertices no face has
			big.pieces.emplace_back();
			surfaces.assign(big.pieces.size(), 1);
			marks = surfaces;
			big.normals.resize(mesh->FaceCount());
			ForEach(big.normals.size(), 1024, Threads::All, [&](std::size_t f) { big.normals[f] = FaceNormal(*mesh, static_cast<std::uint32_t>(f)).ToFloat(); });
		}
		else
		{
			surfaces.assign(big.pieces.size(), big.mirrored != mirrored ? 1 : 0);
			if (big.mesh != mesh)
			{
				const auto faces = ChangedFaces(*big.mesh, *mesh, *links);
				ForEach(faces.size(), 1024, ThreadsFor(faces.size()), [&](std::size_t i) { big.normals[faces[i]] = FaceNormal(*mesh, faces[i]).ToFloat(); });
				for (const auto face : faces)
					surfaces[big.pieceOf[face]] = 1;
			}
			marks = surfaces;
			if (sculpted && big.mesh != mesh)
			{
				for (const auto vertex : ChangedMask(*big.mesh, *mesh))
				{
					for (const auto corner : links->CornersOf(vertex))
						marks[big.pieceOf[links->FaceOf(corner)]] = 1;
				}
			}
			marks.back() = 1;
			if (big.edited != edited || big.sculpted != sculpted || big.wired != wired || !big.parts != !parts || (parts && (parts->Kinds() != big.parts->Kinds() || !big.parts->Fits(*mesh))))
				std::ranges::fill(marks, std::uint8_t(1));
			else if (parts && parts != big.parts)
			{
				auto touch = [&](std::uint32_t vertex) {
					for (const auto corner : links->CornersOf(vertex))
						marks[big.pieceOf[links->FaceOf(corner)]] = 1;
				};
				for (std::uint32_t v = 0; v < parts->vertices.size(); ++v)
				{
					if (parts->vertices[v] != big.parts->vertices[v])
						touch(v);
				}
				for (std::uint32_t e = 0; e < parts->edges.size(); ++e)
				{
					if (parts->edges[e] != big.parts->edges[e])
						touch(mesh->edges[e].a);
				}
				for (std::uint32_t f = 0; f < parts->faces.size(); ++f)
				{
					if (parts->faces[f] != big.parts->faces[f])
						marks[big.pieceOf[f]] = 1;
				}
				for (const auto* which : {parts.get(), big.parts.get()})
				{
					if (const auto vertex = which->Active(PartKind::Vertices); vertex != MeshParts::None)
						touch(vertex);
					if (const auto edge = which->Active(PartKind::Edges); edge != MeshParts::None)
						touch(mesh->edges[edge].a);
					if (const auto face = which->Active(PartKind::Faces); face != MeshParts::None)
						marks[big.pieceOf[face]] = 1;
				}
			}
		}
		const bool moved = big.mesh != mesh;
		big.mesh = mesh;
		big.links = links;
		big.parts = parts;
		big.edited = edited;
		big.sculpted = sculpted;
		big.wired = wired;
		big.mirrored = mirrored;
		std::vector<std::uint32_t> both, only;
		for (std::uint32_t i = 0; i < big.pieces.size(); ++i)
		{
			if (surfaces[i])
				both.push_back(i);
			else if (marks[i])
				only.push_back(i);
		}
		MakePieces(big, both, true);
		MakePieces(big, only, false);
		if (moved || edited)
		{
			for (int marks_ : big.wires)
				target_.FreeMarks(marks_);
			big.wires.clear();
		}
		if (wires && !edited && big.wires.empty())
		{
			std::vector<MeshMark> edges;
			AddEdges(*mesh, math::Matrix3x4d::Identity(), {}, colors_.wire, edges);
			if (!edges.empty())
				big.wires.push_back(target_.MakeMarks(big.place, {}, MarkKind::Lines, MarkLayer::Wire, edges));
		}
	}

	void LiveMeshes::MakePieces(Big& big, std::span<const std::uint32_t> pieces, bool surfaces)
	{
		struct Work
		{
			Vector3d corner;
			std::vector<SurfacePart> parts;
			std::vector<MeshMark> marks[3];
			std::vector<MeshMark> wires;
		};
		const auto& mesh = *big.mesh;
		const auto* parts = big.parts && big.parts->Fits(mesh) ? big.parts.get() : nullptr;
		const auto* mask = MaskOf(mesh);
		std::vector<Work> made(pieces.size());
		ForEach(pieces.size(), 4, pieces.size() > 4 ? Threads::All : Threads::One, [&](std::size_t i) {
			const auto& piece = big.pieces[pieces[i]];
			auto& work = made[i];
			const bool loose = pieces[i] + 1 == big.pieces.size();
			if (!piece.faces.empty())
				work.corner = PointOf(mesh, mesh.cornerVerts[mesh.FaceStart(piece.faces.front())]);
			if (surfaces && !loose)
			{
				work.parts = SurfaceOf(mesh, *big.links, piece.faces, work.corner, nullptr, big.normals);
				for (auto& part : work.parts)
				{
					for (std::size_t k = 0; big.mirrored && k + 2 < part.indices.size(); k += 3)
						std::swap(part.indices[k], part.indices[k + 2]);
				}
			}
			const auto place = [&](std::uint32_t vertex) { return (PointOf(mesh, vertex) - work.corner).ToFloat(); };
			std::vector<std::uint32_t> triangles;
			if (big.sculpted)
			{
				const auto dark = [&](std::uint32_t vertex) { return static_cast<ShapeColor>((*mask)[vertex] * MaskDark) << 24; };
				for (const auto face : piece.faces)
				{
					if (mesh.FaceHidden(face))
						continue;
					const auto first = mesh.FaceStart(face), end = first + mesh.FaceSize(face);
					bool masked = false;
					for (auto corner = first; corner < end; ++corner)
					{
						masked = masked || (mask && (*mask)[mesh.cornerVerts[corner]] > 0.0f);
						if (const auto e = mesh.cornerEdges[corner]; big.wired && big.links->CornerOfEdge(e) == corner)
						{
							for (const auto vertex : {mesh.edges[e].a, mesh.edges[e].b})
								work.wires.push_back({place(vertex), colors_.wire});
						}
					}
					if (!masked)
						continue;
					hammermesh::Triangulate(mesh, face, triangles);
					for (const auto corner : triangles)
						work.marks[0].push_back({place(mesh.cornerVerts[corner]), dark(mesh.cornerVerts[corner])});
				}
			}
			if (!parts)
				return;
			const auto active = [&](PartKind kind, std::uint32_t which) { return parts->Active(kind) == which; };
			const auto edge = [&](std::uint32_t e) {
				for (const auto vertex : {mesh.edges[e].a, mesh.edges[e].b})
				{
					const bool on = parts->kind == PartKind::Vertices ? parts->vertices[vertex] : parts->edges[e];
					work.marks[1].push_back({place(vertex), active(PartKind::Edges, e) ? colors_.active : on ? colors_.selected : colors_.edge});
				}
			};
			const auto dot = [&](std::uint32_t vertex) {
				work.marks[2].push_back({place(vertex), active(PartKind::Vertices, vertex) ? colors_.active : parts->vertices[vertex] ? colors_.selected : colors_.vertex});
			};
			const bool dots = parts->kind == PartKind::Vertices;
			if (loose)
			{
				std::vector<std::uint8_t> used(mesh.VertexCount());
				for (std::uint32_t e = 0; e < mesh.EdgeCount(); ++e)
				{
					if (big.links->CornerOfEdge(e) != MeshLinks::None)
						continue;
					if (!mesh.VertexHidden(mesh.edges[e].a) && !mesh.VertexHidden(mesh.edges[e].b))
						edge(e);
				}
				for (std::uint32_t v = 0; dots && v < mesh.VertexCount(); ++v)
				{
					if (big.links->CornersOf(v).empty() && !mesh.VertexHidden(v))
						dot(v);
				}
				return;
			}
			for (const auto face : piece.faces)
			{
				if (mesh.FaceHidden(face))
					continue;
				const auto first = mesh.FaceStart(face);
				for (auto corner = first; corner < first + mesh.FaceSize(face); ++corner)
				{
					// drawn with the first face that has it
					const auto e = mesh.cornerEdges[corner];
					if (const auto owner = big.links->CornerOfEdge(e); owner == corner || mesh.FaceHidden(big.links->FaceOf(owner)))
						edge(e);
					const auto vertex = mesh.cornerVerts[corner];
					if (dots && *std::ranges::find_if(big.links->CornersOf(vertex), [&](std::uint32_t each) { return !mesh.FaceHidden(big.links->FaceOf(each)); }) == corner)
						dot(vertex);
				}
				if (parts->Picks(PartKind::Faces))
				{
					Vector3d middle;
					for (auto corner = first; corner < first + mesh.FaceSize(face); ++corner)
						middle += (PointOf(mesh, mesh.cornerVerts[corner]) - work.corner) / static_cast<double>(mesh.FaceSize(face));
					work.marks[2].push_back({middle.ToFloat(), active(PartKind::Faces, face) ? colors_.active : parts->faces[face] ? colors_.selected : colors_.vertex});
				}
				if (!parts->faces[face])
					continue;
				hammermesh::Triangulate(mesh, face, triangles);
				for (const auto corner : triangles)
					work.marks[0].push_back({place(mesh.cornerVerts[corner]), colors_.face});
			}
		});
		constexpr MarkKind kinds[] = {MarkKind::Faces, MarkKind::Lines, MarkKind::Dots};
		constexpr MarkLayer layers[] = {MarkLayer::EditFaces, MarkLayer::EditEdges, MarkLayer::EditVertices};
		for (std::size_t i = 0; i < pieces.size(); ++i)
		{
			auto& piece = big.pieces[pieces[i]];
			FreePiece(piece, surfaces);
			for (const auto& part : made[i].parts)
				piece.meshes.push_back(target_.MakeMesh(big.place, made[i].corner, MaterialOf(mesh, part.material), part));
			for (int k = 0; k < 3; ++k)
			{
				if (!made[i].marks[k].empty())
					piece.marks.push_back(target_.MakeMarks(big.place, made[i].corner, kinds[k], layers[k], made[i].marks[k]));
			}
			if (!made[i].wires.empty())
				piece.marks.push_back(target_.MakeMarks(big.place, made[i].corner, MarkKind::Lines, MarkLayer::Wire, made[i].wires));
		}
	}

	void LiveMeshes::MakeOutlines()
	{
		for (int marks : outlines_)
			target_.FreeMarks(marks);
		outlines_.clear();
		outlined_.clear();
		if (editor_.mode != Mode::Object)
			return;
		std::vector<MeshMark> marks;
		std::optional<Vector3d> corner;
		for (const auto& found : editor_.SomeSelected(MostOutlines / 12))
		{
			const auto& object = editor_.Shown(found->id);
			const auto* mesh = object ? MeshOf(*object) : nullptr;
			if (!mesh || !Has(object->id) || mesh->EdgeCount() > MostOutlined || marks.size() > MostOutlines * 2)
				continue;
			// near enough for floats
			if (corner && Distance(*corner, object->placement.origin) > 65536.0)
				continue;
			if (!corner)
				corner = object->placement.origin;
			AddEdges(*mesh, MatrixOf(object->placement), *corner, colors_.selected, marks);
			outlined_.insert(object->id);
		}
		if (!marks.empty())
			outlines_.push_back(target_.MakeMarks(carried_.empty() ? world_ : carry_, *corner, MarkKind::Lines, MarkLayer::Selected, marks));
	}
}

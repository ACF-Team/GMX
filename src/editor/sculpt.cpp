#include "editor/sculpt.h"

#include "editor/runs.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace gmx::editor
{
	using hammermesh::Array;
	using hammermesh::Double3;
	using hammermesh::MeshData;
	using math::Vector3d;
	using math::Vector3f;

	namespace
	{
		constexpr std::uint32_t None = ~0u;
		/// Few enough that starting threads costs more
		constexpr std::size_t FewPieces = 4;
		constexpr std::size_t Run = 1024;
		/// Of a clay strip, how round its corners are and how far over the surface it works
		constexpr double TipRoundness = 0.18, TipHeight = 0.18;
		/// How much Crease pulls together
		constexpr double Pinch = 0.5;

		Threads For(std::size_t count)
		{
			return count > 2 * Run ? Threads::All : Threads::One;
		}

		/// True for the first to ask
		bool Take(std::uint8_t& flag)
		{
			std::atomic_ref<std::uint8_t> shared(flag);
			return !shared.load(std::memory_order_relaxed) && !shared.exchange(1, std::memory_order_relaxed);
		}

		/// fn(i, list) for each of some, and all the lists together
		template <class Fn>
		std::vector<std::uint32_t> Collected(std::size_t count, Fn&& fn)
		{
			const std::size_t runs = (count + Run - 1) / Run;
			std::vector<std::vector<std::uint32_t>> found(runs);
			ForEach(count, Run, For(count), [&](std::size_t i) { fn(i, found[i / Run]); });
			if (runs == 1)
				return std::move(found.front());
			std::size_t total = 0;
			for (const auto& some : found)
				total += some.size();
			std::vector<std::uint32_t> all;
			all.reserve(total);
			for (const auto& some : found)
				all.insert(all.end(), some.begin(), some.end());
			return all;
		}

		Vector3d Of(const Double3& v)
		{
			return {v.x, v.y, v.z};
		}

		int GroupOf(const MeshData& mesh)
		{
			const int found = mesh.FindGroup(MaskGroup);
			return found >= 0 && mesh.groups[static_cast<std::size_t>(found)].weights.size() == mesh.VertexCount() ? found : -1;
		}
	}

	double FalloffAt(Falloff falloff, double p)
	{
		p = std::clamp(p, 0.0, 1.0);
		switch (falloff)
		{
		case Falloff::Smooth:
			return p * p * (3.0 - 2.0 * p);
		case Falloff::Smoother:
			return p * p * p * (p * (p * 6.0 - 15.0) + 10.0);
		case Falloff::Sphere:
			return std::sqrt(p * (2.0 - p));
		case Falloff::Root:
			return std::sqrt(p);
		case Falloff::Sharp:
			return p * p;
		case Falloff::Linear:
			return p;
		case Falloff::Sharper:
			return p * p * p * p;
		case Falloff::InverseSquare:
			return p * (2.0 - p);
		case Falloff::Constant:
			return p > 0.0 ? 1.0 : 0.0;
		}
		return 0.0;
	}

	Brush Brush::Of(BrushKind kind)
	{
		Brush brush;
		brush.kind = kind;
		switch (kind)
		{
		case BrushKind::ClayStrips:
			brush.falloff = Falloff::Smoother;
			brush.spacing = 5.0;
			brush.around = 1.55;
			brush.builds = true;
			brush.evens = false;
			break;
		case BrushKind::Crease:
			brush.strength = 0.25;
			brush.subtract = true;
			break;
		case BrushKind::Smooth:
			brush.strength = 0.7;
			brush.spacing = 5.0;
			brush.builds = true;
			brush.evens = false;
			break;
		case BrushKind::Grab:
			brush.strength = 0.4;
			brush.strengthPressure = false;
			brush.evens = false;
			break;
		case BrushKind::Mask:
			brush.builds = true;
			break;
		default:
			break;
		}
		return brush;
	}

	double Brush::SizeAt(double pressure) const
	{
		if (!radiusPressure)
			return 1.0;
		return kind == BrushKind::ClayStrips ? std::max(0.3, std::pow(pressure, 1.5)) : std::max(0.02, pressure);
	}

	double Brush::Evenness(double apart) const
	{
		if (!evens || spacing >= 100.0)
			return 1.0;
		// how much dabs in a row add up to where they do most, their middles apart along the diameter from -1 to 1
		const double step = std::max(spacing * apart, 0.1) / 50.0;
		double most = 0.0;
		for (int i = 0; i < 10; ++i)
		{
			double sum = 0.0;
			for (double at = i * 0.1 - 1.0; at < 1.0; at += step)
				sum += FalloffAt(falloff, 1.0 - std::abs(at));
			most = std::max(most, sum);
		}
		return most > 0.0 ? 1.0 / most : 1.0;
	}

	const Array<float>* MaskOf(const MeshData& mesh)
	{
		const int group = GroupOf(mesh);
		return group >= 0 ? &mesh.groups[static_cast<std::size_t>(group)].weights : nullptr;
	}

	MeshPtr WithoutMask(const MeshPtr& mesh)
	{
		const int group = GroupOf(*mesh);
		if (group < 0)
			return nullptr;
		auto changed = std::make_shared<MeshData>(*mesh);
		auto& weights = changed->groups[static_cast<std::size_t>(group)].weights;
		bool any = false;
		for (std::uint32_t v = 0; v < mesh->VertexCount(); ++v)
		{
			if (mesh->VertexHidden(v))
				any = any || weights[v] > 0.0f;
			else if (weights[v] != 0.0f)
				weights.Set(v, 0.0f);
		}
		if (!any)
			changed->groups.erase(changed->groups.begin() + group);
		return changed;
	}

	MeshPtr WithMaskInverted(const MeshPtr& mesh)
	{
		auto changed = std::make_shared<MeshData>(*mesh);
		const int group = GroupOf(*mesh);
		std::vector<float> weights = group >= 0 ? mesh->groups[static_cast<std::size_t>(group)].weights.ToVector() : std::vector<float>(mesh->VertexCount());
		bool any = false;
		for (std::uint32_t v = 0; v < weights.size(); ++v)
		{
			if (!mesh->VertexHidden(v))
				weights[v] = 1.0f - weights[v];
			any = any || weights[v] > 0.0f;
		}
		if (group >= 0 && !any)
			changed->groups.erase(changed->groups.begin() + group);
		else if (any)
		{
			auto& to = group >= 0 ? changed->groups[static_cast<std::size_t>(group)] : changed->groups.emplace_back();
			to.name = MaskGroup;
			to.weights.assign(weights);
		}
		return changed;
	}

	SculptMesh::SculptMesh(MeshPtr mesh) : mesh_(std::move(mesh)), data_(*mesh_)
	{
		Reset();
	}

	void SculptMesh::Reset()
	{
		links_ = LinksOf(data_);
		tree_ = TreeOf(*mesh_);
		if (tree_->Worn())
			tree_ = std::make_shared<const MeshTree>(data_);
		data_.tree = tree_;
		faceFirst_ = ArrayPages(data_.faceFirst);
		faceSize_ = ArrayPages(data_.faceSize);
		cornerVerts_ = ArrayPages(data_.cornerVerts);
		ReadArrays();
		const std::size_t vertices = data_.VertexCount(), faces = data_.FaceCount();
		isStale_.assign(vertices, 0);
		isTouched_.assign(vertices, 0);
		marksV_.assign(vertices, 0);
		marksF_.assign(faces, 0);
		savedAt_.assign(vertices, None);
		MakePieces();
		FindStill();

		std::vector<std::uint8_t> sides(data_.EdgeCount());
		boundary_.assign(vertices, 0);
		if (data_.cornerEdges.size() == data_.cornerVerts.size())
		{
			const ArrayPages edges(data_.cornerEdges);
			for (std::uint32_t f = 0; f < faces; ++f)
			{
				for (auto c = faceFirst_[f]; c < faceFirst_[f] + faceSize_[f]; ++c)
				{
					if (edges[c] < sides.size() && sides[edges[c]] < 2)
						++sides[edges[c]];
				}
			}
			for (std::uint32_t e = 0; e < sides.size(); ++e)
			{
				if (sides[e] == 1)
					boundary_[data_.edges[e].a] = boundary_[data_.edges[e].b] = 1;
			}
		}

		faceNormals_.assign(faces, {});
		normals_.assign(vertices, {});
		std::vector<std::uint32_t> all(faces);
		for (std::uint32_t f = 0; f < all.size(); ++f)
			all[f] = f;
		MakeNormals(all, Threads::All);
		ForEach(vertices, 4 * Run, Threads::All, [&](std::size_t v) { normals_[v] = VertexNormal(static_cast<std::uint32_t>(v)); });
	}

	void SculptMesh::MakePieces()
	{
		const auto& pieces = tree_->Boxes().Pieces();
		const std::uint32_t faces = data_.FaceCount();
		pieceOf_.assign(faces, None);
		stalePieces_.assign(pieces.size(), 0);
		loosePieces_.clear();
		owned_.clear();
		owned_.reserve(data_.VertexCount());
		firstOwned_.assign(1, 0);
		std::vector<std::uint8_t> has(data_.VertexCount());
		for (std::uint32_t p = 0; p < pieces.size(); ++p)
		{
			bool loose = false;
			for (const auto item : pieces[p]->items)
			{
				if (item < faces)
					pieceOf_[item] = p;
				else
					loose = true;
			}
			for (const auto vertex : tree_->VerticesIn(p))
			{
				if (!std::exchange(has[vertex], std::uint8_t(1)))
					owned_.push_back(vertex);
				// some that have faces too do no harm
				if (loose)
					loosePieces_.emplace(vertex, p);
			}
			firstOwned_.push_back(static_cast<std::uint32_t>(owned_.size()));
		}
	}

	void SculptMesh::FindStill()
	{
		still_.clear();
		const bool faces = !data_.hiddenFaces.empty();
		if (data_.hiddenVertices.empty() && !faces)
			return;
		still_.assign(data_.VertexCount(), 0);
		for (std::uint32_t v = 0; v < still_.size(); ++v)
		{
			const auto corners = links_->CornersOf(v);
			still_[v] = data_.VertexHidden(v) ||
				(faces && !corners.empty() && std::ranges::all_of(corners, [&](std::uint32_t corner) { return data_.FaceHidden(links_->FaceOf(corner)); }));
		}
	}

	void SculptMesh::ReadArrays()
	{
		positions_ = ArrayPages(data_.positions);
		const int group = GroupOf(data_);
		maskAt_ = group >= 0 ? static_cast<std::size_t>(group) : data_.groups.size();
		mask_ = group >= 0 ? ArrayPages(data_.groups[maskAt_].weights) : ArrayPages<float>();
	}

	bool SculptMesh::Take(const MeshPtr& mesh)
	{
		if (mesh == mesh_ && !changed_)
			return true;
		if (mesh->positions.size() != data_.positions.size() || !links_->Fits(*mesh) || mesh->edges != data_.edges)
			return false;
		const bool hidden = mesh->hiddenVertices != data_.hiddenVertices || mesh->hiddenFaces != data_.hiddenFaces;
		std::vector<std::vector<std::uint32_t>> moved(data_.positions.PageCount());
		ForEach(moved.size(), 1, Threads::All, [&](std::size_t page) {
			if (mesh->positions.SharesPage(data_.positions, page))
				return;
			std::size_t count = 0;
			const auto *a = data_.positions.Page(page, count), *b = mesh->positions.Page(page, count);
			for (std::size_t i = 0; i < count; ++i)
			{
				if (std::memcmp(a + i, b + i, sizeof(Double3)) != 0)
					moved[page].push_back(static_cast<std::uint32_t>((page << ArrayPages<Double3>::Bits) + i));
			}
		});
		data_ = *mesh;
		mesh_ = mesh;
		changed_ = false;
		partCount_ = 0;
		faceFirst_ = ArrayPages(data_.faceFirst);
		faceSize_ = ArrayPages(data_.faceSize);
		cornerVerts_ = ArrayPages(data_.cornerVerts);
		ReadArrays();
		for (const auto& some : moved)
		{
			for (const auto vertex : some)
			{
				if (!std::exchange(isStale_[vertex], std::uint8_t(1)))
					stale_.push_back(vertex);
			}
		}
		if (hidden)
			FindStill();
		RefreshTree();
		return true;
	}

	const MeshPtr& SculptMesh::Mesh()
	{
		if (std::exchange(changed_, false))
		{
			RefreshTree();
			mesh_ = std::make_shared<const MeshData>(data_);
		}
		return mesh_;
	}

	bool SculptMesh::SetScale(const Vector3d& scale)
	{
		if (!(std::min({std::abs(scale.x), std::abs(scale.y), std::abs(scale.z)}) > 1e-9) || !std::isfinite(LengthSqr(scale)))
			return false;
		scale_ = scale;
		return true;
	}

	void SculptMesh::Begin()
	{
		RefreshTree();
		if (tree_->Worn())
		{
			tree_ = std::make_shared<const MeshTree>(data_);
			data_.tree = tree_;
			MakePieces();
		}
		beforePositions_ = data_.positions;
		before_ = ArrayPages(beforePositions_);
		beforeTree_ = tree_;
		for (const auto vertex : touched_)
			isTouched_[vertex] = 0;
		touched_.clear();
		for (const auto& [vertex, normal] : saved_)
			savedAt_[vertex] = None;
		saved_.clear();
	}

	std::optional<MeshHit> SculptMesh::Cast(const Ray& ray, bool before)
	{
		if (!before || !beforeTree_)
			RefreshTree();
		return (before && beforeTree_ ? beforeTree_ : tree_)->Cast(ray, {&data_, true}, scale_);
	}

	Vector3d SculptMesh::At(std::uint32_t vertex, bool before) const
	{
		return Of(before ? before_[vertex] : positions_[vertex]);
	}

	Vector3d SculptMesh::NormalOf(std::uint32_t vertex, bool before) const
	{
		const auto saved = before ? savedAt_[vertex] : None;
		const Vector3d normal(saved != None ? saved_[saved].second : normals_[vertex]);
		return scale_ == Vector3d{1.0, 1.0, 1.0} ? normal : math::Normalized(Unscaled(normal));
	}

	void SculptMesh::MakeNormals(std::span<const std::uint32_t> faces, Threads threads)
	{
		ForEach(faces.size(), Run, threads, [&](std::size_t i) {
			const auto face = faces[i];
			const auto first = faceFirst_[face], end = first + faceSize_[face];
			if (first == end)
				return;
			const auto start = Of(positions_[cornerVerts_[first]]);
			Vector3d normal, last;
			for (auto c = first + 1; c < end; ++c)
			{
				const auto next = Of(positions_[cornerVerts_[c]]) - start;
				// clockwise
				normal += Cross(next, last);
				last = next;
			}
			faceNormals_[face] = normal.ToFloat();
		});
	}

	Vector3f SculptMesh::VertexNormal(std::uint32_t vertex) const
	{
		// each face as much as its angle there
		Vector3d sum;
		const auto at = Of(positions_[vertex]);
		for (const auto corner : links_->CornersOf(vertex))
		{
			const auto face = links_->FaceOf(corner);
			const auto first = faceFirst_[face], end = first + faceSize_[face];
			const auto a = Of(positions_[cornerVerts_[corner == first ? end - 1 : corner - 1]]) - at, b = Of(positions_[cornerVerts_[corner + 1 == end ? first : corner + 1]]) - at;
			const Vector3d normal(faceNormals_[face]);
			const double lengths = std::sqrt(LengthSqr(a) * LengthSqr(b)), size = Length(normal);
			if (lengths > 0.0 && size > 0.0)
				sum += normal * (std::acos(std::clamp(Dot(a, b) / lengths, -1.0, 1.0)) / size);
		}
		return math::Normalized(sum).ToFloat();
	}

	void SculptMesh::RefreshNormals()
	{
		if (stale_.empty())
			return;
		const auto faces = Collected(stale_.size(), [&](std::size_t i, std::vector<std::uint32_t>& found) {
			for (const auto corner : links_->CornersOf(stale_[i]))
			{
				if (const auto face = links_->FaceOf(corner); editor::Take(marksF_[face]))
					found.push_back(face);
			}
		});
		MakeNormals(faces, For(faces.size()));
		const auto vertices = Collected(faces.size(), [&](std::size_t i, std::vector<std::uint32_t>& found) {
			for (auto c = faceFirst_[faces[i]]; c < faceFirst_[faces[i]] + faceSize_[faces[i]]; ++c)
			{
				if (const auto vertex = cornerVerts_[c]; editor::Take(marksV_[vertex]))
					found.push_back(vertex);
			}
		});
		for (const auto vertex : vertices)
		{
			marksV_[vertex] = 0;
			if (beforeTree_ && savedAt_[vertex] == None)
			{
				savedAt_[vertex] = static_cast<std::uint32_t>(saved_.size());
				saved_.emplace_back(vertex, normals_[vertex]);
			}
		}
		ForEach(vertices.size(), Run, For(vertices.size()), [&](std::size_t i) { normals_[vertices[i]] = VertexNormal(vertices[i]); });
		for (const auto face : faces)
		{
			marksF_[face] = 0;
			stalePieces_[pieceOf_[face]] = 1;
		}
		for (const auto vertex : stale_)
		{
			isStale_[vertex] = 0;
			if (loosePieces_.empty())
				continue;
			const auto [first, end] = loosePieces_.equal_range(vertex);
			for (auto piece = first; piece != end; ++piece)
				stalePieces_[piece->second] = 1;
		}
		stale_.clear();
		treeStale_ = true;
	}

	void SculptMesh::RefreshTree()
	{
		RefreshNormals();
		if (!std::exchange(treeStale_, false))
			return;
		std::vector<std::uint32_t> pieces;
		for (std::uint32_t p = 0; p < stalePieces_.size(); ++p)
		{
			if (std::exchange(stalePieces_[p], std::uint8_t(0)))
				pieces.push_back(p);
		}
		tree_ = tree_->Moved(data_, pieces);
		data_.tree = tree_;
		slack_ = 0.0;
	}

	template <class Fn>
	void SculptMesh::Gather(const Vector3d& at, double reach, bool before, bool masked, Fn&& fn)
	{
		before = before && beforeTree_;
		const auto& boxes = (before ? *beforeTree_ : *tree_).Boxes();
		const double around = reach + (before ? 0.0 : slack_);
		const auto size = Unscaled({around, around, around});
		const Vector3d half{std::abs(size.x), std::abs(size.y), std::abs(size.z)};
		partCount_ = 0;
		boxes.PiecesAt({at - half, at + half}, [&](std::uint32_t piece) {
			if (partCount_ == parts_.size())
				parts_.emplace_back();
			parts_[partCount_++].piece = piece;
		});
		const bool hasMask = masked && !mask_.Empty();
		ForEach(partCount_, 1, partCount_ > FewPieces ? Threads::All : Threads::One, [&](std::size_t i) {
			auto& part = parts_[i];
			part.vertices.clear();
			part.from.clear();
			part.factors.clear();
			part.farthest = 0.0;
			for (const auto vertex : OwnedBy(part.piece))
			{
				const auto from = Scaled(At(vertex, before) - at);
				if (!(LengthSqr(from) < reach * reach) || (!still_.empty() && still_[vertex]))
					continue;
				const double factor = hasMask ? 1.0 - double(mask_[vertex]) : 1.0;
				if (!(factor > 0.0))
					continue;
				part.vertices.push_back(vertex);
				part.from.push_back(from);
				part.factors.push_back(factor);
			}
			if (!part.vertices.empty())
				fn(part);
		});
	}

	std::optional<SculptMesh::Plane> SculptMesh::PlaneAt(const Vector3d& at, double radius, const Vector3d& toEye, bool before)
	{
		RefreshNormals();
		struct Side
		{
			Vector3d normal, middle;
			double count = 0.0;
		};
		std::vector<std::array<Side, 2>> sides;
		// as many as there can be
		sides.resize(tree_->Boxes().Pieces().size());
		Gather(at, radius, before, false, [&](Part& part) {
			auto& both = sides[part.piece];
			for (std::size_t i = 0; i < part.vertices.size(); ++i)
			{
				const auto normal = NormalOf(part.vertices[i], before);
				const double weight = FalloffAt(Falloff::Smooth, 1.0 - Length(part.from[i]) / radius);
				auto& side = both[Dot(normal, toEye) <= 0.0];
				side.normal += normal * weight;
				side.middle += part.from[i] * (1.0 - weight);
				side.count += 1.0;
			}
		});
		// what faces the eye, when anything does
		for (int s = 0; s < 2; ++s)
		{
			Side sum;
			for (std::size_t i = 0; i < partCount_; ++i)
			{
				const auto& side = sides[parts_[i].piece][static_cast<std::size_t>(s)];
				sum.normal += side.normal;
				sum.middle += side.middle;
				sum.count += side.count;
			}
			if (sum.count > 0.0 && LengthSqr(sum.normal) > 0.0)
				return Plane{math::Normalized(sum.normal), sum.middle / sum.count};
		}
		return std::nullopt;
	}

	std::optional<Vector3d> SculptMesh::NormalAt(const Vector3d& point, double radius, const Vector3d& toEye, bool before)
	{
		const auto plane = PlaneAt(point, radius, Scaled(toEye), before);
		return plane ? std::optional(plane->normal) : std::nullopt;
	}

	void SculptMesh::AddFront(Part& part, const Brush& brush, const Pass& pass, bool before) const
	{
		if (!brush.frontFaces)
			return;
		for (std::size_t i = 0; i < part.vertices.size(); ++i)
			part.factors[i] *= std::max(0.0, Dot(NormalOf(part.vertices[i], before), pass.toEye));
	}

	void SculptMesh::AddFalloff(Part& part, const Brush& brush, const Pass& pass, bool before) const
	{
		AddFront(part, brush, pass, before);
		for (std::size_t i = 0; i < part.vertices.size(); ++i)
			part.factors[i] *= FalloffAt(brush.falloff, 1.0 - Length(part.from[i]) / pass.radius);
	}

	void SculptMesh::Mark(Part& part, std::uint32_t vertex)
	{
		if (!std::exchange(isTouched_[vertex], std::uint8_t(1)))
			part.fresh.push_back(vertex);
		if (!std::exchange(isStale_[vertex], std::uint8_t(1)))
			part.stale.push_back(vertex);
	}

	void SculptMesh::Collect()
	{
		for (std::size_t i = 0; i < partCount_; ++i)
		{
			auto& part = parts_[i];
			touched_.insert(touched_.end(), part.fresh.begin(), part.fresh.end());
			stale_.insert(stale_.end(), part.stale.begin(), part.stale.end());
			part.fresh.clear();
			part.stale.clear();
		}
	}

	void SculptMesh::Move()
	{
		// the pages first, each its own from then on
		std::vector<std::uint8_t> pages(data_.positions.PageCount());
		const auto threads = partCount_ > FewPieces ? Threads::All : Threads::One;
		ForEach(partCount_, 1, threads, [&](std::size_t i) {
			std::size_t last = ~std::size_t(0);
			for (const auto vertex : parts_[i].vertices)
			{
				if (const auto page = vertex >> ArrayPages<Double3>::Bits; page != last)
					std::atomic_ref(pages[last = page]).store(1, std::memory_order_relaxed);
			}
		});
		std::vector<std::uint32_t> written;
		for (std::uint32_t p = 0; p < pages.size(); ++p)
		{
			if (pages[p])
				written.push_back(p);
		}
		if (written.empty())
			return;
		std::vector<Double3*> places(pages.size());
		ForEach(written.size(), 1, written.size() > 2 ? Threads::All : Threads::One, [&](std::size_t i) {
			const auto page = written[i];
			places[page] = &data_.positions.Write(std::size_t(page) << ArrayPages<Double3>::Bits);
			positions_.SetPage(page, places[page]);
		});
		ForEach(partCount_, 1, threads, [&](std::size_t i) {
			auto& part = parts_[i];
			for (std::size_t k = 0; k < part.vertices.size(); ++k)
			{
				const auto& move = part.moves[k];
				const double far = LengthSqr(move);
				if (!(far > 0.0) || !std::isfinite(far))
					continue;
				const auto vertex = part.vertices[k];
				auto& at = places[vertex >> ArrayPages<Double3>::Bits][vertex & ArrayPages<Double3>::Mask];
				at = {at.x + move.x, at.y + move.y, at.z + move.z};
				part.farthest = std::max(part.farthest, LengthSqr(Scaled(move)));
				Mark(part, vertex);
			}
		});
		double farthest = 0.0;
		for (std::size_t i = 0; i < partCount_; ++i)
			farthest = std::max(farthest, parts_[i].farthest);
		slack_ += std::sqrt(farthest);
		Collect();
		changed_ = changed_ || farthest > 0.0;
	}

	void SculptMesh::Restore()
	{
		for (const auto vertex : touched_)
		{
			data_.positions.Write(vertex) = before_[vertex];
			if (!std::exchange(isStale_[vertex], std::uint8_t(1)))
				stale_.push_back(vertex);
		}
		if (touched_.empty())
			return;
		positions_ = ArrayPages(data_.positions);
		changed_ = true;
	}

	template <class Fn>
	void SculptMesh::ForNeighbours(std::uint32_t vertex, Fn&& fn) const
	{
		std::uint32_t few[24];
		std::vector<std::uint32_t> many;
		std::size_t count = 0;
		const auto add = [&](std::uint32_t other) {
			if (std::find(few, few + std::min(count, std::size(few)), other) != few + std::min(count, std::size(few)) || std::ranges::find(many, other) != many.end())
				return;
			if (count < std::size(few))
				few[count] = other;
			else
				many.push_back(other);
			++count;
			fn(other);
		};
		for (const auto corner : links_->CornersOf(vertex))
		{
			const auto face = links_->FaceOf(corner);
			if (data_.FaceHidden(face))
				continue;
			const auto first = faceFirst_[face], end = first + faceSize_[face];
			add(cornerVerts_[corner == first ? end - 1 : corner - 1]);
			add(cornerVerts_[corner + 1 == end ? first : corner + 1]);
		}
	}

	Vector3d SculptMesh::Between(std::uint32_t vertex, bool before) const
	{
		const auto at = At(vertex, before);
		const bool edge = boundary_[vertex];
		Vector3d sum;
		int count = 0, all = 0;
		ForNeighbours(vertex, [&](std::uint32_t other) {
			++all;
			// an open edge only along itself
			if (edge && !boundary_[other])
				return;
			sum += At(other, before) - at;
			++count;
		});
		// a corner of one stays
		return count && !(edge && all <= 2) ? at + sum / count : at;
	}

	float SculptMesh::MaskBetween(std::uint32_t vertex) const
	{
		float sum = 0.0f;
		int count = 0;
		ForNeighbours(vertex, [&](std::uint32_t other) {
			sum += mask_[other];
			++count;
		});
		return count ? sum / static_cast<float>(count) : mask_[vertex];
	}

	void SculptMesh::Smooth(const Brush& brush, const Pass& pass, double strength)
	{
		// more than a quarter goes over it again
		for (double left = std::clamp(strength, 0.0, 1.0) * 4.0; left > 1e-6; left -= 1.0)
		{
			const double part_ = std::min(left, 1.0);
			Gather(pass.at, pass.radius, false, true, [&](Part& part) {
				AddFalloff(part, brush, pass, false);
				part.moves.resize(part.vertices.size());
				for (std::size_t i = 0; i < part.vertices.size(); ++i)
				{
					const auto vertex = part.vertices[i];
					part.moves[i] = part.factors[i] > 0.0 ? (Between(vertex, false) - At(vertex, false)) * (part.factors[i] * part_) : Vector3d{};
				}
			});
			Move();
		}
	}

	void SculptMesh::Mask(const Brush& brush, const Pass& pass)
	{
		if (mask_.Empty())
		{
			if (pass.strength <= 0.0 || brush.smoothsMask)
				return;
			// one with a name and the wrong size is of no use
			if (const int found = data_.FindGroup(MaskGroup); found >= 0)
				data_.groups.erase(data_.groups.begin() + found);
			auto& group = data_.groups.emplace_back();
			group.name = MaskGroup;
			group.weights.resize(data_.VertexCount(), 0.0f);
			ReadArrays();
		}
		Gather(pass.at, pass.radius, false, false, [&](Part& part) {
			AddFalloff(part, brush, pass, false);
			part.masks.resize(part.vertices.size());
			for (std::size_t i = 0; i < part.vertices.size(); ++i)
			{
				const auto vertex = part.vertices[i];
				const double was = mask_[vertex], factor = part.factors[i] * pass.strength;
				const double to = brush.smoothsMask ? was + (double(MaskBetween(vertex)) - was) * std::min(factor, 1.0) : was + factor * (factor > 0.0 ? 1.0 - was : was);
				part.masks[i] = static_cast<float>(std::clamp(to, 0.0, 1.0));
			}
		});
		auto& weights = data_.groups[maskAt_].weights;
		for (std::size_t p = 0; p < partCount_; ++p)
		{
			for (std::size_t i = 0; i < parts_[p].vertices.size(); ++i)
			{
				const auto vertex = parts_[p].vertices[i];
				if (weights[vertex] == parts_[p].masks[i])
					continue;
				weights.Set(vertex, parts_[p].masks[i]);
				changed_ = true;
			}
		}
		mask_ = ArrayPages(weights);
	}

	void SculptMesh::Work(const Brush& brush, const Pass& pass)
	{
		const auto moves = [&](Part& part, auto&& fn) {
			part.moves.resize(part.vertices.size());
			for (std::size_t i = 0; i < part.vertices.size(); ++i)
				part.moves[i] = Unscaled(fn(i) * part.factors[i]);
		};
		const double radius = pass.radius, strength = pass.strength;
		switch (brush.kind)
		{
		case BrushKind::Draw:
			Gather(pass.at, radius, false, true, [&](Part& part) {
				AddFalloff(part, brush, pass, false);
				moves(part, [&](std::size_t) { return pass.normal * (radius * strength); });
			});
			break;
		case BrushKind::ClayStrips:
		{
			// a square that only fills what's between it and just under the surface
			const double side = pass.flipped ? -1.0 : 1.0;
			const auto middle = pass.middle + pass.normal * (radius * TipHeight * side);
			auto x = math::Cross(pass.normal, pass.moved);
			if (!(math::Normalize(x) > 0.0))
			{
				partCount_ = 0;
				return;
			}
			const auto y = math::Normalized(math::Cross(pass.normal, x)), z = pass.normal * -side;
			Gather(pass.at + Unscaled(middle), radius * std::sqrt(3.0), false, true, [&](Part& part) {
				AddFront(part, brush, pass, false);
				for (std::size_t i = 0; i < part.vertices.size(); ++i)
				{
					const double a = std::abs(Dot(part.from[i], x)) / radius, b = std::abs(Dot(part.from[i], y)) / radius, down = Dot(part.from[i], z) / radius;
					constexpr double flat = 1.0 - TipRoundness;
					double away = 0.0;
					if (std::min(a, b) > flat)
						away = std::hypot(a - flat, b - flat) / TipRoundness;
					else if (std::max(a, b) > flat)
						away = (std::max(a, b) - flat) / TipRoundness;
					part.factors[i] *= std::max(a, b) < 1.0 ? FalloffAt(brush.falloff, 1.0 - away) * std::max(0.0, down * (1.0 - down)) : 0.0;
				}
				moves(part, [&](std::size_t) { return pass.normal * (radius * strength); });
			});
			break;
		}
		case BrushKind::Inflate:
			Gather(pass.at, radius, false, true, [&](Part& part) {
				AddFalloff(part, brush, pass, false);
				moves(part, [&](std::size_t i) { return NormalOf(part.vertices[i], false) * (radius * strength); });
			});
			break;
		case BrushKind::Crease:
		{
			const double alpha = brush.strength * brush.strength;
			const double pinch = alpha > 0.0 ? std::abs(strength) * Pinch * Pinch / alpha : 0.0;
			Gather(pass.at, radius, false, true, [&](Part& part) {
				AddFalloff(part, brush, pass, false);
				moves(part, [&](std::size_t i) {
					// towards the line through the middle, not the point
					const auto in = part.from[i] * -pinch;
					return in - pass.normal * Dot(in, pass.normal) + pass.normal * (radius * strength);
				});
			});
			break;
		}
		case BrushKind::Smooth:
			if (strength >= 0.0)
				return Smooth(brush, pass, strength);
			// what smoothing would have taken away at first, more of it
			Gather(pass.at, radius, false, true, [&](Part& part) {
				AddFalloff(part, brush, pass, false);
				part.moves.resize(part.vertices.size());
				for (std::size_t i = 0; i < part.vertices.size(); ++i)
					part.moves[i] = (Between(part.vertices[i], true) - At(part.vertices[i], true)) * (part.factors[i] * std::max(strength, -1.0));
			});
			break;
		case BrushKind::Flatten:
			Gather(pass.at + Unscaled(pass.middle), radius, false, true, [&](Part& part) {
				AddFalloff(part, brush, pass, false);
				moves(part, [&](std::size_t i) { return pass.normal * (-strength * Dot(part.from[i], pass.normal)); });
			});
			break;
		case BrushKind::Grab:
			Gather(pass.at, radius, true, true, [&](Part& part) {
				AddFalloff(part, brush, pass, true);
				moves(part, [&](std::size_t) { return pass.moved * strength; });
			});
			break;
		case BrushKind::Mask:
			return Mask(brush, pass);
		}
		Move();
	}

	void SculptMesh::Do(const Brush& brush, const Dab& dab, const std::array<bool, 3>& mirror)
	{
		if (!beforeTree_)
			Begin();
		Pass main;
		main.at = dab.at;
		main.toEye = math::Normalized(Scaled(dab.toEye));
		main.moved = Scaled(dab.moved);
		main.radius = dab.radius * brush.SizeAt(dab.pressure);
		main.flipped = brush.subtract != dab.invert;
		if (!(main.radius > 0.0) || !std::isfinite(main.radius))
			return;

		// squared, small ones are easier to set then
		const double alpha = brush.strength * brush.strength, pressure = brush.strengthPressure ? dab.pressure : 1.0, side = main.flipped ? -1.0 : 1.0;
		switch (brush.kind)
		{
		case BrushKind::Draw:
		case BrushKind::Crease:
			main.strength = alpha * side * pressure * dab.evenness;
			break;
		case BrushKind::ClayStrips:
			main.strength = 0.3 * alpha * side * std::pow(pressure, 1.5) * dab.evenness;
			break;
		case BrushKind::Inflate:
			main.strength = (main.flipped ? 0.125 : 0.25) * alpha * side * pressure * dab.evenness;
			break;
		case BrushKind::Flatten:
			main.strength = main.flipped ? -0.5 * alpha * pressure * dab.evenness : alpha * pressure * (1.0 + dab.evenness) / 2.0;
			break;
		case BrushKind::Smooth:
			main.strength = alpha * side * pressure;
			break;
		case BrushKind::Grab:
			main.strength = brush.strength * (brush.strengthPressure ? dab.pressure : 1.0);
			break;
		case BrushKind::Mask:
			main.strength = brush.smoothsMask ? alpha * pressure : alpha * side * pressure * (1.0 + dab.evenness) / 2.0;
			break;
		}

		if (brush.kind == BrushKind::Draw || brush.kind == BrushKind::Crease || brush.kind == BrushKind::ClayStrips || brush.kind == BrushKind::Flatten)
		{
			if (const auto plane = PlaneAt(main.at, main.radius * brush.around, main.toEye, !brush.builds))
			{
				main.normal = plane->normal;
				main.middle = plane->middle;
			}
			else
			{
				// no vertex that near
				main.normal = math::Normalized(Unscaled(dab.normal));
				if (LengthSqr(main.normal) == 0.0)
					return;
			}
		}
		else if (brush.kind == BrushKind::Inflate || brush.frontFaces)
			RefreshNormals();
		if (brush.kind == BrushKind::Grab)
			Restore();
		if (slack_ > main.radius * 0.25)
			RefreshTree();

		for (int which = 0; which < 8; ++which)
		{
			if (((which & 1) && !mirror[0]) || ((which & 2) && !mirror[1]) || ((which & 4) && !mirror[2]))
				continue;
			auto pass = main;
			for (auto* each : {&pass.at, &pass.toEye, &pass.moved, &pass.normal, &pass.middle})
				*each = {which & 1 ? -each->x : each->x, which & 2 ? -each->y : each->y, which & 4 ? -each->z : each->z};
			Work(brush, pass);
			if (brush.autoSmooth > 0.0 && brush.kind != BrushKind::Smooth && brush.kind != BrushKind::Mask)
				Smooth(brush, pass, brush.autoSmooth);
		}
	}
}

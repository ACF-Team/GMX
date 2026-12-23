#include "editor/mesh_tree.h"

#include "editor/runs.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

namespace gmx::editor
{
	namespace
	{
		using hammermesh::Array;
		using hammermesh::Double3;
		using hammermesh::MeshData;
		using math::Vector3d;

		constexpr std::size_t PageBits = Array<Double3>::PageBits;
		constexpr std::size_t PageMask = Array<Double3>::PageSize - 1;

		// Which of a triangle's sides a ray passes is worked out the same way for both triangles beside an edge, and none
		// slips between them: "Watertight Ray/Triangle Intersection", Woop and others, 2013
		class Shot
		{
		public:
			explicit Shot(const Ray& ray) : from_(ray.from)
			{
				const Vector3d size{std::abs(ray.along.x), std::abs(ray.along.y), std::abs(ray.along.z)};
				z_ = size.x > size.y ? (size.x > size.z ? 0 : 2) : (size.y > size.z ? 1 : 2);
				x_ = (z_ + 1) % 3;
				y_ = (z_ + 2) % 3;
				if (ray.along[z_] < 0.0)
					std::swap(x_, y_);
				shearX_ = ray.along[x_] / ray.along[z_];
				shearY_ = ray.along[y_] / ray.along[z_];
				scale_ = 1.0 / ray.along[z_];
			}

			/// False without a hit. facing is over 0 when it goes in at the front
			bool Hits(const Vector3d& a, const Vector3d& b, const Vector3d& c, double& along, double& facing) const
			{
				const auto pa = a - from_, pb = b - from_, pc = c - from_;
				const double ax = pa[x_] - shearX_ * pa[z_], ay = pa[y_] - shearY_ * pa[z_];
				const double bx = pb[x_] - shearX_ * pb[z_], by = pb[y_] - shearY_ * pb[z_];
				const double cx = pc[x_] - shearX_ * pc[z_], cy = pc[y_] - shearY_ * pc[z_];
				const double u = cx * by - cy * bx, v = ax * cy - ay * cx, w = bx * ay - by * ax;
				if ((u < 0.0 || v < 0.0 || w < 0.0) && (u > 0.0 || v > 0.0 || w > 0.0))
					return false;
				const double sum = u + v + w;
				if (sum == 0.0)
					return false;
				along = (u * pa[z_] + v * pb[z_] + w * pc[z_]) * scale_ / sum;
				facing = -sum;
				return true;
			}

		private:
			Vector3d from_;
			int x_, y_, z_;
			double shearX_, shearY_, scale_;
		};

		// a ray's place on a line, 0 to 1
		double PlaceOn(const Vector3d& a, const Vector3d& b, const Vector3d& point)
		{
			const auto line = b - a;
			const double length = math::LengthSqr(line);
			return length > 0.0 ? std::clamp(math::Dot(point - a, line) / length, 0.0, 1.0) : 0.0;
		}

		double LineDistanceSqr(const Vector3d& a, const Vector3d& b, const Vector3d& point)
		{
			return math::LengthSqr(a + (b - a) * PlaceOn(a, b, point) - point);
		}

		double TriangleDistanceSqr(const Vector3d& a, const Vector3d& b, const Vector3d& c, const Vector3d& point)
		{
			const auto normal = math::Cross(b - a, c - a);
			const double area = math::LengthSqr(normal);
			if (area > 0.0)
			{
				const auto from = point - a;
				const double v = math::Dot(math::Cross(from, c - a), normal), w = math::Dot(math::Cross(b - a, from), normal);
				if (v >= 0.0 && w >= 0.0 && v + w <= area)
				{
					const double off = math::Dot(from, normal);
					return off * off / area;
				}
			}
			return std::min({LineDistanceSqr(a, b, point), LineDistanceSqr(b, c, point), LineDistanceSqr(c, a, point)});
		}

		Vector3d Scaled(const Vector3d& v, const Vector3d& scale)
		{
			return {v.x * scale.x, v.y * scale.y, v.z * scale.z};
		}

		// put in order, each once
		void Tidy(std::vector<std::uint32_t>& numbers, std::size_t total)
		{
			if (numbers.size() < total / 64)
			{
				std::ranges::sort(numbers);
				auto extra = std::ranges::unique(numbers);
				numbers.erase(extra.begin(), extra.end());
				return;
			}
			std::vector<std::uint64_t> seen(total / 64 + 1);
			for (auto number : numbers)
				seen[number / 64] |= std::uint64_t(1) << (number % 64);
			numbers.clear();
			for (std::size_t i = 0; i < seen.size(); ++i)
			{
				for (auto bits = seen[i]; bits; bits &= bits - 1)
					numbers.push_back(static_cast<std::uint32_t>(i * 64 + std::countr_zero(bits)));
			}
		}

		// numbers no flag is set for
		std::vector<std::uint32_t> Unset(const std::vector<std::atomic<std::uint8_t>>& flags)
		{
			std::vector<std::uint32_t> numbers;
			for (std::size_t i = 0; i < flags.size(); ++i)
			{
				if (!flags[i].load(std::memory_order_relaxed))
					numbers.push_back(static_cast<std::uint32_t>(i));
			}
			return numbers;
		}

		void Set(std::atomic<std::uint8_t>& flag)
		{
			if (!flag.load(std::memory_order_relaxed))
				flag.store(1, std::memory_order_relaxed);
		}

		constexpr std::size_t FaceRun = 4096;
		// few enough pieces that starting threads costs more
		constexpr std::size_t FewPieces = 8;
	}

	bool MeshTree::Layout::Same(const MeshData& mesh) const
	{
		return firstArray == mesh.faceFirst && sizeArray == mesh.faceSize && cornerArray == mesh.cornerVerts && cornerEdges == mesh.cornerEdges && edges == mesh.edges;
	}

	MeshTree::MeshTree(const MeshData& mesh, Threads threads) : positions_(mesh.positions), pages_(positions_)
	{
		auto faces = std::make_shared<Layout>();
		faces->firstArray = mesh.faceFirst;
		faces->sizeArray = mesh.faceSize;
		faces->cornerArray = mesh.cornerVerts;
		faces->first = ArrayPages(faces->firstArray);
		faces->size = ArrayPages(faces->sizeArray);
		faces->cornerVerts = ArrayPages(faces->cornerArray);
		faces->cornerEdges = mesh.cornerEdges;
		faces->edges = mesh.edges;
		faces->count = mesh.FaceCount();

		const std::size_t runs = (mesh.FaceCount() + FaceRun - 1) / FaceRun;
		std::vector<std::atomic<std::uint8_t>> usedVertices(mesh.VertexCount()), usedEdges(mesh.EdgeCount());
		std::vector<std::uint8_t> nothing(runs);
		const bool hasEdges = mesh.cornerEdges.size() == mesh.cornerVerts.size();
		ForEach(mesh.FaceCount(), FaceRun, threads, [&](std::size_t f) {
			const auto face = static_cast<std::uint32_t>(f);
			const auto start = faces->first[face], count = faces->size[face];
			for (std::uint32_t c = start; c < start + count; ++c)
			{
				Set(usedVertices[faces->cornerVerts[c]]);
				if (hasEdges && mesh.cornerEdges[c] < usedEdges.size())
					Set(usedEdges[mesh.cornerEdges[c]]);
			}
			if (!count)
				nothing[f / FaceRun] = 1;
		});
		faces->looseEdges = Unset(usedEdges);
		for (auto edge : faces->looseEdges)
		{
			Set(usedVertices[mesh.edges[edge].a]);
			Set(usedVertices[mesh.edges[edge].b]);
		}
		faces->looseVertices = Unset(usedVertices);
		layout_ = std::move(faces);

		std::vector<std::uint32_t> items(layout_->count + layout_->looseEdges.size() + layout_->looseVertices.size());
		for (std::size_t i = 0; i < items.size(); ++i)
			items[i] = static_cast<std::uint32_t>(i);
		// a face without corners is nowhere
		if (std::ranges::find(nothing, 1) != nothing.end())
			std::erase_if(items, [&](std::uint32_t item) { return item < layout_->count && !layout_->size[item]; });

		std::vector<Box> some((mesh.VertexCount() + FaceRun - 1) / FaceRun);
		ForEach(mesh.VertexCount(), FaceRun, threads, [&](std::size_t v) { some[v / FaceRun].Add(At(static_cast<std::uint32_t>(v))); });
		Box around;
		for (const auto& box : some)
			around.Add(box);
		boxes_.Build(std::move(items), around, [this](std::uint32_t item) { return BoxOf(item); }, threads);
		triangles_.resize(boxes_.Pieces().size());
		ForEach(triangles_.size(), 8, threads, [&](std::size_t p) { triangles_[p] = TrianglesOf(*boxes_.Pieces()[p]); });
	}

	Vector3d MeshTree::At(std::uint32_t vertex) const
	{
		const auto& p = pages_[vertex];
		// anything that isn't a place on a map is at 0
		auto sane = [](double v) { return std::abs(v) < 1e15 ? v : 0.0; };
		return {sane(p.x), sane(p.y), sane(p.z)};
	}

	Box MeshTree::BoxOf(std::uint32_t item) const
	{
		Box box;
		const auto& faces = *layout_;
		if (item < faces.count)
		{
			const auto first = faces.first[item], end = first + faces.size[item];
			for (std::uint32_t c = first; c < end; ++c)
				box.Add(At(faces.cornerVerts[c]));
		}
		else if (item - faces.count < faces.looseEdges.size())
		{
			const auto& edge = faces.edges[faces.looseEdges[item - faces.count]];
			box.Add(At(edge.a));
			box.Add(At(edge.b));
		}
		else
			box.Add(At(faces.looseVertices[item - faces.count - faces.looseEdges.size()]));
		return box;
	}

	std::shared_ptr<const MeshTree::Triangles> MeshTree::TrianglesOf(const BoxTree::Piece& piece) const
	{
		auto triangles = std::make_shared<Triangles>();
		const auto& faces = *layout_;
		auto& all = triangles->all;
		all.reserve(piece.items.size());
		std::vector<std::uint32_t> corners;
		std::vector<std::array<double, 3>> points;
		for (std::uint32_t place = 0; place < piece.items.size(); ++place)
		{
			const auto item = piece.items[place];
			const auto start = static_cast<std::uint32_t>(all.size());
			if (!triangles->first.empty())
				triangles->first.push_back(start);
			if (item >= faces.count)
			{
				const auto loose = item - faces.count;
				if (loose < faces.looseEdges.size())
				{
					const auto& edge = faces.edges[faces.looseEdges[loose]];
					all.push_back({item, {edge.a, edge.b, None}});
				}
				else
					all.push_back({item, {faces.looseVertices[loose - faces.looseEdges.size()], None, None}});
				continue;
			}
			const auto first = faces.first[item], size = faces.size[item];
			if (size <= 3)
			{
				Triangle triangle{item, {None, None, None}};
				for (std::uint32_t k = 0; k < size; ++k)
					triangle.vertices[k] = faces.cornerVerts[first + k];
				all.push_back(triangle);
				continue;
			}
			if (triangles->first.empty())
			{
				triangles->first.reserve(piece.items.size() + 1);
				for (std::uint32_t i = 0; i <= place; ++i)
					triangles->first.push_back(i);
			}
			points.clear();
			for (std::uint32_t k = 0; k < size; ++k)
			{
				// from its first corner, as far out the areas lose too much
				const auto point = At(faces.cornerVerts[first + k]) - At(faces.cornerVerts[first]);
				points.push_back({point.x, point.y, point.z});
			}
			hammermesh::TriangulatePolygon(size, [&](std::uint32_t k) { return points[k].data(); }, corners);
			for (std::size_t i = 0; i + 2 < corners.size(); i += 3)
				all.push_back({item, {faces.cornerVerts[first + corners[i]], faces.cornerVerts[first + corners[i + 1]], faces.cornerVerts[first + corners[i + 2]]}});
		}
		if (!triangles->first.empty())
			triangles->first.push_back(static_cast<std::uint32_t>(all.size()));
		return triangles;
	}

	bool MeshTree::Fits(const MeshData& mesh) const
	{
		return positions_ == mesh.positions && layout_->Same(mesh);
	}

	bool MeshTree::Shares(const MeshTree& other, std::size_t piece) const
	{
		return piece < boxes_.Pieces().size() && piece < other.boxes_.Pieces().size() && boxes_.Pieces()[piece] == other.boxes_.Pieces()[piece];
	}

	std::vector<std::uint32_t> MeshTree::MovedFrom(const MeshTree& before, Threads threads) const
	{
		constexpr std::size_t Run = 64;
		std::vector<std::vector<std::uint32_t>> found(pages_.Count());
		std::vector<std::uint32_t> pages;
		for (std::size_t p = 0; p < pages_.Count(); ++p)
		{
			if (pages_.Page(p) != before.pages_.Page(p))
				pages.push_back(static_cast<std::uint32_t>(p));
		}
		ForEach(pages.size(), 1, pages.size() < 16 ? Threads::One : threads, [&](std::size_t i) {
			const auto p = pages[i];
			const auto *a = pages_.Page(p), *b = before.pages_.Page(p);
			const std::size_t count = std::min(positions_.size() - (std::size_t(p) << PageBits), PageMask + 1);
			for (std::size_t run = 0; run < count; run += Run)
			{
				const std::size_t end = std::min(count, run + Run);
				if (std::memcmp(a + run, b + run, (end - run) * sizeof(Double3)) == 0)
					continue;
				for (std::size_t v = run; v < end; ++v)
				{
					if (std::memcmp(a + v, b + v, sizeof(Double3)) != 0)
						found[p].push_back(static_cast<std::uint32_t>((std::size_t(p) << PageBits) + v));
				}
			}
		});
		std::vector<std::uint32_t> moved;
		for (const auto& some : found)
			moved.insert(moved.end(), some.begin(), some.end());
		return moved;
	}

	MeshTreePtr MeshTree::Moved(const MeshData& mesh, Threads threads) const
	{
		if (mesh.positions.size() != positions_.size() || !layout_->Same(mesh))
			return nullptr;
		std::shared_ptr<MeshTree> tree(new MeshTree(*this));
		tree->positions_ = mesh.positions;
		tree->pages_ = ArrayPages(tree->positions_);
		const auto moved = tree->MovedFrom(*this, threads);
		const auto& pieces = boxes_.Pieces();
		if (moved.empty() || pieces.empty())
			return tree;

		// the pieces around where they were
		std::vector<std::uint32_t> touched;
		if (moved.size() > positions_.size() / 8)
		{
			for (std::uint32_t p = 0; p < pieces.size(); ++p)
				touched.push_back(p);
		}
		else
		{
			std::vector<std::uint8_t> flags(pieces.size());
			constexpr std::size_t Run = 16;
			for (std::size_t run = 0; run < moved.size(); run += Run)
			{
				Box box;
				for (std::size_t i = run; i < std::min(moved.size(), run + Run); ++i)
					box.Add(At(moved[i]));
				boxes_.PiecesAt(box, [&](std::uint32_t p) { flags[p] = 1; });
			}
			for (std::uint32_t p = 0; p < flags.size(); ++p)
			{
				if (flags[p])
					touched.push_back(p);
			}
		}

		tree->Refit(*this, touched, threads);
		return tree;
	}

	MeshTreePtr MeshTree::Moved(const MeshData& mesh, std::span<const std::uint32_t> pieces, Threads threads) const
	{
		if (mesh.positions.size() != positions_.size() || !layout_->Same(mesh))
			return nullptr;
		std::shared_ptr<MeshTree> tree(new MeshTree(*this));
		tree->positions_ = mesh.positions;
		tree->pages_ = ArrayPages(tree->positions_);
		tree->Refit(*this, pieces, threads);
		return tree;
	}

	void MeshTree::Refit(const MeshTree& before, std::span<const std::uint32_t> touched, Threads threads)
	{
		const auto& pieces = before.boxes_.Pieces();
		std::vector<BoxTree::PiecePtr> changed(touched.size());
		ForEach(touched.size(), 1, touched.size() < FewPieces ? Threads::One : threads, [&](std::size_t i) {
			const auto p = touched[i];
			const auto& triangles = *triangles_[p];
			Box boxes[BoxTree::PieceItems];
			for (std::uint32_t place = 0; place < pieces[p]->items.size(); ++place)
			{
				const auto [first, end] = triangles.Of(place);
				for (std::uint32_t t = first; t < end; ++t)
				{
					for (auto vertex : triangles.all[t].vertices)
					{
						if (vertex != None)
							boxes[place].Add(At(vertex));
					}
				}
			}
			changed[i] = BoxTree::Refit(*pieces[p], std::span(boxes, pieces[p]->items.size()));
			// polygons are cut by where their corners are
			if (!triangles.first.empty() || changed[i]->items != pieces[p]->items)
				triangles_[p] = TrianglesOf(*changed[i]);
		});
		boxes_.ChangePieces(touched, changed);
	}

	std::vector<std::uint32_t> MeshTree::VerticesIn(std::size_t piece) const
	{
		std::vector<std::uint32_t> vertices;
		for (const auto& triangle : triangles_[piece]->all)
		{
			for (const auto vertex : triangle.vertices)
			{
				if (vertex != None)
					vertices.push_back(vertex);
			}
		}
		return vertices;
	}

	bool MeshTree::FaceShown(std::uint32_t face, const Showing& showing) const
	{
		return !showing.hidden || face >= showing.hidden->hiddenFaces.size() || !showing.hidden->hiddenFaces[face];
	}

	bool MeshTree::VertexShown(std::uint32_t vertex, const Showing& showing) const
	{
		return !showing.hidden || vertex >= showing.hidden->hiddenVertices.size() || !showing.hidden->hiddenVertices[vertex];
	}

	Vector3d MeshTree::NormalOf(std::uint32_t face) const
	{
		const auto first = layout_->first[face], size = layout_->size[face];
		const auto origin = At(layout_->cornerVerts[first]);
		Vector3d normal, last;
		for (std::uint32_t k = 1; k < size; ++k)
		{
			const auto point = At(layout_->cornerVerts[first + k]) - origin;
			// clockwise seen from the front
			normal += math::Cross(point, last);
			last = point;
		}
		return math::Normalized(normal);
	}

	std::optional<MeshHit> MeshTree::Cast(const Ray& ray, const Showing& showing, const Vector3d& scale) const
	{
		if (!(math::LengthSqr(ray.along) > 0.0))
			return std::nullopt;
		const Shot shot(ray);
		std::uint32_t face = None;
		bool back = false;
		double most = ray.most;
		boxes_.Cast(ray, 0.0, 0.0, most, [&](std::uint32_t item, std::uint32_t piece, std::uint32_t place) {
			if (item >= layout_->count || !FaceShown(item, showing))
				return;
			const auto& triangles = *triangles_[piece];
			const auto [first, end] = triangles.Of(place);
			for (std::uint32_t t = first; t < end; ++t)
			{
				const auto& v = triangles.all[t].vertices;
				double along, facing;
				if (v[2] == None || !shot.Hits(At(v[0]), At(v[1]), At(v[2]), along, facing))
					continue;
				if (!(along >= 0.0 && along <= most) || (along == most && face != None && item > face) || (facing < 0.0 && !showing.backs))
					continue;
				most = along;
				face = item;
				back = facing < 0.0;
			}
		});
		if (face == None)
			return std::nullopt;

		MeshHit hit;
		hit.along = most;
		hit.point = ray.At(most);
		hit.normal = NormalOf(face);
		hit.face = face;
		hit.back = back;
		const auto first = layout_->first[face], size = layout_->size[face];
		double nearest = Box::Infinity, nearestSide = Box::Infinity;
		for (std::uint32_t k = 0; k < size; ++k)
		{
			const auto c = first + k, next = first + (k + 1) % size;
			const auto a = Scaled(At(layout_->cornerVerts[c]) - hit.point, scale), b = Scaled(At(layout_->cornerVerts[next]) - hit.point, scale);
			if (math::LengthSqr(a) < nearest)
			{
				nearest = math::LengthSqr(a);
				hit.corner = c;
			}
			if (const double distance = LineDistanceSqr(a, b, {}); distance < nearestSide)
			{
				nearestSide = distance;
				hit.side = c;
			}
		}
		hit.vertex = layout_->cornerVerts[hit.corner];
		hit.edge = layout_->cornerEdges.size() == layout_->cornerArray.size() ? layout_->cornerEdges[hit.side] : None;
		return hit;
	}

	bool MeshTree::Covered(const Vector3d& point, const Eye& eye, const Showing& showing, std::uint32_t vertex, std::uint32_t other) const
	{
		// from the point back to the eye
		Ray ray{point, eye.parallel ? -eye.point : eye.point - point, eye.parallel ? Box::Infinity : 1.0};
		if (eye.parallel && eye.cut)
			ray.most = std::max(0.0, eye.cut->Above(point) / math::Dot(eye.point, eye.cut->normal));
		const double length = math::Length(ray.along);
		if (!(length > 0.0))
			return false;
		// what the point itself lies on doesn't cover it
		const double least = (1e-5 + 1e-7 * (eye.parallel ? 0.0 : length) + 1e-14 * (math::Length(point) + math::Length(eye.point))) / length;
		const Shot shot(ray);
		double most = ray.most;
		boxes_.Cast(ray, 0.0, 0.0, most, [&](std::uint32_t item, std::uint32_t piece, std::uint32_t place) {
			if (most < 0.0 || item >= layout_->count || !FaceShown(item, showing))
				return;
			const auto& triangles = *triangles_[piece];
			const auto [first, end] = triangles.Of(place);
			for (std::uint32_t t = first; t < end; ++t)
			{
				const auto& v = triangles.all[t].vertices;
				double along, facing;
				if (v[2] == None || !shot.Hits(At(v[0]), At(v[1]), At(v[2]), along, facing) || !(along > least && along < most))
					continue;
				if (facing > 0.0 && !showing.backs)
					continue;
				if (vertex != None)
				{
					const auto corners = layout_->first[item], size = layout_->size[item];
					bool one = false, both = other == None;
					for (std::uint32_t c = corners; c < corners + size; ++c)
					{
						one |= layout_->cornerVerts[c] == vertex;
						both |= layout_->cornerVerts[c] == other;
					}
					if (one && both)
						continue;
				}
				most = -1.0;
				return;
			}
		});
		return most < 0.0;
	}

	bool MeshTree::Seen(const std::vector<Vector3d>& part, const MeshChoice& choice, std::uint32_t vertex, std::uint32_t other) const
	{
		if (part.empty())
			return false;
		// its middle, then near each of its corners
		Vector3d middle;
		for (const auto& point : part)
			middle += (point - part[0]) / double(part.size());
		middle += part[0];
		auto seen = [&](const Vector3d& point) { return !Covered(point, *choice.eye, choice.showing, vertex, other) && !(choice.covered && choice.covered(point)); };
		return seen(middle) || std::ranges::any_of(part, [&](const Vector3d& point) { return seen(math::Lerp(middle, point, 0.95)); });
	}

	// add(triangle numbers of an item, whether it's all inside, list) for each item the region may touch
	template <class Fn>
	std::vector<std::uint32_t> MeshTree::Gather(const Region& region, const MeshChoice& choice, std::size_t total, Fn&& add) const
	{
		const auto cuts = boxes_.CutBy(region);
		std::vector<std::vector<std::uint32_t>> found(cuts.size());
		ForEach(cuts.size(), 1, cuts.size() < (choice.eye ? 4 : FewPieces) ? Threads::One : choice.threads, [&](std::size_t i) {
			boxes_.Walk(region, cuts[i], [&](std::uint32_t, std::uint32_t piece, std::uint32_t place, bool inside) {
				const auto& triangles = *triangles_[piece];
				const auto [first, end] = triangles.Of(place);
				add(std::span(triangles.all).subspan(first, end - first), inside, found[i]);
				return true;
			});
		});
		std::size_t count = 0;
		for (const auto& some : found)
			count += some.size();
		std::vector<std::uint32_t> all;
		all.reserve(count);
		for (const auto& some : found)
			all.insert(all.end(), some.begin(), some.end());
		Tidy(all, total);
		return all;
	}

	std::vector<std::uint32_t> MeshTree::Faces(const Region& region, const MeshChoice& choice) const
	{
		return Gather(region, choice, layout_->count, [&](std::span<const Triangle> triangles, bool inside, std::vector<std::uint32_t>& list) {
			const auto face = triangles[0].item;
			if (face >= layout_->count || !FaceShown(face, choice.showing))
				return;
			auto points = [&](const Triangle& triangle, Vector3d* out) {
				std::size_t count = 0;
				for (; count < 3 && triangle.vertices[count] != None; ++count)
					out[count] = At(triangle.vertices[count]);
				return std::span<const Vector3d>(out, count);
			};
			Vector3d three[3];
			if (choice.whole && !inside)
			{
				for (const auto& triangle : triangles)
				{
					if (!std::ranges::all_of(points(triangle, three), [&](const Vector3d& point) { return region.Contains(point); }))
						return;
				}
			}
			else if (!inside && std::ranges::none_of(triangles, [&](const Triangle& triangle) { return region.Touches(points(triangle, three)); }))
				return;
			if (choice.eye)
			{
				if (!choice.showing.backs)
				{
					const auto way = choice.eye->parallel ? choice.eye->point : At(triangles[0].vertices[0]) - choice.eye->point;
					if (math::Dot(NormalOf(face), way) >= 0.0)
						return;
				}
				// a face's own triangles don't cover it from a place on it
				if (std::ranges::none_of(triangles, [&](const Triangle& triangle) {
						return Seen(region.Clip(points(triangle, three)), choice, None, None);
					}))
					return;
			}
			list.push_back(face);
		});
	}

	// each once, as several faces have the same ones
	template <class Fn>
	std::vector<std::uint32_t> MeshTree::OnlySeen(std::vector<std::uint32_t> all, const MeshChoice& choice, Fn&& seen) const
	{
		std::vector<std::uint8_t> out(all.size());
		ForEach(all.size(), 256, all.size() > 1024 ? choice.threads : Threads::One, [&](std::size_t i) { out[i] = !seen(all[i]); });
		std::size_t i = 0;
		std::erase_if(all, [&](std::uint32_t) { return out[i++] != 0; });
		return all;
	}

	std::vector<std::uint32_t> MeshTree::Edges(const Region& region, const MeshChoice& choice) const
	{
		if (choice.eye)
		{
			auto without = choice;
			without.eye.reset();
			return OnlySeen(Edges(region, without), choice, [&](std::uint32_t edge) {
				const auto [a, b] = layout_->edges[edge];
				return Seen(region.Clip(std::array{At(a), At(b)}), choice, a, b);
			});
		}
		const bool hasEdges = layout_->cornerEdges.size() == layout_->cornerArray.size();
		return Gather(region, choice, layout_->edges.size(), [&](std::span<const Triangle> triangles, bool inside, std::vector<std::uint32_t>& list) {
			auto test = [&](std::uint32_t edge) {
				if (edge >= layout_->edges.size())
					return;
				const auto [a, b] = layout_->edges[edge];
				if (!VertexShown(a, choice.showing) || !VertexShown(b, choice.showing))
					return;
				const auto from = At(a), to = At(b);
				if (!inside && !(choice.whole ? region.Contains(from) && region.Contains(to) : region.Touches(from, to)))
					return;
				list.push_back(edge);
			};
			const auto item = triangles[0].item;
			if (item < layout_->count)
			{
				if (!hasEdges || !FaceShown(item, choice.showing))
					return;
				const auto first = layout_->first[item];
				for (std::uint32_t c = first; c < first + layout_->size[item]; ++c)
					test(layout_->cornerEdges[c]);
			}
			else if (item - layout_->count < layout_->looseEdges.size())
				test(layout_->looseEdges[item - layout_->count]);
		});
	}

	std::vector<std::uint32_t> MeshTree::Vertices(const Region& region, const MeshChoice& choice) const
	{
		if (choice.eye)
		{
			auto without = choice;
			without.eye.reset();
			return OnlySeen(Vertices(region, without), choice, [&](std::uint32_t vertex) {
				const auto point = At(vertex);
				return !Covered(point, *choice.eye, choice.showing, vertex) && !(choice.covered && choice.covered(point));
			});
		}
		return Gather(region, choice, positions_.size(), [&](std::span<const Triangle> triangles, bool inside, std::vector<std::uint32_t>& list) {
			if (triangles[0].item < layout_->count && !FaceShown(triangles[0].item, choice.showing))
				return;
			for (const auto& triangle : triangles)
			{
				for (auto vertex : triangle.vertices)
				{
					if (vertex == None || !VertexShown(vertex, choice.showing))
						continue;
					if (inside || region.Contains(At(vertex)))
						list.push_back(vertex);
				}
			}
		});
	}

	Side MeshTree::Against(const Region& region) const
	{
		const auto rough = region.Roughly(Bounds());
		if (rough != Side::Touches)
			return rough;
		bool all = true, any = false;
		std::size_t seen = 0, items = 0;
		boxes_.Walk(region, [&](std::uint32_t, std::uint32_t piece, std::uint32_t place, bool inside) {
			++seen;
			const auto& triangles = *triangles_[piece];
			const auto [first, end] = triangles.Of(place);
			for (std::uint32_t t = first; t < end && !inside && (all || !any); ++t)
			{
				Vector3d points[3];
				std::size_t count = 0;
				for (; count < 3 && triangles.all[t].vertices[count] != None; ++count)
					points[count] = At(triangles.all[t].vertices[count]);
				const std::span<const Vector3d> polygon(points, count);
				all = all && std::ranges::all_of(polygon, [&](const Vector3d& point) { return region.Contains(point); });
				any = any || all || region.Touches(polygon);
			}
			any = any || inside;
			return all || !any;
		});
		for (const auto& piece : boxes_.Pieces())
			items += piece->items.size();
		return !any ? Side::Out : all && seen == items ? Side::In : Side::Touches;
	}

	std::vector<std::uint32_t> MeshTree::FacesNear(const Vector3d& point, double radius, const Showing& showing, const Vector3d& scale) const
	{
		std::vector<std::uint32_t> faces;
		double most = radius * radius;
		boxes_.Near(point, scale, most, [&](std::uint32_t item, std::uint32_t piece, std::uint32_t place) {
			if (item >= layout_->count || !FaceShown(item, showing))
				return;
			const auto [first, end] = triangles_[piece]->Of(place);
			for (std::uint32_t t = first; t < end; ++t)
			{
				const auto& v = triangles_[piece]->all[t].vertices;
				auto from = [&](std::uint32_t vertex) { return Scaled(At(vertex) - point, scale); };
				const auto a = from(v[0]), b = v[1] == None ? a : from(v[1]), c = v[2] == None ? a : from(v[2]);
				if (TriangleDistanceSqr(a, b, c, {}) <= most)
				{
					faces.push_back(item);
					return;
				}
			}
		});
		Tidy(faces, layout_->count);
		return faces;
	}

	std::vector<std::uint32_t> MeshTree::VerticesNear(const Vector3d& point, double radius, const Showing& showing, const Vector3d& scale) const
	{
		std::vector<std::uint32_t> vertices;
		double most = radius * radius;
		boxes_.Near(point, scale, most, [&](std::uint32_t item, std::uint32_t piece, std::uint32_t place) {
			if (item < layout_->count && !FaceShown(item, showing))
				return;
			const auto [first, end] = triangles_[piece]->Of(place);
			for (std::uint32_t t = first; t < end; ++t)
			{
				for (auto vertex : triangles_[piece]->all[t].vertices)
				{
					if (vertex != None && VertexShown(vertex, showing) && math::LengthSqr(Scaled(At(vertex) - point, scale)) <= most)
						vertices.push_back(vertex);
				}
			}
		});
		Tidy(vertices, positions_.size());
		return vertices;
	}

	namespace
	{
		// for the pointers in meshes, by where the mesh is
		std::mutex& LockFor(const MeshData& mesh)
		{
			static std::array<std::mutex, 64> locks;
			return locks[(reinterpret_cast<std::uintptr_t>(&mesh) >> 6) % locks.size()];
		}

		MeshTreePtr Kept(const MeshData& mesh)
		{
			std::scoped_lock lock(LockFor(mesh));
			return std::static_pointer_cast<const MeshTree>(mesh.tree);
		}
	}

	MeshTreePtr TreeOf(const MeshData& mesh, Threads threads)
	{
		auto tree = Kept(mesh);
		if (tree && tree->Fits(mesh))
			return tree;
		if (tree)
			tree = tree->Moved(mesh, threads);
		if (!tree || tree->Worn())
			tree = std::make_shared<const MeshTree>(mesh, threads);
		std::scoped_lock lock(LockFor(mesh));
		mesh.tree = tree;
		return tree;
	}

	MeshTreePtr MadeTreeOf(const MeshData& mesh)
	{
		auto tree = Kept(mesh);
		return tree && tree->Fits(mesh) ? tree : nullptr;
	}
}

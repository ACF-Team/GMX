#include "editor/spatial_index.h"

#include "editor/runs.h"

#include <algorithm>
#include <atomic>

namespace gmx::editor
{
	namespace
	{
		constexpr std::size_t Run = 256;
		// moved fewer than this and starting threads costs more
		constexpr std::size_t Few = 1024;

		template <class Bucket>
		auto PlaceOf(Bucket& bucket, Id id)
		{
			return std::lower_bound(bucket.begin(), bucket.end(), id, [](const auto& place, Id than) { return place.id < than; });
		}

		bool SameBox(const Object& a, const Object& b)
		{
			return a.placement == b.placement && a.shape == b.shape && a.entity == b.entity && a.settings == b.settings;
		}
	}

	SpatialIndex::SpatialIndex(Document& document, SizeOf sizeOf, Threads threads) : SpatialIndex(std::move(sizeOf), threads)
	{
		Build(document.Objects());
		document.Watch([this, alive = std::weak_ptr<int>(alive_)](const Edit& edit) {
			if (!alive.expired())
				Follow(edit);
		});
	}

	Box SpatialIndex::Measured(const Object& object) const
	{
		const auto box = QuickBoundsOf(object, sizeOf_);
		return box.Finite() ? box : Box{};
	}

	std::uint32_t SpatialIndex::Find(Id id) const
	{
		const auto& bucket = buckets_[Table::BucketOf(id)];
		const auto place = PlaceOf(bucket, id);
		return place != bucket.end() && place->id == id ? place->slot : None;
	}

	Box SpatialIndex::BoundsOf(Id id) const
	{
		const auto slot = Find(id);
		return slot == None ? Box{} : slots_[slot].box;
	}

	void SpatialIndex::Build(const Table& objects)
	{
		std::vector<std::uint32_t> starts(Table::BucketCount);
		std::uint32_t sum = 0;
		for (std::size_t b = 0; b < starts.size(); ++b)
		{
			starts[b] = sum;
			sum += static_cast<std::uint32_t>(objects.At(b).size());
		}
		size_ = sum;
		free_.clear();
		slots_.clear();
		slots_.resize(sum);
		ForEach(starts.size(), 8, threads_, [&](std::size_t b) {
			const auto& from = objects.At(b);
			auto& bucket = buckets_[b];
			bucket.resize(from.size());
			for (std::size_t i = 0; i < from.size(); ++i)
			{
				const auto slot = starts[b] + static_cast<std::uint32_t>(i);
				bucket[i] = {from[i]->id, slot};
				slots_[slot].object = from[i];
				slots_[slot].box = Measured(*from[i]);
			}
		});
		Rebuild();
	}

	void SpatialIndex::Rebuild()
	{
		std::vector<std::uint32_t> items;
		Box around;
		items.reserve(size_);
		for (std::uint32_t s = 0; s < slots_.size(); ++s)
		{
			slots_[s].piece = None;
			if (!slots_[s].object || slots_[s].box.Empty())
				continue;
			items.push_back(s);
			around.Add(slots_[s].box);
		}
		tree_.Build(std::move(items), around, [this](std::uint32_t slot) -> Box { return slots_[slot].box; }, threads_);
		const auto& pieces = tree_.Pieces();
		ForEach(pieces.size(), 16, threads_, [&](std::size_t p) {
			for (auto slot : pieces[p]->items)
				slots_[slot].piece = static_cast<std::uint32_t>(p);
		});
	}

	void SpatialIndex::Follow(const Edit& edit)
	{
		std::vector<std::pair<Id, ObjectPtr>> changes;
		changes.reserve(edit.changes.size());
		for (const auto& change : edit.changes)
			changes.emplace_back(change.Of(), change.after);
		Change(changes, false);
	}

	void SpatialIndex::Measure(std::span<const Id> ids)
	{
		std::vector<Id> each(ids.begin(), ids.end());
		std::ranges::sort(each);
		const auto extra = std::ranges::unique(each);
		each.erase(extra.begin(), extra.end());
		std::vector<std::pair<Id, ObjectPtr>> changes;
		for (auto id : each)
		{
			if (const auto slot = Find(id); slot != None)
				changes.emplace_back(id, slots_[slot].object);
		}
		Change(changes, true);
	}

	void SpatialIndex::Change(std::span<const std::pair<Id, ObjectPtr>> changes, bool measure)
	{
		enum : std::uint8_t
		{
			Same,
			Stays,
			// into the tree, out of it, or to another piece
			Leaves,
			Unknown,
		};
		std::vector<std::uint8_t> found(changes.size());
		std::vector<std::uint32_t> slots(changes.size()), pieces(changes.size());
		auto put = [&](std::size_t i, const Box& box) {
			auto& at = slots_[slots[i]];
			at.object = changes[i].second;
			pieces[i] = at.piece;
			if (box == at.box || (box.Empty() && at.box.Empty()))
				return;
			at.box = box;
			// it stays where it still fits
			const bool fits = at.piece != None && !box.Empty() && tree_.Pieces()[at.piece]->box.Contains(box);
			found[i] = fits ? Stays : Leaves;
			if (!fits)
				at.piece = None;
		};
		std::vector<Box> fresh(changes.size());
		ForEach(changes.size(), Run, changes.size() < Few ? Threads::One : threads_, [&](std::size_t i) {
			const auto& [id, object] = changes[i];
			slots[i] = Find(id);
			// hidden, renamed or moved to a folder
			if (!measure && object && slots[i] != None && SameBox(*slots_[slots[i]].object, *object))
			{
				slots_[slots[i]].object = object;
				return;
			}
			if (object)
				fresh[i] = Measured(*object);
			if (slots[i] == None)
				found[i] = Unknown;
			else
				put(i, fresh[i]);
		});

		std::vector<std::uint8_t> touched(tree_.Pieces().size());
		std::vector<std::uint32_t> loose;
		bool changed = false;
		for (std::size_t i = 0; i < changes.size(); ++i)
		{
			const auto& [id, object] = changes[i];
			auto& bucket = buckets_[Table::BucketOf(id)];
			if (found[i] == Unknown)
			{
				found[i] = Same;
				if (!object)
					continue;
				if (free_.empty())
				{
					free_.push_back(static_cast<std::uint32_t>(slots_.size()));
					slots_.emplace_back();
				}
				slots[i] = free_.back();
				free_.pop_back();
				bucket.insert(PlaceOf(bucket, id), {id, slots[i]});
				++size_;
				put(i, fresh[i]);
			}
			else if (!object)
			{
				bucket.erase(PlaceOf(bucket, id));
				free_.push_back(slots[i]);
				--size_;
			}
			if (found[i] == Same)
				continue;
			changed = true;
			if (pieces[i] != None)
				touched[pieces[i]] = std::max(touched[pieces[i]], found[i]);
			if (found[i] == Leaves && !fresh[i].Empty())
				loose.push_back(slots[i]);
		}
		if (!changed)
			return;
		if (loose.size() > size_ / 2)
			Rebuild();
		else
			Replace(std::move(loose), std::move(touched));
	}

	void SpatialIndex::Replace(std::vector<std::uint32_t> loose, std::vector<std::uint8_t> touched)
	{
		const BoxTree::BoxOf boxOf = [this](std::uint32_t slot) -> Box { return slots_[slot].box; };
		auto pieces = tree_.Pieces();
		// those with others in them, and those whose items only moved
		std::vector<std::uint32_t> which, moved;
		for (std::uint32_t p = 0; p < touched.size(); ++p)
		{
			if (touched[p])
				(touched[p] > 1 ? which : moved).push_back(p);
		}
		// what each of them has left
		std::vector<std::vector<std::uint32_t>> items(pieces.size());
		const Threads threads = which.size() * BoxTree::PieceItems + loose.size() < 16 * Few ? Threads::One : threads_;
		ForEach(which.size(), 4, threads, [&](std::size_t i) {
			const auto p = which[i];
			for (auto slot : pieces[p]->items)
			{
				if (slots_[slot].piece == p)
					items[p].push_back(slot);
			}
		});
		for (auto p : which)
		{
			if (items[p].size() >= BoxTree::PieceItems / 8)
				continue;
			// too few to keep a piece for
			loose.insert(loose.end(), items[p].begin(), items[p].end());
			items[p].clear();
			pieces[p] = nullptr;
		}

		std::vector<std::vector<std::uint32_t>> made;
		auto group = [&](std::vector<std::uint32_t> some) {
			Box around;
			for (auto slot : some)
				around.Add(slots_[slot].box);
			const auto ends = BoxTree::Group(some, around, boxOf, some.size() < 16 * Few ? Threads::One : threads_);
			for (std::size_t i = 0; i < ends.size(); ++i)
				made.emplace_back(some.begin() + (i ? ends[i - 1] : 0), some.begin() + ends[i]);
		};
		if (loose.size() >= BoxTree::PieceItems / 2 || std::ranges::count(pieces, nullptr) == static_cast<std::ptrdiff_t>(pieces.size()))
			group(std::move(loose));
		else
		{
			// each to the piece it makes the least bigger
			std::vector<std::uint32_t> best(loose.size());
			ForEach(loose.size(), 16, loose.size() * pieces.size() < 200000 ? Threads::One : threads_, [&](std::size_t i) {
				const auto& box = slots_[loose[i]].box;
				double least = Box::Infinity;
				for (std::uint32_t p = 0; p < pieces.size(); ++p)
				{
					if (!pieces[p])
						continue;
					auto both = pieces[p]->box;
					const double area = both.Area();
					both.Add(box);
					const double cost = both.Area() - area + area / 64.0;
					if (cost < least)
					{
						least = cost;
						best[i] = p;
					}
				}
			});
			for (std::size_t i = 0; i < loose.size(); ++i)
			{
				auto& list = items[best[i]];
				if (touched[best[i]] < 2)
				{
					touched[best[i]] = 2;
					list = pieces[best[i]]->items;
				}
				list.push_back(loose[i]);
			}
		}
		for (std::uint32_t p = 0; p < pieces.size(); ++p)
		{
			if (items[p].size() <= BoxTree::PieceItems)
				continue;
			group(std::move(items[p]));
			items[p].clear();
			pieces[p] = nullptr;
		}

		// new ones in the places of those that are gone, then after them
		std::vector<std::uint32_t> places;
		for (std::uint32_t p = 0; p < pieces.size(); ++p)
		{
			if (!pieces[p] && places.size() < made.size())
			{
				items[p] = std::move(made[places.size()]);
				places.push_back(p);
			}
		}
		for (std::size_t i = places.size(); i < made.size(); ++i)
		{
			pieces.push_back(nullptr);
			items.push_back(std::move(made[i]));
		}
		which.clear();
		for (std::uint32_t p = 0; p < items.size(); ++p)
		{
			if (!items[p].empty())
				which.push_back(p);
		}
		const auto remade = which.size();
		for (auto p : moved)
		{
			if (items[p].empty() && pieces[p])
				which.push_back(p);
		}
		ForEach(which.size(), 2, which.size() < 24 ? Threads::One : threads_, [&](std::size_t i) {
			auto& piece = pieces[which[i]];
			const auto& list = i < remade ? items[which[i]] : piece->items;
			Box boxes[BoxTree::PieceItems];
			for (std::size_t k = 0; k < list.size(); ++k)
				boxes[k] = slots_[list[k]].box;
			const std::span<const Box> all(boxes, list.size());
			piece = i < remade ? BoxTree::Make(list, all) : BoxTree::Refit(*piece, all);
		});
		if (std::ranges::find(pieces, nullptr) == pieces.end() && pieces.size() == tree_.Pieces().size())
		{
			ForEach(remade, 16, remade < 64 ? Threads::One : threads_, [&](std::size_t i) {
				for (auto slot : pieces[which[i]]->items)
					slots_[slot].piece = which[i];
			});
			std::vector<BoxTree::PiecePtr> changed;
			for (auto p : which)
				changed.push_back(pieces[p]);
			tree_.ChangePieces(which, changed);
			return;
		}
		// and the last ones where there's still a gap
		for (std::uint32_t p = 0; p < pieces.size(); ++p)
		{
			while (!pieces.empty() && !pieces.back())
				pieces.pop_back();
			if (p < pieces.size() && !pieces[p])
			{
				std::swap(pieces[p], pieces.back());
				pieces.pop_back();
				which.push_back(p);
			}
		}
		std::erase_if(which, [&](std::uint32_t p) { return p >= pieces.size(); });
		ForEach(which.size(), 16, which.size() < 64 ? Threads::One : threads_, [&](std::size_t i) {
			for (auto slot : pieces[which[i]]->items)
				slots_[slot].piece = which[i];
		});
		tree_.SetPieces(std::move(pieces));
		if (tree_.Pieces().size() > 64 + 8 * (size_ / BoxTree::PieceItems))
			Rebuild();
	}

	std::vector<SpatialIndex::Crossed> SpatialIndex::Along(const Ray& ray) const
	{
		std::vector<Crossed> all;
		double most = ray.most;
		tree_.Cast(ray, 0.0, 0.0, most, [&](std::uint32_t slot, std::uint32_t, std::uint32_t) {
			double enter, leave;
			if (Cross(slots_[slot].box, ray, enter, leave))
				all.push_back({slots_[slot].object, enter});
		});
		std::ranges::sort(all, [](const Crossed& a, const Crossed& b) { return a.enter < b.enter || (a.enter == b.enter && a.object->id < b.object->id); });
		return all;
	}

	void SpatialIndex::Cast(const Ray& ray, double reach, double slope, const std::function<void(const ObjectPtr&, double&)>& visit) const
	{
		double most = ray.most;
		tree_.Cast(ray, reach, slope, most, [&](std::uint32_t slot, std::uint32_t, std::uint32_t) {
			const auto& at = slots_[slot];
			auto box = at.box;
			const double pad = reach + slope * (math::Distance(ray.from, box.Centre()) + math::Length(box.Size()) * 0.5);
			box.low -= math::Vector3d{pad, pad, pad};
			box.high += math::Vector3d{pad, pad, pad};
			double enter, leave;
			if (Cross(box, {ray.from, ray.along, most}, enter, leave))
				visit(at.object, most);
		});
	}

	std::vector<SpatialIndex::Found> SpatialIndex::In(const Region& region) const
	{
		const auto cuts = tree_.CutBy(region);
		std::vector<std::vector<Found>> some(cuts.size());
		const Threads threads = cuts.size() < 32 ? Threads::One : threads_;
		ForEach(cuts.size(), 1, threads, [&](std::size_t i) {
			tree_.Walk(region, cuts[i], [&](std::uint32_t slot, std::uint32_t, std::uint32_t, bool inside) {
				const auto side = inside ? Side::In : region.Roughly(slots_[slot].box);
				if (side != Side::Out)
					some[i].push_back({slots_[slot].object, side == Side::In});
				return true;
			});
		});
		// by the ids' top bits, then each part by itself
		std::vector<std::uint32_t> starts(Table::BucketCount + 1);
		std::size_t count = 0;
		for (const auto& found : some)
		{
			count += found.size();
			for (const auto& one : found)
				++starts[Table::BucketOf(one.object->id) + 1];
		}
		for (std::size_t b = 0; b < Table::BucketCount; ++b)
			starts[b + 1] += starts[b];
		auto next = starts;
		std::vector<Found> all(count);
		for (auto& found : some)
		{
			for (auto& one : found)
			{
				const auto place = next[Table::BucketOf(one.object->id)]++;
				all[place] = std::move(one);
			}
		}
		ForEach(Table::BucketCount, 64, count < 16 * Few ? Threads::One : threads_, [&](std::size_t b) {
			std::sort(all.begin() + starts[b], all.begin() + starts[b + 1], [](const Found& x, const Found& y) { return x.object->id < y.object->id; });
		});
		return all;
	}

	void SpatialIndex::Each(const Region& region, const std::function<void(const ObjectPtr&, const Box&)>& fn) const
	{
		tree_.Walk(region, [&](std::uint32_t slot, std::uint32_t, std::uint32_t, bool inside) {
			const auto& at = slots_[slot];
			if (inside || region.Roughly(at.box) != Side::Out)
				fn(at.object, at.box);
			return true;
		});
	}

	std::optional<SpatialIndex::Span> SpatialIndex::SpanOf(const Region& region, const math::Vector3d& along, const std::function<bool(const Object&)>& counts) const
	{
		auto spanOf = [&](const Box& box) {
			const auto size = box.Size();
			const double middle = math::Dot(box.Centre(), along);
			const double reach = (std::abs(along.x) * size.x + std::abs(along.y) * size.y + std::abs(along.z) * size.z) * 0.5;
			return Span{middle - reach, middle + reach};
		};
		struct Part
		{
			BoxTree::Cut cut;
			Span span;
		};
		std::vector<Part> parts;
		for (const auto& cut : tree_.CutBy(region))
			parts.push_back({cut, spanOf(tree_.Pieces()[cut.piece]->box)});
		Span span{Box::Infinity, -Box::Infinity};
		auto look = [&](const Part& part) {
			tree_.Walk(region, part.cut, [&](std::uint32_t slot, std::uint32_t, std::uint32_t, bool inside) {
				const auto own = spanOf(slots_[slot].box);
				if ((own.low < span.low || own.high > span.high) && (inside || region.Roughly(slots_[slot].box) != Side::Out) && counts(*slots_[slot].object))
					span = {std::min(span.low, own.low), std::max(span.high, own.high)};
				return true;
			});
		};
		// from both ends, up to the pieces that can't add to it
		std::ranges::sort(parts, {}, [](const Part& part) { return part.span.low; });
		for (const auto& part : parts)
		{
			if (part.span.low >= span.low)
				break;
			look(part);
		}
		std::ranges::sort(parts, std::ranges::greater(), [](const Part& part) { return part.span.high; });
		for (const auto& part : parts)
		{
			if (part.span.high <= span.high)
				break;
			look(part);
		}
		return span.low <= span.high ? std::optional(span) : std::nullopt;
	}

	std::vector<SpatialIndex::Near> SpatialIndex::NearestTo(const math::Vector3d& point, std::size_t count, double most) const
	{
		struct Best
		{
			double distanceSqr;
			Id id;
			std::uint32_t slot;

			bool operator<(const Best& other) const { return distanceSqr < other.distanceSqr || (distanceSqr == other.distanceSqr && id < other.id); }
		};
		// the farthest of them on top
		std::vector<Best> best;
		double mostSqr = most * most;
		if (count)
		{
			tree_.Near(point, {1, 1, 1}, mostSqr, [&](std::uint32_t slot, std::uint32_t, std::uint32_t) {
				const Best one{slots_[slot].box.DistanceSqr(point), slots_[slot].object->id, slot};
				if (one.distanceSqr > mostSqr || (best.size() == count && !(one < best.front())))
					return;
				if (best.size() == count)
				{
					std::pop_heap(best.begin(), best.end());
					best.pop_back();
				}
				best.push_back(one);
				std::push_heap(best.begin(), best.end());
				if (best.size() == count)
					mostSqr = best.front().distanceSqr;
			});
		}
		std::sort_heap(best.begin(), best.end());
		std::vector<Near> all;
		for (const auto& one : best)
			all.push_back({slots_[one.slot].object, std::sqrt(one.distanceSqr)});
		return all;
	}
}

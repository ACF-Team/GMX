#pragma once

#include "editor/bounds.h"
#include "editor/box_tree.h"
#include "editor/document.h"
#include "editor/region.h"

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace gmx::editor
{
	/// A map's objects by their boxes in the world (QuickBoundsOf). Searches can run on several threads at once, but not
	/// during a change
	class SpatialIndex
	{
	public:
		explicit SpatialIndex(SizeOf sizeOf = {}, Threads threads = Threads::All) : sizeOf_(std::move(sizeOf)), threads_(threads) {}
		/// Of a map, following its edits for as long as both are there
		explicit SpatialIndex(Document& document, SizeOf sizeOf = {}, Threads threads = Threads::All);
		SpatialIndex(const SpatialIndex&) = delete;
		SpatialIndex& operator=(const SpatialIndex&) = delete;

		void Build(const Table& objects);
		/// What an edit did
		void Follow(const Edit& edit);
		/// Their boxes worked out again, for when what sizeOf gives has changed
		void Measure(std::span<const Id> ids);

		/// Folders too, which have no box
		std::size_t Size() const { return size_; }
		/// Empty for none
		Box BoundsOf(Id id) const;
		/// Around everything
		const Box& Bounds() const { return tree_.Bounds(); }
		const SizeOf& Sizes() const { return sizeOf_; }

		struct Crossed
		{
			ObjectPtr object;
			/// Where the ray goes in its box, in lengths of the ray
			double enter = 0.0;
		};
		/// All the ray goes through, the nearest first
		std::vector<Crossed> Along(const Ray& ray) const;
		/// Called for what a ray passes within reach of, near ones first but not strictly. reach grows by slope for each
		/// unit away. Lowering most, in lengths of the ray, leaves out what's past it
		void Cast(const Ray& ray, double reach, double slope, const std::function<void(const ObjectPtr&, double& most)>& visit) const;

		struct Found
		{
			ObjectPtr object;
			/// Its whole box is
			bool inside = false;
		};
		/// Boxes the region touches, in order of their ids. One near the region's corners may be just outside
		std::vector<Found> In(const Region& region) const;
		std::vector<Found> In(const Box& box) const { return In(Region(box)); }
		/// The same ones in no order, without a list of them
		void Each(const Region& region, const std::function<void(const ObjectPtr&, const Box&)>& fn) const;

		struct Span
		{
			double low = 0.0;
			double high = 0.0;
		};
		/// Where the boxes a region touches start and end along a direction, of the objects that count. Nothing for none
		std::optional<Span> SpanOf(const Region& region, const math::Vector3d& along, const std::function<bool(const Object&)>& counts) const;

		struct Near
		{
			ObjectPtr object;
			double distance = 0.0;
		};
		/// The nearest boxes to a point, the nearest first. 0 away for one it's in
		std::vector<Near> NearestTo(const math::Vector3d& point, std::size_t count = 1, double most = std::numeric_limits<double>::infinity()) const;

	private:
		static constexpr std::uint32_t None = ~0u;

		struct Slot
		{
			Box box;
			ObjectPtr object;
			// The tree's piece it's in, None for no box
			std::uint32_t piece = None;
		};
		struct Place
		{
			Id id;
			std::uint32_t slot;
		};
		using Bucket = std::vector<Place>;

		std::uint32_t Find(Id id) const;
		Box Measured(const Object& object) const;
		/// measured when what isn't in the objects may have changed too
		void Change(std::span<const std::pair<Id, ObjectPtr>> changes, bool measure);
		void Rebuild();
		void Replace(std::vector<std::uint32_t> loose, std::vector<std::uint8_t> touched);

		SizeOf sizeOf_;
		Threads threads_ = Threads::All;
		std::vector<Slot> slots_;
		std::vector<std::uint32_t> free_;
		// as the table's, in order of ids
		std::vector<Bucket> buckets_{Table::BucketCount};
		std::size_t size_ = 0;
		BoxTree tree_;
		// a document's watcher stops when it's gone
		std::shared_ptr<int> alive_ = std::make_shared<int>();
	};
}

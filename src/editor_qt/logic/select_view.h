#pragma once

#include "editor/mesh_tree.h"
#include "editor_qt/logic/editor.h"
#include "editor_qt/logic/view_shapes.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace gmx::editor
{
	// Places in a view are in pixels from its middle, right and down positive

	/// A part of a view that's selected in, made of pieces without dents
	class SelectArea
	{
	public:
		using Point = FlatLine::Point;
		using Piece = std::vector<Point>;

		static SelectArea Box(const Point& a, const Point& b);
		/// All a circle passes on its way
		static SelectArea Circle(const Point& from, const Point& to, double radius);
		/// What's inside an odd number of times, when it crosses itself
		static SelectArea Lasso(std::vector<Point> points);

		const std::vector<Piece>& Pieces() const { return pieces_; }
		/// Edges that are only partly in it are left out when some are all in it, as Blender does for all but a circle
		bool PrefersWhole() const { return whole_; }
		bool Has(const Point& point) const;

	private:
		std::vector<Piece> pieces_;
		bool whole_ = true;
	};

	/// What's seen in a piece of a view
	Region RegionOf(const Camera& camera, int height, const SelectArea::Piece& piece);

	/// Whether what's hidden behind something is picked too
	bool PicksThrough(const Editor& editor, const ViewState& view);

	/// Parts of the mesh in Edit Mode, in order
	std::vector<std::uint32_t> PartsIn(const Editor& editor, const ViewState& view, const Camera& camera, const SelectArea& area, PartKind kind);
	/// What can be selected, in order of their ids
	std::vector<ObjectPtr> ObjectsIn(const Editor& editor, const ViewState& view, const Camera& camera, const SelectArea& area);

	struct PartAt
	{
		PartKind kind = PartKind::Vertices;
		std::uint32_t index = MeshParts::None;

		explicit operator bool() const { return index != MeshParts::None; }
		bool operator==(const PartAt&) const = default;
	};
	/// What a click picks in Edit Mode, of the kinds that have their MeshParts::Bit. last is what the same place gave before,
	/// for going on to the next one there when it picks through
	PartAt PartUnder(const Editor& editor, const ViewState& view, const Camera& camera, double x, double y, std::uint8_t kinds, const PartAt& last = {});
}

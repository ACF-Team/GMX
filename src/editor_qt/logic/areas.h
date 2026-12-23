#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gmx::editor
{
	struct Rect
	{
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;

		int Right() const { return x + width; }
		int Bottom() const { return y + height; }
		bool Has(int px, int py) const { return px >= x && py >= y && px < Right() && py < Bottom(); }
		bool operator==(const Rect&) const = default;
	};

	/// How a window is divided: rows and columns of areas, each showing one kind of panel, as Blender's screens
	class Areas
	{
	public:
		using AreaId = int;
		/// Pixels between two areas
		static constexpr int Gap = 4;
		static constexpr int MinWidth = 60;
		static constexpr int MinHeight = 34;

		struct Area
		{
			AreaId id = 0;
			std::string kind;
			/// What the panel keeps between runs
			std::string state;
		};
		struct Placed
		{
			AreaId id = 0;
			Rect rect;
		};
		/// Between two areas. A sideways one is dragged up and down
		struct Edge
		{
			Rect rect;
			bool sideways = false;
			/// The two areas or groups of them it's between
			int split = 0;
			std::size_t after = 0;
		};
		enum class Where
		{
			Left,
			Right,
			Above,
			Below,
			/// In its place
			Over,
		};

		explicit Areas(std::string kind = "view", std::string state = {});
		Areas(Areas&&) noexcept = default;
		Areas& operator=(Areas&&) noexcept = default;

		Area* Find(AreaId id);
		const Area* Find(AreaId id) const;
		std::size_t Count() const;

		std::vector<Placed> Place(const Rect& all) const;
		std::vector<Edge> Edges(const Rect& all) const;

		/// The new one has the same kind and state and is the right or lower part. at is from 0 to 1. Gives its id, 0 when there's no such area
		AreaId Split(AreaId id, bool sideBySide, double at);
		AreaId Add(AreaId beside, Where where, std::string kind, std::string state, double share = 0.5);
		/// The last one stays
		bool Close(AreaId id);
		void Swap(AreaId a, AreaId b);
		/// Takes an area from its place and puts it at another
		bool Move(AreaId id, AreaId to, Where where);

		/// The edges in line with it, touching at a corner, go with it. Gives where it ended up
		int Drag(const Edge& edge, int to, const Rect& all);

		/// Areas of a kind that fill a rectangle together, each in one group
		std::vector<std::vector<AreaId>> Groups(std::string_view kind) const;

		std::string Text() const;
		static std::optional<Areas> Parse(std::string_view text);

	private:
		struct Node
		{
			/// Its area's, or its own
			int id = 0;
			Area area;
			bool sideBySide = false;
			/// Of its parent's length
			double share = 1.0;
			std::vector<std::unique_ptr<Node>> children;

			bool IsArea() const { return children.empty(); }
		};
		struct Spot
		{
			Node* parent = nullptr;
			std::size_t index = 0;
		};

		static std::vector<int> Lengths(const Node& node, int length);
		static void Place(const Node& node, const Rect& rect, std::vector<Placed>* areas, std::vector<Edge>* edges, std::vector<std::pair<int, Rect>>* splits = nullptr);
		static void Lengthen(Node& node, bool wide, int length, int by, bool atEnd);
		static int Shortest(const Node& node, bool wide);
		static bool AllOf(const Node& node, std::string_view kind, std::vector<AreaId>& areas);
		static void Collect(const Node& node, std::string_view kind, std::vector<std::vector<AreaId>>& groups);
		static void Write(const Node& node, std::string& text);
		bool Read(Node& node, std::string_view& text, int depth);
		static bool Locate(Node& from, int id, Spot& spot);
		static Node* Node_(Node& from, int id);
		void Flatten(Node& node);
		bool DragOne(int split, std::size_t after, int by, const Rect& all);

		std::unique_ptr<Node> root_;
		int next_ = 1;
	};
}

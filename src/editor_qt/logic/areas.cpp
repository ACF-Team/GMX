#include "editor_qt/logic/areas.h"

#include "editor_qt/logic/numbers.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gmx::editor
{
	Areas::Areas(std::string kind, std::string state) : root_(std::make_unique<Node>())
	{
		root_->id = next_++;
		root_->area = {root_->id, std::move(kind), std::move(state)};
	}

	Areas::Node* Areas::Node_(Node& from, int id)
	{
		if (from.id == id)
			return &from;
		for (auto& child : from.children)
		{
			if (auto* node = Node_(*child, id))
				return node;
		}
		return nullptr;
	}

	bool Areas::Locate(Node& from, int id, Spot& spot)
	{
		for (std::size_t i = 0; i < from.children.size(); ++i)
		{
			if (from.children[i]->id == id)
			{
				spot = {&from, i};
				return true;
			}
			if (Locate(*from.children[i], id, spot))
				return true;
		}
		return false;
	}

	Areas::Area* Areas::Find(AreaId id)
	{
		auto* node = Node_(*root_, id);
		return node && node->IsArea() ? &node->area : nullptr;
	}

	const Areas::Area* Areas::Find(AreaId id) const
	{
		return const_cast<Areas*>(this)->Find(id);
	}

	std::size_t Areas::Count() const
	{
		return Place({0, 0, 1, 1}).size();
	}

	std::vector<int> Areas::Lengths(const Node& node, int length)
	{
		const auto count = node.children.size();
		const int room = std::max(0, length - Gap * static_cast<int>(count - 1));
		std::vector<int> lengths(count);
		double share = 0.0;
		int before = 0;
		for (std::size_t i = 0; i < count; ++i)
		{
			share += node.children[i]->share;
			const int end = i + 1 == count ? room : std::clamp(static_cast<int>(std::lround(share * room)), before, room);
			lengths[i] = end - before;
			before = end;
		}
		return lengths;
	}

	void Areas::Place(const Node& node, const Rect& rect, std::vector<Placed>* areas, std::vector<Edge>* edges, std::vector<std::pair<int, Rect>>* splits)
	{
		if (node.IsArea())
		{
			if (areas)
				areas->push_back({node.id, rect});
			return;
		}
		if (splits)
			splits->push_back({node.id, rect});
		auto lengths = Lengths(node, node.sideBySide ? rect.width : rect.height);
		int at = node.sideBySide ? rect.x : rect.y;
		for (std::size_t i = 0; i < node.children.size(); ++i)
		{
			auto part = node.sideBySide ? Rect{at, rect.y, lengths[i], rect.height} : Rect{rect.x, at, rect.width, lengths[i]};
			Place(*node.children[i], part, areas, edges, splits);
			at += lengths[i];
			if (edges && i + 1 < node.children.size())
				edges->push_back({node.sideBySide ? Rect{at, rect.y, Gap, rect.height} : Rect{rect.x, at, rect.width, Gap}, !node.sideBySide, node.id, i});
			at += Gap;
		}
	}

	std::vector<Areas::Placed> Areas::Place(const Rect& all) const
	{
		std::vector<Placed> areas;
		Place(*root_, all, &areas, nullptr);
		return areas;
	}

	std::vector<Areas::Edge> Areas::Edges(const Rect& all) const
	{
		std::vector<Edge> edges;
		Place(*root_, all, nullptr, &edges);
		return edges;
	}

	Areas::AreaId Areas::Split(AreaId id, bool sideBySide, double at)
	{
		auto* area = Find(id);
		if (!area)
			return 0;
		return Add(id, sideBySide ? Where::Right : Where::Below, area->kind, area->state, 1.0 - std::clamp(at, 0.05, 0.95));
	}

	Areas::AreaId Areas::Add(AreaId beside, Where where, std::string kind, std::string state, double share)
	{
		auto* node = Node_(*root_, beside);
		if (!node || !node->IsArea())
			return 0;
		if (where == Where::Over)
		{
			node->area.kind = std::move(kind);
			node->area.state = std::move(state);
			return node->id;
		}
		share = std::clamp(share, 0.05, 0.95);
		auto added = std::make_unique<Node>();
		added->id = next_++;
		added->area = {added->id, std::move(kind), std::move(state)};
		added->share = share;
		auto kept = std::make_unique<Node>();
		kept->id = node->id;
		kept->area = std::move(node->area);
		kept->share = 1.0 - share;

		const int id = added->id;
		const bool first = where == Where::Left || where == Where::Above;
		node->id = next_++;
		node->area = {};
		node->sideBySide = where == Where::Left || where == Where::Right;
		node->children.push_back(std::move(first ? added : kept));
		node->children.push_back(std::move(first ? kept : added));
		Flatten(*root_);
		return id;
	}

	// a row in a row is one row, a group of one is that one
	void Areas::Flatten(Node& node)
	{
		for (auto& child : node.children)
			Flatten(*child);
		std::vector<std::unique_ptr<Node>> children;
		for (auto& child : node.children)
		{
			if (child->IsArea() || child->sideBySide != node.sideBySide)
			{
				children.push_back(std::move(child));
				continue;
			}
			for (auto& inner : child->children)
			{
				inner->share *= child->share;
				children.push_back(std::move(inner));
			}
		}
		node.children = std::move(children);
		if (node.children.size() == 1)
		{
			auto only = std::move(node.children.front());
			only->share = node.share;
			node = std::move(*only);
		}
	}

	bool Areas::Close(AreaId id)
	{
		Spot spot;
		if (!Find(id) || !Locate(*root_, id, spot))
			return false;
		auto& children = spot.parent->children;
		const double share = children[spot.index]->share;
		children[spot.index > 0 ? spot.index - 1 : 1]->share += share;
		children.erase(children.begin() + static_cast<std::ptrdiff_t>(spot.index));
		Flatten(*root_);
		return true;
	}

	void Areas::Swap(AreaId a, AreaId b)
	{
		auto *first = Node_(*root_, a), *second = Node_(*root_, b);
		if (!first || !second || first == second || !first->IsArea() || !second->IsArea())
			return;
		std::swap(first->id, second->id);
		std::swap(first->area, second->area);
	}

	bool Areas::Move(AreaId id, AreaId to, Where where)
	{
		auto* area = Find(id);
		if (!area || !Find(to) || id == to)
			return false;
		auto moved = *area;
		Close(id);
		const auto place = Add(to, where, std::move(moved.kind), std::move(moved.state));
		// it stays the same area
		auto* node = Node_(*root_, place);
		node->id = node->area.id = id;
		return true;
	}

	int Areas::Shortest(const Node& node, bool wide)
	{
		if (node.IsArea())
			return wide ? MinWidth : MinHeight;
		int shortest = node.sideBySide == wide ? Gap * static_cast<int>(node.children.size() - 1) : 0;
		for (const auto& child : node.children)
		{
			const int each = Shortest(*child, wide);
			shortest = node.sideBySide == wide ? shortest + each : std::max(shortest, each);
		}
		return shortest;
	}

	// only what touches the end that moved changes
	void Areas::Lengthen(Node& node, bool wide, int length, int by, bool atEnd)
	{
		if (node.IsArea())
			return;
		if (node.sideBySide != wide)
		{
			for (auto& child : node.children)
				Lengthen(*child, wide, length, by, atEnd);
			return;
		}
		auto lengths = Lengths(node, length);
		const auto last = lengths.size() - 1;
		// what doesn't fit in the one at the end comes from the next one in
		int left = by;
		for (std::size_t i = 0; i <= last && left != 0; ++i)
		{
			const auto at = atEnd ? last - i : i;
			const int least = Shortest(*node.children[at], wide);
			const int change = i == last ? left : std::max(left, std::min(0, least - lengths[at]));
			Lengthen(*node.children[at], wide, lengths[at], change, atEnd);
			lengths[at] += change;
			left -= change;
		}
		int all = 0;
		for (int each : lengths)
			all += each;
		for (std::size_t i = 0; i < lengths.size() && all > 0; ++i)
			node.children[i]->share = double(lengths[i]) / all;
	}

	bool Areas::DragOne(int split, std::size_t after, int by, const Rect& all)
	{
		auto* node = Node_(*root_, split);
		std::vector<std::pair<int, Rect>> splits;
		Place(*root_, all, nullptr, nullptr, &splits);
		auto rect = std::ranges::find(splits, split, &std::pair<int, Rect>::first)->second;
		const bool wide = node->sideBySide;
		auto lengths = Lengths(*node, wide ? rect.width : rect.height);
		Lengthen(*node->children[after], wide, lengths[after], by, true);
		Lengthen(*node->children[after + 1], wide, lengths[after + 1], -by, false);
		lengths[after] += by;
		lengths[after + 1] -= by;
		int whole = 0;
		for (int each : lengths)
			whole += each;
		for (std::size_t i = 0; i < lengths.size() && whole > 0; ++i)
			node->children[i]->share = double(lengths[i]) / whole;
		return true;
	}

	int Areas::Drag(const Edge& edge, int to, const Rect& all)
	{
		const auto edges = Edges(all);
		const bool wide = !edge.sideways;
		auto start = [&](const Edge& e) { return wide ? e.rect.x : e.rect.y; };
		auto from = [&](const Edge& e) { return wide ? e.rect.y : e.rect.x; };
		auto end = [&](const Edge& e) { return wide ? e.rect.Bottom() : e.rect.Right(); };
		std::vector<Edge> together;
		for (const auto& each : edges)
		{
			if (each.split == edge.split && each.after == edge.after)
				together.push_back(each);
		}
		if (together.empty())
			return to;
		const int was = start(together.front());
		for (bool more = true; more;)
		{
			more = false;
			for (const auto& each : edges)
			{
				if (each.sideways != edge.sideways || std::abs(start(each) - was) > 1)
					continue;
				if (std::ranges::any_of(together, [&](const Edge& e) { return e.split == each.split && e.after == each.after; }))
					continue;
				if (!std::ranges::any_of(together, [&](const Edge& e) { return std::abs(from(each) - end(e)) <= Gap || std::abs(end(each) - from(e)) <= Gap; }))
					continue;
				together.push_back(each);
				more = true;
			}
		}

		int least = -1 << 20, most = 1 << 20;
		std::vector<std::pair<int, Rect>> splits;
		Place(*root_, all, nullptr, nullptr, &splits);
		for (const auto& each : together)
		{
			const auto* node = Node_(*root_, each.split);
			const auto rect = std::ranges::find(splits, each.split, &std::pair<int, Rect>::first)->second;
			const auto lengths = Lengths(*node, wide ? rect.width : rect.height);
			least = std::max(least, std::min(0, Shortest(*node->children[each.after], wide) - lengths[each.after]));
			most = std::min(most, std::max(0, lengths[each.after + 1] - Shortest(*node->children[each.after + 1], wide)));
		}
		const int by = std::clamp(to - was, least, most);
		for (const auto& each : together)
			DragOne(each.split, each.after, by + was - start(each), all);
		return was + by;
	}

	bool Areas::AllOf(const Node& node, std::string_view kind, std::vector<AreaId>& areas)
	{
		if (node.IsArea())
		{
			areas.push_back(node.id);
			return node.area.kind == kind;
		}
		return std::ranges::all_of(node.children, [&](const auto& child) { return AllOf(*child, kind, areas); });
	}

	void Areas::Collect(const Node& node, std::string_view kind, std::vector<std::vector<AreaId>>& groups)
	{
		std::vector<AreaId> group;
		for (const auto& child : node.children)
		{
			std::vector<AreaId> areas;
			if (AllOf(*child, kind, areas))
			{
				group.insert(group.end(), areas.begin(), areas.end());
				continue;
			}
			if (!group.empty())
				groups.push_back(std::exchange(group, {}));
			Collect(*child, kind, groups);
		}
		if (!group.empty())
			groups.push_back(std::move(group));
	}

	std::vector<std::vector<Areas::AreaId>> Areas::Groups(std::string_view kind) const
	{
		std::vector<std::vector<AreaId>> groups;
		std::vector<AreaId> areas;
		if (AllOf(*root_, kind, areas))
			groups.push_back(std::move(areas));
		else
			Collect(*root_, kind, groups);
		return groups;
	}

	// row(0.5 view{state} 0.5 column(...))
	void Areas::Write(const Node& node, std::string& text)
	{
		if (node.IsArea())
		{
			text += node.area.kind + "{";
			for (char c : node.area.state)
			{
				if (c == '}' || c == '\\' || c == '\n')
					text += '\\';
				text += c == '\n' ? 'n' : c;
			}
			text += "}";
			return;
		}
		text += node.sideBySide ? "row(" : "column(";
		for (const auto& child : node.children)
		{
			if (child != node.children.front())
				text += ' ';
			text += NumberText(child->share, 6) + ' ';
			Write(*child, text);
		}
		text += ")";
	}

	std::string Areas::Text() const
	{
		std::string text;
		Write(*root_, text);
		return text;
	}

	bool Areas::Read(Node& node, std::string_view& text, int depth)
	{
		const auto end = text.find_first_of("({");
		if (end == text.npos || end == 0 || depth > 32)
			return false;
		node.id = next_++;
		const std::string word(text.substr(0, end));
		const bool isArea = text[end] == '{';
		text.remove_prefix(end + 1);
		if (isArea)
		{
			node.area = {node.id, word, {}};
			while (!text.empty() && text.front() != '}')
			{
				const bool escaped = text.front() == '\\';
				if (escaped)
					text.remove_prefix(1);
				if (text.empty())
					return false;
				node.area.state += escaped && text.front() == 'n' ? '\n' : text.front();
				text.remove_prefix(1);
			}
			if (text.empty())
				return false;
			text.remove_prefix(1);
			return true;
		}

		if (word != "row" && word != "column")
			return false;
		node.sideBySide = word == "row";
		double all = 0.0;
		while (true)
		{
			const auto space = text.find(' ');
			const auto share = ParseNumber(text.substr(0, space));
			if (space == text.npos || !share || *share <= 0.0)
				return false;
			text.remove_prefix(space + 1);
			auto child = std::make_unique<Node>();
			if (!Read(*child, text, depth + 1))
				return false;
			child->share = *share;
			all += *share;
			node.children.push_back(std::move(child));
			if (text.empty())
				return false;
			const char next = text.front();
			text.remove_prefix(1);
			if (next == ')')
				break;
			if (next != ' ')
				return false;
		}
		for (auto& child : node.children)
			child->share /= all;
		return node.children.size() > 1;
	}

	std::optional<Areas> Areas::Parse(std::string_view text)
	{
		Areas areas;
		areas.root_ = std::make_unique<Node>();
		if (!areas.Read(*areas.root_, text, 0) || !text.empty())
			return std::nullopt;
		areas.Flatten(*areas.root_);
		return areas;
	}
}

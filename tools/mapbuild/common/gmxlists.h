#pragma once

// Lists of numbers that say what their columns are, as RECIPE_DATA has them (gmxmap.h). Reading takes nothing in them for
// granted.
// Header only

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace gmxlists
{
	enum class Kind : std::uint32_t
	{
		/// A whole number times the column's step
		Number,
		/// 32 bits as they are
		Float,
		/// A row of the list the column names, in the same block
		Row,
		/// A row of a list in the recipe's shared block
		SharedRow,
		/// MATERIALS, or -1 for none. Only shared lists can have it: what a recipe can draw with is known without its squares
		Material,
		/// A sweep of the same square, from its first
		Sweep,
		Count
	};

	struct Column
	{
		std::string name;
		Kind kind = Kind::Number;
		float step = 1.0f;
		/// Row and SharedRow: which list
		std::uint32_t of = 0;
	};

	struct List
	{
		std::string name;
		std::vector<Column> columns;
	};

	/// A list's rows, a double a column each
	struct Rows
	{
		std::vector<double> values;
		std::uint32_t count = 0;

		void Add(std::initializer_list<double> row)
		{
			values.insert(values.end(), row);
			++count;
		}
	};

	/// How a column's numbers are written. Pack takes the shortest
	enum Way : std::uint8_t
	{
		/// 0 all the way, no bytes
		Zero,
		/// One number for them all
		Same,
		Plain,
		/// What they add to the row above's
		Change,
		/// Row: 0 for the first row nobody asked for yet, else how far back from that
		Back,
		/// Four bytes each
		Bits,
		WayCount
	};

	/// What a block's numbers can be
	struct Bounds
	{
		/// The recipe's shared lists' rows
		std::vector<std::uint32_t> shared;
		std::uint32_t materials = 0;
		/// The square's
		std::uint32_t sweeps = 0;
		/// Rows times columns, all lists together
		std::uint64_t most = std::uint64_t{1} << 24;
	};

	namespace detail
	{
		inline void Put(std::vector<std::uint8_t>& out, std::uint64_t v)
		{
			for (; v > 127; v >>= 7)
				out.push_back(static_cast<std::uint8_t>(v | 128));
			out.push_back(static_cast<std::uint8_t>(v));
		}

		inline std::uint64_t Turned(std::int64_t v) { return (static_cast<std::uint64_t>(v) << 1) ^ static_cast<std::uint64_t>(v >> 63); }
		inline std::int64_t Back(std::uint64_t v) { return static_cast<std::int64_t>(v >> 1) ^ -static_cast<std::int64_t>(v & 1); }

		/// False past the end or for a number that doesn't fit
		inline bool Take(const std::uint8_t*& at, const std::uint8_t* end, std::uint64_t& v)
		{
			if (at < end && *at < 128)
			{
				v = *at++;
				return true;
			}
			v = 0;
			for (int shift = 0; shift < 63; shift += 7)
			{
				if (at >= end)
					return false;
				const std::uint8_t byte = *at++;
				v |= static_cast<std::uint64_t>(byte & 127) << shift;
				if (byte < 128)
					return true;
			}
			return false;
		}

		/// Numbers a double holds exactly
		inline constexpr std::int64_t Most = std::int64_t{1} << 52;
	}

	/// For each list: its row count, each column's way and bytes. Then the columns one after another
	inline std::vector<std::uint8_t> Pack(const std::vector<List>& lists, const std::vector<Rows>& rows)
	{
		std::vector<std::uint8_t> head, body;
		for (std::size_t l = 0; l < lists.size(); ++l)
		{
			const auto& columns = lists[l].columns;
			const std::uint32_t count = rows[l].count;
			detail::Put(head, count);
			if (!count)
				continue;
			for (std::size_t c = 0; c < columns.size(); ++c)
			{
				auto value = [&](std::uint32_t i) { return rows[l].values[i * columns.size() + c]; };
				Way way = Zero;
				std::vector<std::uint8_t> best;
				if (columns[c].kind == Kind::Float)
				{
					way = Bits;
					for (std::uint32_t i = 0; i < count; ++i)
					{
						const float v = static_cast<float>(value(i));
						const auto* bytes = reinterpret_cast<const std::uint8_t*>(&v);
						best.insert(best.end(), bytes, bytes + 4);
					}
				}
				else
				{
					const double step = columns[c].kind == Kind::Number ? columns[c].step : 1.0;
					std::vector<std::int64_t> whole(count);
					bool same = true;
					for (std::uint32_t i = 0; i < count; ++i)
					{
						whole[i] = std::llround(value(i) / step);
						same = same && whole[i] == whole[0];
					}
					if (same && whole[0] == 0)
						way = Zero;
					else if (same)
					{
						way = Same;
						detail::Put(best, detail::Turned(whole[0]));
					}
					else
					{
						std::vector<std::uint8_t> plain, change, back;
						std::int64_t last = 0, next = 0;
						bool canBack = columns[c].kind == Kind::Row;
						for (const auto v : whole)
						{
							detail::Put(plain, detail::Turned(v));
							detail::Put(change, detail::Turned(v - last));
							last = v;
							if (canBack)
							{
								canBack = v <= next;
								detail::Put(back, v >= next ? 0 : static_cast<std::uint64_t>(next - v));
								next = std::max(next, v + 1);
							}
						}
						way = change.size() < plain.size() ? Change : Plain;
						best = way == Change ? std::move(change) : std::move(plain);
						if (canBack && back.size() < best.size())
						{
							way = Back;
							best = std::move(back);
						}
					}
				}
				head.push_back(way);
				if (way != Zero)
					detail::Put(head, best.size());
				body.insert(body.end(), best.begin(), best.end());
			}
		}
		head.insert(head.end(), body.begin(), body.end());
		return head;
	}

	/// False when it isn't what Pack writes, or a number is out of bounds. room(list, count) gives a list's rows' memory, a
	/// double a column each, or null
	template <class Room>
	bool Unpack(const std::vector<List>& lists, const std::uint8_t* data, std::size_t size, const Bounds& bounds, Room&& room)
	{
		struct Part
		{
			Way way = Zero;
			std::uint64_t bytes = 0;
		};
		const std::uint8_t *at = data, *end = data + size;
		std::vector<std::uint32_t> counts;
		std::vector<Part> parts;
		std::uint64_t values = 0;
		for (std::size_t l = 0; l < lists.size(); ++l)
		{
			const std::size_t columns = lists[l].columns.size();
			std::uint64_t count;
			if (!detail::Take(at, end, count) || count > bounds.most || (values += count * columns) > bounds.most)
				return false;
			counts.push_back(static_cast<std::uint32_t>(count));
			for (std::size_t c = 0; c < columns; ++c)
			{
				Part part;
				if (count)
				{
					if (at >= end || *at >= WayCount)
						return false;
					part.way = static_cast<Way>(*at++);
					if (part.way != Zero && !detail::Take(at, end, part.bytes))
						return false;
				}
				parts.push_back(part);
			}
		}

		std::size_t next = 0;
		for (std::size_t l = 0; l < lists.size(); ++l)
		{
			const auto& columns = lists[l].columns;
			const std::uint32_t count = counts[l];
			const std::size_t stride = columns.size();
			double* rows = room(l, count);
			if (!rows && count && stride)
				return false;
			for (std::size_t c = 0; c < stride; ++c)
			{
				const Part& part = parts[next++];
				const Column& column = columns[c];
				double* out = rows + c;
				if (part.bytes > static_cast<std::uint64_t>(end - at))
					return false;
				const std::uint8_t* stop = at + part.bytes;
				if (column.kind == Kind::Float)
				{
					if (part.way == Zero)
					{
						for (std::uint32_t i = 0; i < count; ++i)
							out[i * stride] = 0.0;
						continue;
					}
					if (part.way != Bits || part.bytes != count * std::uint64_t{4})
						return false;
					for (std::uint32_t i = 0; i < count; ++i, at += 4)
					{
						float v;
						std::memcpy(&v, at, 4);
						if (!std::isfinite(v))
							return false;
						out[i * stride] = v;
					}
					continue;
				}

				// what it can be
				std::int64_t low = 0, high = 0;
				switch (column.kind)
				{
				case Kind::Number: low = -detail::Most; high = detail::Most; break;
				case Kind::Row: high = column.of < counts.size() ? static_cast<std::int64_t>(counts[column.of]) - 1 : -1; break;
				case Kind::SharedRow: high = column.of < bounds.shared.size() ? static_cast<std::int64_t>(bounds.shared[column.of]) - 1 : -1; break;
				case Kind::Material: low = -1; high = static_cast<std::int64_t>(bounds.materials) - 1; break;
				case Kind::Sweep: high = static_cast<std::int64_t>(bounds.sweeps) - 1; break;
				default: return false;
				}
				const double step = column.kind == Kind::Number ? column.step : 1.0;
				std::int64_t least = std::numeric_limits<std::int64_t>::max(), greatest = std::numeric_limits<std::int64_t>::min();
				auto put = [&](std::uint32_t i, std::int64_t v) {
					least = std::min(least, v);
					greatest = std::max(greatest, v);
					out[i * stride] = static_cast<double>(v) * step;
				};
				std::uint64_t v = 0;
				switch (part.way)
				{
				case Zero:
				case Same:
					if (part.way == Same && !detail::Take(at, stop, v))
						return false;
					for (std::uint32_t i = 0; i < count; ++i)
						put(i, detail::Back(v));
					break;
				case Plain:
					for (std::uint32_t i = 0; i < count; ++i)
					{
						if (!detail::Take(at, stop, v))
							return false;
						put(i, detail::Back(v));
					}
					break;
				case Change:
				{
					std::uint64_t last = 0;
					for (std::uint32_t i = 0; i < count; ++i)
					{
						if (!detail::Take(at, stop, v))
							return false;
						last += static_cast<std::uint64_t>(detail::Back(v));
						put(i, static_cast<std::int64_t>(last));
					}
					break;
				}
				case Back:
				{
					std::int64_t first = 0;
					for (std::uint32_t i = 0; i < count; ++i)
					{
						if (!detail::Take(at, stop, v) || v > static_cast<std::uint64_t>(first))
							return false;
						put(i, v ? first - static_cast<std::int64_t>(v) : first++);
					}
					break;
				}
				default:
					return false;
				}
				if (at != stop || (count && (least < low || greatest > high)))
					return false;
			}
		}
		return at == end;
	}

	inline bool Unpack(const std::vector<List>& lists, const std::uint8_t* data, std::size_t size, const Bounds& bounds, std::vector<Rows>& rows)
	{
		rows.resize(lists.size());
		return Unpack(lists, data, size, bounds, [&](std::size_t list, std::uint32_t count) {
			rows[list].count = count;
			rows[list].values.resize(count * lists[list].columns.size());
			return rows[list].values.data();
		});
	}
}

#include "recipe/build.h"

#include "recipe/build_kit.h"
#include "recipe/embedded.h"

extern "C"
{
#include "lua.h"
}

#include <algorithm>

namespace gmx::recipe
{
	namespace
	{
		constexpr std::size_t MostLists = 32;

		/// lua/build.lua's Lists
		struct Given
		{
			List* shared[MostLists];
			List* given[MostLists];
			std::uint32_t sharedCount, givenCount;
		};

		void PushNames(lua_State* L, const std::vector<gmxlists::List>& lists)
		{
			lua_createtable(L, static_cast<int>(lists.size()), 0);
			for (std::size_t i = 0; i < lists.size(); ++i)
			{
				std::string fields;
				for (const auto& column : lists[i].columns)
					fields += (fields.empty() ? "" : " ") + column.name;
				lua_createtable(L, 2, 0);
				lua_pushlstring(L, lists[i].name.data(), lists[i].name.size());
				lua_rawseti(L, -2, 1);
				lua_pushlstring(L, fields.data(), fields.size());
				lua_rawseti(L, -2, 2);
				lua_rawseti(L, -2, static_cast<int>(i) + 1);
			}
		}
	}

	/// A Lua with the recipe in it
	class Builder::Worker
	{
	public:
		Worker(const gmxrecipes::Recipe& recipe, std::uint32_t materials, const Limits& limits) : recipe_(recipe), kit_(limits.stepBytes, materials) {}

		bool Start(const Limits& limits, std::string& error)
		{
			if (recipe_.shared.size() > MostLists || recipe_.lists.size() > MostLists)
			{
				error = "too many lists";
				return false;
			}
			given_.sharedCount = static_cast<std::uint32_t>(recipe_.shared.size());
			given_.givenCount = static_cast<std::uint32_t>(recipe_.lists.size());
			for (std::size_t l = 0; l < recipe_.shared.size(); ++l)
			{
				const auto& rows = recipe_.sharedRows[l];
				List* list = given_.shared[l] = kit_.lists.Make(static_cast<std::uint32_t>(recipe_.shared[l].columns.size()));
				if (!list || !kit_.lists.Need(*list, rows.count))
				{
					error = "out of memory";
					return false;
				}
				std::copy(rows.values.begin(), rows.values.end(), list->data);
				list->count = rows.count;
				// a script counts rows from 1
				for (std::size_t c = 0; c < recipe_.shared[l].columns.size(); ++c)
				{
					for (std::uint32_t i = 0; recipe_.shared[l].columns[c].kind == gmxlists::Kind::Row && i < rows.count; ++i)
						list->At(i)[c] += 1.0;
				}
			}
			void* const calls[] = {&given_};
			state_ = State::Make(kit_, embedded::build, embedded::buildSize, calls, {{recipe_.name, recipe_.text}}, limits, error);
			return state_ != nullptr;
		}

		bool Build(const std::vector<std::uint8_t>& block, const gmxlists::Bounds& bounds, Detail detail, double finest, double seconds, gmxsweep::Cell* mesh, LiquidSurface* surface,
			std::string& error)
		{
			const auto room = [&](std::size_t l, std::uint32_t count) -> double* {
				List* list = given_.given[l] = kit_.lists.Make(static_cast<std::uint32_t>(recipe_.lists[l].columns.size()));
				if (!list || !kit_.lists.Need(*list, count))
					return nullptr;
				list->count = count;
				return list->data;
			};
			kit_.LetGo();
			if (!gmxlists::Unpack(recipe_.lists, block.data(), block.size(), bounds, room))
			{
				error = "its lists can't be read";
				return false;
			}
			for (std::size_t l = 0; l < recipe_.lists.size(); ++l)
			{
				for (std::size_t c = 0; c < recipe_.lists[l].columns.size(); ++c)
				{
					const auto kind = recipe_.lists[l].columns[c].kind;
					const List& list = *given_.given[l];
					for (std::uint32_t i = 0; (kind == gmxlists::Kind::Row || kind == gmxlists::Kind::SharedRow) && i < list.count; ++i)
						list.At(i)[c] += 1.0;
				}
			}
			kit_.mesh = mesh;
			kit_.surface = surface;
			kit_.solid = detail == Detail::Near;
			const bool made = state_->Call(
				[&](lua_State* L) {
					PushNames(L, recipe_.shared);
					PushNames(L, recipe_.lists);
					lua_pushnumber(L, static_cast<double>(detail));
					lua_pushnumber(L, finest);
					return 4;
				},
				seconds, error);
			kit_.mesh = nullptr;
			kit_.surface = nullptr;
			return made;
		}

		bool Whole(double seconds, Liquids& out, std::string& error)
		{
			kit_.LetGo();
			kit_.liquids = &out;
			const bool made = state_->Call(
				[&](lua_State* L) {
					PushNames(L, recipe_.shared);
					lua_createtable(L, 0, 0);
					lua_pushnumber(L, -1.0);
					lua_pushnumber(L, 0.0);
					return 4;
				},
				seconds, error);
			kit_.liquids = nullptr;
			return made;
		}

	private:
		const gmxrecipes::Recipe& recipe_;
		BuildKit kit_;
		Given given_{};
		std::unique_ptr<State> state_;
	};

	Builder::Builder(gmxrecipes::Recipe recipe, std::uint32_t materials) : recipe_(std::move(recipe)), materials_(materials)
	{
		limits.stepBytes = std::int64_t{256} << 20;
		limits.luaBytes = std::size_t{64} << 20;
		limits.seconds = 5.0;
		for (std::size_t l = 0; l < recipe_.shared.size(); ++l)
		{
			const auto& columns = recipe_.shared[l].columns;
			const auto& rows = recipe_.sharedRows[l];
			sharedCounts_.push_back(rows.count);
			for (std::size_t c = 0; c < columns.size(); ++c)
			{
				for (std::uint32_t i = 0; columns[c].kind == gmxlists::Kind::Material && i < rows.count; ++i)
				{
					const double material = rows.values[i * columns.size() + c];
					if (material >= 0.0)
						drawn_.push_back(static_cast<std::uint32_t>(material));
				}
			}
		}
		std::sort(drawn_.begin(), drawn_.end());
		drawn_.erase(std::unique(drawn_.begin(), drawn_.end()), drawn_.end());
	}

	Builder::~Builder() = default;

	std::unique_ptr<Builder::Worker> Builder::Take(std::string& error)
	{
		{
			std::lock_guard lock(mutex_);
			if (!workers_.empty())
			{
				auto worker = std::move(workers_.back());
				workers_.pop_back();
				return worker;
			}
		}
		auto worker = std::make_unique<Worker>(recipe_, materials_, limits);
		return worker->Start(limits, error) ? std::move(worker) : nullptr;
	}

	bool Builder::Whole(Liquids& out, std::string& error)
	{
		// older ones have none
		if (recipe_.steps < 2)
			return true;
		if (recipe_.steps > gmxrecipes::Steps)
		{
			error = "it's made for a newer GMX";
			return false;
		}
		auto worker = Take(error);
		if (!worker)
			return false;
		const auto bodies = out.bodies.size(), rings = out.rings.size(), corners = out.corners.size();
		if (worker->Whole(limits.seconds, out, error))
		{
			std::lock_guard lock(mutex_);
			workers_.push_back(std::move(worker));
			return true;
		}
		out.bodies.resize(bodies);
		out.rings.resize(rings);
		out.corners.resize(corners);
		return false;
	}

	bool Builder::Make(const std::vector<std::uint8_t>& block, std::uint32_t sweeps, Detail detail, double finest, gmxsweep::Cell* mesh, LiquidSurface* surface, std::string& error)
	{
		if (recipe_.steps > gmxrecipes::Steps)
		{
			error = "it's made for a newer GMX";
			return false;
		}
		auto worker = Take(error);
		if (!worker)
			return false;
		gmxlists::Bounds bounds;
		bounds.shared = sharedCounts_;
		bounds.materials = materials_;
		bounds.sweeps = sweeps;
		// one that went wrong isn't used again
		if (!worker->Build(block, bounds, detail, finest, limits.seconds, mesh, surface, error))
			return false;
		std::lock_guard lock(mutex_);
		workers_.push_back(std::move(worker));
		return true;
	}

	bool Builder::Build(const std::vector<std::uint8_t>& block, std::uint32_t sweeps, Detail detail, gmxsweep::Cell& out, std::string& error,
		double finest)
	{
		const auto vertices = out.vertices.size(), parts = out.parts.size();
		std::vector<std::size_t> indices;
		for (const auto& part : out.parts)
			indices.push_back(part.indices.size());
		if (Make(block, sweeps, detail, finest, &out, nullptr, error))
			return true;
		out.vertices.resize(vertices);
		out.parts.resize(parts);
		for (std::size_t p = 0; p < parts; ++p)
			out.parts[p].indices.resize(indices[p]);
		return false;
	}

	bool Builder::Surface(const std::vector<std::uint8_t>& block, Detail detail, LiquidSurface& out, std::string& error, double finest)
	{
		const auto corners = out.corners.size(), triangles = out.triangles.size(), drops = out.drops.size(), points = out.points.size();
		if (Make(block, 0, detail, finest, nullptr, &out, error))
			return true;
		out.corners.resize(corners);
		out.triangles.resize(triangles);
		out.drops.resize(drops);
		out.points.resize(points);
		return false;
	}
}

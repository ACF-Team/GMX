#include "editor_qt/logic/select_history.h"

#include <utility>

namespace gmx::editor
{
	PartsHistory::Kept::Kept(const MeshParts& parts)
		: count(parts.Own().size()), bits((count + 63) / 64), kind(parts.kind), otherKind(parts.otherKind), also(parts.also), active(parts.active), otherActive(parts.otherActive), order(parts.order)
	{
		const auto& flags = parts.Own();
		for (std::size_t i = 0; i < count; ++i)
			bits[i / 64] |= std::uint64_t(flags[i] != 0) << (i % 64);
	}

	std::optional<MeshParts> PartsHistory::Kept::Of(const hammermesh::MeshData& data) const
	{
		auto parts = MeshParts::Of(data, kind, also);
		auto& flags = parts.Own();
		if (flags.size() != count)
			return std::nullopt;
		for (std::size_t i = 0; i < count; ++i)
			flags[i] = (bits[i / 64] >> (i % 64)) & 1;
		parts.active = active;
		parts.otherActive = otherActive;
		parts.otherKind = otherKind;
		parts.order = order;
		parts.Follow(data);
		return parts;
	}

	void PartsHistory::Push(Steps& steps, const MeshParts& parts)
	{
		steps.all.emplace_back(parts);
		steps.at = steps.all.size() - 1;
		bytes_ += steps.all.back().Bytes();
	}

	void PartsHistory::Cut(Steps& steps, std::size_t count)
	{
		while (steps.all.size() > count)
		{
			bytes_ -= steps.all.back().Bytes();
			steps.all.pop_back();
		}
	}

	void PartsHistory::Start(std::uint64_t state, Id mesh, const MeshParts& parts)
	{
		auto& steps = states_[state];
		Cut(steps, 0);
		steps.mesh = mesh;
		Push(steps, parts);
		Fit(state);
	}

	void PartsHistory::Leave(std::uint64_t state, Id mesh, const MeshParts& parts)
	{
		if (const auto found = states_.find(state); found == states_.end() || found->second.mesh != mesh)
			Start(state, mesh, parts);
		else
			Cut(found->second, found->second.at + 1);
	}

	void PartsHistory::Add(std::uint64_t state, Id mesh, const MeshParts& from, const MeshParts& to, bool again)
	{
		Leave(state, mesh, from);
		auto& steps = states_[state];
		Cut(steps, steps.at + (again && steps.at > 0 ? 0 : 1));
		Push(steps, to);
		Fit(state);
	}

	void PartsHistory::Forget(std::uint64_t after, std::uint64_t before)
	{
		const auto end = states_.lower_bound(before);
		for (auto at = states_.upper_bound(after); at != end;)
		{
			Cut(at->second, 0);
			at = states_.erase(at);
		}
	}

	void PartsHistory::Fit(std::uint64_t state)
	{
		// the oldest go first
		while (bytes_ > MostBytes && states_.size() > 1 && states_.begin()->first != state)
		{
			Cut(states_.begin()->second, 0);
			states_.erase(states_.begin());
		}
		auto& steps = states_[state];
		std::size_t gone = 0;
		while (bytes_ > MostBytes && gone < steps.at)
			bytes_ -= steps.all[gone++].Bytes();
		steps.all.erase(steps.all.begin(), steps.all.begin() + static_cast<std::ptrdiff_t>(gone));
		steps.at -= gone;
	}

	bool PartsHistory::CanGo(std::uint64_t state, Id mesh, bool forward) const
	{
		const auto found = states_.find(state);
		if (found == states_.end() || found->second.mesh != mesh)
			return false;
		return forward ? found->second.at + 1 < found->second.all.size() : found->second.at > 0;
	}

	std::optional<MeshParts> PartsHistory::Go(std::uint64_t state, Id mesh, const hammermesh::MeshData& data, bool forward)
	{
		if (!CanGo(state, mesh, forward))
			return std::nullopt;
		auto& steps = states_[state];
		forward ? ++steps.at : --steps.at;
		return At(state, mesh, data);
	}

	std::optional<MeshParts> PartsHistory::At(std::uint64_t state, Id mesh, const hammermesh::MeshData& data) const
	{
		const auto found = states_.find(state);
		return found != states_.end() && found->second.mesh == mesh ? found->second.all[found->second.at].Of(data) : std::nullopt;
	}
}

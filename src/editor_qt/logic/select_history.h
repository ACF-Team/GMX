#pragma once

#include "editor/id.h"
#include "editor/mesh_parts.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace gmx::editor
{
	/// What was selected in Edit Mode, one after another, beside the edits undo has. Each of the map's states has its own
	class PartsHistory
	{
	public:
		void Clear() { *this = {}; }
		/// A state's first ones, in place of what it had
		void Start(std::uint64_t state, Id mesh, const MeshParts& parts);
		/// Something else happens there: the ones Go could still go forward to are forgotten. parts when it has none
		void Leave(std::uint64_t state, Id mesh, const MeshParts& parts);
		/// From one to another. again: in place of the last one
		void Add(std::uint64_t state, Id mesh, const MeshParts& from, const MeshParts& to, bool again = false);
		/// Those of states between two
		void Forget(std::uint64_t after, std::uint64_t before);

		bool CanGo(std::uint64_t state, Id mesh, bool forward) const;
		/// None when there's nothing that way
		std::optional<MeshParts> Go(std::uint64_t state, Id mesh, const hammermesh::MeshData& data, bool forward);
		/// The ones it was left with. None for a state without any, or ones that aren't the mesh's
		std::optional<MeshParts> At(std::uint64_t state, Id mesh, const hammermesh::MeshData& data) const;

		static constexpr std::size_t MostBytes = std::size_t(64) << 20;

	private:
		/// Only what's picked, a bit each
		struct Kept
		{
			explicit Kept(const MeshParts& parts);
			std::optional<MeshParts> Of(const hammermesh::MeshData& data) const;
			std::size_t Bytes() const { return bits.size() * sizeof(bits[0]) + order.size() * sizeof(order[0]) + sizeof(*this); }

			std::size_t count = 0;
			std::vector<std::uint64_t> bits;
			PartKind kind, otherKind;
			std::uint8_t also;
			std::uint32_t active, otherActive;
			std::vector<std::uint32_t> order;
		};
		struct Steps
		{
			Id mesh;
			std::vector<Kept> all;
			std::size_t at = 0;
		};

		void Push(Steps& steps, const MeshParts& parts);
		void Cut(Steps& steps, std::size_t count);
		void Fit(std::uint64_t state);

		std::map<std::uint64_t, Steps> states_;
		std::size_t bytes_ = 0;
	};
}

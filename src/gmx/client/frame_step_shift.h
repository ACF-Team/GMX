#pragma once

#include "gmx/patching/patch.h"

#include <cstdint>
#include <optional>

// What the engine keeps relative to the client's frame outside its entities, moved with the frame when it steps
// (client/client_frame_patch.h), so it stays where it is in the world:
// - client.dll: particles of both systems (CParticleMgr's effects and CNewParticleEffect's collections, children
//   included), with their bounds and sort origins, and beams (attachment points and trails). Control points the
//   system's functions read as values (counts, sizes, colours) stay as they are
// - engine.dll: sound channels started at a position, and debug overlays
// What follows an entity is rewritten from the entity anyway. Layouts are from 2026.09.17

namespace gmx::client
{
	/// A CNewParticleEffect's control points its functions read as values rather than positions, bit n for point n.
	/// Nothing for an effect with no definition, or before the patch applies
	std::optional<std::uint64_t> ValueControlPoints(const void* effect);

	class ClientShiftPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "client frame step: particles and beams"; }
		std::string_view Module() const override { return "client.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};

	class EngineShiftPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "client frame step: sounds and overlays"; }
		std::string_view Module() const override { return "engine.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}

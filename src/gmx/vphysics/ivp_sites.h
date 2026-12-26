#pragma once

#include "gmx/patching/site.h"

#include <cstddef>
#include <cstdint>

// vphysics.dll's IVP layouts, shared by the patches that read IVP's objects directly

namespace gmx::vphysics::sites
{
	// IVP_Core
	inline constexpr Value<std::ptrdiff_t> IvpCoreFlags = Value<std::ptrdiff_t>("IVP_Core flags").With(Windows64, 0x0).With(LinuxDev64, 0x0);
	inline constexpr Value<std::uint16_t> IvpCoreUnmovable = Value<std::uint16_t>("IVP_Core unmovable flag").With(Windows64, 0x2).With(LinuxDev64, 0x2);
	inline constexpr Value<std::ptrdiff_t> IvpCoreRadius = Value<std::ptrdiff_t>("IVP_Core::upper_limit_radius").With(Windows64, 0x4).With(LinuxDev64, 0x4);
	inline constexpr Value<std::ptrdiff_t> IvpCoreEnvironment = Value<std::ptrdiff_t>("IVP_Core::environment").With(Windows64, 0x10).With(LinuxDev64, 0x10);
	inline constexpr Value<std::ptrdiff_t> IvpCoreInverseMass = Value<std::ptrdiff_t>("IVP_Core inverse mass").With(Windows64, 0x4C).With(LinuxDev64, 0x4C);
	inline constexpr Value<std::ptrdiff_t> IvpCoreObjectCount = Value<std::ptrdiff_t>("IVP_Core objects' count").With(Windows64, 0x6A).With(LinuxDev64, 0x6A);
	inline constexpr Value<std::ptrdiff_t> IvpCoreObjects = Value<std::ptrdiff_t>("IVP_Core objects").With(Windows64, 0x70).With(LinuxDev64, 0x70);
	/// m_world_f_core_last_psi, and its origin
	inline constexpr Value<std::ptrdiff_t> IvpCoreMatrix =
		Value<std::ptrdiff_t>("IVP_Core::m_world_f_core_last_psi").With(Windows64, 0x90).With(LinuxDev64, 0x90);
	inline constexpr Value<std::ptrdiff_t> IvpCoreOrigin =
		Value<std::ptrdiff_t>("IVP_Core::m_world_f_core_last_psi origin").With(Windows64, 0xF0).With(LinuxDev64, 0xF0);
	inline constexpr Value<std::ptrdiff_t> IvpCorePendingAngular =
		Value<std::ptrdiff_t>("IVP_Core pending rotation speed").With(Windows64, 0x110).With(LinuxDev64, 0x110);
	inline constexpr Value<std::ptrdiff_t> IvpCorePendingLinear =
		Value<std::ptrdiff_t>("IVP_Core pending speed").With(Windows64, 0x120).With(LinuxDev64, 0x120);
	inline constexpr Value<std::ptrdiff_t> IvpCoreRotationSpeed = Value<std::ptrdiff_t>("IVP_Core::rot_speed").With(Windows64, 0x130).With(LinuxDev64, 0x130);
	inline constexpr Value<std::ptrdiff_t> IvpCoreSpeed = Value<std::ptrdiff_t>("IVP_Core::speed").With(Windows64, 0x140).With(LinuxDev64, 0x140);
	/// pos_world_f_core_last_psi
	inline constexpr Value<std::ptrdiff_t> IvpCorePosition =
		Value<std::ptrdiff_t>("IVP_Core::pos_world_f_core_last_psi").With(Windows64, 0x150).With(LinuxDev64, 0x150);
	/// time_of_last_psi, a double. 0 until its first step or beam (sub_18009A870 in 2026.09.17 writes it), and only then does waking
	/// it (sub_1800892B0) keep its speed
	inline constexpr Value<std::ptrdiff_t> IvpCoreLastStep = Value<std::ptrdiff_t>("IVP_Core::time_of_last_psi").With(Windows64, 0x1D0).With(LinuxDev64, 0x1D0);

	// IVP_Real_Object
	inline constexpr Value<std::ptrdiff_t> IvpObjectEnvironment =
		Value<std::ptrdiff_t>("IVP_Real_Object environment").With(Windows64, 0x30).With(LinuxDev64, 0x30);
	inline constexpr Value<std::ptrdiff_t> IvpObjectHull = Value<std::ptrdiff_t>("IVP_Real_Object hull manager").With(Windows64, 0x80).With(LinuxDev64, 0x80);
	inline constexpr Value<std::ptrdiff_t> IvpObjectCore =
		Value<std::ptrdiff_t>("IVP_Real_Object physical core").With(Windows64, 0xE8).With(LinuxDev64, 0xE8);
}

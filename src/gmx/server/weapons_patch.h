#pragma once

#include "gmx/patching/patch.h"

#include <cstdint>

// A player's weapons work from its float eye: bullets start there, the physgun holds props at a point in front of
// it. At 2^33 that's 1024-unit steps. Far out, CBasePlayer::ItemPostFrame (where every weapon thinks and fires) and
// PlayerUse run in an entity frame at the player (server/entity_frame.h).
// The physgun, +use and the gravity gun keep the point they hold at for the physics step, which runs outside the
// frame. That point is kept in double, and the step pulls toward it with the held object's core moved next to it.
// A weapon's animation events (a grenade thrown), leaving a seat, dropping a weapon and the ragdoll left when they die go by the player's float place too

namespace gmx::server
{
	struct WeaponsSites
	{
		/// CBasePlayer::ItemPostFrame
		std::uintptr_t itemPostFrame = 0;
		/// CGMOD_Player::PlayerUse, where +use finds and picks things up
		std::uintptr_t playerUse = 0;
		/// CPlayerPickupController::Use, holding what +use picked up
		std::uintptr_t pickupUse = 0;
		/// CPhysGunControllerPoint::Simulate
		std::uintptr_t physgunSimulate = 0;
		const std::uintptr_t* controllerVTable = nullptr;
		/// CBaseCombatCharacter::m_hActiveWeapon
		std::ptrdiff_t activeWeaponOffset = 0;
		/// CBasePlayer::m_nButtons
		std::ptrdiff_t buttonsOffset = 0;
		/// CGrabController::Simulate, for +use and the gravity gun
		std::uintptr_t grabSimulate = 0;
		/// CGrabController::UpdateObject
		std::uintptr_t updateObject = 0;
		/// CBaseCombatCharacter::Weapon_FrameUpdate
		std::uintptr_t frameUpdate = 0;
		/// CBasePlayer::LeaveVehicle, Weapon_Drop, and CHL2MP_Player::CreateRagdollEntity
		std::uintptr_t leaveVehicle = 0;
		std::uintptr_t weaponDrop = 0;
		std::uintptr_t createRagdoll = 0;

		static std::expected<WeaponsSites, std::string> Locate(const ModuleImage& image);
	};

	class WeaponsPatch final : public Patch
	{
	public:
		std::string_view Name() const override { return "server far weapons"; }
		std::string_view Module() const override { return "server.dll"; }
		std::expected<void, std::string> Apply(const ModuleImage& image) override;
	};
}

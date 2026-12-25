#pragma once

#include "cbase.h"

#include "weapon_neobasecombatweapon.h"

#include "in_buttons.h"

// Buttons that count as the "secondary" (weaker throw) input for throwable
// weapons: the classic secondary attack (+attack2, X by default) and the aim
// button (+aim/+toggle_aim, right mouse by default in NT). Throwables can't
// aim, so the aim button is free to double as a throw strength modifier on
// them without conflicting with anything.
constexpr int NEO_THROWABLE_SECONDARY_BUTTONS = IN_ATTACK2 | IN_AIM;

class CNEOBaseProjectile : public CNEOBaseCombatWeapon
{
	DECLARE_CLASS(CNEOBaseProjectile, CNEOBaseCombatWeapon);
public:
	virtual bool IsWeaponReloadable(void) const override { return false; }

	// Launch speed multiplier for the next throw, in the range [near, 1.0]:
	// 1.0 is a full strength (far) throw, smaller values scale the launch speed
	// down for medium and near throws. The strength is driven by the attack
	// buttons held while winding up; see BeginThrowWindup/UpdateThrowStrength.
	float GetThrowSpeedScale() const { return m_flThrowSpeedScale; }

protected:
	void GetThrowPos(const Vector& throwFwd, const Vector& pos, Vector& outPos) const;
	inline void GetThrowPos(const Vector& throwFwd, Vector& posInPlace) const
	{
		GetThrowPos(throwFwd, posInPlace, posInPlace);
	}

	// Computes the exact launch parameters that ThrowGrenade would use right
	// now: pitch-remapped aim, launch speed scaled by the current throw
	// strength and clamped by sv_neo_grenade_throw_intensity, the hull-traced
	// throw position, and the player's velocity folded in. Shared by the real
	// throw and the debug trajectory prediction so the two can never drift
	// apart.
	void CalcGrenadeThrowLaunch(CNEO_Player* pPlayer, Vector& outSrc, Vector& outVel) const;

#ifdef GAME_DLL
	// Simulates that launch against the world, bounces included, and draws the
	// predicted path with the same visuals as the grenade show_path trail.
	// Self-gating: only draws while sv_neo_grenade_show_trajectory is enabled
	// (cheat-protected), or while waiting for players / in warmup.
	void DebugDrawThrowTrajectory(CNEO_Player* pPlayer) const;
#endif

	// Snaps the throw strength to the level implied by the attack buttons held
	// right now (LMB only: far, LMB+secondary: medium, secondary only: near,
	// where secondary = NEO_THROWABLE_SECONDARY_BUTTONS); call when a wind-up
	// (cook) begins.
	void BeginThrowWindup(const CBasePlayer* pPlayer);

	// Eases the throw strength toward the level implied by the held attack
	// buttons over sv_neo_grenade_throw_transition_time instead of jumping, so
	// switching combos mid wind-up lets go at an intermediate strength; call
	// every frame while the weapon is out, before the throw triggers are
	// evaluated. With no attack buttons held, only the post-throw wait is
	// cleared - the strength must survive the release frame for the throw it
	// triggers, and the next wind-up re-snaps it via BeginThrowWindup. A
	// release during the wind-up opens a grace window (one transition time
	// long) during which the strength keeps tracking the released combo's
	// level, so a staggered LMB/RMB release doesn't drag the strength toward
	// the remaining button's level; holding the remaining button past the
	// window resumes tracking it, so levels can still be switched freely.
	void UpdateThrowStrength(const CBasePlayer* pPlayer);

	// Resets the throw strength to full (far) and clears the post-throw wait;
	// call on deploy/holster.
	void ResetThrowStrength();

	float m_flThrowSpeedScale = 1.0f;
	float m_flThrowStrengthFrom = 1.0f;
	float m_flThrowStrengthTarget = 1.0f;
	float m_flThrowStrengthRampStartTime = 0.0f;

	// A release during a wind-up opens a grace window of one transition time
	// during which the strength keeps tracking the combo held right before the
	// release; see UpdateThrowStrength.
	float m_flThrowStrengthReleaseGraceEndTime = 0.0f;
	int m_nThrowStrengthGraceButtons = 0;

	// Attack buttons held as of the previous frame, for release detection.
	int m_nLastAttackButtons = 0;

	// Set when a grenade has been thrown; blocks the start of a new wind-up
	// until all attack buttons have been released, so a button still held down
	// doesn't instantly re-cook and eat another grenade.
	bool m_bAwaitAttackRelease = false;
};

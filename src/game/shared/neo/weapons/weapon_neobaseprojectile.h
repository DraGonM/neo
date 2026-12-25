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

class CViewSetup;

// Simulated grenade flight path: one position per simulation tick (points[0]
// is the launch position), plus the simulated duration from launch to the end
// of the path.
struct NeoGrenadeTrajectoryPath
{
	CUtlVector<Vector> m_vecPoints;
	float m_flDuration = 0.0f;
};

// Simulates a grenade launch against the world - the same physics the real
// projectile and the server-side trajectory highlight use - and fills in
// outPath. bExplosive selects the end condition: an explosive grenade
// detonates on its fuse even in mid-air, a smoke grenade flies until it comes
// to rest. Shared by the server-side highlight and the client-side
// follow-cam preview. bLogCollisions additionally logs every trace hit the
// simulation takes (entity, normal, fraction) - used to debug the client
// simulation diverging from the real grenade's physics.
void SimulateNeoGrenadeTrajectory(bool bExplosive, const Vector& vecSrc, const Vector& vecVel, NeoGrenadeTrajectoryPath& outPath, bool bLogCollisions = false);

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

#ifdef CLIENT_DLL
public:
	// Builds the picture-in-picture view setup for the wind-up landing preview:
	// the camera hovers above the target at flPitchDeg (down angle against the
	// floor, offset opposite flCamYaw), collision-traced out of geometry, so the
	// predicted landing point sits at the centre of the preview.
	// Returns false if no view is available.
	static bool CalcGrenadePreviewView(const Vector& vecTarget, float flCamYaw, float flPitchDeg, CViewSetup& outView);

	// Builds the post-release follow view: a frozen-angle camera - vecOrient is
	// frozen at release (launch yaw, downward pitch) and never rotates, not
	// even through bounces - whose position vecCamPos is driven each frame by
	// the HUD element: a fixed offset from the grenade along the inverse of
	// that axis, so the camera translates 1:1 with the grenade and keeps it
	// centred.
	static bool CalcGrenadeFollowView(const Vector& vecCamPos, const QAngle& vecOrient, CViewSetup& outView);

	// Queues the picture-in-picture world view built by CalcGrenadePreviewView,
	// using the same overlay mechanism as CWeaponIFMBaseCamera. Only one view
	// can be queued per scene, so all preview queueing is driven by the HUD
	// element (CNEOHud_GrenadePreview), which also frames the view around
	// CalcGrenadePreviewRect's rect.
	static void QueueGrenadePreviewView(const Vector& vecTarget, float flCamYaw);

	// Bottom-left picture-in-picture rect for the landing preview, in screen
	// coordinates, sized by cl_neo_grenade_preview_size.
	static void CalcGrenadePreviewRect(int& x, int& y, int& w, int& h);

	// Accessors for the replicated preview/throw state the HUD follow-cam
	// consumes; see the members.
	float GetNeoGrenadeThrowTime() const { return m_flNeoGrenadeThrowTime; }
	const Vector& GetNeoGrenadeThrowSrc() const { return m_vecNeoGrenadeThrowSrc; }
	const Vector& GetNeoGrenadeThrowVel() const { return m_vecNeoGrenadeThrowVel; }
	float GetNeoGrenadePreviewExpire() const { return m_flNeoGrenadePreviewExpire; }
	const Vector& GetNeoGrenadePreviewEnd() const { return m_vecNeoGrenadePreviewEnd; }
#endif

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
	// (cheat-protected), or while waiting for players / in warmup. Also
	// replicates the predicted landing point for the client-side preview (see
	// m_vecNeoGrenadePreviewEnd), so it must stay non-const.
	void DebugDrawThrowTrajectory(CNEO_Player* pPlayer);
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

	// Predicted landing point of the current wind-up throw, replicated so
	// clients can render the picture-in-picture landing preview. The server
	// refreshes the expire time each frame the trajectory prediction runs;
	// clients show the preview while curtime < expire.
	Vector m_vecNeoGrenadePreviewEnd = Vector(0.0f, 0.0f, 0.0f);
	float m_flNeoGrenadePreviewExpire = 0.0f;

	// Launch parameters replicated at the moment of release, so the client
	// can simulate the flight for the follow-cam preview (see
	// SimulateNeoGrenadeTrajectory). The throw time also doubles as the
	// "a grenade was just released" signal.
	Vector m_vecNeoGrenadeThrowSrc = Vector(0.0f, 0.0f, 0.0f);
	Vector m_vecNeoGrenadeThrowVel = Vector(0.0f, 0.0f, 0.0f);
	float m_flNeoGrenadeThrowTime = 0.0f;
};

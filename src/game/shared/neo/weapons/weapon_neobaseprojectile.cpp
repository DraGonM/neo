#include "weapon_neobaseprojectile.h"
#include "weapon_smokegrenade.h"

#include "in_buttons.h"

constexpr float PROJECTILE_RADIUS = 4;

#ifdef GAME_DLL
#include "neo_detpack.h"
#include "neo_gamerules.h"
#include "debugoverlay_shared.h"
#include "movevars_shared.h"
#include "util_shared.h"
static_assert(PROJECTILE_RADIUS == GRENADE_RADIUS);
static_assert(PROJECTILE_RADIUS == NEO_DEPLOYED_DETPACK_RADIUS);
#endif
#if defined(DBGFLAG_ASSERT)
#include "neo_gamerules.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar sv_neo_grenade_throw_intensity;

#ifdef GAME_DLL
extern ConVar sv_neo_grenade_gravity;
extern ConVar sv_neo_grenade_cor;
extern ConVar sv_neo_grenade_fuse_timer;
#endif

//-----------------------------------------------------------------------------
// Variable grenade throw strength
//
// The throw strength is a launch speed multiplier with three anchor levels,
// derived from the attack buttons held while winding up (cooking) a grenade:
//   LMB only         -> far   (1.0, identical to the pre-variable-throw behavior)
//   LMB + secondary  -> mid   (sv_neo_grenade_throw_scale_mid)
//   secondary only   -> near  (sv_neo_grenade_throw_scale_near)
// "secondary" = NEO_THROWABLE_SECONDARY_BUTTONS: the classic secondary attack
// (+attack2) or the aim button (+aim/+toggle_aim, right mouse by default in
// NT, which throwables can't use for aiming anyway).
// Switching levels mid wind-up doesn't jump: the strength eases linearly
// between anchors over sv_neo_grenade_throw_transition_time, so letting go
// during a transition throws at an intermediate strength.
//-----------------------------------------------------------------------------

ConVar sv_neo_grenade_throw_scale_near("sv_neo_grenade_throw_scale_near", "0.35", FCVAR_REPLICATED,
	"Launch speed multiplier for near (right-click only) grenade throws.");

ConVar sv_neo_grenade_throw_scale_mid("sv_neo_grenade_throw_scale_mid", "0.7", FCVAR_REPLICATED,
	"Launch speed multiplier for medium (both attack buttons) grenade throws.");

ConVar sv_neo_grenade_throw_transition_time("sv_neo_grenade_throw_transition_time", "0.25", FCVAR_REPLICATED,
	"Seconds a grenade throw strength takes to ease between strength levels when the held attack buttons change. 0 snaps instantly.");

ConVar sv_neo_grenade_show_trajectory("sv_neo_grenade_show_trajectory", "0", FCVAR_CHEAT,
	"Draw a predicted grenade trajectory while winding up a throw, using the same visuals as the grenade path trail. Requires sv_cheats; always shown while waiting for players and during warmup.", true, 0.0, true, 1.0);

namespace
{
float GetThrowStrengthAnchor(int nAttackButtons)
{
	const bool bPrimary = (nAttackButtons & IN_ATTACK) != 0;
	const bool bSecondary = (nAttackButtons & NEO_THROWABLE_SECONDARY_BUTTONS) != 0;

	if (bPrimary && bSecondary)
	{
		return sv_neo_grenade_throw_scale_mid.GetFloat();
	}

	if (bSecondary)
	{
		return sv_neo_grenade_throw_scale_near.GetFloat();
	}

	// LMB only (or nothing held): full strength
	return 1.0f;
}
} // namespace

void CNEOBaseProjectile::BeginThrowWindup(const CBasePlayer* pPlayer)
{
	const int nAttackButtons = pPlayer->m_nButtons & (IN_ATTACK | NEO_THROWABLE_SECONDARY_BUTTONS);
	const float flAnchor = GetThrowStrengthAnchor(nAttackButtons);

	m_flThrowSpeedScale = flAnchor;
	m_flThrowStrengthFrom = flAnchor;
	m_flThrowStrengthTarget = flAnchor;
	m_flThrowStrengthRampStartTime = gpGlobals->curtime;
	m_flThrowStrengthReleaseGraceEndTime = 0.0f;
	m_nLastAttackButtons = nAttackButtons;
}

void CNEOBaseProjectile::UpdateThrowStrength(const CBasePlayer* pPlayer)
{
	const int nAttackButtons = pPlayer->m_nButtons & (IN_ATTACK | NEO_THROWABLE_SECONDARY_BUTTONS);
	const int nPrevAttackButtons = m_nLastAttackButtons;
	const int nReleasedButtons = nPrevAttackButtons & ~nAttackButtons;
	m_nLastAttackButtons = nAttackButtons;

	if (nAttackButtons == 0)
	{
		// Nothing held: allow a new wind-up to begin again. The strength is
		// deliberately left untouched - the throw triggered by this very
		// release (same frame, later in the weapon's ItemPostFrame) still needs
		// the level the wind-up eased to, and the next wind-up re-snaps the
		// strength via BeginThrowWindup anyway.
		m_bAwaitAttackRelease = false;
		return;
	}

	// A release during the wind-up opens a grace window during which the
	// strength keeps tracking the released combo's anchor: the throw waits for
	// all attack buttons to be released, so a slightly staggered LMB/RMB
	// release must not drag the strength toward the remaining button's anchor.
	// Tracking resumes once the remaining button is held past the window, so
	// levels can still be switched freely mid wind-up.
	if (nReleasedButtons != 0)
	{
		m_flThrowStrengthReleaseGraceEndTime = gpGlobals->curtime +
			sv_neo_grenade_throw_transition_time.GetFloat();
		m_nThrowStrengthGraceButtons = nPrevAttackButtons;
	}

	const int nAnchorButtons = gpGlobals->curtime < m_flThrowStrengthReleaseGraceEndTime
		? m_nThrowStrengthGraceButtons
		: nAttackButtons;
	const float flAnchor = GetThrowStrengthAnchor(nAnchorButtons);
	if (flAnchor != m_flThrowStrengthTarget)
	{
		// Attack button combo changed mid wind-up: ease from the current strength
		// to the newly implied level instead of jumping.
		m_flThrowStrengthFrom = m_flThrowSpeedScale;
		m_flThrowStrengthTarget = flAnchor;
		m_flThrowStrengthRampStartTime = gpGlobals->curtime;
	}

	const float flTransitionTime = sv_neo_grenade_throw_transition_time.GetFloat();
	const float flElapsed = gpGlobals->curtime - m_flThrowStrengthRampStartTime;
	if (flTransitionTime <= 0.0f || flElapsed >= flTransitionTime)
	{
		m_flThrowSpeedScale = m_flThrowStrengthTarget;
	}
	else
	{
		m_flThrowSpeedScale = m_flThrowStrengthFrom +
			(m_flThrowStrengthTarget - m_flThrowStrengthFrom) * (flElapsed / flTransitionTime);
	}
}

void CNEOBaseProjectile::ResetThrowStrength()
{
	m_flThrowSpeedScale = 1.0f;
	m_flThrowStrengthFrom = 1.0f;
	m_flThrowStrengthTarget = 1.0f;
	m_flThrowStrengthRampStartTime = gpGlobals->curtime;
	m_bAwaitAttackRelease = false;
	m_flThrowStrengthReleaseGraceEndTime = 0.0f;
	m_nLastAttackButtons = 0;
}

void CNEOBaseProjectile::CalcGrenadeThrowLaunch(CNEO_Player* pPlayer, Vector& outSrc, Vector& outVel) const
{
	QAngle angThrow = pPlayer->LocalEyeAngles();

	if (angThrow.x >= 0)
		// Below horizon
		angThrow.x = -10 + angThrow.x * ((90 + 10) / 90.0);
	else
		// Above horizon
		angThrow.x = -10 + angThrow.x * ((90 - 10) / 90.0);

	float flVel = (90 - angThrow.x) * 6;

	// Variable throw strength: scales the launch speed by the current strength
	// level (far = 1.0, same as before). Applied before the intensity clamp so
	// a full strength throw is unaffected.
	flVel *= GetThrowSpeedScale();

	if (flVel > sv_neo_grenade_throw_intensity.GetFloat())
		flVel = sv_neo_grenade_throw_intensity.GetFloat();

	Vector vForward;
	AngleVectors(angThrow, &vForward, nullptr, nullptr);

	outSrc = pPlayer->GetAbsOrigin() + pPlayer->GetViewOffset();
	GetThrowPos(vForward, outSrc);

	outVel = vForward * flVel + pPlayer->GetAbsVelocity();
}

#ifdef GAME_DLL
void CNEOBaseProjectile::DebugDrawThrowTrajectory(CNEO_Player* pPlayer) const
{
	if (!pPlayer || !pPlayer->IsAlive())
	{
		return;
	}

	CNEORules* pRules = NEORules();
	if (!pRules)
	{
		return;
	}

	// Self-gating: the cheat-protected cvar, force-enabled while waiting for
	// players (Idle) and during warmup.
	const NeoRoundStatus roundStatus = pRules->GetRoundStatus();
	if (roundStatus != NeoRoundStatus::Warmup && roundStatus != NeoRoundStatus::Idle &&
		!sv_neo_grenade_show_trajectory.GetBool())
	{
		return;
	}

	Vector vecSrc, vecVel;
	CalcGrenadeThrowLaunch(pPlayer, vecSrc, vecVel);

	// Thrower's team glow color, same source as the grenade path trail.
	float flR = 0.0f, flG = 0.0f, flB = 0.0f;
	pRules->GetTeamGlowColor(pPlayer->GetTeamNumber(), flR, flG, flB);
	flR *= 255.0f;
	flG *= 255.0f;
	flB *= 255.0f;

	// Explosive grenades (frag) get the path trail's red shift as the projected
	// detonation approaches, keyed off simulated age here instead of entity age.
	const bool bExplosive = (GetNeoWepBits() & NEO_WEP_EXPLOSIVE) != 0;

	auto ColorAtTime = [&](float flTime, int& outR, int& outG, int& outB)
	{
		float r = flR, g = flG, b = flB;
		if (bExplosive)
		{
			const float flT = flTime * 0.5f;
			r = clamp(r * (1.0f - flT) + (255.0f * flT), 0.0f, 255.0f);
			g = clamp(g * (1.0f - flT), 0.0f, 255.0f);
			b = clamp(b * (1.0f - flT), 0.0f, 255.0f);
		}
		outR = static_cast<int>(r);
		outG = static_cast<int>(g);
		outB = static_cast<int>(b);
	};

	// Physics mirrors CBaseGrenadeProjectile / CBaseEntity::PhysicsToss:
	// trapezoidal gravity integration, swept hull against the world, specular
	// reflection scaled by elasticity, rest once below 30 units/s. Approximated:
	// no water drag, no breakable pass-through, no player/NPC bounces (the
	// trace filter skips them).
	const float flGravity = GetCurrentGravity() * sv_neo_grenade_gravity.GetFloat();
	const float flElasticity = clamp(sv_neo_grenade_cor.GetFloat(), 0.0f, 0.9f);
	const float flFuseTime = sv_neo_grenade_fuse_timer.GetFloat();
	const float flDt = TICK_INTERVAL;
	constexpr int kMaxSteps = 512;

	// CBaseGrenadeProjectile::Spawn's collision box.
	static const Vector hullMin(-2, -2, -2);
	static const Vector hullMax(2, 2, 2);

	CTraceFilterNoNPCsOrPlayer filter(nullptr, COLLISION_GROUP_NONE);

	Vector vecPos = vecSrc;
	Vector vecLastPos = vecPos;
	Vector vecCurrentVel = vecVel;
	float flSimTime = 0.0f;

	// Smoke grenades only activate once they have settled (CNEOGrenadeSmoke's
	// TryDetonate gates detonation on m_hasSettled), so their trajectory is
	// simulated all the way to rest; explosive grenades detonate on their fuse
	// even in mid-air, so the curve ends when the fuse runs out.
	for (int iStep = 0; iStep < kMaxSteps && (!bExplosive || flSimTime < flFuseTime); ++iStep)
	{
		// Trapezoidal gravity integration, as in PhysicsAddGravityMove.
		const float flNewVelZ = vecCurrentVel.z - flGravity * flDt;
		const Vector vecMove(
			vecCurrentVel.x * flDt,
			vecCurrentVel.y * flDt,
			((vecCurrentVel.z + flNewVelZ) / 2.0f) * flDt);
		vecCurrentVel.z = flNewVelZ;

		trace_t tr;
		UTIL_TraceHull(vecPos, vecPos + vecMove, hullMin, hullMax, MASK_SOLID, &filter, &tr);

		const bool bHit = tr.fraction < 1.0f && !tr.startsolid && !tr.allsolid;
		const Vector vecStepEnd = bHit ? tr.endpos : vecPos + vecMove;

		int r, g, b;
		ColorAtTime(flSimTime, r, g, b);
		DebugDrawLine(vecLastPos, vecStepEnd, r, g, b, true, 0.1f);

		vecLastPos = vecStepEnd;
		vecPos = vecStepEnd;
		flSimTime += flDt;

		if (!bHit)
		{
			continue;
		}

		// Specular reflection (PhysicsClipVelocity with overbounce 2.0) scaled
		// by the grenade elasticity, mirroring ResolveFlyCollisionCustom.
		const Vector& normal = tr.plane.normal;
		const float flBackoff = vecCurrentVel.Dot(normal) * 2.0f;
		Vector vecReflected;
		for (int i = 0; i < 3; i++)
		{
			vecReflected[i] = vecCurrentVel[i] - normal[i] * flBackoff;
			if (vecReflected[i] > -0.1f && vecReflected[i] < 0.1f)
			{
				vecReflected[i] = 0.0f; // STOP_EPSILON snap, as in PhysicsClipVelocity
			}
		}
		vecReflected *= flElasticity;

		if (vecReflected.LengthSqr() < (30.0f * 30.0f))
		{
			// Comes to rest here; the curve ends at this point. Smoke
			// activates here once settled; a frag would sit until its
			// fuse expires.
			break;
		}

		vecCurrentVel = vecReflected;
	}

	// Endpoint marker at the detonation or rest point.
	int r, g, b;
	ColorAtTime(flSimTime, r, g, b);
	NDebugOverlay::Cross3D(vecLastPos, 6.0f, r, g, b, true, 0.1f);
}
#endif // GAME_DLL

void CNEOBaseProjectile::GetThrowPos(const Vector& throwFwd, const Vector& pos, Vector& outPos) const
{
	constexpr float playerMaxsY = 16; // Cached for perf
#ifdef DBGFLAG_ASSERT
	Assert(NEORules()->GetViewVectors()->m_vHullMax.y == playerMaxsY);
	AssertFloatEquals(throwFwd.LengthSqr(), 1.f, 0.01f); // Expecting unit vector
#endif

	// The projectile hull... and a bit of magical leeway, because for slanted
	// surfaces, we might get stuck if doing a hull trace with the exact radius.
	constexpr float fuzzFactor = 2;
	static const Vector projectileMaxs{
		PROJECTILE_RADIUS + fuzzFactor,
		PROJECTILE_RADIUS + fuzzFactor,
		PROJECTILE_RADIUS + fuzzFactor };
	static const Vector projectileMins = -projectileMaxs;

	// Projectile spawning in front of the player's fwd hull maxs needs a
	// clearance of at least the size of the projectile's collider radius.
	constexpr float clearanceRequired = PROJECTILE_RADIUS + playerMaxsY;

	CTraceFilterNoNPCsOrPlayer filter(nullptr, COLLISION_GROUP_NONE);
	trace_t tr;
	UTIL_TraceHull(pos,
		pos + throwFwd * clearanceRequired,
		projectileMins, projectileMaxs,
		CONTENTS_SOLID, &filter, &tr);
	outPos = pos + throwFwd * (playerMaxsY * tr.fraction);
}

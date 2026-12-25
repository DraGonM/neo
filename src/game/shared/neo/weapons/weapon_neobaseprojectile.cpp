#include "weapon_neobaseprojectile.h"
#include "weapon_smokegrenade.h"

#include "in_buttons.h"

constexpr float PROJECTILE_RADIUS = 4;

#include "movevars_shared.h"
#include "util_shared.h"
#include "basegrenade_shared.h"

#ifdef GAME_DLL
#include "neo_detpack.h"
#include "neo_gamerules.h"
#include "debugoverlay_shared.h"
static_assert(PROJECTILE_RADIUS == GRENADE_RADIUS);
static_assert(PROJECTILE_RADIUS == NEO_DEPLOYED_DETPACK_RADIUS);
#endif
#ifdef CLIENT_DLL
#include "view_shared.h"
#include "iviewrender.h"
#endif
#if defined(DBGFLAG_ASSERT)
#include "neo_gamerules.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar sv_neo_grenade_throw_intensity;

extern ConVar sv_neo_grenade_gravity;
extern ConVar sv_neo_grenade_cor;
extern ConVar sv_neo_grenade_fuse_timer;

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

ConVar sv_neo_grenade_debug("sv_neo_grenade_debug", "0", FCVAR_REPLICATED,
	"Log real grenade physics to the console: throw launch values, periodic position/velocity samples, collision events (including hits on players), and settle/detonate events. For debugging the follow-cam's predicted curve against the real grenade.", true, 0.0, true, 1.0);

#ifdef CLIENT_DLL
//-----------------------------------------------------------------------------
// Grenade landing-point preview (picture-in-picture camera)
//
// While the server-side trajectory prediction runs (same gating as the curve
// highlight), the server replicates the predicted landing point and the
// client renders a small world view of it from a camera hovering above the
// landing point on the player's side, looking down at it. Purely local
// presentation settings.
//-----------------------------------------------------------------------------

ConVar cl_neo_grenade_preview("cl_neo_grenade_preview", "1", FCVAR_ARCHIVE,
	"Show a picture-in-picture view of where the winding-up grenade throw will land, while the trajectory highlight is active.");

ConVar cl_neo_grenade_preview_distance("cl_neo_grenade_preview_distance", "320", FCVAR_ARCHIVE,
	"Distance of the landing preview camera from the predicted landing point, in units.", true, 64.0, true, 1024.0);

ConVar cl_neo_grenade_preview_angle("cl_neo_grenade_preview_angle", "37.5", FCVAR_ARCHIVE,
	"Downward angle of the landing preview camera against the floor, in degrees.", true, 30.0, true, 45.0);

ConVar cl_neo_grenade_preview_fov("cl_neo_grenade_preview_fov", "90", FCVAR_ARCHIVE,
	"Field of view of the landing preview camera, in degrees.", true, 60.0, true, 120.0);

ConVar cl_neo_grenade_preview_size("cl_neo_grenade_preview_size", "0.3", FCVAR_ARCHIVE,
	"Size of the grenade preview picture-in-picture, as a fraction of the screen width and height. The rect is anchored at the bottom, so changing this grows it upward without moving the bottom offset.", true, 0.05, true, 0.6);

ConVar cl_neo_grenade_preview_offset("cl_neo_grenade_preview_offset", "0.15", FCVAR_ARCHIVE,
	"Fraction of the screen height to lift the landing preview off the bottom edge, so it clears other HUD elements.", true, 0.0, true, 0.5);

ConVar cl_neo_grenade_preview_follow_distance("cl_neo_grenade_preview_follow_distance", "80", FCVAR_ARCHIVE,
	"3D distance from the follow camera to the grenade, measured along the frozen view axis. The camera sits this far above-and-behind the grenade and translates with it 1:1.", true, 32.0, true, 512.0);

ConVar cl_neo_grenade_preview_follow_angle("cl_neo_grenade_preview_follow_angle", "45", FCVAR_ARCHIVE,
	"Downward pitch of the follow camera, in degrees. The camera looks down at the grenade from above-and-behind along the launch yaw frozen at release; the angles never rotate during flight, not even through bounces.", true, 0.0, true, 80.0);
#endif // CLIENT_DLL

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

// Trace filter for the trajectory simulation: on top of what
// CTraceFilterNoNPCsOrPlayer skips (players/NPCs - bouncing off them is a
// known approximation, the real projectile bounces off them with 0.3
// elasticity), it also skips grenade entities. That matters on the client:
// by the time the follow-cam sim runs, the just-thrown grenade's own
// client-side entity already exists near the launch point and moving at the
// launch velocity, so without skipping it the simulated curve bounces off
// its own real counterpart on the first steps.
class CTraceFilterNeoTrajSim : public CTraceFilterNoNPCsOrPlayer
{
public:
	CTraceFilterNeoTrajSim()
		: CTraceFilterNoNPCsOrPlayer(nullptr, COLLISION_GROUP_NONE)
	{
	}

	virtual bool ShouldHitEntity(IHandleEntity* pHandleEntity, int contentsMask) override
	{
		if (!CTraceFilterNoNPCsOrPlayer::ShouldHitEntity(pHandleEntity, contentsMask))
		{
			return false;
		}

		CBaseEntity* pEntity = EntityFromEntityHandle(pHandleEntity);
		return !pEntity || dynamic_cast<CBaseGrenade*>(pEntity) == nullptr;
	}
};

void SimulateNeoGrenadeTrajectory(bool bExplosive, const Vector& vecSrc, const Vector& vecVel, NeoGrenadeTrajectoryPath& outPath, bool bLogCollisions)
{
	outPath.m_vecPoints.RemoveAll();
	outPath.m_flDuration = 0.0f;
	outPath.m_vecPoints.AddToTail(vecSrc);

	// Physics mirrors CBaseGrenadeProjectile / CBaseEntity::PhysicsToss:
	// trapezoidal gravity integration, swept hull against the world, specular
	// reflection scaled by elasticity, rest once below 30 units/s. Approximated:
	// no water drag, no breakable pass-through, no player/NPC bounces, no
	// grenade-vs-grenade bounces (the trace filter skips them - see
	// CTraceFilterNeoTrajSim).
	const float flGravity = GetCurrentGravity() * sv_neo_grenade_gravity.GetFloat();
	const float flElasticity = clamp(sv_neo_grenade_cor.GetFloat(), 0.0f, 0.9f);
	const float flFuseTime = sv_neo_grenade_fuse_timer.GetFloat();
	const float flDt = TICK_INTERVAL;
	constexpr int kMaxSteps = 512;

	// CBaseGrenadeProjectile::Spawn's collision box.
	static const Vector hullMin(-2, -2, -2);
	static const Vector hullMax(2, 2, 2);

	CTraceFilterNeoTrajSim filter;

	Vector vecPos = vecSrc;
	Vector vecCurrentVel = vecVel;
	float flSimTime = 0.0f;

	// Smoke grenades only activate once they have settled (CNEOGrenadeSmoke's
	// TryDetonate gates detonation on m_hasSettled), so their trajectory is
	// simulated all the way to rest; explosive grenades detonate on their fuse
	// even in mid-air, so the path ends when the fuse runs out.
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

		// Debug: log every trace hit the simulation takes, including ones it
		// ignores (startsolid/allsolid are treated as free movement above).
		// Shows what the simulated curve bounces off - compare against the
		// real grenade's [NadePhys] bounce lines.
		if (bLogCollisions && tr.fraction < 1.0f)
		{
#ifdef CLIENT_DLL
			const char* pszSide = "C";
#else
			const char* pszSide = "S";
#endif
			CBaseEntity* pEnt = tr.m_pEnt;
			ConMsg("[TrajSim-%s] hit: step=%d frac=%.2f startsolid=%d allsolid=%d from=(%.1f %.1f %.1f) end=(%.1f %.1f %.1f) normal=(%.2f %.2f %.2f) ent=%s idx=%d velIn=(%.1f %.1f %.1f)\n",
				pszSide, iStep, tr.fraction, tr.startsolid ? 1 : 0, tr.allsolid ? 1 : 0,
				vecPos.x, vecPos.y, vecPos.z,
				tr.endpos.x, tr.endpos.y, tr.endpos.z,
				tr.plane.normal.x, tr.plane.normal.y, tr.plane.normal.z,
				pEnt ? pEnt->GetClassname() : "world",
				pEnt ? pEnt->entindex() : -1,
				vecCurrentVel.x, vecCurrentVel.y, vecCurrentVel.z);
		}

		const bool bHit = tr.fraction < 1.0f && !tr.startsolid && !tr.allsolid;
		const Vector vecStepEnd = bHit ? tr.endpos : vecPos + vecMove;

		outPath.m_vecPoints.AddToTail(vecStepEnd);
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
			// Comes to rest here; the path ends at this point. Smoke
			// activates here once settled; a frag would sit until its
			// fuse expires.
			break;
		}

		vecCurrentVel = vecReflected;
	}

	// points[i] is the position at launch + i * TICK_INTERVAL.
	outPath.m_flDuration = (outPath.m_vecPoints.Count() - 1) * flDt;
}

#ifdef GAME_DLL
void CNEOBaseProjectile::DebugDrawThrowTrajectory(CNEO_Player* pPlayer)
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

	// The shared simulation (SimulateNeoGrenadeTrajectory) drives both this
	// highlight and the client-side follow-cam preview, so the camera and the
	// drawn curve can never drift apart.
	NeoGrenadeTrajectoryPath path;
	SimulateNeoGrenadeTrajectory(bExplosive, vecSrc, vecVel, path);

	// Draw the simulated path with the grenade trail visuals.
	for (int i = 0; i + 1 < path.m_vecPoints.Count(); ++i)
	{
		int r, g, b;
		ColorAtTime(i * TICK_INTERVAL, r, g, b);
		DebugDrawLine(path.m_vecPoints[i], path.m_vecPoints[i + 1], r, g, b, true, 0.1f);
	}

	// Endpoint marker at the detonation or rest point.
	const Vector& vecEnd = path.m_vecPoints[path.m_vecPoints.Count() - 1];
	int r, g, b;
	ColorAtTime(path.m_flDuration, r, g, b);
	NDebugOverlay::Cross3D(vecEnd, 6.0f, r, g, b, true, 0.1f);

	// Replicate the landing point for the client-side picture-in-picture
	// preview. The short expire keeps it fresh across wind-up ticks and lets
	// it lapse once the wind-up ends or the highlight gate closes.
	m_vecNeoGrenadePreviewEnd = vecEnd;
	m_flNeoGrenadePreviewExpire = gpGlobals->curtime + 0.15f;
}
#endif // GAME_DLL

#ifdef CLIENT_DLL
void CNEOBaseProjectile::CalcGrenadePreviewRect(int& x, int& y, int& w, int& h)
{
	const CViewSetup* pViewSetup = view->GetViewSetup();
	const float flSize = clamp(cl_neo_grenade_preview_size.GetFloat(), 0.05f, 0.6f);

	w = static_cast<int>(pViewSetup->width * flSize);
	h = static_cast<int>(pViewSetup->height * flSize);

	// Bottom-left corner, slightly inset, lifted off the bottom edge by the
	// configured fraction of the screen height so it clears other HUD
	// elements.
	constexpr int kMargin = 8;
	const int yTop = pViewSetup->y + kMargin;
	const int yBottom = pViewSetup->y + pViewSetup->height - h - kMargin;
	const float flLift = clamp(cl_neo_grenade_preview_offset.GetFloat(), 0.0f, 0.5f) * pViewSetup->height;

	x = pViewSetup->x + kMargin;
	y = static_cast<int>(yBottom - flLift);
	if (y < yTop)
	{
		y = yTop;
	}
}

bool CNEOBaseProjectile::CalcGrenadePreviewView(const Vector& vecTarget, float flCamYaw, float flPitchDeg, CViewSetup& outView)
{
	const CViewSetup* pMainView = view->GetViewSetup();
	if (!pMainView)
	{
		return false;
	}

	int x, y, w, h;
	CalcGrenadePreviewRect(x, y, w, h);

	// The camera hovers above and behind the target relative to flCamYaw and
	// looks down at it: pitch is the configured angle against the floor -
	// positive pitch looks down in this engine (AngleVectors:
	// forward.z = -sin(pitch)) - so the target sits at the centre of the
	// preview.
	const float flAngle = clamp(flPitchDeg, 0.0f, 89.0f);
	const QAngle camAngles(flAngle, flCamYaw, 0.0f);

	Vector vecForward;
	AngleVectors(camAngles, &vecForward, nullptr, nullptr);

	float flDistance = cl_neo_grenade_preview_distance.GetFloat();
	Vector vecCamPos = vecTarget - vecForward * flDistance;

	// Keep the camera out of geometry: pull it in along the same ray if
	// something blocks it (NT maps are largely indoor, so a naive "above"
	// camera would end up inside ceilings).
	trace_t tr;
	CTraceFilterNoNPCsOrPlayer filter(nullptr, COLLISION_GROUP_NONE);
	UTIL_TraceLine(vecTarget, vecCamPos, MASK_SOLID, &filter, &tr);
	if (tr.fraction < 1.0f && !tr.startsolid)
	{
		flDistance = clamp(tr.fraction * flDistance - 8.0f, 16.0f, flDistance);
		vecCamPos = vecTarget - vecForward * flDistance;
	}

	outView = *pMainView;
	outView.x = x;
	outView.y = y;
	outView.width = w;
	outView.height = h;
	outView.m_bRenderToSubrectOfLargerScreen = true;
	outView.origin = vecCamPos;
	outView.angles = camAngles;
	outView.fov = cl_neo_grenade_preview_fov.GetFloat();

	return true;
}

void CNEOBaseProjectile::QueueGrenadePreviewView(const Vector& vecTarget, float flCamYaw)
{
	CViewSetup pipView;
	if (CalcGrenadePreviewView(vecTarget, flCamYaw, cl_neo_grenade_preview_angle.GetFloat(), pipView))
	{
		view->QueueOverlayRenderView(pipView, VIEW_CLEAR_COLOR | VIEW_CLEAR_DEPTH, RENDERVIEW_UNSPECIFIED);
	}
}

bool CNEOBaseProjectile::CalcGrenadeFollowView(const Vector& vecCamPos, const QAngle& vecOrient, CViewSetup& outView)
{
	const CViewSetup* pMainView = view->GetViewSetup();
	if (!pMainView)
	{
		return false;
	}

	int x, y, w, h;
	CalcGrenadePreviewRect(x, y, w, h);

	// Frozen-angle follow camera: vecOrient is frozen at release (launch yaw,
	// downward pitch) and never changes - the camera does not turn through
	// bounces. vecCamPos is driven each frame by the HUD element: a fixed
	// offset from the grenade along the inverse of that axis, so the camera
	// translates 1:1 with the grenade and keeps it centred.
	outView = *pMainView;
	outView.x = x;
	outView.y = y;
	outView.width = w;
	outView.height = h;
	outView.m_bRenderToSubrectOfLargerScreen = true;
	outView.origin = vecCamPos;
	outView.angles = vecOrient;
	outView.fov = cl_neo_grenade_preview_fov.GetFloat();

	return true;
}
#endif // CLIENT_DLL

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

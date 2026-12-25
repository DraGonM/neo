#include "cbase.h"
#include "weapon_smokegrenade.h"

#include "basegrenade_shared.h"

#ifdef GAME_DLL
#include "neo_smokegrenade.h"
#endif

#ifdef CLIENT_DLL
#include "c_hl2mp_player.h"
#include "c_te_effect_dispatch.h"
#else
#include "hl2mp_player.h"
#include "te_effect_dispatch.h"
#include "grenade_frag.h"
#endif

#include "effect_dispatch_data.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar sv_neo_grenade_throw_intensity;
extern ConVar sv_neo_grenade_lob_intensity;
extern ConVar sv_neo_grenade_roll_intensity;

ConVar sv_neo_infinite_smoke_grenades("sv_neo_infinite_smoke_grenades", "0", FCVAR_REPLICATED | FCVAR_CHEAT, "Should smoke grenades use up ammo.", true, 0.0, true, 1.0);

IMPLEMENT_NETWORKCLASS_ALIASED(WeaponSmokeGrenade, DT_WeaponSmokeGrenade)

BEGIN_NETWORK_TABLE(CWeaponSmokeGrenade, DT_WeaponSmokeGrenade)
#ifdef CLIENT_DLL
	RecvPropVector(RECVINFO(m_vecNeoGrenadePreviewEnd)),
	RecvPropTime(RECVINFO(m_flNeoGrenadePreviewExpire)),
	RecvPropVector(RECVINFO(m_vecNeoGrenadeThrowSrc)),
	RecvPropVector(RECVINFO(m_vecNeoGrenadeThrowVel)),
	RecvPropTime(RECVINFO(m_flNeoGrenadeThrowTime)),
#else
	SendPropVector(SENDINFO_NOCHECK(m_vecNeoGrenadePreviewEnd), 0, SPROP_NOSCALE),
	SendPropTime(SENDINFO_NOCHECK(m_flNeoGrenadePreviewExpire)),
	SendPropVector(SENDINFO_NOCHECK(m_vecNeoGrenadeThrowSrc), 0, SPROP_NOSCALE),
	SendPropVector(SENDINFO_NOCHECK(m_vecNeoGrenadeThrowVel), 0, SPROP_NOSCALE),
	SendPropTime(SENDINFO_NOCHECK(m_flNeoGrenadeThrowTime)),
#endif
END_NETWORK_TABLE()

#ifdef CLIENT_DLL
BEGIN_PREDICTION_DATA(CWeaponSmokeGrenade)
END_PREDICTION_DATA()
#endif

NEO_IMPLEMENT_ACTTABLE(CWeaponSmokeGrenade)

LINK_ENTITY_TO_CLASS(weapon_smokegrenade, CWeaponSmokeGrenade);

PRECACHE_WEAPON_REGISTER(weapon_smokegrenade);

#define RETHROW_DELAY 0.5

CWeaponSmokeGrenade::CWeaponSmokeGrenade()
{
	m_bRedraw = false;
	SetViewOffset(Vector(0, 0, 1.0));
}

void CWeaponSmokeGrenade::Precache(void)
{
	BaseClass::Precache();
}

bool CWeaponSmokeGrenade::Deploy(void)
{
	m_bRedraw = false;
	m_bDrawbackFinished = false;
	ResetThrowStrength();

	return BaseClass::Deploy();
}

// Output : Returns true on success, false on failure.
bool CWeaponSmokeGrenade::Holster(CBaseCombatWeapon* pSwitchingTo)
{
	m_bRedraw = false;
	m_bDrawbackFinished = false;
	m_AttackPaused = GRENADE_PAUSED_NO;
	ResetThrowStrength();

	return BaseClass::Holster(pSwitchingTo);
}

// Output : Returns true on success, false on failure.
bool CWeaponSmokeGrenade::Reload(void)
{
	if (!HasPrimaryAmmo())
	{
		return false;
	}

	if ((m_bRedraw) && (m_flNextPrimaryAttack <= gpGlobals->curtime) && (m_flNextSecondaryAttack <= gpGlobals->curtime))
	{
		//Redraw the weapon
		SendWeaponAnim(ACT_VM_DRAW);

		//Update our times
		m_flNextPrimaryAttack = m_flNextSecondaryAttack = m_flTimeWeaponIdle = gpGlobals->curtime + SequenceDuration();

		//Mark this as done
		m_bRedraw = false;
	}

	return true;
}

void CWeaponSmokeGrenade::PrimaryAttack(void)
{
	if (ShootingIsPrevented())
	{
		return;
	}

	if (m_bRedraw || !HasPrimaryAmmo())
	{
		return;
	}

	auto pPlayer = ToBasePlayer(GetOwner());
	if (!pPlayer)
	{
		return;
	}

	if (m_flNextPrimaryAttack > gpGlobals->curtime)
	{
		return;
	}

	// A wind-up in progress (primary or secondary) owns the attack buttons: don't
	// let LMB hijack an RMB cook, and don't re-cook while a button from the last
	// throw is still held down.
	if (m_AttackPaused == GRENADE_PAUSED_NO && !m_bAwaitAttackRelease)
	{
		// Note that this is a primary attack and prepare the grenade attack to pause.
		// Snaps the throw strength to the level implied by the held buttons
		// (LMB only: far; LMB+RMB held: medium).
		BeginThrowWindup(pPlayer);
		m_AttackPaused = GRENADE_PAUSED_PRIMARY;
		SendWeaponAnim(ACT_VM_PULLPIN);

		// Don't let weapon idle interfere in the middle of a throw!
		m_flTimeWeaponIdle = FLT_MAX;
		m_flNextPrimaryAttack = gpGlobals->curtime + SequenceDuration();
		m_bDrawbackFinished = false;
	}
}

void CWeaponSmokeGrenade::DecrementAmmo(CBaseCombatCharacter* pOwner)
{
	m_iPrimaryAmmoCount -= 1;
}

void CWeaponSmokeGrenade::ItemPostFrame(void)
{
	if (!HasPrimaryAmmo() && (GetIdealActivity() == ACT_VM_IDLE || GetIdealActivity() == ACT_VM_DRAW)) {
		// Finished Throwing Animation, switch to next weapon and destroy this one
#ifdef GAME_DLL
		CBasePlayer* pOwner = ToBasePlayer(GetOwner());
		if (pOwner)
		{ // NEO NOTE (Adam) we could call SwitchToNextBestWeapon both on client and server but that's causing some stutter when throwing the last smokegrenade. HL2MP weapons like slam handle this only server side
			pOwner->SwitchToNextBestWeapon(this);
			pOwner->Weapon_Drop(this, NULL, NULL);
		}
		UTIL_Remove(this);
#endif
		return;
	}

	auto pOwner = static_cast<CNEO_Player*>(GetOwner());

	if (pOwner)
	{
		// Ease the throw strength toward the level implied by the held attack
		// buttons (far/medium/near), and clear the post-throw wait once no attack
		// buttons are held anymore.
		UpdateThrowStrength(pOwner);

		// Secondary-button-only wind-up: a near-throw cook started with the
		// secondary attack button (right mouse / aim button / +attack2 key).
		// Skipped when LMB was pressed on the same frame, so a simultaneous press
		// goes through the primary attack path instead (both buttons held: medium
		// strength).
		if ((pOwner->m_afButtonPressed & NEO_THROWABLE_SECONDARY_BUTTONS) &&
			!(pOwner->m_afButtonPressed & IN_ATTACK) &&
			m_AttackPaused == GRENADE_PAUSED_NO &&
			!m_bAwaitAttackRelease &&
			!m_bRedraw &&
			HasPrimaryAmmo() &&
			!ShootingIsPrevented() &&
			gpGlobals->curtime >= m_flNextPrimaryAttack &&
			gpGlobals->curtime >= m_flNextSecondaryAttack)
		{
			BeginThrowWindup(pOwner);
			m_AttackPaused = GRENADE_PAUSED_SECONDARY;
			SendWeaponAnim(ACT_VM_PULLPIN);

			// Don't let weapon idle interfere in the middle of a throw!
			m_flTimeWeaponIdle = FLT_MAX;
			m_flNextPrimaryAttack = m_flNextSecondaryAttack = gpGlobals->curtime + SequenceDuration();
			m_bDrawbackFinished = false;
		}
	}

	if (!m_bDrawbackFinished)
	{
		if ((m_flNextPrimaryAttack <= gpGlobals->curtime) && (m_flNextSecondaryAttack <= gpGlobals->curtime))
		{
			m_bDrawbackFinished = true;
		}
	}

	if (m_bDrawbackFinished && pOwner)
	{
		// The throw only fires once all attack buttons are released, so a
		// staggered LMB/RMB release doesn't let go early.
		switch (m_AttackPaused)
		{
		case GRENADE_PAUSED_PRIMARY:
			if (!(pOwner->m_nButtons & (IN_ATTACK | NEO_THROWABLE_SECONDARY_BUTTONS)) && gpGlobals->curtime >= m_flNextPrimaryAttack)
			{
				ThrowGrenade(pOwner);

				SendWeaponAnim(ACT_VM_THROW);
				m_flNextPrimaryAttack = m_flNextSecondaryAttack = m_flTimeWeaponIdle = gpGlobals->curtime + SequenceDuration();
				m_bDrawbackFinished = false;
				m_AttackPaused = GRENADE_PAUSED_NO;
				m_bAwaitAttackRelease = true;
			}
			break;

		case GRENADE_PAUSED_SECONDARY:
			if (!(pOwner->m_nButtons & (IN_ATTACK | NEO_THROWABLE_SECONDARY_BUTTONS)) && gpGlobals->curtime >= m_flNextSecondaryAttack)
			{
				ThrowGrenade(pOwner);

				SendWeaponAnim(ACT_VM_THROW);
				m_flNextPrimaryAttack = m_flNextSecondaryAttack = m_flTimeWeaponIdle = gpGlobals->curtime + SequenceDuration();
				m_bDrawbackFinished = false;
				m_AttackPaused = GRENADE_PAUSED_NO;
				m_bAwaitAttackRelease = true;
			}
			break;

		default:
			if (m_bRedraw)
			{
				Reload();
			}
			break;
		}
	}

	BaseClass::ItemPostFrame();

#ifdef GAME_DLL
	// Debug overlay: predicted trajectory while the wind-up is active.
	// Self-gating (cheat-protected cvar / warmup) happens inside.
	if (pOwner && m_AttackPaused != GRENADE_PAUSED_NO)
	{
		DebugDrawThrowTrajectory(pOwner);
	}
#endif
}

extern ConVar sv_neo_grenade_fuse_timer;
extern ConVar sv_neo_grenade_debug;
void CWeaponSmokeGrenade::ThrowGrenade(CNEO_Player* pPlayer, bool isAlive, CBaseEntity *pAttacker)
{
	if (!sv_neo_infinite_smoke_grenades.GetBool())
	{
		Assert(HasPrimaryAmmo());
		DecrementAmmo(pPlayer);
	}

#ifndef CLIENT_DLL
	// Same launch math the trajectory debug overlay predicts with.
	Vector vecSrc, vecThrow;
	CalcGrenadeThrowLaunch(pPlayer, vecSrc, vecThrow);

	// Replicate the launch for the client-side follow-cam preview.
	m_vecNeoGrenadeThrowSrc = vecSrc;
	m_vecNeoGrenadeThrowVel = vecThrow;
	m_flNeoGrenadeThrowTime = gpGlobals->curtime;

	// Debug: the exact launch values the real grenade spawns with - compare
	// against the client's [FollowCam] activate line (the replicated values).
	if (sv_neo_grenade_debug.GetBool())
	{
		const Vector& vecPlayerVel = pPlayer->GetAbsVelocity();
		ConMsg("[NadeThrow] smoke: now=%.2f src=(%.1f %.1f %.1f) vel=(%.1f %.1f %.1f) scale=%.2f playerVel=(%.1f %.1f %.1f) tick=%.4f frame=%.4f\n",
			gpGlobals->curtime,
			vecSrc.x, vecSrc.y, vecSrc.z,
			vecThrow.x, vecThrow.y, vecThrow.z,
			GetThrowSpeedScale(),
			vecPlayerVel.x, vecPlayerVel.y, vecPlayerVel.z,
			gpGlobals->interval_per_tick, gpGlobals->frametime);

		// Run the same simulation the client's follow-cam uses, against the
		// server's world: its [TrajSim-S] hit lines vs. the client's
		// [TrajSim-C] lines vs. the real grenade's [NadePhys] bounce lines
		// pinpoint where the three disagree.
		NeoGrenadeTrajectoryPath debugPath;
		SimulateNeoGrenadeTrajectory(false, vecSrc, vecThrow, debugPath, true);
		const int nDebugPoints = debugPath.m_vecPoints.Count();
		ConMsg("[NadeThrow] smoke sim: dur=%.2f end=(%.1f %.1f %.1f)\n",
			debugPath.m_flDuration,
			nDebugPoints > 0 ? debugPath.m_vecPoints[nDebugPoints - 1].x : 0.0f,
			nDebugPoints > 0 ? debugPath.m_vecPoints[nDebugPoints - 1].y : 0.0f,
			nDebugPoints > 0 ? debugPath.m_vecPoints[nDebugPoints - 1].z : 0.0f);
	}

	CBaseGrenadeProjectile* pGrenade = NEOSmokegrenade_Create(vecSrc, vec3_angle, vecThrow, AngularImpulse(600, random->RandomInt(-1200, 1200), 0), ((!(pPlayer->IsAlive()) || !isAlive) && pAttacker) ? pAttacker : pPlayer);

	if (pGrenade)
	{
		pGrenade->SetDamage(0);
		pGrenade->SetDamageRadius(0);
		pGrenade->SetDetonateTimerLength(sv_neo_grenade_fuse_timer.GetFloat());
	}
#endif

	// player "shoot" animation
	pPlayer->DoAnimationEvent(PLAYERANIMEVENT_ATTACK_PRIMARY);

	m_bRedraw = true;
}

bool CWeaponSmokeGrenade::CanDrop()
{
	auto owner = GetOwner(); 
	return owner && !owner->IsAlive();
}

void CWeaponSmokeGrenade::Drop(const Vector& vecVelocity)
{
	BaseClass::Drop(vecVelocity);
}

bool CWeaponSmokeGrenade::CanBePickedUpByClass(int classId)
{
	return classId != NEO_CLASS_JUGGERNAUT;
}

#ifndef CLIENT_DLL
void CWeaponSmokeGrenade::Operator_HandleAnimEvent(animevent_t* pEvent, CBaseCombatCharacter* pOperator)
{
	auto pOwner = static_cast<CNEO_Player*>(GetOwner());
	Assert(pOwner);

	bool fThrewGrenade = false;

	switch (pEvent->event)
	{
	case EVENT_WEAPON_SEQUENCE_FINISHED:
		m_bDrawbackFinished = true;
		break;

	case EVENT_WEAPON_THROW:
		ThrowGrenade(pOwner);
		DecrementAmmo(pOwner);
		fThrewGrenade = true;
		break;

	default:
		BaseClass::Operator_HandleAnimEvent(pEvent, pOperator);
		break;
	}

	if (fThrewGrenade)
	{
		m_flNextPrimaryAttack = gpGlobals->curtime + RETHROW_DELAY;
		m_flNextSecondaryAttack = gpGlobals->curtime + RETHROW_DELAY;
	}
}
#endif

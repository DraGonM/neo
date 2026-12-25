#include "cbase.h"

#include "neo_hud_grenade_preview.h"

#include "iclientmode.h"
#include "iviewrender.h"
#include "ivrenderview.h"
#include "movevars_shared.h"
#include "view.h"
#include "view_shared.h"

#include <vgui/ISurface.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using vgui::surface;

namespace
{
	// Liang-Barsky clip: draws a 2D segment only where it is inside the given
	// rect, clipped to its edges. Used by the follow PiP's curve overlay,
	// whose projected path points can fall outside the subrect.
	void DrawLineClippedToRect(float x0, float y0, float x1, float y1,
		int rx, int ry, int rw, int rh)
	{
		const float dx = x1 - x0;
		const float dy = y1 - y0;
		const float p[4] = { -dx, dx, -dy, dy };
		const float q[4] = {
			x0 - static_cast<float>(rx),
			static_cast<float>(rx + rw) - x0,
			y0 - static_cast<float>(ry),
			static_cast<float>(ry + rh) - y0
		};

		float t0 = 0.0f;
		float t1 = 1.0f;
		for (int i = 0; i < 4; ++i)
		{
			if (p[i] == 0.0f)
			{
				if (q[i] < 0.0f)
				{
					return; // Parallel to this edge and outside of it.
				}
			}
			else
			{
				const float t = q[i] / p[i];
				if (p[i] < 0.0f)
				{
					if (t > t1)
					{
						return;
					}
					if (t > t0)
					{
						t0 = t;
					}
				}
				else
				{
					if (t < t0)
					{
						return;
					}
					if (t < t1)
					{
						t1 = t;
					}
				}
			}
		}

		if (t0 > t1)
		{
			return;
		}

		surface()->DrawLine(
			static_cast<int>(x0 + t0 * dx), static_cast<int>(y0 + t0 * dy),
			static_cast<int>(x0 + t1 * dx), static_cast<int>(y0 + t1 * dy));
	}
} // namespace

DECLARE_NAMED_HUDELEMENT(CNEOHud_GrenadePreview, NGrenadePreview);

NEO_HUD_ELEMENT_DECLARE_FREQ_CVAR(GrenadePreview, 0.0)

extern ConVar cl_neo_grenade_preview;
extern ConVar cl_neo_grenade_preview_follow_distance;
extern ConVar cl_neo_grenade_preview_follow_angle;
extern ConVar sv_neo_grenade_gravity;
extern ConVar sv_neo_grenade_cor;
extern ConVar sv_neo_grenade_fuse_timer;

ConVar cl_neo_grenade_preview_follow_delay("cl_neo_grenade_preview_follow_delay", "0.25", FCVAR_ARCHIVE,
	"Seconds the follow-cam preview holds on the grenade's final position before closing.", true, 0.0, true, 2.0);

ConVar cl_neo_grenade_preview_follow_debug("cl_neo_grenade_preview_follow_debug", "0", FCVAR_ARCHIVE,
	"Log the follow-cam camera position vs. the predicted flight curve to the console while the post-release follow view runs, throttled to roughly 20 lines per second plus activate/close lines.");

CNEOHud_GrenadePreview::CNEOHud_GrenadePreview(const char* pElementName, vgui::Panel* parent)
	: CHudElement(pElementName)
	, Panel(parent, pElementName)
{
	SetAutoDelete(true);
	m_iHideHudElementNumber = NEO_HUD_ELEMENT_GRENADE_PREVIEW;

	if (parent)
	{
		SetParent(parent);
	}
	else
	{
		SetParent(g_pClientMode->GetViewport());
	}

	// Full-screen bounds; the element only draws into the preview rect with
	// surface calls.
	int resX, resY;
	surface()->GetScreenSize(resX, resY);
	SetBounds(0, 0, resX, resY);
}

void CNEOHud_GrenadePreview::Paint()
{
	PaintNeoElement();
	BaseClass::Paint();
}

void CNEOHud_GrenadePreview::UpdateStateForNeoHudElementDraw()
{
	const float curtime = gpGlobals->curtime;

	CNEOBaseProjectile* pWeapon = nullptr;
	C_BasePlayer* pLocalPlayer = C_BasePlayer::GetLocalPlayer();
	if (pLocalPlayer && pLocalPlayer->IsAlive())
	{
		pWeapon = dynamic_cast<CNEOBaseProjectile*>(pLocalPlayer->GetActiveWeapon());
	}

	const bool bPreviewEnabled = cl_neo_grenade_preview.GetBool();

	// --- Follow-cam: the local player just released a grenade --------------
	if (pWeapon && bPreviewEnabled && pWeapon->GetNeoGrenadeThrowTime() > m_flFollowThrowTime)
	{
		// Only start the follow view when the trajectory highlight was active
		// for the wind-up: the server refreshes the preview expire while it
		// predicts, so an expire still at/after the throw time means the gate
		// was open. The handled throw time is only consumed inside the gate,
		// so a throw made while the gate is closed can't corrupt the timing
		// of an already-running follow view.
		if (pWeapon->GetNeoGrenadePreviewExpire() >= pWeapon->GetNeoGrenadeThrowTime())
		{
			m_flFollowThrowTime = pWeapon->GetNeoGrenadeThrowTime();

			m_bFollowExplosive = pWeapon->IsExplosive();

			SimulateNeoGrenadeTrajectory(m_bFollowExplosive, pWeapon->GetNeoGrenadeThrowSrc(),
				pWeapon->GetNeoGrenadeThrowVel(), m_FollowPath,
				cl_neo_grenade_preview_follow_debug.GetBool());

			// Freeze the follow camera's yaw once at release: the launch
			// direction's yaw, or the player's aim yaw for a near-vertical
			// launch, which has no meaningful horizontal direction. Pitch is
			// level. These angles are held for the whole follow - the camera
			// never turns, not even through bounces; only its position trails
			// the grenade along the flight curve.
			const Vector& vecVel = pWeapon->GetNeoGrenadeThrowVel();
			const Vector vecVelHorizontal(vecVel.x, vecVel.y, 0.0f);
			const CViewSetup* pViewSetupAtThrow = view->GetViewSetup();
			QAngle vecVelAngles;
			VectorAngles(vecVel, vecVelAngles);
			m_flFollowYaw = vecVelAngles.y;
			if (vecVelHorizontal.LengthSqr() < 1.0f && pViewSetupAtThrow)
			{
				m_flFollowYaw = pViewSetupAtThrow->angles.y;
			}

			m_flFollowStartExpire = pWeapon->GetNeoGrenadePreviewExpire();

			// The grenade reaches its final position (server-time domain) at
			// throw + simulated duration; the view holds on it afterwards for
			// the configured delay.
			m_flFollowCloseTime = m_flFollowThrowTime + m_FollowPath.m_flDuration +
				cl_neo_grenade_preview_follow_delay.GetFloat();

			m_bFollowActive = true;

			// Debug: dump everything the follow view runs on, then start the
			// throttled per-sample logging immediately.
			if (cl_neo_grenade_preview_follow_debug.GetBool())
			{
				m_flFollowNextLogTime = curtime;
				m_nFollowLogSamples = 0;

				const Vector& vecSrcDbg = pWeapon->GetNeoGrenadeThrowSrc();
				const Vector& vecVelDbg = pWeapon->GetNeoGrenadeThrowVel();
				ConMsg("[FollowCam] activate: src=(%.1f %.1f %.1f) vel=(%.1f %.1f %.1f) yaw=%.1f explosive=%d pts=%d dur=%.2f dist=%.1f angle=%.1f grav=%.2f cor=%.2f fuse=%.2f\n",
					vecSrcDbg.x, vecSrcDbg.y, vecSrcDbg.z,
					vecVelDbg.x, vecVelDbg.y, vecVelDbg.z,
					m_flFollowYaw, m_bFollowExplosive ? 1 : 0,
					m_FollowPath.m_vecPoints.Count(), m_FollowPath.m_flDuration,
					cl_neo_grenade_preview_follow_distance.GetFloat(),
					cl_neo_grenade_preview_follow_angle.GetFloat(),
					GetCurrentGravity() * sv_neo_grenade_gravity.GetFloat(),
					sv_neo_grenade_cor.GetFloat(),
					sv_neo_grenade_fuse_timer.GetFloat());
			}
		}
	}

	// --- Follow-cam: close early when the player starts cooking another
	// grenade. A fresh wind-up refreshes the replicated expire, while it
	// stays frozen during the follow, so only a strict increase means a new
	// wind-up began.
	if (m_bFollowActive && pWeapon && pWeapon->GetNeoGrenadePreviewExpire() > m_flFollowStartExpire)
	{
		if (cl_neo_grenade_preview_follow_debug.GetBool())
		{
			ConMsg("[FollowCam] close: reason=new-windup t=+%.2f samples=%d\n",
				curtime - m_flFollowThrowTime, m_nFollowLogSamples);
		}
		m_bFollowActive = false;
	}

	// --- Follow-cam: close timer (final position + hold delay) -------------
	if (m_bFollowActive && curtime > m_flFollowCloseTime)
	{
		if (cl_neo_grenade_preview_follow_debug.GetBool())
		{
			ConMsg("[FollowCam] close: reason=timer t=+%.2f samples=%d\n",
				curtime - m_flFollowThrowTime, m_nFollowLogSamples);
		}
		m_bFollowActive = false;
	}

	// --- Follow-cam debug: throttled sample of where the camera is vs. where
	// the predicted curve says the grenade is right now. ----------------------
	if (m_bFollowActive && cl_neo_grenade_preview_follow_debug.GetBool() &&
		curtime >= m_flFollowNextLogTime)
	{
		m_flFollowNextLogTime = curtime + 0.05f;
		++m_nFollowLogSamples;

		const float flSinceThrow = curtime - m_flFollowThrowTime;
		const Vector vecNadeOnCurve = FollowPathPositionAt(curtime);
		const Vector vecCamPos = FollowCamPosAt(vecNadeOnCurve);

		ConMsg("[FollowCam] t=+%.2f idx=%.1f nade=(%.1f %.1f %.1f) cam=(%.1f %.1f %.1f) camToNade=%.1f yaw=%.1f samples=%d\n",
			flSinceThrow, flSinceThrow / TICK_INTERVAL,
			vecNadeOnCurve.x, vecNadeOnCurve.y, vecNadeOnCurve.z,
			vecCamPos.x, vecCamPos.y, vecCamPos.z,
			(vecCamPos - vecNadeOnCurve).Length(), m_flFollowYaw, m_nFollowLogSamples);
	}

	// --- Landing preview (wind-up) -----------------------------------------
	m_bLandingPreviewPrevActive = m_bLandingPreviewActive;
	m_bLandingPreviewActive = bPreviewEnabled && pWeapon && curtime < pWeapon->GetNeoGrenadePreviewExpire();

	if (m_bLandingPreviewActive)
	{
		// Ease the camera target toward the latest replicated landing point so
		// the view glides as the aim (and thus the prediction) moves; snap on
		// a fresh activation so it doesn't glide in from wherever the camera
		// was before (e.g. the previous throw's follow-cam).
		if (!m_bLandingPreviewPrevActive)
		{
			m_vecLandingCamTarget = pWeapon->GetNeoGrenadePreviewEnd();
		}
		else
		{
			const float flLerp = clamp(gpGlobals->frametime / 0.1f, 0.0f, 1.0f);
			m_vecLandingCamTarget += (pWeapon->GetNeoGrenadePreviewEnd() - m_vecLandingCamTarget) * flLerp;
		}
	}
}

Vector CNEOHud_GrenadePreview::FollowPathPositionAt(float flTime) const
{
	const int nPoints = m_FollowPath.m_vecPoints.Count();
	if (nPoints == 0)
	{
		return vec3_origin;
	}

	// points[i] is the grenade's position at throw time + i * TICK_INTERVAL.
	const float flIndex = clamp((flTime - m_flFollowThrowTime) / TICK_INTERVAL,
		0.0f, static_cast<float>(nPoints - 1));
	const int iFloor = static_cast<int>(flIndex);
	if (iFloor >= nPoints - 1)
	{
		return m_FollowPath.m_vecPoints[nPoints - 1];
	}

	const float flFrac = flIndex - iFloor;
	return m_FollowPath.m_vecPoints[iFloor] +
		(m_FollowPath.m_vecPoints[iFloor + 1] - m_FollowPath.m_vecPoints[iFloor]) * flFrac;
}

Vector CNEOHud_GrenadePreview::FollowCamPosAt(const Vector& vecNadePos) const
{
	// The camera sits the configured distance from the grenade along the
	// inverse of the frozen view axis: the grenade ends up exactly on the
	// view axis (centred), above-and-behind by the pitch/yaw combination.
	Vector vecFwd;
	AngleVectors(QAngle(cl_neo_grenade_preview_follow_angle.GetFloat(), m_flFollowYaw, 0.0f),
		&vecFwd, nullptr, nullptr);
	return vecNadePos - vecFwd * cl_neo_grenade_preview_follow_distance.GetFloat();
}

void CNEOHud_GrenadePreview::DrawFollowPathOverlay(const CViewSetup& savedView)
{
	const int nPoints = m_FollowPath.m_vecPoints.Count();
	if (nPoints < 2)
	{
		return;
	}

	const int rx = savedView.x;
	const int ry = savedView.y;
	const int rw = savedView.width;
	const int rh = savedView.height;

	// Projection, mirroring the engine's overlay render (CViewRender::
	// RenderView): the CViewSetup fov is the horizontal FOV at a 4:3 baseline;
	// the overlay rescales it by the view aspect (ScaleFOVByWidthRatio) and
	// the vertical FOV stays at the 4:3 value, i.e. tan(v/2) = tan(h/2) * h/w.
	// NDC [-1,1] maps onto the subrect, screen y growing downwards.
	Vector vecFwd, vecRight, vecUp;
	AngleVectors(savedView.angles, &vecFwd, &vecRight, &vecUp);

	const float flAspect = static_cast<float>(rw) / static_cast<float>(rh);
	const float flFov = ScaleFOVByWidthRatio(savedView.fov, flAspect / (4.0f / 3.0f));
	const float flTanHalfH = tan(flFov * 0.5f * (static_cast<float>(M_PI) / 180.0f));
	const float flTanHalfV = flTanHalfH * static_cast<float>(rh) / static_cast<float>(rw);

	auto ToPixel = [&](float cx, float cy, float cz, int& px, int& py)
	{
		const float flNdcX = (cx / cz) / flTanHalfH;
		const float flNdcY = (cy / cz) / flTanHalfV;
		px = rx + static_cast<int>((1.0f + flNdcX) * 0.5f * rw);
		py = ry + static_cast<int>((1.0f - flNdcY) * 0.5f * rh);
	};

	// Debug: project the grenade's current curve position so the console can
	// verify the 2D curve lines up with the 3D PiP render (it should sit
	// inside the rect, on top of the grenade).
	if (cl_neo_grenade_preview_follow_debug.GetBool() &&
		gpGlobals->curtime >= m_flNextCurveAlignLogTime)
	{
		m_flNextCurveAlignLogTime = gpGlobals->curtime + 0.5f;

		const Vector vecD = FollowPathPositionAt(gpGlobals->curtime) - savedView.origin;
		int px = 0, py = 0;
		ToPixel(vecD.Dot(vecRight), vecD.Dot(vecUp), vecD.Dot(vecFwd), px, py);
		ConMsg("[FollowCam] curve align: nadeScreen=(%d %d) rect=(%d %d %d %d)\n",
			px, py, rx, ry, rw, rh);
	}

	surface()->DrawSetColor(Color(255, 255, 255, 170));

	// Near-plane distance for the camera-space clip below.
	constexpr float kNearZ = 0.5f;

	for (int i = 1; i < nPoints; ++i)
	{
		const Vector vecDPrev = m_FollowPath.m_vecPoints[i - 1] - savedView.origin;
		const Vector vecDCurr = m_FollowPath.m_vecPoints[i] - savedView.origin;

		const float cx0 = vecDPrev.Dot(vecRight);
		const float cy0 = vecDPrev.Dot(vecUp);
		const float cz0 = vecDPrev.Dot(vecFwd);
		const float cx1 = vecDCurr.Dot(vecRight);
		const float cy1 = vecDCurr.Dot(vecUp);
		const float cz1 = vecDCurr.Dot(vecFwd);

		// Clip the segment against the near plane in camera space (camera
		// coordinates are linear along it), so the curve ends cleanly at the
		// frustum instead of dropping segments that cross behind the camera.
		const float dz = cz1 - cz0;
		float t0 = 0.0f;
		float t1 = 1.0f;
		if (dz > -0.000001f && dz < 0.000001f)
		{
			if (cz0 < kNearZ)
			{
				continue; // Parallel to the near plane and behind it.
			}
		}
		else if (dz > 0.0f)
		{
			t0 = max(t0, (kNearZ - cz0) / dz);
		}
		else
		{
			t1 = min(t1, (kNearZ - cz0) / dz);
		}
		if (t0 > t1)
		{
			continue;
		}

		int pax = 0, pay = 0, pbx = 0, pby = 0;
		ToPixel(cx0 + (cx1 - cx0) * t0, cy0 + (cy1 - cy0) * t0, cz0 + dz * t0, pax, pay);
		ToPixel(cx0 + (cx1 - cx0) * t1, cy0 + (cy1 - cy0) * t1, cz0 + dz * t1, pbx, pby);
		DrawLineClippedToRect(static_cast<float>(pax), static_cast<float>(pay),
			static_cast<float>(pbx), static_cast<float>(pby), rx, ry, rw, rh);
	}
}

void CNEOHud_GrenadePreview::DrawNeoHudElement()
{
	if (!cl_neo_grenade_preview.GetBool())
	{
		return;
	}

	// One overlay view per scene: the follow-cam takes priority while it
	// runs, the wind-up landing preview otherwise. Queued from the HUD pass
	// (consumed by the next frame's 3D stage) so the state machine above stays
	// the single authority.
	if (m_bFollowActive)
	{
		// 2D curve overlay: the subrect currently holds the render of the view
		// queued during the *previous* paint, so project the simulated path
		// through that saved view and draw it over the rect. The first follow
		// frame has no saved follow view yet (the subrect still shows whatever
		// was queued before), so the curve appears from the second frame on.
		if (m_bSavedFollowPipViewValid)
		{
			DrawFollowPathOverlay(m_SavedFollowPipView);
		}

		// Frozen-axis follow camera: the angles are frozen at release (launch
		// yaw, downward pitch from cl_neo_grenade_preview_follow_angle) and
		// never rotate - not even through bounces. The position is a fixed
		// offset from the grenade's current point on the flight curve, along
		// the inverse of that axis: the camera translates 1:1 with the
		// grenade (same speed, same curve shape) and keeps it centred.
		const Vector vecNade = FollowPathPositionAt(gpGlobals->curtime);
		const Vector vecCamPos = FollowCamPosAt(vecNade);
		const QAngle vecOrient(cl_neo_grenade_preview_follow_angle.GetFloat(), m_flFollowYaw, 0.0f);
		CViewSetup pipView;
		if (CNEOBaseProjectile::CalcGrenadeFollowView(vecCamPos, vecOrient, pipView))
		{
			view->QueueOverlayRenderView(pipView, VIEW_CLEAR_COLOR | VIEW_CLEAR_DEPTH, RENDERVIEW_UNSPECIFIED);

			// Save the queued view: next frame's subrect shows its render, and
			// the curve overlay must project through exactly this camera.
			m_SavedFollowPipView = pipView;
			m_bSavedFollowPipViewValid = true;
		}
		else
		{
			m_bSavedFollowPipViewValid = false;
		}
	}
	else if (m_bLandingPreviewActive)
	{
		// The subrect will show the landing view next frame - no follow curve.
		m_bSavedFollowPipViewValid = false;

		// The landing preview trails the player's live view yaw, matching the
		// aim the wind-up is tracking.
		const CViewSetup* pMainView = view->GetViewSetup();
		CNEOBaseProjectile::QueueGrenadePreviewView(m_vecLandingCamTarget,
			pMainView ? pMainView->angles.y : 0.0f);
	}
	else
	{
		m_bSavedFollowPipViewValid = false;
		return;
	}

	DrawPreviewFrame();
}

void CNEOHud_GrenadePreview::DrawPreviewFrame()
{
	int x, y, w, h;
	CNEOBaseProjectile::CalcGrenadePreviewRect(x, y, w, h);

	// Border around the picture-in-picture view.
	constexpr int kBorderThickness = 3;
	surface()->DrawSetColor(Color(255, 255, 255, 140));
	surface()->DrawFilledRect(x - kBorderThickness, y - kBorderThickness,
		x + w + kBorderThickness, y);
	surface()->DrawFilledRect(x - kBorderThickness, y + h,
		x + w + kBorderThickness, y + h + kBorderThickness);
	surface()->DrawFilledRect(x - kBorderThickness, y, x, y + h);
	surface()->DrawFilledRect(x + w, y, x + w + kBorderThickness, y + h);

	// Centre marker: only for the wind-up landing preview, where the camera
	// aims straight at the landing point so it sits at the centre. In the
	// follow-cam the camera already aims straight at the grenade from its
	// fixed offset, so a marker there would just sit on top of the grenade -
	// border only.
	if (!m_bFollowActive)
	{
		const int cx = x + w / 2;
		const int cy = y + h / 2;
		constexpr int kMarkerArm = 10;
		constexpr int kMarkerThickness = 1;
		surface()->DrawSetColor(Color(255, 255, 255, 200));
		surface()->DrawFilledRect(cx - kMarkerArm, cy - kMarkerThickness,
			cx + kMarkerArm, cy + kMarkerThickness);
		surface()->DrawFilledRect(cx - kMarkerThickness, cy - kMarkerArm,
			cx + kMarkerThickness, cy + kMarkerArm);
	}
}

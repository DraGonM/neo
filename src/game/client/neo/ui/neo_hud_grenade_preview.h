#ifndef NEO_HUD_GRENADE_PREVIEW_H
#define NEO_HUD_GRENADE_PREVIEW_H
#ifdef _WIN32
#pragma once
#endif

#include "neo_hud_childelement.h"
#include "hudelement.h"
#include "weapon_neobaseprojectile.h"
#include "view_shared.h"

#include <vgui_controls/Panel.h>

// Frames and drives the grenade picture-in-picture views: the wind-up landing
// preview (camera above the predicted landing point) and the post-release
// follow-cam (a frozen-angle camera - launch yaw, downward pitch, frozen at
// release, never rotating even through bounces - that holds a fixed distance
// above-and-behind the grenade along the inverse of its frozen view axis, so
// it translates 1:1 with the grenade and keeps it centred, until the grenade
// ends, then holding for cl_neo_grenade_preview_follow_delay before closing,
// or closing early when the player starts cooking another grenade). This
// element is the single authority queueing the overlay view, since only one
// view can be queued per scene.
class CNEOHud_GrenadePreview : public CNEOHud_ChildElement, public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE(CNEOHud_GrenadePreview, Panel);

public:
	CNEOHud_GrenadePreview(const char* pElementName, vgui::Panel* parent = nullptr);

	virtual void Paint();

protected:
	virtual void UpdateStateForNeoHudElementDraw();
	virtual void DrawNeoHudElement();
	virtual ConVar* GetUpdateFrequencyConVar() const;

private:
	// Point on the followed flight path at flTime (interpolated between the
	// two nearest simulated ticks, clamped to the path).
	Vector FollowPathPositionAt(float flTime) const;

	// Frozen-axis follow-camera placement: the camera sits
	// cl_neo_grenade_preview_follow_distance units from the grenade along the
	// inverse of the frozen view axis (downward pitch
	// cl_neo_grenade_preview_follow_angle, yaw frozen at release), so the
	// grenade stays centred while the camera only translates with it.
	Vector FollowCamPosAt(const Vector& vecNadePos) const;

	// 2D curve overlay for the follow PiP: the engine renders the overlay
	// view queued during the *previous* paint into the subrect this frame, so
	// the simulated path is projected through that saved view setup (exact
	// engine convention: fov rescale + subrect aspect) and drawn over the
	// rect with vgui surface calls.
	void DrawFollowPathOverlay(const CViewSetup& savedView);

	// Border + centre marker around the preview rect.
	void DrawPreviewFrame();

	// Follow-cam state: the simulated flight path of the last local release
	// and the view's lifecycle times (server-time domain).
	bool m_bFollowActive = false;
	NeoGrenadeTrajectoryPath m_FollowPath;
	float m_flFollowThrowTime = 0.0f;
	float m_flFollowCloseTime = 0.0f;
	float m_flFollowStartExpire = 0.0f;

	// Follow-cam debug log (cl_neo_grenade_preview_follow_debug): time of the
	// next throttled sample and how many samples the running follow logged.
	float m_flFollowNextLogTime = 0.0f;
	int m_nFollowLogSamples = 0;

	// The overlay view queued during the previous paint - the one whose render
	// currently fills the subrect - saved so the 2D curve overlay can be
	// projected through exactly the camera that produced it.
	CViewSetup m_SavedFollowPipView;
	bool m_bSavedFollowPipViewValid = false;
	float m_flNextCurveAlignLogTime = 0.0f;

	// Follow-camera orientation, frozen once at release: the launch yaw (the
	// player's aim yaw for a near-vertical launch, which has no meaningful
	// horizontal direction). Pitch comes from
	// cl_neo_grenade_preview_follow_angle (45 degrees down by default). The
	// camera never rotates - not even through bounces - only its position
	// follows the grenade at a fixed offset along the inverse of this axis
	// (see FollowCamPosAt).
	float m_flFollowYaw = 0.0f;

	// Whether the followed grenade is explosive; selects the trajectory
	// simulation's end condition (fuse detonation vs. coming to rest).
	bool m_bFollowExplosive = false;

	// Landing preview (wind-up) state: smoothed camera target.
	bool m_bLandingPreviewActive = false;
	bool m_bLandingPreviewPrevActive = false;
	Vector m_vecLandingCamTarget = Vector(0.0f, 0.0f, 0.0f);

	CNEOHud_GrenadePreview(const CNEOHud_GrenadePreview& other);
};

#endif // NEO_HUD_GRENADE_PREVIEW_H

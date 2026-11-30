#ifndef NEO_SMOKE_VISUAL_STATE_H
#define NEO_SMOKE_VISUAL_STATE_H
#ifdef _WIN32
#pragma once
#endif

#include "mathlib/vector.h"

class C_BaseEntity;

// Snapshot of how big a smoke grenade's cloud currently looks, so other code
// (e.g. the cap zone ring's depth proxies) can follow it as it expands and
// dissipates. C_ParticleSmokeGrenade has no header of its own.
struct NeoSmokeGrenadeVisualState_t
{
	Vector center;
	// Radius of the expanding smoke sphere right now (0 -> ~330 over the first
	// SMOKESPHERE_EXPAND_TIME seconds, then constant).
	float expandRadius;
	// Pure time fade: 1 until the fade window starts, 0 once it has ended.
	float fade;
	// True if this smoke has already been drawn in the current translucent
	// pass, i.e. depth written now can't depth-reject any of its particles.
	bool drawnThisPass;
};

// Returns false if pEnt isn't a smoke grenade or its volume isn't formed yet.
bool NeoGetSmokeGrenadeVisualState(C_BaseEntity *pEnt, NeoSmokeGrenadeVisualState_t &outState);

// Call once at the start of every translucent pass (CRendering3dView::
// DrawTranslucentRenderables / DrawTranslucentRenderablesNoWorld). Smoke draws
// are stamped with the current pass, so NeoSmokeGrenadeVisualState_t::
// drawnThisPass is only true for smokes drawn after this call.
void NeoSmokeBeginTranslucentPass();

#endif // NEO_SMOKE_VISUAL_STATE_H

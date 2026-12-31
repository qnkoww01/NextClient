#pragma once

#include <goldsrc/entity.h>

#include "hud/PostFx.h"

// The players of this frame as shadow casters, nearest first; returns how many.
// local_origin, yaw and ducking describe the viewer, who is not drawn in first person.
int CollectShadowBodies(hud::ShadowBody* out, const float* local_origin, float yaw, bool ducking, bool local_alive);

int StudioDrawModel(int flags);
int StudioDrawPlayer(int flags, goldsrc::entity_state_t* pplayer);

#pragma once

#include <vector>

namespace hud
{
    // Grades the finished 3D frame. Call before anything of the HUD is drawn.
    // floor_gloss scales the reflections on the floor, 0 turns them off.
    // shadows draws the sun shadows of the collected casters around origin.
    // sky adds the atmosphere: sun, clouds and haze.
    // sun is the direction the light travels.
    void DrawPostFx(float floor_gloss, bool shadows, bool sky, const float* origin, const float* sun);

    // World space triangles (9 floats each) that cast a shadow this frame
    std::vector<float>& ShadowCasters();

    // Remembers the camera matrices. Call while the 3D world is being drawn.
    void CaptureView();
}

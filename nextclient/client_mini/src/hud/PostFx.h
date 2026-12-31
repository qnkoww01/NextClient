#pragma once

namespace hud
{
    constexpr int kShadowParts = 10;
    constexpr int kShadowBodies = 8;

    // One player as rounded sticks, in world space: what the sun cannot see through
    struct ShadowBody
    {
        float a[kShadowParts][4]; // xyz one end, w radius
        float b[kShadowParts][4]; // xyz other end
        float center[4];          // w radius around the whole body
    };

    // Grades the finished 3D frame. Call before anything of the HUD is drawn.
    // floor_gloss scales the reflections on the floor, 0 turns them off.
    // sun is the direction the light travels.
    void DrawPostFx(float floor_gloss, const ShadowBody* bodies, int body_count, const float* sun);

    // Remembers the camera matrices. Call while the 3D world is being drawn.
    void CaptureView();
}

#pragma once

namespace hud
{
    // Grades the finished 3D frame. Call before anything of the HUD is drawn.
    // floor_gloss scales the reflections on the floor, 0 turns them off.
    void DrawPostFx(float floor_gloss);

    // Remembers the camera matrices. Call while the 3D world is being drawn.
    void CaptureView();
}

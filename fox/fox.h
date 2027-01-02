#pragma once
#include <string>
namespace fox {
// Whether the app was started with the native renderer (FOX_RENDERER=1).
bool Requested();
// Tells the SDK to leave the drawing to us. Before the graphics system starts. `data` is the app's
// folder: logs, settings (fox.ini) and the shaders (native/spirv) are in it.
void Prepare(const std::string& data);
// Frames a second at most, 0 for no limit.
void SetFrameLimit(int frames);
// 0: every pixel of the 3D passes is shaded, 1: pairs of them, 2: blocks of four.
void SetCoarseShading(int level);
// Draws the next 6 x 90 frames in ways that show what the GPU's time goes to; the results go to the log.
void StartGpuTest();
}

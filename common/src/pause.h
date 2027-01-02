// Holds the game between two frames, for the pause menu and while the app is in the background.
#pragma once

namespace game_pause {

/** Asks for a pause or ends it. From any thread. */
void Set(bool paused);

/** Called for every frame and every block of sound. Returns when the game may go on. */
void Wait();

/** The frame rate that the player's choice limits the game to, 0 for none. */
int FrameLimit();

/** The player's choice of how far away the game draws things: 0 as the original, up to 3. */
int DrawDistance();

/** The player's choice of shading: 0 for each pixel, 1 for pairs, 2 for blocks of four. */
int Shading();

/** True once after the player asked for the GPU test. */
bool TakeGpuTest();

}  // namespace game_pause

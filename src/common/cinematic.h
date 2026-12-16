#pragma once
#include "core/input.h"

// CINEMATIC MODE, a photo mode entered from the pause menu (src/game/cinematic.cpp): a free camera about the car
namespace game {

void CinematicRequest(bool from_pause_menu);  // game thread: the pause menu's icon picked; taken by the next frame
bool CinematicActive();                       // any thread
bool CinematicClean();                        // any thread: the picture is the game's alone (menu hidden)
// the pad filter (GameInfo::pad), port 0 first: true while the pad is the camera's, or still held after leaving
bool CinematicPad(int port, const input::Pad& pad);
void DrawCinematicHud();                      // UI thread, in the ImGui frame
bool CinematicMenuHit(float x, float y);      // UI thread: a point (screen pixels) on the menu, for the touch controls

}  // namespace game

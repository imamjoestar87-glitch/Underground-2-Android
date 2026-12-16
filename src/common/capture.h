#pragma once
#include <cstdint>
#include <string>
#include <vector>

// CINEMATIC MODE's photo (native/capture.cpp): the game's own picture, before the menu and the touch controls are
// drawn over it, saved as a PNG
namespace capture {

void RequestPhoto();      // any thread: the next frame is saved
bool TakePhotoRequest();  // render thread: a photo was asked for (taken, so false again)
// render thread: the frame as BGRA, w x h, saved as out_w x out_h (the picture as the screen shows it, the game's
// frame is 4:3 and stretched to the screen); the PNG is written on a thread of its own
void SavePhoto(std::vector<uint8_t>&& bgra, uint32_t w, uint32_t h, uint32_t out_w, uint32_t out_h);
void Failed(const char* why);
// any thread: what to tell the player (a photo saved or not) for a few seconds, "" after
std::string Toast();

}  // namespace capture

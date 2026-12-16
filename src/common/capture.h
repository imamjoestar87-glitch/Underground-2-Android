#pragma once
#include <cstdint>
#include <string>
#include <vector>

// CINEMATIC MODE's photo and video (native/capture.cpp): the game's own picture, before the menu and the touch controls
// are drawn over it
namespace capture {

// ---- photo: a PNG in the phone's Pictures
void RequestPhoto();      // any thread: the next frame is saved
bool TakePhotoRequest();  // render thread: a photo was asked for (taken, so false again)
// render thread: the frame as BGRA, w x h, saved as out_w x out_h (the picture as the screen shows it, the game's
// frame is 4:3 and stretched to the screen); the PNG is written on a thread of its own
void SavePhoto(std::vector<uint8_t>&& bgra, uint32_t w, uint32_t h, uint32_t out_w, uint32_t out_h);
void Failed(const char* why);

// ---- video: an MP4 in the phone's Movies, H.264 at 30 frames a second, the path played a fixed step a frame
bool VideoBegin();         // game thread: the encoder started; false when it could not be (not on Android)
void VideoRequestFrame();  // game thread, each frame of the recording: the next frame presented is one of the video
bool VideoFrameWanted();   // render thread, before a present: a frame of the video is to be read back
void VideoPush(std::vector<uint8_t>&& bgra, uint32_t w, uint32_t h);  // render thread: that frame
void VideoFinish();        // game thread: no more frames; the file is closed once the last is encoded
bool Recording();          // any thread: a video is being made (the encoder not yet done)

// any thread: what to tell the player (a photo or video saved or not) for a few seconds, "" after
std::string Toast();

}  // namespace capture

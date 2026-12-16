// CINEMATIC MODE's photo: the frame the renderer read back (native/vulkan.cpp, Present) as a PNG in the phone's Pictures
#include "common/capture.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <thread>

#include "app/app.h"
#include "core/log.h"

namespace capture {

namespace {

std::atomic<bool> g_photo{false};
std::mutex g_lock;
std::string g_toast;
std::chrono::steady_clock::time_point g_toast_at;

void Say(std::string text) {
    std::lock_guard lock(g_lock);
    g_toast = std::move(text);
    g_toast_at = std::chrono::steady_clock::now();
}

std::filesystem::path Folder() {
#ifdef __ANDROID__
    return "/storage/emulated/0/Pictures/Underground2";
#else
    return app::ExeDir() / "photos";
#endif
}

// bilinear, BGRA
constexpr bool kScaled = true;
std::vector<uint8_t> Scale(const std::vector<uint8_t>& src, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh) {
    std::vector<uint8_t> out(size_t(ow) * oh * 4);
    for (uint32_t y = 0; y < oh; y++) {
        float fy = (float(y) + 0.5f) * float(h) / float(oh) - 0.5f;
        fy = fy < 0 ? 0 : fy > float(h - 1) ? float(h - 1) : fy;
        uint32_t y0 = uint32_t(fy), y1 = y0 + 1 < h ? y0 + 1 : y0;
        float ty = fy - float(y0);
        for (uint32_t x = 0; x < ow; x++) {
            float fx = (float(x) + 0.5f) * float(w) / float(ow) - 0.5f;
            fx = fx < 0 ? 0 : fx > float(w - 1) ? float(w - 1) : fx;
            uint32_t x0 = uint32_t(fx), x1 = x0 + 1 < w ? x0 + 1 : x0;
            float tx = fx - float(x0);
            for (int c = 0; c < 4; c++) {
                float a = src[(size_t(y0) * w + x0) * 4 + c] * (1 - tx) + src[(size_t(y0) * w + x1) * 4 + c] * tx;
                float b = src[(size_t(y1) * w + x0) * 4 + c] * (1 - tx) + src[(size_t(y1) * w + x1) * 4 + c] * tx;
                out[(size_t(y) * ow + x) * 4 + c] = uint8_t(a * (1 - ty) + b * ty + 0.5f);
            }
        }
    }
    return out;
}

}  // namespace

void RequestPhoto() { g_photo = true; }

bool TakePhotoRequest() { return g_photo.exchange(false); }

void Failed(const char* why) {
    LOGR("capture: photo failed, %s", why);
    Say("PHOTO FAILED");
}

void SavePhoto(std::vector<uint8_t>&& bgra, uint32_t w, uint32_t h, uint32_t out_w, uint32_t out_h) {
    std::thread([px = std::move(bgra), w, h, out_w, out_h]() mutable {
        if (out_w && out_h && (out_w != w || out_h != h)) {
            px = Scale(px, w, h, out_w, out_h);
            w = out_w;
            h = out_h;
        }
        std::error_code ec;
        std::filesystem::path dir = Folder();
        std::filesystem::create_directories(dir, ec);
        std::time_t now = std::time(nullptr);
        std::tm local{};
        localtime_r(&now, &local);
        char name[64];
        std::strftime(name, sizeof name, "NFSU2_%Y%m%d_%H%M%S.png", &local);
        std::string path = (dir / name).string();
        SDL_Surface* s = SDL_CreateSurfaceFrom(int(w), int(h), SDL_PIXELFORMAT_BGRX32, px.data(), int(w * 4));
        bool ok = s && SDL_SavePNG(s, path.c_str());
        if (s) SDL_DestroySurface(s);
        if (ok) {
            LOGR("capture: photo %ux%u saved to %s", w, h, path.c_str());
            Say("PHOTO SAVED");
        } else {
            LOGR("capture: photo not saved to %s: %s", path.c_str(), SDL_GetError());
            Say("PHOTO FAILED");
        }
    }).detach();
}

std::string Toast() {
    std::lock_guard lock(g_lock);
    if (g_toast.empty()) return "";
    if (std::chrono::steady_clock::now() - g_toast_at > std::chrono::seconds(3)) return "";
    return g_toast;
}

}  // namespace capture

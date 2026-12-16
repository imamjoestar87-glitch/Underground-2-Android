// CINEMATIC MODE's photo and video: the frames the renderer read back (native/vulkan.cpp, Present). A photo is a PNG
// in the phone's Pictures. A video is H.264 through Android's MediaCodec in an MP4 (MediaMuxer) in Movies: a frame is
// scaled to the screen's aspect at 720 lines and sent as NV12; the path is played a step of 1/30 s a frame, so the
// video is smooth however long the phone takes to encode it.
#include "common/capture.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>

#ifdef __ANDROID__
#include <fcntl.h>
#include <jni.h>
#include <unistd.h>

#include <SDL3/SDL_system.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>
#endif

#include "app/app.h"
#include "common/aspect.h"
#include "core/log.h"

namespace capture {

namespace {

constexpr int kVideoFps = 30;
constexpr uint32_t kVideoLines = 720, kVideoMaxWidth = 1920;
constexpr size_t kQueued = 3;  // frames waiting for the encoder: the render waits for it past these

std::atomic<bool> g_photo{false};
std::mutex g_lock;
std::string g_toast;
std::chrono::steady_clock::time_point g_toast_at;

void Say(std::string text) {
    std::lock_guard lock(g_lock);
    g_toast = std::move(text);
    g_toast_at = std::chrono::steady_clock::now();
}

std::string Stamp(const char* prefix, const char* ext) {
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char name[64];
    std::strftime(name, sizeof name, "%Y%m%d_%H%M%S", &local);
    return std::string(prefix) + name + ext;
}

std::filesystem::path Folder(const char* android, const char* other) {
#ifdef __ANDROID__
    (void)other;
    return android;
#else
    (void)android;
    return app::ExeDir() / other;
#endif
}

// bilinear, BGRA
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

// BGRA, ow x oh, into the encoder's buffer as it lays it out: stride bytes a row, slice rows a plane. NV12 (Y, then U and
// V interleaved) or, when that is what it takes, I420 (Y, U, V planes); BT.709, limited range
void ToYuv(const std::vector<uint8_t>& bgra, uint32_t ow, uint32_t oh, int32_t stride, int32_t slice, int32_t color,
           uint8_t* out) {
    uint8_t* yp = out;
    uint8_t* uv = out + size_t(stride) * size_t(slice);
    for (uint32_t y = 0; y < oh; y++) {
        const uint8_t* row = &bgra[size_t(y) * ow * 4];
        uint8_t* dst = yp + size_t(y) * size_t(stride);
        for (uint32_t x = 0; x < ow; x++) {
            int b = row[x * 4], g = row[x * 4 + 1], r = row[x * 4 + 2];
            dst[x] = uint8_t(((47 * r + 157 * g + 16 * b + 128) >> 8) + 16);
        }
    }
    for (uint32_t y = 0; y < oh; y += 2) {
        const uint8_t* r0 = &bgra[size_t(y) * ow * 4];
        const uint8_t* r1 = &bgra[size_t(y + 1) * ow * 4];
        for (uint32_t x = 0; x < ow; x += 2) {
            int b = (r0[x * 4] + r0[x * 4 + 4] + r1[x * 4] + r1[x * 4 + 4] + 2) >> 2;
            int g = (r0[x * 4 + 1] + r0[x * 4 + 5] + r1[x * 4 + 1] + r1[x * 4 + 5] + 2) >> 2;
            int r = (r0[x * 4 + 2] + r0[x * 4 + 6] + r1[x * 4 + 2] + r1[x * 4 + 6] + 2) >> 2;
            uint8_t u = uint8_t(((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128);
            uint8_t v = uint8_t(((112 * r - 102 * g - 10 * b + 128) >> 8) + 128);
            if (color == 21) {
                uv[size_t(y / 2) * size_t(stride) + x] = u;
                uv[size_t(y / 2) * size_t(stride) + x + 1] = v;
            } else {
                uint8_t* up = uv;
                uint8_t* vp = uv + size_t(stride / 2) * size_t(slice / 2);
                up[size_t(y / 2) * size_t(stride / 2) + x / 2] = u;
                vp[size_t(y / 2) * size_t(stride / 2) + x / 2] = v;
            }
        }
    }
}

// ---- the video's state: the frames asked for, the queue to the encoder's thread, how it ends
struct Frame {
    std::vector<uint8_t> px;
    uint32_t w = 0, h = 0;
};
std::mutex g_vlock;
std::condition_variable g_vcv;
std::deque<Frame> g_queue;
int g_pending = 0;       // frames asked for and not yet read back
bool g_finish = false;   // no more are asked for
bool g_ending = false;   // none are on their way: the encoder ends once its queue is empty
std::atomic<bool> g_running{false};
std::thread g_thread;

#ifdef __ANDROID__
// the gallery told of a new file (MediaScannerConnection.scanFile), as it shows it only once it is
void Scan(const std::string& path, const char* mime) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return;
    jclass scanner = env->FindClass("android/media/MediaScannerConnection");
    jclass string = env->FindClass("java/lang/String");
    if (scanner && string) {
        jmethodID scan = env->GetStaticMethodID(scanner, "scanFile",
            "(Landroid/content/Context;[Ljava/lang/String;[Ljava/lang/String;"
            "Landroid/media/MediaScannerConnection$OnScanCompletedListener;)V");
        jobjectArray paths = env->NewObjectArray(1, string, env->NewStringUTF(path.c_str()));
        jobjectArray types = env->NewObjectArray(1, string, env->NewStringUTF(mime));
        if (scan) env->CallStaticVoidMethod(scanner, scan, activity, paths, types, nullptr);
        env->DeleteLocalRef(paths);
        env->DeleteLocalRef(types);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (scanner) env->DeleteLocalRef(scanner);
    if (string) env->DeleteLocalRef(string);
    env->DeleteLocalRef(activity);
}

// the H.264 encoder for w x h frames of the colour format (21 NV12, 19 I420), started; its input buffers' stride and
// slice height as it reports them
bool OpenCodec(AMediaCodec*& codec, uint32_t w, uint32_t h, int32_t color, int32_t& stride, int32_t& slice) {
    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setString(f, "mime", "video/avc");
    AMediaFormat_setInt32(f, "width", int32_t(w));
    AMediaFormat_setInt32(f, "height", int32_t(h));
    AMediaFormat_setInt32(f, "color-format", color);
    AMediaFormat_setInt32(f, "bitrate", int32_t(double(w) * h * kVideoFps * 0.25));
    AMediaFormat_setInt32(f, "frame-rate", kVideoFps);
    AMediaFormat_setInt32(f, "i-frame-interval", 1);
    AMediaFormat_setInt32(f, "color-standard", 1);  // BT.709
    AMediaFormat_setInt32(f, "color-range", 2);     // limited
    codec = AMediaCodec_createEncoderByType("video/avc");
    bool ok = codec && AMediaCodec_configure(codec, f, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE) == AMEDIA_OK &&
              AMediaCodec_start(codec) == AMEDIA_OK;
    AMediaFormat_delete(f);
    if (!ok) {
        if (codec) AMediaCodec_delete(codec);
        codec = nullptr;
        return false;
    }
    stride = slice = 0;
    if (AMediaFormat* in = AMediaCodec_getInputFormat(codec)) {
        AMediaFormat_getInt32(in, "stride", &stride);
        AMediaFormat_getInt32(in, "slice-height", &slice);
        AMediaFormat_delete(in);
    }
    if (stride < int32_t(w)) stride = int32_t(w);
    if (slice < int32_t(h)) slice = int32_t(h);
    return true;
}

void Encode(uint32_t ow, uint32_t oh, std::string path) {
    AMediaCodec* codec = nullptr;
    AMediaMuxer* mux = nullptr;
    int fd = -1;
    ssize_t track = -1;
    bool muxing = false, failed = false, eos_seen = false;
    int64_t frames = 0;
    int32_t color = 21, stride = int32_t(ow), slice = int32_t(oh);
    std::string err;

    // what the encoder has made, into the file; true once its end is through
    auto drain = [&](int64_t wait_us) {
        for (;;) {
            AMediaCodecBufferInfo info{};
            ssize_t o = AMediaCodec_dequeueOutputBuffer(codec, &info, wait_us);
            if (o == -2) {  // AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED: the muxer takes the track from it
                AMediaFormat* f = AMediaCodec_getOutputFormat(codec);
                track = AMediaMuxer_addTrack(mux, f);
                AMediaFormat_delete(f);
                if (track < 0 || AMediaMuxer_start(mux) != AMEDIA_OK) {
                    err = "muxer start";
                    failed = true;
                    return;
                }
                muxing = true;
                continue;
            }
            if (o < 0) return;  // tried again later, or the buffers changed
            size_t cap = 0;
            uint8_t* data = AMediaCodec_getOutputBuffer(codec, size_t(o), &cap);
            if (data && info.size > 0 && muxing && !(info.flags & 2 /* codec config */))
                AMediaMuxer_writeSampleData(mux, size_t(track), data + info.offset, &info);
            if (info.flags & 4 /* end of stream */) eos_seen = true;
            AMediaCodec_releaseOutputBuffer(codec, size_t(o), false);
            if (eos_seen) return;
        }
    };

    do {
        if (!OpenCodec(codec, ow, oh, 21, stride, slice)) {  // NV12, else I420
            color = 19;
            if (!OpenCodec(codec, ow, oh, 19, stride, slice)) {
                err = "no H.264 encoder takes the size";
                failed = true;
                break;
            }
        }
        fd = open(path.c_str(), O_CREAT | O_RDWR | O_TRUNC, 0644);
        if (fd < 0) {
            err = "cannot write " + path;
            failed = true;
            break;
        }
        mux = AMediaMuxer_new(fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
        if (!mux) {
            err = "muxer";
            failed = true;
        }
    } while (false);

    std::vector<uint8_t> nv12(size_t(stride) * size_t(slice) * 3 / 2);
    uint32_t warned = 0;
    for (;;) {
        Frame fr;
        {
            std::unique_lock lock(g_vlock);
            g_vcv.wait_for(lock, std::chrono::seconds(2), [] { return !g_queue.empty() || g_ending; });
            if (g_queue.empty()) {
                // nothing more is coming: it said so, or it said it would stop and a frame never came
                if (g_ending || g_finish) break;
                continue;
            }
            fr = std::move(g_queue.front());
            g_queue.pop_front();
        }
        g_vcv.notify_all();
        if (failed) continue;  // the rest are let go
        std::vector<uint8_t> scaled = Scale(fr.px, fr.w, fr.h, ow, oh);
        ToYuv(scaled, ow, oh, stride, slice, color, nv12.data());
        ssize_t in = -1;
        for (int tries = 0; tries < 200 && (in = AMediaCodec_dequeueInputBuffer(codec, 10000)) < 0; tries++) drain(0);
        if (in < 0) {
            err = "encoder stalled";
            failed = true;
            continue;
        }
        size_t cap = 0;
        uint8_t* buf = AMediaCodec_getInputBuffer(codec, size_t(in), &cap);
        if (!buf || cap < nv12.size()) {
            if (!warned++) LOGR("capture: video input buffer %zu bytes, a frame is %zu", cap, nv12.size());
            err = "encoder input buffer";
            failed = true;
            AMediaCodec_queueInputBuffer(codec, size_t(in), 0, 0, 0, 0);
            continue;
        }
        std::memcpy(buf, nv12.data(), nv12.size());
        AMediaCodec_queueInputBuffer(codec, size_t(in), 0, nv12.size(), uint64_t(frames) * 1000000ull / kVideoFps, 0);
        frames++;
        drain(0);
    }

    if (codec && !failed) {
        // the end of the stream, then what is left of the frames out of the encoder
        ssize_t in = -1;
        for (int tries = 0; tries < 200 && (in = AMediaCodec_dequeueInputBuffer(codec, 10000)) < 0; tries++) drain(0);
        if (in >= 0) AMediaCodec_queueInputBuffer(codec, size_t(in), 0, 0, uint64_t(frames) * 1000000ull / kVideoFps, 4);
        for (int tries = 0; tries < 300 && !eos_seen && !failed; tries++) drain(10000);
        if (!eos_seen) {
            err = "encoder did not finish";
            failed = true;
        }
    }
    if (codec) {
        AMediaCodec_stop(codec);
        AMediaCodec_delete(codec);
    }
    if (mux) {
        if (muxing) AMediaMuxer_stop(mux);
        AMediaMuxer_delete(mux);
    }
    if (fd >= 0) close(fd);
    if (frames == 0 || failed) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        LOGR("capture: video failed, %s (%lld frames)", err.empty() ? "no frames" : err.c_str(), (long long)frames);
        Say("VIDEO FAILED");
    } else {
        LOGR("capture: video %ux%u, %lld frames, colour %d stride %d slice %d, saved to %s", ow, oh, (long long)frames,
             color, stride, slice, path.c_str());
        Scan(path, "video/mp4");
        Say("VIDEO SAVED");
    }
    {
        std::lock_guard lock(g_vlock);
        g_queue.clear();
        g_running = false;
    }
    g_vcv.notify_all();
}
#endif

}  // namespace

// ---- photo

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
        std::filesystem::path dir = Folder("/storage/emulated/0/Pictures/Underground2", "photos");
        std::filesystem::create_directories(dir, ec);
        std::string path = (dir / Stamp("NFSU2_", ".png")).string();
        SDL_Surface* s = SDL_CreateSurfaceFrom(int(w), int(h), SDL_PIXELFORMAT_BGRX32, px.data(), int(w * 4));
        bool ok = s && SDL_SavePNG(s, path.c_str());
        if (s) SDL_DestroySurface(s);
        if (ok) {
            LOGR("capture: photo %ux%u saved to %s", w, h, path.c_str());
#ifdef __ANDROID__
            Scan(path, "image/png");
#endif
            Say("PHOTO SAVED");
        } else {
            LOGR("capture: photo not saved to %s: %s", path.c_str(), SDL_GetError());
            Say("PHOTO FAILED");
        }
    }).detach();
}

// ---- video

bool VideoBegin() {
#ifdef __ANDROID__
    if (g_running) return false;
    if (g_thread.joinable()) g_thread.join();
    float aspect = game::Aspect();
    if (!(aspect > 0.5f && aspect < 4.0f)) aspect = 16.0f / 9.0f;
    // multiples of 16, as encoders take them; 1920 wide at most
    uint32_t oh = kVideoLines, ow = uint32_t(std::lround(float(oh) * aspect / 16.0f)) * 16;
    if (ow > kVideoMaxWidth) {
        ow = kVideoMaxWidth;
        oh = std::max(16u, uint32_t(std::lround(float(ow) / aspect / 16.0f)) * 16);
    }
    std::error_code ec;
    std::filesystem::path dir = Folder("/storage/emulated/0/Movies/Underground2", "videos");
    std::filesystem::create_directories(dir, ec);
    std::string path = (dir / Stamp("NFSU2_", ".mp4")).string();
    {
        std::lock_guard lock(g_vlock);
        g_queue.clear();
        g_pending = 0;
        g_finish = g_ending = false;
        g_running = true;
    }
    g_thread = std::thread(Encode, ow, oh, path);
    Say("RECORDING");
    return true;
#else
    Say("VIDEO NEEDS ANDROID");
    return false;
#endif
}

void VideoRequestFrame() {
    std::lock_guard lock(g_vlock);
    if (g_running && !g_finish) g_pending++;
}

bool VideoFrameWanted() {
    std::lock_guard lock(g_vlock);
    return g_running && g_pending > 0;
}

void VideoPush(std::vector<uint8_t>&& bgra, uint32_t w, uint32_t h) {
    std::unique_lock lock(g_vlock);
    g_vcv.wait(lock, [] { return g_queue.size() < kQueued || !g_running; });
    if (!g_running) return;
    g_queue.push_back({std::move(bgra), w, h});
    if (g_pending > 0) g_pending--;
    if (g_finish && g_pending == 0) g_ending = true;
    lock.unlock();
    g_vcv.notify_all();
}

void VideoFinish() {
    {
        std::lock_guard lock(g_vlock);
        if (!g_running) return;
        g_finish = true;
        if (g_pending == 0) g_ending = true;
    }
    g_vcv.notify_all();
}

bool Recording() { return g_running; }

std::string Toast() {
    std::lock_guard lock(g_lock);
    if (g_toast.empty()) return "";
    if (std::chrono::steady_clock::now() - g_toast_at > std::chrono::seconds(3)) return "";
    return g_toast;
}

}  // namespace capture

// Remote testing on the Vita: see remote.h.
#include "core/cv_wait.h"
#include "core/card_paths.h"
#include "remote.h"

#include <psp2/avconfig.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/net/net.h>
#include <psp2/registrymgr.h>
#include <psp2/sysmodule.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include <SDL.h>
#include "core/png.h"
#include "gfx/gl.h"

namespace remote {
namespace {

constexpr unsigned short kPort = 1339;
const char *const kDir = TS_CARD_APP "/test";

std::mutex g_mutex;
std::condition_variable g_done;
std::function<std::string()> g_report;
std::string g_shot_wanted;   // the path the next frame is saved to ("" = none asked)
std::string g_shot_answer;
std::function<std::string(const std::string &)> g_handler;
std::string g_line_wanted;   // a game command for the next frame ("" = none)
std::string g_line_answer;
std::atomic<unsigned> g_frames{ 0 };
bool g_dimmed = false;
std::atomic<int> g_backlight{ 0 };   // what dim set (0: the Vita's own)

void set_backlight(int percent)
{
    int most = 0;
    if (sceAVConfigGetDisplayMaxBrightness(&most) < 0 || most <= 0)
        most = 65536;
    // The lowest the Vita's own slider goes is about a twentieth of its most.
    const int value = std::max(most / 20, most * std::clamp(percent, 0, 100) / 100);
    sceAVConfigSetDisplayBrightness(value);
    g_backlight = value;
    g_dimmed = true;
    std::printf("remote: backlight %d%% (%d of %d)\n", percent, value, most);
}

void restore_backlight()
{
    if (!g_dimmed)
        return;
    int setting = 0;
    if (sceRegMgrGetKeyInt("/CONFIG/DISPLAY", "brightness", &setting) >= 0 && setting > 0)
        sceAVConfigSetDisplayBrightness(setting);
    g_backlight = 0;
    g_dimmed = false;
    std::printf("remote: backlight restored (%d)\n", setting);
}

// The next frame's pixels as a PNG at path (on the drawing thread, before the swap).
void save(const std::string &path, int w, int h)
{
    std::vector<uint32_t> px(size_t(w) * h), flipped(size_t(w) * h);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    for (int y = 0; y < h; y++)   // GL rows go bottom-up
        std::memcpy(&flipped[size_t(y) * w], &px[size_t(h - 1 - y) * w], size_t(w) * 4);
    for (uint32_t &p : flipped)
        p |= 0xff000000u;
    const bool ok = ts::write_png(path, w, h, flipped);
    g_shot_answer = ok ? "shot " + path : "error: can't write " + path;
}

std::string answer(const std::string &line)
{
    const size_t space = line.find(' ');
    const std::string cmd = line.substr(0, space);
    const std::string arg = space == std::string::npos ? std::string() : line.substr(space + 1);
    if (cmd == "ping")
        return "pong " + std::to_string(g_frames.load());
    if (cmd == "state") {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_report ? g_report() : "state: none";
    }
    if (cmd == "dim") {
        set_backlight(arg.empty() ? 0 : std::atoi(arg.c_str()));
        return "ok";
    }
    if (cmd == "crash") {   // to rehearse getting past the Vita's error message from the PC
        std::printf("remote: crashing on purpose\n");
        *static_cast<volatile int *>(nullptr) = 0;
    }
    if (cmd == "undim") {
        restore_backlight();
        return "ok";
    }
    if (cmd == "shot") {
        static int count = 0;
        std::error_code ec;
        std::filesystem::create_directories(kDir, ec);
        const std::string name = arg.empty() ? "shot_" + std::to_string(++count) : arg;
        std::unique_lock<std::mutex> lock(g_mutex);
        g_shot_wanted = std::string(kDir) + "/" + name + ".png";
        g_shot_answer.clear();
        // A frame drawn within 10 s, or the game is stuck (loading, or a dialog of the Vita's).
        if (!ts::cv_wait_for(g_done, lock, std::chrono::seconds(10), [] { return !g_shot_answer.empty(); })) {
            g_shot_wanted.clear();
            return "error: no frame drawn in 10 s";
        }
        return g_shot_answer;
    }
    {   // the game's own, run on its main thread at the next frame
        std::unique_lock<std::mutex> lock(g_mutex);
        if (!g_handler)
            return "error: unknown command " + cmd;
        g_line_wanted = line;
        g_line_answer.clear();
        if (!ts::cv_wait_for(g_done, lock, std::chrono::seconds(10), [] { return !g_line_answer.empty(); })) {
            g_line_wanted.clear();
            return "error: no frame drawn in 10 s";
        }
        return g_line_answer;
    }
}

void serve()
{
    const int listener = sceNetSocket("ts_remote", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
    if (listener < 0) {
        std::printf("remote: no socket (%08x)\n", unsigned(listener));
        return;
    }
    int on = 1;
    sceNetSetsockopt(listener, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEADDR, &on, sizeof on);
    SceNetSockaddrIn at{};
    at.sin_len = sizeof at;
    at.sin_family = SCE_NET_AF_INET;
    at.sin_port = sceNetHtons(kPort);
    at.sin_addr.s_addr = 0;   // any
    if (sceNetBind(listener, reinterpret_cast<SceNetSockaddr *>(&at), sizeof at) < 0 || sceNetListen(listener, 2) < 0) {
        std::printf("remote: can't listen on %u\n", unsigned(kPort));
        sceNetSocketClose(listener);
        return;
    }
    std::printf("remote: listening on %u\n", unsigned(kPort));
    for (;;) {
        const int peer = sceNetAccept(listener, nullptr, nullptr);
        if (peer < 0) {
            SDL_Delay(500);
            continue;
        }
        // One command a connection, and no waiting on a quiet one: a PC that never closed its
        // end kept every later command out (the first test, 2026-10-28).
        const int timeout_us = 5 * 1000 * 1000;
        sceNetSetsockopt(peer, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO, &timeout_us, sizeof timeout_us);
        sceNetSetsockopt(peer, SCE_NET_SOL_SOCKET, SCE_NET_SO_SNDTIMEO, &timeout_us, sizeof timeout_us);
        std::string line;
        bool whole = false;
        char buf[256];
        while (!whole && line.size() < 1024) {
            const int got = sceNetRecv(peer, buf, sizeof buf, 0);
            if (got <= 0)
                break;
            for (int i = 0; i < got && !whole; i++) {
                if (buf[i] == '\n')
                    whole = true;
                else if (buf[i] != '\r')
                    line += buf[i];
            }
        }
        if (whole) {
            std::printf("remote: %s\n", line.c_str());
            const std::string out = answer(line) + "\n";
            sceNetSend(peer, out.data(), out.size(), 0);
        }
        sceNetSocketClose(peer);
    }
}

} // namespace

void start()
{
#if defined(TS_PUBLIC)
    return;   // public releases: no remote control, no dimming (they read no env.txt either)
#endif
    if (const char *dim = std::getenv("TS_DIM"))
        set_backlight(std::atoi(dim));
    if (!std::getenv("TS_REMOTE"))
        return;
    // Nobody touches the console: the screen kept on (dimmed), not only the console awake (as
    // VitaCompanion does). With the screen off the frames wait to be shown and the game looks
    // frozen (the first test, 2026-10-28).
    std::thread([] {
        for (int i = 0;; i++) {
            // Only the screen-off timer: resetting all of them (TICK_DEFAULT) also put the
            // backlight back up to the setting's, undoing dim.
            if (i % 40 == 0)
                sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_OLED_OFF);
            // And dim set again four times a second: every press or touch from the PC puts the
            // Vita's own brightness back (with dim set only every 10 s the screen was at full
            // brightness while being driven, 2026-10-28).
            if (const int value = g_backlight.load())
                sceAVConfigSetDisplayBrightness(value);
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }).detach();
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    static char memory[256 * 1024];
    SceNetInitParam param{ memory, int(sizeof memory), 0 };
    const int init = sceNetInit(&param);
    if (init < 0 && unsigned(init) != unsigned(SCE_NET_ERROR_EBUSY))   // (busy: already started)
        std::printf("remote: sceNetInit %08x\n", unsigned(init));
    std::thread(serve).detach();
}

void set_state(std::function<std::string()> report)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_report = std::move(report);
}

void set_handler(std::function<std::string(const std::string &line)> on_main)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_handler = std::move(on_main);
}

void commands()
{
    g_frames++;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_line_wanted.empty()) {
        g_line_answer = g_handler(g_line_wanted);
        if (g_line_answer.empty())
            g_line_answer = "ok";
        g_line_wanted.clear();
        g_done.notify_all();
    }
}

void shot(int w, int h)
{
    // (Not waited for: a command being run by the game's thread may itself be waiting for this frame to be
    // drawn. The shot is then the next frame's.)
    std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
    if (!lock.owns_lock() || g_shot_wanted.empty())
        return;
    save(g_shot_wanted, w, h);
    g_shot_wanted.clear();
    g_done.notify_all();
}

void frame(int w, int h)
{
    commands();
    shot(w, h);
}

void stop()
{
    restore_backlight();
}

} // namespace remote

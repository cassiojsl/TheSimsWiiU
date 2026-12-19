#if defined(__WIIU__)

#include "wiiu_platform.h"

#include "core/card_paths.h"
#include "gfx/gx2gl.h"

#include <coreinit/foreground.h>
#include <proc_ui/procui.h>
#include <sysapp/launch.h>
#include <whb/proc.h>

#include <SDL.h>

#include <cstdlib>

#include <cstdio>
#include <filesystem>
#include <atomic>
#include <thread>
#include <unistd.h>

namespace ts::wiiu {

namespace {
int view_w = 960, view_h = 544;
bool quit_sent = false;
std::atomic<bool> stopped{false};
int fake_window, fake_context;
} // namespace

void start()
{
    WHBProcInit();
    // However the program ends (main returning early, exit()), it goes back to the system's
    // way: a title that just exits leaves the console on a black screen.
    std::atexit(stop);
    // The buttons by their letters (A is A, the Vita's Cross), as ui/buttons.cpp draws them.
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "1");
    std::error_code ec;
    std::filesystem::create_directories(TS_CARD_APP, ec);
    // What the program prints goes to the card (nothing else shows it), flushed as it goes.
    if (std::freopen(TS_CARD_APP "/log.txt", "w", stdout))
        std::setvbuf(stdout, nullptr, _IOLBF, 1 << 14);
    if (std::freopen(TS_CARD_APP "/log.txt", "a", stderr))
        std::setvbuf(stderr, nullptr, _IONBF, 0);
    // The log made lasting on the card every 2 s (fsync: the file system's own cache written out): a
    // console that freezes is switched off with POWER, and what was only in the cache was lost with it,
    // the watchdog's lines on where it stuck among them.
    std::thread([] {
        while (!stopped) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            if (stopped)
                break;
            std::fflush(stdout);
            fsync(fileno(stdout));
        }
    }).detach();
}

bool start_gpu(int w, int h, const char **error)
{
    view_w = w;
    view_h = h;
    return ts::gx2gl::init(w, h, error);
}

void swap()
{
    ts::gx2gl::present();
    if (!WHBProcIsRunning() && !quit_sent) {
        quit_sent = true;
        SDL_Event e{};
        e.type = SDL_QUIT;
        SDL_PushEvent(&e);
    }
}

void drawable_size(int *w, int *h)
{
    if (w)
        *w = view_w;
    if (h)
        *h = view_h;
}

void stop()
{
    if (stopped.exchange(true))
        return;
    std::fflush(stdout);
    ts::gx2gl::shutdown();
    // Quitting on its own (not the HOME menu's close): ask for the Wii U Menu, then let ProcUI
    // run until the system says the title may end.
    if (WHBProcIsRunning()) {
        SYSLaunchMenu();
        while (WHBProcIsRunning()) {
        }
    }
    WHBProcShutdown();
}

SDL_Window *window() { return reinterpret_cast<SDL_Window *>(&fake_window); }
SDL_GLContext context() { return &fake_context; }
void *no_proc(const char *) { return nullptr; }

} // namespace ts::wiiu

#endif

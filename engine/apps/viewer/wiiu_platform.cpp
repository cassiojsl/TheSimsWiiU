#if defined(__WIIU__)

#include "wiiu_platform.h"

#include "core/card_paths.h"
#include "gfx/gx2gl.h"

#include <whb/proc.h>

#include <cstdio>
#include <filesystem>

namespace ts::wiiu {

namespace {
int view_w = 960, view_h = 544;
bool quit_sent = false;
int fake_window, fake_context;
} // namespace

void start()
{
    WHBProcInit();
    std::error_code ec;
    std::filesystem::create_directories(TS_CARD_APP, ec);
    // What the program prints goes to the card (nothing else shows it), flushed as it goes.
    if (std::freopen(TS_CARD_APP "/log.txt", "w", stdout))
        std::setvbuf(stdout, nullptr, _IOLBF, 1 << 14);
    if (std::freopen(TS_CARD_APP "/log.txt", "a", stderr))
        std::setvbuf(stderr, nullptr, _IONBF, 0);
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
    std::fflush(stdout);
    ts::gx2gl::shutdown();
    WHBProcShutdown();
}

SDL_Window *window() { return reinterpret_cast<SDL_Window *>(&fake_window); }
SDL_GLContext context() { return &fake_context; }
void *no_proc(const char *) { return nullptr; }

} // namespace ts::wiiu

#endif

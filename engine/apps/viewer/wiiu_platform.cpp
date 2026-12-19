#if defined(__WIIU__)

#include "wiiu_platform.h"

#include "core/card_paths.h"
#include "gfx/gx2gl.h"

#include <coreinit/foreground.h>
#include <coreinit/time.h>
#include <padscore/kpad.h>
#include <padscore/wpad.h>
#include <proc_ui/procui.h>
#include <sysapp/launch.h>
#include <whb/proc.h>

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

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

// The Wii Remote's pointer. SDL reads the remotes (KPADReadEx, for their buttons as a controller): the
// link wraps that call (-Wl,--wrap=KPADReadEx), so each read passes here first. A remote pointed at the
// screen moves the game's mouse, A clicking with its left button and B (the trigger) with its right; those
// two are taken from what SDL sees while it points, so they don't also press the controller's A and B.
namespace {
struct Pointer {
    bool on = false;          // pointed at the screen
    float x = 0, y = 0;       // where, in the view's pixels
    uint32_t held = 0;        // A, B held, as SDL_BUTTON_LMASK / RMASK
};
Pointer pointers[4];
int pointer_owner = -1;   // the remote the mouse follows: the last one that moved or clicked
float mouse_x = 480, mouse_y = 272;
uint32_t mouse_held = 0;

void push_motion(float x, float y)
{
    SDL_Event e{};
    e.type = SDL_MOUSEMOTION;
    e.motion.x = int(x);
    e.motion.y = int(y);
    e.motion.xrel = int(x) - int(mouse_x);
    e.motion.yrel = int(y) - int(mouse_y);
    e.motion.state = mouse_held;
    mouse_x = x, mouse_y = y;
    SDL_PushEvent(&e);
}

void push_button(bool down, uint8_t button)
{
    SDL_Event e{};
    e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    e.button.button = button;
    e.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    e.button.clicks = 1;
    e.button.x = int(mouse_x);
    e.button.y = int(mouse_y);
    SDL_PushEvent(&e);
}

void push_pad_button(bool down, SDL_GameControllerButton button)
{
    SDL_Event e{};
    e.type = down ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
    e.cbutton.which = -1;   // (no SDL controller: nothing to ask about it)
    e.cbutton.button = uint8_t(button);
    e.cbutton.state = down ? SDL_PRESSED : SDL_RELEASED;
    SDL_PushEvent(&e);
}

// The remote's other buttons, held upright as it points: the D-pad as the controller's, + Start (the
// options), - Select (the next Sim), 1 and 2 the shoulders (turning the view), the Nunchuk's C and Z the
// controller's X (cancel) and Y (buy). Its stick moves the view (the right stick's work: remote_stick).
const struct {
    uint32_t wpad;
    SDL_GameControllerButton pad;
} kRemoteButtons[] = {
    { WPAD_BUTTON_UP, SDL_CONTROLLER_BUTTON_DPAD_UP },       { WPAD_BUTTON_DOWN, SDL_CONTROLLER_BUTTON_DPAD_DOWN },
    { WPAD_BUTTON_LEFT, SDL_CONTROLLER_BUTTON_DPAD_LEFT },   { WPAD_BUTTON_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_RIGHT },
    { WPAD_BUTTON_PLUS, SDL_CONTROLLER_BUTTON_START },        { WPAD_BUTTON_MINUS, SDL_CONTROLLER_BUTTON_BACK },
    { WPAD_BUTTON_1, SDL_CONTROLLER_BUTTON_LEFTSHOULDER },    { WPAD_BUTTON_2, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER },
    { WPAD_BUTTON_C, SDL_CONTROLLER_BUTTON_X },               { WPAD_BUTTON_Z, SDL_CONTROLLER_BUTTON_Y },
};
uint32_t remote_held[4];

// The pointer drives the mouse only once taken up: A or B pressed while it points (not its moving: a
// remote lying pointed at the sensor bar shakes, and a light's glint makes it jump). Each frame's motion
// turned the game to the mouse's ways, the GamePad's D-pad no longer stepping from house to house (the
// user, 2026-12-19). The GamePad (or another controller SDL reads) used again puts it down.
bool pointer_taken = false;
float anchor_x = -1, anchor_y = -1;
bool watching = false;

int SDLCALL watch_events(void *, SDL_Event *e)
{
    if (((e->type == SDL_CONTROLLERBUTTONDOWN && e->cbutton.which != -1) ||
         (e->type == SDL_CONTROLLERAXISMOTION && e->caxis.which != -1 && std::abs(int(e->caxis.value)) > 12000) ||
         e->type == SDL_FINGERDOWN)) {
        pointer_taken = false;
        anchor_x = anchor_y = -1;
    }
    return 1;
}
float stick_x[4], stick_y[4];

void remote_read(int chan, KPADStatus *data, uint32_t n)
{
    if (chan < 0 || chan >= 4)
        return;
    Pointer &p = pointers[chan];
    const KPADStatus now = data[0];   // (the newest first)
    const bool nunchuk = now.extensionType == WPAD_EXT_NUNCHUK || now.extensionType == WPAD_EXT_MPLUS_NUNCHUK;
    const bool remote = nunchuk || now.extensionType == WPAD_EXT_CORE || now.extensionType == WPAD_EXT_MPLUS;
    if (!remote) {   // a Classic Controller or a Pro Controller: SDL's, as it was
        stick_x[chan] = stick_y[chan] = 0;
        return;
    }
    // The remote is ours alone: SDL sees it idle (its own reading turned the D-pad on its side, and moved
    // the view behind the options' box).
    for (uint32_t i = 0; i < n; i++) {
        data[i].hold = data[i].trigger = data[i].release = 0;
        data[i].acc = KPADVec3D{};
        data[i].nunchuk.stick = KPADVec2D{};
        data[i].nunchuk.acc = KPADVec3D{};
        data[i].nunchuk.hold = data[i].nunchuk.trigger = data[i].nunchuk.release = 0;
    }
    stick_x[chan] = nunchuk ? now.nunchuk.stick.x : 0;
    stick_y[chan] = nunchuk ? -now.nunchuk.stick.y : 0;   // (up is +y there, down on SDL's)

    const bool on = now.posValid > 0 && std::fabs(now.pos.x) <= 1.05f && std::fabs(now.pos.y) <= 1.05f;
    // A and B: the mouse's buttons while it points (or pressed while it pointed), else the controller's.
    uint32_t held = 0;
    if (on || p.held) {
        held = (now.hold & WPAD_BUTTON_A ? SDL_BUTTON_LMASK : 0) | (now.hold & WPAD_BUTTON_B ? SDL_BUTTON_RMASK : 0);
        if (!on)
            held &= p.held;
    }
    uint32_t buttons = now.hold & ~(WPAD_BUTTON_A | WPAD_BUTTON_B);
    if (!(on || p.held))
        buttons = now.hold;
    if (!watching) {
        watching = true;
        SDL_AddEventWatch(watch_events, nullptr);
    }
    if (on) {
        const float x = std::clamp((now.pos.x + 1.0f) * 0.5f, 0.0f, 1.0f) * float(view_w - 1);
        const float y = std::clamp((now.pos.y + 1.0f) * 0.5f, 0.0f, 1.0f) * float(view_h - 1);
        if (!pointer_taken) {
            if (anchor_x < 0)
                anchor_x = x, anchor_y = y;
            if (held)
                pointer_taken = true, p.on = false;   // (its first motion sent below)
        }
        const bool moved = !p.on || std::fabs(x - p.x) >= 1.0f || std::fabs(y - p.y) >= 1.0f;
        p.x = x, p.y = y;
        if (pointer_taken && (moved || held != p.held))
            pointer_owner = chan;
        if (pointer_taken && pointer_owner == chan && moved)
            push_motion(x, y);
    }
    p.on = on;
    if (!pointer_taken)
        held = 0;   // (A and B the controller's below until it is)
    if (pointer_owner == chan) {
        const uint32_t changed = held ^ p.held;
        mouse_held = held;
        if (changed & SDL_BUTTON_LMASK)
            push_button(held & SDL_BUTTON_LMASK, SDL_BUTTON_LEFT);
        if (changed & SDL_BUTTON_RMASK)
            push_button(held & SDL_BUTTON_RMASK, SDL_BUTTON_RIGHT);
    }
    p.held = held;
    const uint32_t changed = buttons ^ remote_held[chan];
    if (changed & WPAD_BUTTON_A)
        push_pad_button(buttons & WPAD_BUTTON_A, SDL_CONTROLLER_BUTTON_A);
    if (changed & WPAD_BUTTON_B)
        push_pad_button(buttons & WPAD_BUTTON_B, SDL_CONTROLLER_BUTTON_B);
    for (const auto &b : kRemoteButtons)
        if (changed & b.wpad)
            push_pad_button(buttons & b.wpad, b.pad);
    remote_held[chan] = buttons;
}
} // namespace

// A step of the ending in the log, on the card at once (where a hang on the way out stopped).
void trace(const char *what)
{
    std::printf("exit: %s\n", what);
    std::fflush(stdout);
    fsync(fileno(stdout));
}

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

// The system's messages (HOME's menu, Close, the Wii U Menu asked for). With the console given up to
// the system (the HOME menu over the game) this waits, drawing nothing, until it comes back or the title
// is to end: the TV's and the GamePad's screens are the system's memory meanwhile, and a frame drawn into
// them (WHBProcIsRunning lets one through after the release) left the Wii U Menu stuck on its loading screen.
bool running = true;
void process_messages()
{
    // Debug: TS_WIIU_EXIT_AT=<s>: the system's end of the title played that many seconds in (the way out
    // tried where there's no HOME menu, as in Cemu).
    static const char *exit_at = std::getenv("TS_WIIU_EXIT_AT");
    static const OSTime started = OSGetTime();
    if (exit_at && running && OSTicksToSeconds(OSGetTime() - started) >= std::atoi(exit_at)) {
        running = false;
        ts::gx2gl::lose();
        std::printf("exit: the system ends the title (TS_WIIU_EXIT_AT)\n");
        return;
    }
    while (running) {
        const ProcUIStatus status = ProcUIProcessMessages(TRUE);
        if (status == PROCUI_STATUS_EXITING) {
            running = false;
            ts::gx2gl::lose();
            std::printf("exit: the system ends the title\n");
        }
        else if (status == PROCUI_STATUS_RELEASE_FOREGROUND)
            ProcUIDrawDoneRelease();
        else
            break;
    }
}

void swap()
{
    if (running)
        ts::gx2gl::present();
    process_messages();
    if (!running && !quit_sent) {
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
    trace("the GPU let go");
    ts::gx2gl::shutdown();
    trace("the GPU let go: done");
    // Quitting on its own (not the HOME menu's close): ask for the Wii U Menu, then let ProcUI
    // run until the system says the title may end.
    if (running) {
        SYSLaunchMenu();
        while (running)
            process_messages();
    }
    trace("ProcUI let go");
    WHBProcShutdown();
    trace("ProcUI let go: done");
}

bool exiting() { return !running; }

void remote_stick(float &x, float &y)
{
    for (int i = 0; i < 4; i++) {
        x += std::fabs(stick_x[i]) < 0.2f ? 0.0f : stick_x[i];
        y += std::fabs(stick_y[i]) < 0.2f ? 0.0f : stick_y[i];
    }
}

SDL_Window *window() { return reinterpret_cast<SDL_Window *>(&fake_window); }
SDL_GLContext context() { return &fake_context; }
void *no_proc(const char *) { return nullptr; }

} // namespace ts::wiiu

extern "C" {
uint32_t __real_KPADReadEx(KPADChan chan, KPADStatus *data, uint32_t count, KPADError *error);
uint32_t __wrap_KPADReadEx(KPADChan chan, KPADStatus *data, uint32_t count, KPADError *error)
{
    KPADError err = KPAD_ERROR_OK;
    const uint32_t n = __real_KPADReadEx(chan, data, count, &err);
    if (error)
        *error = err;
    if (n > 0 && err == KPAD_ERROR_OK)
        ts::wiiu::remote_read(int(chan), data, n);
    return n;
}
// The Wii Remote is the game's own (remote_read): never opened as an SDL controller, whose reading of it
// (on its side) pressed the GamePad's buttons' work twice.
SDL_GameController *__real_SDL_GameControllerOpen(int index);
SDL_GameController *__wrap_SDL_GameControllerOpen(int index)
{
    const char *name = SDL_JoystickNameForIndex(index);
    if (name && std::strncmp(name, "Wii Remote", 10) == 0)
        return nullptr;
    return __real_SDL_GameControllerOpen(index);
}
// The mouse's state as SDL would give it (the right button held, for the view's drag): the remote's.
uint32_t __real_SDL_GetMouseState(int *x, int *y);
uint32_t __wrap_SDL_GetMouseState(int *x, int *y)
{
    if (x)
        *x = int(ts::wiiu::mouse_x);
    if (y)
        *y = int(ts::wiiu::mouse_y);
    return ts::wiiu::mouse_held;
}
}

#endif

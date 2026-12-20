#if defined(__WIIU__)

#include "wiiu_platform.h"

#include "core/card_paths.h"
#include "gfx/gx2gl.h"

#include <coreinit/foreground.h>
#include <coreinit/time.h>
#include <coreinit/filesystem.h>
#include <coreinit/mcp.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/userconfig.h>
#include <nn/swkbd.h>
#include <padscore/kpad.h>
#include <vpad/input.h>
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
#include <vector>
#include <string>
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
// The D-pad used (stepping through a list, the options' box): the pointer let go until it is moved well
// away, A and B the controller's meanwhile. A pointed elsewhere had clicked there, not on the line the
// D-pad had lit, and the choice was missed (the user, 2026-12-19).
bool paused[4];
float paused_x[4], paused_y[4];

float stick_x[4], stick_y[4];

// The system keyboard's state (below): the remotes' reads are its while it is up.
bool kb_made = false, kb_failed = false, kb_up = false;
void *kb_work = nullptr;
FSClient *kb_fs = nullptr;
VPADStatus kb_vpad{};
bool kb_vpad_new = false;
KPADStatus kb_kpad[4]{};
bool kb_kpad_new[4]{};

void remote_read(int chan, KPADStatus *data, uint32_t n)
{
    if (chan < 0 || chan >= 4)
        return;
    Pointer &p = pointers[chan];
    const KPADStatus now = data[0];   // (the newest first)
    kb_kpad[chan] = now, kb_kpad_new[chan] = true;   // (the keyboard's, while it is up)
    if (kb_up) {   // the keyboard's alone: the game sees the remote idle
        for (uint32_t i = 0; i < n; i++) {
            const KPADStatus keep = data[i];
            data[i] = KPADStatus{};
            data[i].extensionType = keep.extensionType;
        }
        stick_x[chan] = stick_y[chan] = 0;
        return;
    }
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

    bool on = now.posValid > 0 && std::fabs(now.pos.x) <= 1.05f && std::fabs(now.pos.y) <= 1.05f;
    const uint32_t kDpad = WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT;
    if ((now.hold & kDpad & ~remote_held[chan]) && !p.held) {
        paused[chan] = true;
        paused_x[chan] = p.x, paused_y[chan] = p.y;
    }
    if (paused[chan] && on) {
        const float x = std::clamp((now.pos.x + 1.0f) * 0.5f, 0.0f, 1.0f) * float(view_w - 1);
        const float y = std::clamp((now.pos.y + 1.0f) * 0.5f, 0.0f, 1.0f) * float(view_h - 1);
        if (std::hypot(x - paused_x[chan], y - paused_y[chan]) > 12.0f)
            paused[chan] = false, p.on = false;   // (its motion sent below)
    }
    if (paused[chan])
        on = false;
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
    if (on) {
        const float x = std::clamp((now.pos.x + 1.0f) * 0.5f, 0.0f, 1.0f) * float(view_w - 1);
        const float y = std::clamp((now.pos.y + 1.0f) * 0.5f, 0.0f, 1.0f) * float(view_h - 1);
        const bool moved = !p.on || std::fabs(x - p.x) >= 1.0f || std::fabs(y - p.y) >= 1.0f;
        p.x = x, p.y = y;
        if (moved || held != p.held)
            pointer_owner = chan;
        if (pointer_owner == chan && moved)
            push_motion(x, y);
    }
    p.on = on;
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


// The system's keyboard (nn::swkbd). SDL's own is drawn by its renderer, which the game doesn't use (its
// video isn't started here): SDL_StartTextInput did nothing and no keyboard ever came up (a tester's
// report, 2026-12-20: "the virtual keyboard won't come up"). The game opens it here, it is worked out
// each frame with the GamePad's and the remotes' reads (taken from the game while it is up) and drawn
// over both screens; OK sends its text as the console's keyboards do: all of it at once, as it closes.
namespace {

nn::swkbd::RegionType system_region(nn::swkbd::LanguageType &language)
{
    language = nn::swkbd::LanguageType::English;
    UCHandle uc = UCOpen();
    if (uc >= 0) {
        alignas(64) UCSysConfig c{};
        std::strcpy(c.name, "cafe.language");
        c.access = 0x777;
        c.dataType = UC_DATATYPE_UNSIGNED_INT;
        uint32_t value = 1;
        c.dataSize = sizeof(value);
        c.data = &value;
        if (UCReadSysConfig(uc, 1, &c) == UC_ERROR_OK && value < 12)
            language = nn::swkbd::LanguageType(value);
        UCClose(uc);
    }
    nn::swkbd::RegionType region = nn::swkbd::RegionType::Europe;
    const int32_t mcp = MCP_Open();
    if (mcp >= 0) {
        alignas(64) MCPSysProdSettings settings{};
        if (MCP_GetSysProdSettings(mcp, &settings) == 0)
            switch (settings.product_area) {
            case MCP_REGION_JAPAN: region = nn::swkbd::RegionType::Japan; break;
            case MCP_REGION_USA: region = nn::swkbd::RegionType::USA; break;
            case MCP_REGION_CHINA: region = nn::swkbd::RegionType::China; break;
            case MCP_REGION_KOREA: region = nn::swkbd::RegionType::Korea; break;
            case MCP_REGION_TAIWAN: region = nn::swkbd::RegionType::Taiwan; break;
            default: break;
            }
        MCP_Close(mcp);
    }
    return region;
}

bool kb_make()
{
    if (kb_made || kb_failed)
        return kb_made;
    kb_failed = true;
    std::printf("keyboard: making it\n");
    std::fflush(stdout), fsync(fileno(stdout));
    kb_fs = static_cast<FSClient *>(MEMAllocFromDefaultHeapEx(sizeof(FSClient), 0x40));
    const uint32_t size = nn::swkbd::GetWorkMemorySize(0);
    kb_work = MEMAllocFromDefaultHeapEx(size, 0x40);
    if (!kb_fs || !kb_work) {
        std::printf("keyboard: no memory for it (%u bytes)\n", unsigned(size));
        return false;
    }
    FSAddClient(kb_fs, FS_ERROR_FLAG_ALL);
    std::printf("keyboard: %u bytes, file client added\n", unsigned(size));
    std::fflush(stdout), fsync(fileno(stdout));
    nn::swkbd::LanguageType language;
    nn::swkbd::CreateArg arg;
    arg.workMemory = kb_work;
    arg.regionType = system_region(language);
    std::printf("keyboard: region %d, language %d\n", int(arg.regionType), int(language));
    std::fflush(stdout), fsync(fileno(stdout));
    arg.fsClient = kb_fs;
    if (!nn::swkbd::Create(arg)) {
        std::printf("keyboard: nn::swkbd::Create failed\n");
        return false;
    }
    kb_made = true;
    kb_failed = false;
    std::printf("keyboard: made (%u bytes, region %d, language %d)\n", unsigned(size), int(arg.regionType), int(language));
    return true;
}

void kb_send(const char16_t *text)
{
    std::string utf8;
    for (const char16_t *c = text; c && *c; c++) {
        const uint32_t u = *c;
        if (u < 0x80)
            utf8 += char(u);
        else if (u < 0x800)
            utf8 += char(0xC0 | (u >> 6)), utf8 += char(0x80 | (u & 0x3F));
        else
            utf8 += char(0xE0 | (u >> 12)), utf8 += char(0x80 | ((u >> 6) & 0x3F)), utf8 += char(0x80 | (u & 0x3F));
    }
    SDL_Event e{};
    e.type = SDL_TEXTINPUT;
    size_t n = std::min(utf8.size(), sizeof(e.text.text) - 1);
    while (n > 0 && n < utf8.size() && (uint8_t(utf8[n]) & 0xC0) == 0x80)   // (not in the middle of a letter)
        n--;
    std::memcpy(e.text.text, utf8.data(), n);
    SDL_PushEvent(&e);
    std::printf("keyboard: OK, %d bytes sent\n", int(n));
}
} // namespace

void keyboard_show()
{
    if (kb_up || !kb_make())
        return;
    nn::swkbd::LanguageType language;
    system_region(language);
    nn::swkbd::AppearArg arg;
    arg.keyboardArg.configArg.languageType = language;
    arg.keyboardArg.configArg.controllerType = nn::swkbd::ControllerType::DrcGamepad;
    arg.keyboardArg.configArg.drawSysWiiPointer = true;
    arg.inputFormArg.maxTextLength = 31;
    kb_up = nn::swkbd::AppearInputForm(arg);
    kb_vpad_new = false;
    for (bool &k : kb_kpad_new)
        k = false;
    std::printf("keyboard: %s\n", kb_up ? "up" : "AppearInputForm failed");
}

void keyboard_hide()
{
    if (!kb_up)
        return;
    nn::swkbd::DisappearInputForm();
    kb_up = false;
    std::printf("keyboard: put away\n");
}

bool keyboard_shown() { return kb_up; }

void keyboard_pad(VPADStatus *buffers, int32_t n)
{
    kb_vpad = buffers[0], kb_vpad_new = true;
    // (The keyboard takes the touch in the screen's points: the raw reading missed its keys, the buttons alone
    // typed, the user 2026-12-20.)
    VPADGetTPCalibratedPoint(VPAD_CHAN_0, &kb_vpad.tpNormal, &buffers[0].tpNormal);
    if (!kb_up)
        return;
    for (int32_t i = 0; i < n; i++) {
        const VPADStatus keep = buffers[i];
        buffers[i] = VPADStatus{};
        buffers[i].battery = keep.battery;
    }
}

namespace {
// Each frame: the keyboard worked with the newest reads, OK or Cancel seen.
void keyboard_frame()
{
    if (!kb_made)
        return;
    nn::swkbd::ControllerInfo info;
    info.vpad = kb_vpad_new ? &kb_vpad : nullptr;
    for (int i = 0; i < 4; i++)
        info.kpad[i] = kb_kpad_new[i] ? &kb_kpad[i] : nullptr;
    kb_vpad_new = false;
    for (bool &k : kb_kpad_new)
        k = false;
    nn::swkbd::Calc(info);
    if (nn::swkbd::IsNeedCalcSubThreadFont())
        nn::swkbd::CalcSubThreadFont();
    if (nn::swkbd::IsNeedCalcSubThreadPredict())
        nn::swkbd::CalcSubThreadPredict();
    if (!kb_up)
        return;
    if (nn::swkbd::IsDecideOkButton(nullptr)) {
        kb_send(nn::swkbd::GetInputFormString());
        keyboard_hide();
    } else if (nn::swkbd::IsDecideCancelButton(nullptr)) {
        keyboard_hide();
    }
}

void keyboard_draw(bool tv)
{
    if (!kb_made || nn::swkbd::GetStateInputForm() == nn::swkbd::State::Hidden)
        return;
    if (tv)
        nn::swkbd::DrawTV();
    else
        nn::swkbd::DrawDRC();
}
} // namespace


// Debug: TS_FAKE_REMOTE="x,y[,button@seconds...]": a Wii Remote pointed at x,y of the view (960x544) with a
// hand's tremble, its buttons pressed for a moment at those times (plus, a, b, up, down, left, right, 1, 2,
// minus), its reads sent the real ones' way (where no remote reaches the game, as in Cemu).
void fake_remote()
{
    static const char *spec = std::getenv("TS_FAKE_REMOTE");
    if (!spec)
        return;
    static const OSTime started = OSGetTime();
    static float fx = 480, fy = 272;
    struct Press { uint32_t button; float at; };
    static std::vector<Press> presses;
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        std::sscanf(spec, "%f,%f", &fx, &fy);
        const std::string s(spec);
        size_t i = 0;
        for (int commas = 0; i < s.size() && commas < 2; i++)
            if (s[i] == ',')
                commas++;
        while (i < s.size()) {
            size_t j = s.find(',', i);
            if (j == std::string::npos)
                j = s.size();
            const std::string item = s.substr(i, j - i);
            const size_t at = item.find('@');
            if (at != std::string::npos) {
                const std::string name = item.substr(0, at);
                static const std::pair<const char *, uint32_t> names[] = {
                    { "plus", WPAD_BUTTON_PLUS }, { "minus", WPAD_BUTTON_MINUS }, { "a", WPAD_BUTTON_A },
                    { "b", WPAD_BUTTON_B }, { "up", WPAD_BUTTON_UP }, { "down", WPAD_BUTTON_DOWN },
                    { "left", WPAD_BUTTON_LEFT }, { "right", WPAD_BUTTON_RIGHT }, { "1", WPAD_BUTTON_1 },
                    { "2", WPAD_BUTTON_2 } };
                for (const auto &[n, b] : names)
                    if (name == n)
                        presses.push_back({ b, float(std::atof(item.c_str() + at + 1)) });
            }
            i = j + 1;
        }
    }
    const float t = float(OSTicksToMilliseconds(OSGetTime() - started)) / 1000.0f;
    KPADStatus st{};
    st.extensionType = WPAD_EXT_CORE;
    st.posValid = 1;
    static int frame = 0;
    frame++;
    const float x = fx + 1.5f * std::sin(frame * 0.7f), y = fy + 1.5f * std::cos(frame * 0.9f);
    st.pos.x = x / float(view_w - 1) * 2.0f - 1.0f;
    st.pos.y = y / float(view_h - 1) * 2.0f - 1.0f;
    for (const Press &p : presses)
        if (t >= p.at && t < p.at + 0.15f)
            st.hold |= p.button;
    remote_read(0, &st, 1);
}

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
    ts::gx2gl::overlay = keyboard_draw;   // (the system keyboard, over each screen)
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
    if (running) {
        // Debug: TS_WIIU_KEYBOARD_AT=<s>: the system keyboard opened that many seconds in.
        static const char *kb_at = std::getenv("TS_WIIU_KEYBOARD_AT");
        static const OSTime kb_started = OSGetTime();
        static bool kb_tried = false;
        if (kb_at && !kb_tried && OSTicksToSeconds(OSGetTime() - kb_started) >= std::atoi(kb_at))
            kb_tried = true, keyboard_show();
        fake_remote();
        keyboard_frame();
        ts::gx2gl::present();
    }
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
// The GamePad's reads (SDL's): the system keyboard's too, and while it is up the game sees the GamePad idle.
int32_t __real_VPADRead(VPADChan chan, VPADStatus *buffers, uint32_t count, VPADReadError *error);
int32_t __wrap_VPADRead(VPADChan chan, VPADStatus *buffers, uint32_t count, VPADReadError *error)
{
    VPADReadError err = VPAD_READ_SUCCESS;
    const int32_t n = __real_VPADRead(chan, buffers, count, &err);
    if (error)
        *error = err;
    if (n > 0 && err == VPAD_READ_SUCCESS && chan == VPAD_CHAN_0)
        ts::wiiu::keyboard_pad(buffers, n);
    return n;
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

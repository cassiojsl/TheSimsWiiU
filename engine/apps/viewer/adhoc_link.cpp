// Ad hoc Share's link: see adhoc_link.h. The calls and their order are vitaQuake's (its
// sys_psp2.c, menu.c, net_adhoc_psp2.c); the parcel (numbered datagrams, acknowledged, sent again)
// is the experiment's (adhoc_test.cpp: 600 KB in 0.94 s, every byte right, 2026-11-11).
#if defined(__vita__)
#include "adhoc_link.h"

#include "core/log_sink.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/netcheck_dialog.h>
#include <psp2/pspnet_adhoc.h>
#include <psp2/pspnet_adhocctl.h>
#include <psp2/sysmodule.h>
#include <vitaGL.h>

namespace adhoc {
namespace {

constexpr int kPort = 0x3A5;
constexpr int kDatagram = 1200;                  // (under SCE_NET_ADHOC_PDP_MFS, 1444: one frame each)
constexpr int kHead = 12;                        // a data datagram's: "TSFD", its number, its attempt
constexpr int kData = kDatagram - kHead;
constexpr int kWindow = 16;                      // datagrams in the air (19 KB: the socket holds 32)
constexpr uint32_t kChecked = 0x80000000u;       // in the last acknowledgement: all here, the hash right
constexpr uint32_t kWrong = 0x40000000u;         // all here, the hash wrong
constexpr double kLost = 10;                     // seconds of silence that end a transfer

bool g_started = false;   // the libraries are up (leave takes them down)
int g_socket = 0;
SceNetEtherAddr g_me, g_other;
bool g_found = false;
int g_callback = -1;                    // the netctl ad hoc callback's id (join registers it, leave takes it away)
volatile bool g_disconnected = false;   // the Vita said the disconnect asked for is finished
char g_router[16] = "";                 // the router's address while the Vita was on its Wi-Fi (ask_for_internet tries it)

// netctl's ad hoc events (CTR: High Octane's NATIVE_ADHOC_NETCTL_EVENT_DISCONNECT_REQ_FINISHED).
constexpr int kDisconnectFinished = 2;
void on_adhoc_event(int event, void *)
{
    if (event == kDisconnectFinished)
        g_disconnected = true;
}

void say(const char *format, ...)
{
    char line[400];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    std::printf("adhoc: %s\n", line);
    ts::log_flush();
}

uint64_t now_us() { return sceKernelGetProcessTimeWide(); }
double since(uint64_t start) { return double(now_us() - start) / 1e6; }
void nap(unsigned ms) { sceKernelDelayThread(ms * 1000); }
bool would_block(int result) { return unsigned(result) == unsigned(SCE_ERROR_NET_ADHOC_WOULD_BLOCK); }

uint32_t hash_of(const uint8_t *data, size_t size)
{
    uint32_t h = 2166136261u;   // FNV-1a
    for (size_t i = 0; i < size; i++)
        h = (h ^ data[i]) * 16777619u;
    return h;
}

// A word between the two: its kind, two values and the attempt it belongs to (a number the sender
// picks for each send: a new try is never taken for the old one, nor a late word of the old one
// for the new).
struct Message {
    char tag[4];
    uint32_t a, b, attempt;
};
bool is(const void *m, const char *tag) { return std::memcmp(m, tag, 4) == 0; }

int send_bytes(const SceNetEtherAddr &to, const void *data, int size)
{
    int sent = 0;
    for (int tries = 0; tries < 250; ++tries) {   // (half a second for room in the socket)
        sent = sceNetAdhocPdpSend(g_socket, &to, kPort, data, size, 0, SCE_NET_ADHOC_F_NONBLOCK);
        if (!would_block(sent))
            break;
        nap(2);
    }
    return sent;
}

int send_word(const SceNetEtherAddr &to, const char *tag, uint32_t a = 0, uint32_t b = 0, uint32_t attempt = 0)
{
    Message m;
    std::memcpy(m.tag, tag, 4);
    m.a = a;
    m.b = b;
    m.attempt = attempt;
    return send_bytes(to, &m, sizeof m);
}

// One datagram, looked for during `wait_ms`; its length, 0 when none came.
int take(SceNetEtherAddr *from, void *buffer, int size, unsigned wait_ms)
{
    const uint64_t start = now_us();
    for (;;) {
        SceUShort16 port = 0;
        int length = size;
        const int got = sceNetAdhocPdpRecv(g_socket, from, &port, buffer, &length, 0, SCE_NET_ADHOC_F_NONBLOCK);
        if (got >= 0 && length > 0)
            return length;
        if (now_us() - start >= uint64_t(wait_ms) * 1000)
            return 0;
        nap(2);
    }
}

bool same(const SceNetEtherAddr &a, const SceNetEtherAddr &b) { return std::memcmp(a.data, b.data, 6) == 0; }

// Called off: the other Vita told (several times: a datagram may be lost), with the attempt it is
// the end of: the ones left over reach the other after it has stopped, and must not end its next
// try (they did: the receiver gave up two more tries in a row at once, 2026-11-11).
void call_off(uint32_t attempt)
{
    for (int i = 0; i < 5; i++) {
        send_word(g_other, "TSCA", 0, 0, attempt);
        nap(20);
    }
}

}   // namespace

bool join(double limit_s, const std::function<void()> &draw, const Progress &tick, std::string &error)
{
    g_found = false;
    g_socket = 0;
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    const int module = sceSysmoduleLoadModule(SCE_SYSMODULE_PSPNET_ADHOC);
    static char memory[256 * 1024];
    SceNetInitParam net{ memory, int(sizeof memory), 0 };
    sceNetInit(&net);   // (busy: started already, by the remote)
    sceNetCtlInit();
    // The dialog needs the application utility library (without it: 80100601 after a 29 s search).
    SceAppUtilInitParam app_init;
    SceAppUtilBootParam app_boot;
    std::memset(&app_init, 0, sizeof app_init);
    std::memset(&app_boot, 0, sizeof app_boot);
    sceAppUtilInit(&app_init, &app_boot);
    const int started = sceNetAdhocInit();
    SceNetAdhocctlAdhocId id;
    std::memset(&id, 0, sizeof id);
    id.type = SCE_NET_ADHOCCTL_ADHOCTYPE_RESERVED;
    std::memcpy(id.data, "SIMS00001", SCE_NET_ADHOCCTL_ADHOCID_LEN);
    const int control = sceNetAdhocctlInit(&id);
    g_started = true;
    // While the Vita is still on its Wi-Fi: its router's address (for asking for the network again
    // after), and the callback that says when a disconnect from ad hoc has finished.
    SceNetCtlInfo info;
    std::memset(&info, 0, sizeof info);
    g_router[0] = '\0';
    if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_DEFAULT_ROUTE, &info) >= 0)
        std::snprintf(g_router, sizeof g_router, "%s", info.default_route);
    g_callback = -1;
    const int registered = sceNetCtlAdhocRegisterCallback(on_adhoc_event, nullptr, &g_callback);
    say("join: module %08x, adhoc %08x, adhocctl %08x, callback %08x, the router %s", unsigned(module), unsigned(started),
        unsigned(control), unsigned(registered), g_router[0] ? g_router : "unknown");

    SceNetCheckDialogParam param;
    sceNetCheckDialogParamInit(&param);
    static SceNetAdhocctlGroupName group;
    std::memset(group.data, 0, sizeof group.data);
    param.groupName = &group;
    std::memcpy(param.npCommunicationId.data, "SIMS00001", 9);
    param.npCommunicationId.term = '\0';
    param.npCommunicationId.num = 0;
    param.mode = SCE_NETCHECK_DIALOG_MODE_PSP_ADHOC_CONN;
    param.timeoutUs = 0;
    const int init = sceNetCheckDialogInit(&param);
    if (init < 0) {
        char text[64];
        std::snprintf(text, sizeof text, "the ad hoc dialog would not open (%08x)", unsigned(init));
        error = text;
        return false;
    }
    const uint64_t start = now_us();
    bool aborted = false;
    while (sceNetCheckDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED) {
        const bool stop = tick && tick(0, 0) != Step::Go;
        if (!aborted && (stop || since(start) > limit_s)) {
            sceNetCheckDialogAbort();
            aborted = true;
        }
        if (since(start) > limit_s + 15)
            break;
        if (draw) {
            draw();   // (our frame under the dialog)
        } else {
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        vglSwapBuffers(GL_TRUE);
    }
    SceNetCheckDialogResult result;
    std::memset(&result, 0, sizeof result);
    sceNetCheckDialogGetResult(&result);
    sceNetCheckDialogTerm();
    for (int i = 0; i < 3; ++i) {   // (the dialog's last frames off the screen)
        if (draw)
            draw();
        else
            glClear(GL_COLOR_BUFFER_BIT);
        vglSwapBuffers(GL_FALSE);
    }
    say("join: the dialog's result %08x after %.1f s%s", unsigned(result.result), since(start), aborted ? ", aborted" : "");
    if (aborted || result.result != SCE_COMMON_DIALOG_RESULT_OK) {
        error = result.result == SCE_COMMON_DIALOG_RESULT_USER_CANCELED ? "ad hoc mode was not switched on"
                : aborted                                                ? "ad hoc mode took too long to start"
                                                                         : "ad hoc mode could not be started";
        return false;
    }
    std::memset(&g_me, 0, sizeof g_me);
    sceNetAdhocctlGetEtherAddr(&g_me);
    g_socket = sceNetAdhocPdpCreate(&g_me, kPort, 0x8000, 0);
    if (g_socket <= 0) {
        char text[64];
        std::snprintf(text, sizeof text, "no ad hoc socket (%08x)", unsigned(g_socket));
        error = text;
        g_socket = 0;
        return false;
    }
    return true;
}

void leave()
{
    if (!g_started)
        return;
    if (g_socket > 0)
        sceNetAdhocPdpDelete(g_socket, 0);
    g_socket = 0;
    g_found = false;
    // Out of ad hoc as CTR: High Octane goes (platform/native_adhoc.c: "when an AdHoc connection is
    // interrupted, the console will automatically return in Internet mode"): the Vita is asked to
    // disconnect from ad hoc, its word that the disconnect has finished is waited for
    // (sceNetCtlCheckCallback runs the callback), and only then are the libraries ended. Ended at
    // once, as ours were (and vitaQuake's are), the Vita stayed in ad hoc mode: the next join took
    // a second with no question asked, and the Wi-Fi never came back (the user's test, 2026-11-11:
    // "when the share is complete it should turn off Adhoc").
    int before = -1, after = -1, dropped = 0;
    sceNetCtlAdhocGetState(&before);
    g_disconnected = false;
    const uint64_t asked = now_us();
    if (before != SCE_NETCTL_STATE_DISCONNECTED) {
        dropped = sceNetCtlAdhocDisconnect();
        while (dropped >= 0 && since(asked) < 10) {
            sceNetCtlCheckCallback();
            int state = -1;
            sceNetCtlAdhocGetState(&state);
            if (g_disconnected || (state == SCE_NETCTL_STATE_DISCONNECTED && since(asked) > 1))
                break;
            nap(50);
        }
    }
    const double waited = since(asked);
    if (g_callback >= 0)
        sceNetCtlAdhocUnregisterCallback(g_callback);
    g_callback = -1;
    const int control = sceNetAdhocctlTerm();
    const int ended = sceNetAdhocTerm();
    sceNetCtlAdhocGetState(&after);
    sceSysmoduleUnloadModule(SCE_SYSMODULE_PSPNET_ADHOC);
    g_started = false;
    say("left: the console's ad hoc state %d, disconnect %08x %s after %.1f s, adhocctl %08x, adhoc %08x, ad hoc state %d after, internet state %d",
        before, unsigned(dropped), g_disconnected ? "finished" : "not said finished", waited, unsigned(control), unsigned(ended), after,
        internet_state());
}

// The network asked for from the game, as any program's use of it asks: a connection begun to the
// Vita's own router (nothing beyond it), not waited for. A Vita off its Wi-Fi goes back to it when
// a program wants the network (CTR: High Octane asks by refreshing its leaderboard, every two
// seconds until the connection's state is connected). False: no router known.
bool ask_for_internet()
{
    static int s = -1;
    if (s >= 0)
        sceNetSocketClose(s);
    s = -1;
    if (!g_router[0])
        return false;
    s = sceNetSocket("ts_back_online", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
    if (s < 0)
        return false;
    int on = 1;
    sceNetSetsockopt(s, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &on, sizeof on);
    SceNetSockaddrIn to;
    std::memset(&to, 0, sizeof to);
    to.sin_family = SCE_NET_AF_INET;
    to.sin_port = sceNetHtons(80);
    sceNetInetPton(SCE_NET_AF_INET, g_router, &to.sin_addr);
    const int begun = sceNetConnect(s, reinterpret_cast<SceNetSockaddr *>(&to), sizeof to);
    say("asked for the network (a connection to the router %s): %08x, internet state %d", g_router, unsigned(begun), internet_state());
    return true;
}

int internet_state()
{
    int state = -1;
    return sceNetCtlInetGetState(&state) < 0 ? -1 : state;
}

void tell(bool yes, uint32_t token, uint32_t extra)
{
    if (!g_found)
        return;
    for (int i = 0; i < 5; i++) {
        send_word(g_other, yes ? "TSYE" : "TSNO", token, yes ? extra : 0);
        nap(20);
    }
}

bool answer(double limit_s, const Progress &tick, uint32_t token, bool &yes, std::string &error, uint32_t *extra)
{
    if (!g_found) {
        error = "nobody to hear from";
        return false;
    }
    const uint64_t start = now_us();
    while (since(start) < limit_s) {
        const Step step = tick ? tick(0, 0) : Step::Go;
        if (step != Step::Go) {
            if (step == Step::Cancel)
                call_off(0);
            error = "the transfer was called off";
            return false;
        }
        Message m;
        SceNetEtherAddr from;
        if (take(&from, &m, sizeof m, 30) != int(sizeof m) || !same(from, g_other))
            continue;
        if ((is(&m, "TSYE") || is(&m, "TSNO")) && m.a == token) {   // (this offer's: an earlier share's answers are still about)
            yes = is(&m, "TSYE");
            if (extra)
                *extra = yes ? m.b : 0;
            return true;
        }
        if (is(&m, "TSCA") && m.attempt == 0) {
            error = "the other PlayStation Vita called it off";
            return false;
        }
    }
    error = "the other PlayStation Vita did not answer";
    return false;
}

bool find(bool sender, uint32_t build, double limit_s, const Progress &tick, uint32_t &other_build, std::string &error)
{
    if (g_socket <= 0) {
        error = "ad hoc mode is not on";
        return false;
    }
    const SceNetEtherAddr everyone = { { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff } };
    // (A share after another without leaving ad hoc: what the last one's words left in the socket goes first.)
    {
        static uint8_t stale[kDatagram + 64];
        SceNetEtherAddr from;
        for (int i = 0; i < 400 && take(&from, stale, sizeof stale, 0) > 0; i++) {
        }
    }
    const uint64_t start = now_us();
    uint64_t called = 0;
    while (since(start) < limit_s) {
        if (tick && tick(0, 0) != Step::Go) {
            error = "called off";
            return false;
        }
        if (!sender && now_us() - called > 250000) {   // the receiver calls: to everyone, and to a peer the library lists
            called = now_us();
            send_word(everyone, "TSHI", build);
            static SceNetAdhocctlPeerInfo peers[8];
            int size = sizeof peers;
            if (sceNetAdhocctlGetPeerList(&size, peers) >= 0 && size >= int(sizeof peers[0]))
                send_word(peers[0].macAddr, "TSHI", build);
        }
        Message m;
        SceNetEtherAddr from;
        if (take(&from, &m, sizeof m, 40) != int(sizeof m))
            continue;
        if (sender && is(&m, "TSHI")) {
            g_other = from;
            other_build = m.a;
            for (int i = 0; i < 5; i++)
                send_word(g_other, "TSHO", build);
            g_found = true;
            say("find: a receiver (build %u) called after %.1f s", m.a, since(start));
            return true;
        }
        if (!sender && is(&m, "TSHO")) {
            g_other = from;
            other_build = m.a;
            g_found = true;
            say("find: the sender (build %u) answered after %.1f s", m.a, since(start));
            return true;
        }
    }
    error = "no other PlayStation Vita was found nearby";
    return false;
}

bool send(const std::vector<uint8_t> &package, const Progress &progress, std::string &error)
{
    if (!g_found || package.empty()) {
        error = "nobody to send to";
        return false;
    }
    const uint32_t size = uint32_t(package.size()), count = (size + kData - 1) / kData;
    const uint32_t hash = hash_of(package.data(), package.size());
    static uint32_t attempts = 0;
    const uint32_t attempt = (uint32_t(now_us()) << 8) | (++attempts & 0xff);
    auto asked = [&](uint32_t done) {   // the caller's word; false: stop (the other told, or not)
        const Step step = progress ? progress(size_t(done) * kData > size ? size : size_t(done) * kData, size) : Step::Go;
        if (step == Step::Cancel) {
            call_off(attempt);
            error = "the transfer was called off";
        } else if (step == Step::Drop) {
            error = "the transfer was dropped";
        }
        return step == Step::Go;
    };
    // The offer (the size and the hash), until the receiver says it is listening.
    const uint64_t start = now_us();
    uint64_t offered = 0;
    bool taken = false;
    while (!taken) {
        if (!asked(0))
            return false;
        if (since(start) > 30) {
            error = "the other PlayStation Vita did not answer";
            return false;
        }
        if (now_us() - offered > 100000) {
            offered = now_us();
            send_word(g_other, "TSOF", size, hash, attempt);
        }
        Message m;
        SceNetEtherAddr from;
        if (take(&from, &m, sizeof m, 20) == int(sizeof m) && same(from, g_other)) {
            if (is(&m, "TSCA") && (m.attempt == attempt || m.attempt == 0)) {
                error = "the other PlayStation Vita called it off";
                return false;
            }
            taken = is(&m, "TSFA") && m.a == 0 && m.attempt == attempt;
        }
    }
    static uint8_t packet[kDatagram];
    uint32_t base = 0, next = 0, verdict = 0, sent = 0, again = 0;
    const uint64_t begun = now_us();
    uint64_t moved = now_us(), heard = now_us();
    while (!(verdict & (kChecked | kWrong))) {
        if (!asked(base))
            return false;
        while (next < count && next < base + kWindow) {
            const uint32_t at = next * kData, length = std::min(uint32_t(kData), size - at);
            std::memcpy(packet, "TSFD", 4);
            std::memcpy(packet + 4, &next, 4);
            std::memcpy(packet + 8, &attempt, 4);
            std::memcpy(packet + kHead, package.data() + at, length);
            if (send_bytes(g_other, packet, int(kHead + length)) < 0)
                break;
            ++next;
            ++sent;
        }
        Message m;
        SceNetEtherAddr from;
        while (take(&from, &m, sizeof m, 1) == int(sizeof m)) {
            if (!same(from, g_other))
                continue;
            if (is(&m, "TSCA") && (m.attempt == attempt || m.attempt == 0)) {
                error = "the other PlayStation Vita called it off";
                return false;
            }
            if (!is(&m, "TSFA") || m.attempt != attempt)
                continue;
            heard = now_us();
            if (m.a > base) {
                base = m.a;
                moved = now_us();
            }
            if (m.a >= count)
                verdict = m.b;
        }
        if (base < count && since(moved) > 0.15 && since(heard) > 0.05) {   // (lost on the way: from there again)
            again += next - base;
            next = base;
            heard = now_us();
            if (since(moved) > kLost) {
                error = "the connection was lost";
                return false;
            }
        }
        if (base >= count && since(moved) > kLost) {
            error = "the other PlayStation Vita did not confirm";
            return false;
        }
    }
    say("send: %u KB in %.2f s (%.0f KB/s): %u datagrams, %u of them sent again; the receiver: %s", size / 1024, since(begun),
        size / 1024 / std::max(0.001, since(begun)), sent, again, (verdict & kChecked) ? "whole" : "NOT WHOLE");
    if (!(verdict & kChecked)) {
        error = "the package did not arrive whole";
        return false;
    }
    return true;
}

bool receive(std::vector<uint8_t> &package, double wait_s, const Progress &progress, std::string &error)
{
    package.clear();
    if (!g_found) {
        error = "nobody to receive from";
        return false;
    }
    static uint8_t packet[kDatagram + 64];
    uint32_t size = 0, hash = 0, count = 0, expected = 0, unsaid = 0, repeats = 0, attempt = 0;
    const uint64_t start = now_us();
    uint64_t begun = 0, heard = now_us(), said = 0;
    auto asked = [&]() {
        const Step step = progress ? progress(std::min(size_t(expected) * kData, size_t(size)), size) : Step::Go;
        if (step == Step::Cancel) {
            call_off(attempt);
            error = "the transfer was called off";
        } else if (step == Step::Drop) {
            error = "the transfer was dropped";
        }
        return step == Step::Go;
    };
    for (;;) {
        if (!asked())
            return false;
        SceNetEtherAddr from;
        const int length = take(&from, packet, sizeof packet, 5);
        if (length > 0 && same(from, g_other)) {
            heard = now_us();
            if (length == int(sizeof(Message)) && is(packet, "TSCA")) {
                Message m;
                std::memcpy(&m, packet, sizeof m);
                if (count && m.attempt == attempt) {
                    error = "the other PlayStation Vita called it off";
                    return false;
                }
            }
            if (length == int(sizeof(Message)) && is(packet, "TSOF")) {   // the offer (again: our answer was lost, or a new one after a failed try)
                Message m;
                std::memcpy(&m, packet, sizeof m);
                if (!count || m.attempt != attempt) {   // (a new try: from its beginning)
                    attempt = m.attempt;
                    size = m.a;
                    hash = m.b;
                    if (size == 0 || size > (16u << 20)) {
                        error = "the package offered is too big";
                        call_off(attempt);
                        return false;
                    }
                    count = (size + kData - 1) / kData;
                    expected = 0;
                    package.assign(size, 0);
                    begun = now_us();
                }
                if (expected == 0)
                    send_word(g_other, "TSFA", 0, 0, attempt);
            } else if (count && length >= kHead && is(packet, "TSFD")) {
                uint32_t number = 0, of = 0;
                std::memcpy(&number, packet + 4, 4);
                std::memcpy(&of, packet + 8, 4);
                if (of != attempt) {
                    // (an earlier try's, still on its way)
                } else if (number == expected && size_t(expected) * kData + size_t(length - kHead) <= size) {
                    std::memcpy(package.data() + size_t(expected) * kData, packet + kHead, size_t(length - kHead));
                    ++expected;
                } else {
                    ++repeats;   // (after a lost one, or sent twice)
                }
                ++unsaid;
            }
        }
        if (count && expected >= count)
            break;
        if (count && expected > 0 && (unsaid >= 8 || (length == 0 && unsaid > 0) || now_us() - said > 100000)) {
            send_word(g_other, "TSFA", expected, 0, attempt);
            unsaid = 0;
            said = now_us();
        }
        if (!count && since(start) > wait_s) {
            error = "nothing was offered";
            return false;
        }
        if (count && since(heard) > kLost) {
            error = "the connection was lost";
            package.clear();
            return false;
        }
    }
    const bool whole = hash_of(package.data(), package.size()) == hash;
    say("receive: %u KB in %.2f s (%.0f KB/s), %u repeats, the hash %s", size / 1024, since(begun),
        size / 1024 / std::max(0.001, since(begun)), repeats, whole ? "right" : "WRONG");
    for (int i = 0; i < 10; ++i) {
        send_word(g_other, "TSFA", count, whole ? kChecked : kWrong, attempt);
        nap(20);
    }
    if (!whole) {
        error = "the package did not arrive whole";
        package.clear();
        return false;
    }
    return true;
}

}   // namespace adhoc

#else
// The PC's stand-in, for trying the screens (no ad hoc there): each step takes a second or two,
// asking the caller's callback as the real one does; what is "sent" is written beside
// TS_SHARE_FILE (<file>.1, <file>.2, ... in the order sent) and "received" from there in the same
// order; the answer to an offer is TS_SHARE_ANSWER ("no": declined), else yes.
#include "adhoc_link.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace adhoc {
namespace {

int g_sent = 0, g_received = 0;

std::string file_of(int n)
{
    const char *named = std::getenv("TS_SHARE_FILE");
    return std::string(named && *named ? named : "shared.tslot") + "." + std::to_string(n);
}

// `seconds` in steps, the callback asked at each: false when it stops it.
bool spend(double seconds, const Progress &tick, size_t total, std::string &error)
{
    const int steps = int(seconds * 30);
    for (int i = 0; i <= steps; i++) {
        const Step step = tick ? tick(total ? total * size_t(i) / size_t(steps ? steps : 1) : 0, total) : Step::Go;
        if (step != Step::Go) {
            error = step == Step::Cancel ? "the transfer was called off" : "the transfer was dropped";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(33));
    }
    return true;
}

}   // namespace

bool join(double, const std::function<void()> &, const Progress &tick, std::string &error)
{
    g_sent = g_received = 0;
    if (std::getenv("TS_SHARE_NO_ADHOC")) {
        error = "ad hoc mode was not switched on";
        return false;
    }
    std::printf("adhoc (stand-in): joined\n");
    return spend(1.0, tick, 0, error);
}

void leave() { std::printf("adhoc (stand-in): left\n"); }
int internet_state() { return 3; }
bool ask_for_internet() { return false; }

bool find(bool, uint32_t build, double, const Progress &tick, uint32_t &other_build, std::string &error)
{
    other_build = std::getenv("TS_SHARE_OTHER_BUILD") ? uint32_t(std::atoi(std::getenv("TS_SHARE_OTHER_BUILD"))) : build;
    return spend(1.0, tick, 0, error);
}

bool send(const std::vector<uint8_t> &package, const Progress &progress, std::string &error)
{
    if (!spend(package.size() > 100000 ? 2.0 : 0.3, progress, package.size(), error))
        return false;
    const std::string path = file_of(++g_sent);
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) {
        error = "the stand-in can't write " + path;
        return false;
    }
    std::fwrite(package.data(), 1, package.size(), f);
    std::fclose(f);
    std::printf("adhoc (stand-in): sent %u bytes as %s\n", unsigned(package.size()), path.c_str());
    return true;
}

bool receive(std::vector<uint8_t> &package, double, const Progress &progress, std::string &error)
{
    const std::string path = file_of(++g_received);
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) {
        error = "nothing was offered";
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    package.resize(size_t(std::ftell(f)));
    std::fseek(f, 0, SEEK_SET);
    const bool whole = std::fread(package.data(), 1, package.size(), f) == package.size();
    std::fclose(f);
    if (!whole || !spend(package.size() > 100000 ? 2.0 : 0.3, progress, package.size(), error)) {
        package.clear();
        if (!whole)
            error = "the stand-in can't read " + path;
        return false;
    }
    std::printf("adhoc (stand-in): received %u bytes from %s\n", unsigned(package.size()), path.c_str());
    return true;
}

void tell(bool yes, uint32_t, uint32_t extra)
{
    std::printf("adhoc (stand-in): the answer is %s%s\n", yes ? "yes" : "no", yes && extra ? ", with its custom content" : "");
}

// (The stand-in's sender: TS_SHARE_ANSWER=no; TS_SHARE_WANT=<mask, hex>: the packs the other asked for.)
bool answer(double, const Progress &tick, uint32_t, bool &yes, std::string &error, uint32_t *extra)
{
    const char *said = std::getenv("TS_SHARE_ANSWER");
    yes = !(said && std::string(said) == "no");
    if (extra)
        *extra = yes && std::getenv("TS_SHARE_WANT") ? uint32_t(std::strtoul(std::getenv("TS_SHARE_WANT"), nullptr, 16)) : 0;
    return spend(1.0, tick, 0, error);
}

}   // namespace adhoc
#endif

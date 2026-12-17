// The ad hoc experiment: see adhoc_test.h. The calls and their order are vitaQuake's (its
// source/sys_psp2.c, menu.c, net_adhoc_psp2.c): the PSP-style ad hoc libraries, joined through
// the system's network check dialog, then PDP datagrams to the other console's MAC address.
// The PTP (stream) half is ours: no homebrew read uses it.
#if defined(__vita__) && !defined(TS_PUBLIC)
#include "adhoc_test.h"

#include "core/log_sink.h"

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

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

namespace adhoc_test {
namespace {

constexpr int kPdpPort = 0x3A1;   // the datagrams (hello, the counted ones, the reports)
constexpr int kPtpPort = 0x3A2;   // the host's listening stream port
constexpr int kDatagram = 1200;   // (under SCE_NET_ADHOC_PDP_MFS, 1444: one frame each)
constexpr int kDatagrams = 512;

void say(const char *format, ...)
{
    char line[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof line, format, args);
    va_end(args);
    std::printf("adhoc: %s\n", line);
    ts::log_flush();
}

uint64_t now_us() { return sceKernelGetProcessTimeWide(); }
double seconds_since(uint64_t start) { return double(now_us() - start) / 1e6; }
void nap(unsigned ms) { sceKernelDelayThread(ms * 1000); }

std::string mac_text(const SceNetEtherAddr &a)
{
    char text[24];
    std::snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", a.data[0], a.data[1], a.data[2], a.data[3],
                  a.data[4], a.data[5]);
    return text;
}

int env_int(const char *name, int otherwise)
{
    const char *value = std::getenv(name);
    return value && *value ? std::atoi(value) : otherwise;
}

// The file's bytes: the same on both Vitas, so the guest can check every one.
uint8_t pattern(uint32_t i) { return uint8_t((i * 2654435761u) >> 13); }

int peers(SceNetEtherAddr *first, bool tell);

// What the ad hoc control library and the system say of the connection, in a line: said during
// the dialog whenever it changes (the dialog itself can't be seen from the PC: the Vita has left
// the Wi-Fi by then).
std::string situation()
{
    SceNetAdhocctlParameter where;
    std::memset(&where, 0, sizeof where);
    const int parameter = sceNetAdhocctlGetParameter(&where);
    int state = -1;
    sceNetCtlInetGetState(&state);
    char text[200];
    std::snprintf(text, sizeof text, "parameter %08x channel %d group '%.8s' bssid %02x:%02x:%02x:%02x:%02x:%02x, %d peer(s), internet %d",
                  unsigned(parameter), where.channel, reinterpret_cast<const char *>(where.groupName.data), where.bssid.data[0],
                  where.bssid.data[1], where.bssid.data[2], where.bssid.data[3], where.bssid.data[4], where.bssid.data[5],
                  peers(nullptr, false), state);
    return text;
}

// The system's dialog, drawn over our (black) frames until it finishes; aborted after `limit`.
bool dialog(int mode, const char *group, double limit)
{
    SceNetCheckDialogParam param;
    sceNetCheckDialogParamInit(&param);
    static SceNetAdhocctlGroupName name;
    std::memset(name.data, 0, sizeof name.data);
    if (group)
        std::memcpy(name.data, group, std::min(std::strlen(group), sizeof name.data));
    param.groupName = &name;
    const char *id = std::getenv("TS_ADHOC_ID") ? std::getenv("TS_ADHOC_ID") : "SIMS00001";
    std::memset(param.npCommunicationId.data, 0, sizeof param.npCommunicationId.data);
    std::memcpy(param.npCommunicationId.data, id, std::min(std::strlen(id), size_t(9)));
    param.npCommunicationId.term = '\0';
    param.npCommunicationId.num = 0;
    param.mode = mode;
    param.timeoutUs = 0;
    const int init = sceNetCheckDialogInit(&param);
    say("dialog: mode %d, group '%s': init %08x", mode, group ? group : "", unsigned(init));
    if (init < 0)
        return false;
    const uint64_t start = now_us();
    bool aborted = false;
    int last = -1;
    std::string was;
    uint64_t looked = 0;
    for (;;) {
        if (now_us() - looked > 1000000) {
            looked = now_us();
            const std::string now = situation();
            if (now != was) {
                say("dialog: at %.1f s: %s", seconds_since(start), now.c_str());
                was = now;
            }
        }
        const int status = int(sceNetCheckDialogGetStatus());
        if (status != last) {
            say("dialog: status %d at %.1f s", status, seconds_since(start));
            last = status;
        }
        if (status == SCE_COMMON_DIALOG_STATUS_FINISHED)
            break;
        if (!aborted && seconds_since(start) > limit) {
            say("dialog: not finished after %.0f s: abort %08x", limit, unsigned(sceNetCheckDialogAbort()));
            aborted = true;
        }
        if (seconds_since(start) > limit + 15) {
            say("dialog: would not end");
            break;
        }
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        vglSwapBuffers(GL_TRUE);
    }
    SceNetCheckDialogResult result;
    std::memset(&result, 0, sizeof result);
    const int got = sceNetCheckDialogGetResult(&result);
    say("dialog: result %08x (get %08x) after %.1f s%s", unsigned(result.result), unsigned(got), seconds_since(start),
        aborted ? ", aborted" : "");
    say("dialog: term %08x", unsigned(sceNetCheckDialogTerm()));
    for (int i = 0; i < 3; ++i) {   // (the dialog's last frames off the screen)
        glClear(GL_COLOR_BUFFER_BIT);
        vglSwapBuffers(GL_FALSE);
    }
    return got >= 0 && result.result == SCE_COMMON_DIALOG_RESULT_OK && !aborted;
}

// The other consoles the ad hoc control library knows of; the first one's address in `first`.
int peers(SceNetEtherAddr *first, bool tell)
{
    static SceNetAdhocctlPeerInfo list[8];
    int size = sizeof list;
    const int got = sceNetAdhocctlGetPeerList(&size, list);
    if (got < 0) {
        if (tell)
            say("peers: %08x", unsigned(got));
        return 0;
    }
    const int count = size / int(sizeof list[0]);
    for (int i = 0; i < count; ++i) {
        if (tell)
            say("peer %d: %s '%.32s'", i, mac_text(list[i].macAddr).c_str(), reinterpret_cast<const char *>(list[i].nickname.data));
        if (i == 0 && first)
            *first = list[i].macAddr;
    }
    return count;
}

struct Message {
    char tag[4];
    uint32_t a, b;
};

bool is(const Message &m, const char *tag) { return std::memcmp(m.tag, tag, 4) == 0; }

// Never the blocking calls: a blocking receive with a timeout and nothing to read never came back
// (both Vitas stood there until closed by hand, 2026-11-11). vitaQuake's are all non-blocking.
bool would_block(int result) { return unsigned(result) == unsigned(SCE_ERROR_NET_ADHOC_WOULD_BLOCK); }

int send_bytes(int pdp, const SceNetEtherAddr &to, const void *data, int size)
{
    int sent = 0;
    for (int tries = 0; tries < 250; ++tries) {   // (half a second for room in the socket)
        sent = sceNetAdhocPdpSend(pdp, &to, kPdpPort, data, size, 0, SCE_NET_ADHOC_F_NONBLOCK);
        if (!would_block(sent))
            break;
        nap(2);
    }
    return sent;
}

int send_to(int pdp, const SceNetEtherAddr &to, const char *tag, uint32_t a = 0, uint32_t b = 0)
{
    Message m;
    std::memcpy(m.tag, tag, 4);
    m.a = a;
    m.b = b;
    return send_bytes(pdp, to, &m, sizeof m);
}

// One datagram, looked for during `wait_ms`; its length, 0 when none came.
int receive(int pdp, SceNetEtherAddr *from, void *buffer, int size, unsigned wait_ms)
{
    const uint64_t start = now_us();
    for (;;) {
        SceUShort16 port = 0;
        int length = size;
        const int got = sceNetAdhocPdpRecv(pdp, from, &port, buffer, &length, 0, SCE_NET_ADHOC_F_NONBLOCK);
        if (got >= 0 && length > 0)
            return length;
        if (now_us() - start >= uint64_t(wait_ms) * 1000)
            return 0;
        nap(2);
    }
}

// The two find each other: the guest calls (to everyone, and to each peer the library lists), the
// host answers the caller.
bool find_other(int pdp, bool host, double limit, SceNetEtherAddr &other)
{
    const SceNetEtherAddr everyone = { { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff } };
    const uint64_t start = now_us();
    int listed = -1, calls = 0;
    while (seconds_since(start) < limit) {
        SceNetEtherAddr peer;
        const int count = peers(&peer, false);
        if (count != listed) {
            say("find: the library lists %d peer(s) at %.1f s", count, seconds_since(start));
            peers(nullptr, true);
            listed = count;
        }
        if (!host) {
            const int all = send_to(pdp, everyone, "TSHI");
            const int one = count > 0 ? send_to(pdp, peer, "TSHI") : 0;
            if (calls++ % 20 == 0)
                say("find: calling at %.1f s (to everyone %08x, to the peer %08x)", seconds_since(start), unsigned(all),
                    unsigned(one));
        } else if (calls++ % 20 == 0) {
            say("find: listening at %.1f s", seconds_since(start));
        }
        Message m;
        SceNetEtherAddr from;
        for (int i = 0; i < 5; ++i) {
            if (receive(pdp, &from, &m, sizeof m, 50) != int(sizeof m))
                continue;
            if (host && is(m, "TSHI")) {
                other = from;
                for (int k = 0; k < 5; ++k)
                    send_to(pdp, other, "TSHO");
                say("find: a guest called from %s after %.1f s", mac_text(other).c_str(), seconds_since(start));
                return true;
            }
            if (!host && is(m, "TSHO")) {
                other = from;
                say("find: the host answered from %s after %.1f s", mac_text(other).c_str(), seconds_since(start));
                return true;
            }
        }
    }
    say("find: nobody after %.0f s", limit);
    return false;
}

// Datagrams with no resending: how many arrive, and how fast.
void datagrams_host(int pdp, const SceNetEtherAddr &guest)
{
    nap(500);   // (the guest's last calls out of the way)
    static uint8_t packet[kDatagram];
    const uint64_t start = now_us();
    int failed = 0;
    for (int n = 0; n < kDatagrams; ++n) {
        std::memcpy(packet, "TSDA", 4);
        std::memcpy(packet + 4, &n, 4);
        for (int i = 8; i < kDatagram; ++i)
            packet[i] = pattern(uint32_t(n * kDatagram + i));
        if (send_bytes(pdp, guest, packet, kDatagram) < 0)
            ++failed;
    }
    const double took = seconds_since(start);
    for (int i = 0; i < 10; ++i) {
        send_to(pdp, guest, "TSEN", kDatagrams);
        nap(20);
    }
    say("datagrams: sent %d of %d bytes in %.2f s (%.0f KB/s), %d refused", kDatagrams, kDatagram, took,
        double(kDatagrams) * kDatagram / 1024 / took, failed);
    const uint64_t wait = now_us();
    while (seconds_since(wait) < 5) {
        Message m;
        SceNetEtherAddr from;
        if (receive(pdp, &from, &m, sizeof m, 200) == int(sizeof m) && is(m, "TSRP")) {
            say("datagrams: the guest got %u of %d, %u damaged", m.a, kDatagrams, m.b);
            return;
        }
    }
    say("datagrams: no report from the guest");
}

void datagrams_guest(int pdp, const SceNetEtherAddr &host)
{
    static uint8_t packet[kDatagram + 64];
    static bool seen[kDatagrams];
    std::memset(seen, 0, sizeof seen);
    uint32_t got = 0, damaged = 0, out_of_order = 0;
    int highest = -1;
    uint64_t first = 0, last = 0;
    const uint64_t start = now_us();
    uint64_t quiet = now_us();
    while (seconds_since(start) < 40 && seconds_since(quiet) < 8) {
        SceNetEtherAddr from;
        const int length = receive(pdp, &from, packet, sizeof packet, 200);
        if (length <= 0)
            continue;
        quiet = now_us();
        if (length == int(sizeof(Message)) && std::memcmp(packet, "TSEN", 4) == 0)
            break;
        if (length != kDatagram || std::memcmp(packet, "TSDA", 4) != 0)
            continue;   // (the host's late answers to our calls)
        int n = 0;
        std::memcpy(&n, packet + 4, 4);
        bool good = n >= 0 && n < kDatagrams;
        for (int i = 8; good && i < kDatagram; ++i)
            good = packet[i] == pattern(uint32_t(n * kDatagram + i));
        if (!good) {
            ++damaged;
            continue;
        }
        if (!seen[n]) {
            seen[n] = true;
            ++got;
        }
        if (n < highest)
            ++out_of_order;
        highest = std::max(highest, n);
        if (!first)
            first = now_us();
        last = now_us();
    }
    const double took = first ? double(last - first) / 1e6 : 0;
    say("datagrams: got %u of %d (%u damaged, %u out of order) in %.2f s (%.0f KB/s)", got, kDatagrams, damaged,
        out_of_order, took, took > 0 ? double(got) * kDatagram / 1024 / took : 0.0);
    for (int i = 0; i < 5; ++i) {
        send_to(pdp, host, "TSRP", got, damaged);
        nap(40);
    }
}

// The parcel: a file sent whole over the datagrams, with our own numbering, acknowledging and
// sending again (the datagrams alone lost 313 of 512 sent without a pause, none damaged, none out
// of order: 2026-11-11). The host keeps a window of datagrams in the air; the guest takes them in
// order and says how far it has got; with no word for a while the host goes back to there.
constexpr int kParcelHead = 12;                        // "TSFD", number, the file's size
constexpr int kParcelData = kDatagram - kParcelHead;   // bytes of the file a datagram
constexpr uint32_t kChecked = 0x80000000u;             // (in the last acknowledgement: checked, with the wrong bytes' count)

void parcel_host(int pdp, const SceNetEtherAddr &guest, int kb)
{
    const uint32_t size = uint32_t(kb) * 1024, count = (size + kParcelData - 1) / kParcelData;
    const int window = env_int("TS_ADHOC_WINDOW", 16);
    static uint8_t packet[kDatagram];
    uint32_t base = 0, next = 0, verdict = 0, sent = 0, again = 0;
    const uint64_t start = now_us();
    uint64_t moved = now_us(), heard = now_us();
    while (base < count || !(verdict & kChecked)) {
        while (next < count && next < base + uint32_t(window)) {
            const uint32_t at = next * kParcelData, length = std::min(uint32_t(kParcelData), size - at);
            std::memcpy(packet, "TSFD", 4);
            std::memcpy(packet + 4, &next, 4);
            std::memcpy(packet + 8, &size, 4);
            for (uint32_t i = 0; i < length; ++i)
                packet[kParcelHead + i] = pattern(at + i);
            if (send_bytes(pdp, guest, packet, int(kParcelHead + length)) < 0)
                break;
            ++next;
            ++sent;
        }
        Message m;
        SceNetEtherAddr from;
        while (receive(pdp, &from, &m, sizeof m, 1) == int(sizeof m)) {
            if (!is(m, "TSFA"))
                continue;
            heard = now_us();
            if (m.a > base) {
                base = m.a;
                moved = now_us();
            }
            if (m.a >= count)
                verdict = m.b;
        }
        if (base < count && seconds_since(moved) > 0.15 && seconds_since(heard) > 0.05) {   // (lost on the way: from there again)
            again += next - base;
            next = base;
            moved = now_us();
            heard = now_us();
        }
        if (seconds_since(start) > 120 || (base >= count && seconds_since(moved) > 10)) {
            say("parcel: given up at datagram %u of %u after %.1f s", base, count, seconds_since(start));
            return;
        }
    }
    const double took = seconds_since(start);
    say("parcel: %d KB sent in %.2f s (%.0f KB/s): %u datagrams, %u of them sent again; the guest's word: %s (%u wrong)", kb, took,
        kb / took, sent, again, (verdict & ~kChecked) == 0 ? "every byte right" : "WRONG bytes", verdict & ~kChecked);
}

void parcel_guest(int pdp, const SceNetEtherAddr &host)
{
    static uint8_t packet[kDatagram + 64];
    std::vector<uint8_t> file;
    uint32_t size = 0, count = 0, expected = 0, since = 0, strays = 0, repeats = 0;
    const uint64_t wait = now_us();
    uint64_t start = 0, moved = now_us(), said = now_us();
    for (;;) {
        SceNetEtherAddr from;
        const int length = receive(pdp, &from, packet, sizeof packet, 5);
        if (length >= kParcelHead && std::memcmp(packet, "TSFD", 4) == 0) {
            uint32_t number = 0, total = 0;
            std::memcpy(&number, packet + 4, 4);
            std::memcpy(&total, packet + 8, 4);
            if (!count && total && total <= (8u << 20)) {
                size = total;
                count = (size + kParcelData - 1) / kParcelData;
                file.resize(size);
                start = now_us();
            }
            if (count && number == expected && expected * kParcelData + uint32_t(length - kParcelHead) <= size) {
                std::memcpy(file.data() + expected * kParcelData, packet + kParcelHead, size_t(length - kParcelHead));
                ++expected;
                moved = now_us();
            } else {
                ++repeats;   // (after a lost one, or sent twice)
            }
            ++since;
        } else if (length > 0) {
            ++strays;   // (the last test's late words)
        }
        if (count && expected >= count)
            break;
        if (count && (since >= 8 || (length == 0 && since > 0) || seconds_since(said) > 0.1)) {
            send_to(pdp, host, "TSFA", expected, 0);
            since = 0;
            said = now_us();
        }
        if (seconds_since(moved) > 20 || (!count && seconds_since(wait) > 30)) {
            say("parcel: nothing more after datagram %u of %u (%u repeats, %u strays)", expected, count, repeats, strays);
            return;
        }
    }
    const double took = seconds_since(start);
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < size; ++i)
        wrong += file[i] != pattern(i);
    say("parcel: %u KB received in %.2f s (%.0f KB/s), %u wrong bytes (%u repeats, %u strays)", size / 1024, took,
        took > 0 ? size / 1024 / took : 0.0, wrong, repeats, strays);
    for (int i = 0; i < 10; ++i) {
        send_to(pdp, host, "TSFA", count, kChecked | wrong);
        nap(20);
    }
}

// The stream (PTP): the same file over the library's own reliable stream. NOT WORKING as called
// here, and not needed (the parcel does the job): listen, connect and accept work, the first
// segments arrive right, then a whole segment of wrong bytes comes in (at byte 25048 of the file)
// and the host is told DISCONNECTED after 16 segments (both tries, 2026-11-11). Kept for the
// record; every call's answer is said and the bytes are checked as they come.
int g_stream_buffer = 0x4000, g_stream_resend = 200000;

bool stream_send(int id, const void *data, int size, bool tell)
{
    const char *at = static_cast<const char *>(data);
    const int whole = size;
    const uint64_t start = now_us();
    uint64_t moved = now_us();
    int calls = 0, waits = 0, told = 0;
    while (size > 0) {
        int length = std::min(size, 4 * SCE_NET_ADHOC_PTP_MSS);
        const int asked = length;
        const int sent = sceNetAdhocPtpSend(id, at, &length, 0, SCE_NET_ADHOC_F_NONBLOCK);
        ++calls;
        if (tell && calls <= 4)
            say("stream: send #%d: %08x, %d of %d taken", calls, unsigned(sent), length, asked);
        if (sent >= 0 && length > 0 && length <= asked) {
            at += length;
            size -= length;
            moved = now_us();
            if (tell && (whole - size) / (128 << 10) > told) {
                told = (whole - size) / (128 << 10);
                say("stream: %d KB taken at %.2f s (%d calls, %d waits)", (whole - size) >> 10, seconds_since(start), calls, waits);
            }
        } else if (sent < 0 && !would_block(sent)) {
            say("stream: send #%d: %08x with %d of %d bytes left (%d waits)", calls, unsigned(sent), size, whole, waits);
            return false;
        } else if (seconds_since(moved) > 15) {
            say("stream: nothing taken for 15 s with %d of %d bytes left (last answer %08x, %d)", size, whole, unsigned(sent), length);
            return false;
        } else {
            ++waits;
            nap(2);
        }
    }
    return true;
}

int stream_state(int id)
{
    static SceNetAdhocPtpStat stats[8];
    int size = sizeof stats;
    if (sceNetAdhocGetPtpStat(&size, stats) < 0)
        return -1;
    for (int i = 0; i < size / int(sizeof stats[0]); ++i)
        if (stats[i].id == id)
            return stats[i].state;
    return -1;
}

// `size` bytes, each checked against `check_from` + its place when that is given (the file's);
// false when they stop coming or one is wrong (said, with the call's answer).
bool stream_receive(int id, void *data, int size, bool tell, bool check, uint32_t *wrong)
{
    uint8_t *bytes = static_cast<uint8_t *>(data);
    const int whole = size;
    const uint64_t start = now_us();
    uint64_t moved = now_us();
    int calls = 0, waits = 0, told = 0, at = 0;
    while (at < whole) {
        int length = std::min(whole - at, 4096);
        const int asked = length;
        const int got = sceNetAdhocPtpRecv(id, bytes + at, &length, 0, SCE_NET_ADHOC_F_NONBLOCK);
        ++calls;
        if (tell && calls <= 6)
            say("stream: receive #%d: %08x, %d of %d asked", calls, unsigned(got), length, asked);
        if (got >= 0 && length > 0 && length <= asked) {
            if (check) {
                uint32_t bad = 0;
                for (int i = 0; i < length; ++i)
                    bad += bytes[at + i] != pattern(uint32_t(at + i));
                if (bad) {
                    *wrong += bad;
                    say("stream: %u wrong bytes in receive #%d (%08x, %d of %d asked) at byte %d of %d, state %d, %.2f s, %d waits",
                        bad, calls, unsigned(got), length, asked, at, whole, stream_state(id), seconds_since(start), waits);
                    return false;
                }
            }
            at += length;
            moved = now_us();
            if (tell && at / (128 << 10) > told) {
                told = at / (128 << 10);
                say("stream: %d KB in at %.2f s (%d calls, %d waits)", at >> 10, seconds_since(start), calls, waits);
            }
        } else if (got < 0 && !would_block(got)) {
            say("stream: receive #%d: %08x with %d of %d bytes in (%d waits)", calls, unsigned(got), at, whole, waits);
            return false;
        } else if (seconds_since(moved) > 15) {
            say("stream: nothing in for 15 s at %d of %d bytes (last answer %08x, %d; state %d)", at, whole, unsigned(got), length,
                stream_state(id));
            return false;
        } else {
            ++waits;
            nap(2);
        }
    }
    return true;
}

void stream_close(int id)
{
    int flushed = 0;
    const uint64_t start = now_us();
    do {
        flushed = sceNetAdhocPtpFlush(id, 0, SCE_NET_ADHOC_F_NONBLOCK);
        if (would_block(flushed))
            nap(20);
    } while (would_block(flushed) && seconds_since(start) < 3);
    say("stream: flush %08x after %.2f s, close %08x", unsigned(flushed), seconds_since(start),
        unsigned(sceNetAdhocPtpClose(id, 0)));
}

void stream_host(const SceNetEtherAddr &me, int kb)
{
    const int listener = sceNetAdhocPtpListen(&me, kPtpPort, g_stream_buffer, g_stream_resend, 60, 1, 0);
    say("stream: listen %08x (buffer %d, resend %d us)", unsigned(listener), g_stream_buffer, g_stream_resend);
    if (listener <= 0)
        return;
    SceNetEtherAddr from;
    SceUShort16 port = 0;
    int id = 0;
    const uint64_t wait = now_us();
    while (seconds_since(wait) < 30) {
        id = sceNetAdhocPtpAccept(listener, &from, &port, 0, SCE_NET_ADHOC_F_NONBLOCK);
        if (id > 0 || (id < 0 && !would_block(id)))
            break;
        nap(20);
    }
    say("stream: accept %08x after %.1f s from %s port %u", unsigned(id), seconds_since(wait),
        id > 0 ? mac_text(from).c_str() : "-", unsigned(port));
    if (id > 0) {
        const uint32_t size = uint32_t(kb) * 1024;
        std::vector<uint8_t> file(size);
        for (uint32_t i = 0; i < size; ++i)
            file[i] = pattern(i);
        const uint64_t start = now_us();
        uint32_t header[2] = { 0x4c535354u, size };   // "TSSL"
        bool good = stream_send(id, header, sizeof header, false) && stream_send(id, file.data(), int(size), true);
        const double sent = seconds_since(start);
        uint32_t verdict = 0, none = 0;
        good = good && stream_receive(id, &verdict, sizeof verdict, false, false, &none);
        say("stream: %d KB %s in %.2f s (%.0f KB/s; the guest's word after %.2f s: %s)", kb, good ? "sent" : "NOT sent", sent,
            sent > 0 ? kb / sent : 0.0, seconds_since(start),
            !good ? "none" : verdict == 0x4b4f5354u ? "every byte right" : "WRONG bytes");
        stream_close(id);
    }
    say("stream: listener closed %08x", unsigned(sceNetAdhocPtpClose(listener, 0)));
}

void stream_guest(const SceNetEtherAddr &me, const SceNetEtherAddr &host)
{
    nap(1500);   // (the host listening first)
    const int id = sceNetAdhocPtpOpen(&me, kPtpPort + 1, &host, kPtpPort, g_stream_buffer, g_stream_resend, 60, 0);
    say("stream: open %08x (buffer %d, resend %d us)", unsigned(id), g_stream_buffer, g_stream_resend);
    if (id <= 0)
        return;
    const int connect = sceNetAdhocPtpConnect(id, 0, SCE_NET_ADHOC_F_NONBLOCK);
    const uint64_t wait = now_us();
    int state = stream_state(id);
    while (state != SCE_NET_ADHOC_PTP_STATE_ESTABLISHED && seconds_since(wait) < 30) {
        nap(20);
        state = stream_state(id);
    }
    say("stream: connect %08x, state %d after %.1f s", unsigned(connect), state, seconds_since(wait));
    if (state == SCE_NET_ADHOC_PTP_STATE_ESTABLISHED) {
        const uint64_t start = now_us();
        uint32_t header[2] = { 0, 0 }, wrong = 0;
        if (stream_receive(id, header, sizeof header, true, false, &wrong) && header[0] == 0x4c535354u && header[1] <= (8u << 20)) {
            std::vector<uint8_t> file(header[1]);
            const bool whole = stream_receive(id, file.data(), int(header[1]), true, true, &wrong);
            const double took = seconds_since(start);
            say("stream: %u KB %s in %.2f s (%.0f KB/s), %u wrong bytes", header[1] / 1024, whole ? "received" : "NOT received",
                took, took > 0 ? header[1] / 1024 / took : 0.0, wrong);
            uint32_t verdict = whole && !wrong ? 0x4b4f5354u : 0x44414254u;   // "TSOK" / "TBAD"
            stream_send(id, &verdict, sizeof verdict, false);
        } else {
            say("stream: no header (%08x %u)", header[0], header[1]);
        }
    }
    stream_close(id);
}

std::atomic<bool> g_over{ false };

}   // namespace

void run()
{
    const char *role = std::getenv("TS_ADHOC");
    if (!role || !*role)
        return;
    const bool host = std::strcmp(role, "host") == 0, guest = std::strcmp(role, "guest") == 0;
    const double limit = env_int("TS_ADHOC_WAIT", 60);
    say("the experiment as '%s' (mode %d, %d KB, up to %.0f s a wait)", role, env_int("TS_ADHOC_MODE", 5),
        env_int("TS_ADHOC_KB", 600), limit);
    // Nobody can reach a Vita standing in ad hoc mode: whatever happens, the program ends.
    const int hard = int(limit) * 2 + 150;
    std::thread([hard] {
        for (int i = 0; i < hard && !g_over.load(); ++i)
            nap(1000);
        if (!g_over.load()) {
            say("still going after %d s: ending the program", hard);
            sceKernelExitProcess(0);
        }
    }).detach();

    const int module_net = sceSysmoduleLoadModule(SCE_SYSMODULE_NET);   // (each in its own statement: the order counts)
    const int module_adhoc = sceSysmoduleLoadModule(SCE_SYSMODULE_PSPNET_ADHOC);
    say("module net %08x, adhoc %08x", unsigned(module_net), unsigned(module_adhoc));
    static char memory[256 * 1024];
    SceNetInitParam net{ memory, int(sizeof memory), 0 };
    const int net_init = sceNetInit(&net);
    const int netctl_init = sceNetCtlInit();
    say("net init %08x (busy = started already), netctl init %08x", unsigned(net_init), unsigned(netctl_init));
    // The dialog needs the application utility library started (vitaQuake starts it at its start):
    // without it the dialog asked its question, searched for 29 s and ended with 80100601,
    // SCE_APPUTIL_ERROR_NOT_INITIALIZED (the test Vita, 2026-11-11).
    SceAppUtilInitParam app_init;
    SceAppUtilBootParam app_boot;
    std::memset(&app_init, 0, sizeof app_init);
    std::memset(&app_boot, 0, sizeof app_boot);
    say("apputil init %08x", unsigned(sceAppUtilInit(&app_init, &app_boot)));
    say("adhoc init %08x", unsigned(sceNetAdhocInit()));
    SceNetAdhocctlAdhocId id;
    std::memset(&id, 0, sizeof id);
    id.type = SCE_NET_ADHOCCTL_ADHOCTYPE_RESERVED;
    const char *name = std::getenv("TS_ADHOC_ID") ? std::getenv("TS_ADHOC_ID") : "SIMS00001";
    std::memcpy(id.data, name, std::min(std::strlen(name), size_t(SCE_NET_ADHOCCTL_ADHOCID_LEN)));
    say("adhocctl init %08x (id '%.9s')", unsigned(sceNetAdhocctlInit(&id)), name);

    const uint64_t start = now_us();
    if (dialog(env_int("TS_ADHOC_MODE", SCE_NETCHECK_DIALOG_MODE_PSP_ADHOC_CONN), std::getenv("TS_ADHOC_GROUP"), limit)) {
        SceNetEtherAddr me;
        std::memset(&me, 0, sizeof me);
        say("my address: %08x %s", unsigned(sceNetAdhocctlGetEtherAddr(&me)), mac_text(me).c_str());
        SceNetAdhocctlParameter where;
        std::memset(&where, 0, sizeof where);
        const int parameter = sceNetAdhocctlGetParameter(&where);
        say("joined: %08x channel %d, group '%.8s', name '%.32s', bssid %02x:%02x:%02x:%02x:%02x:%02x", unsigned(parameter),
            where.channel, reinterpret_cast<const char *>(where.groupName.data),
            reinterpret_cast<const char *>(where.nickname.data), where.bssid.data[0], where.bssid.data[1],
            where.bssid.data[2], where.bssid.data[3], where.bssid.data[4], where.bssid.data[5]);
        if (!host && !guest) {
            for (int i = 0; i < 10; ++i) {
                say("probe: %d peer(s)", peers(nullptr, i == 0 || i == 9));
                nap(1000);
            }
        } else {
            int pdp = sceNetAdhocPdpCreate(&me, kPdpPort, 0x8000, 0);
            if (pdp <= 0) {
                say("datagram socket (32 KB): %08x; trying 8 KB", unsigned(pdp));
                pdp = sceNetAdhocPdpCreate(&me, kPdpPort, 0x2000, 0);
            }
            say("datagram socket: %08x", unsigned(pdp));
            SceNetEtherAddr other;
            if (pdp > 0 && find_other(pdp, host, limit, other)) {
                g_stream_buffer = env_int("TS_ADHOC_BUFFER", g_stream_buffer);
                g_stream_resend = env_int("TS_ADHOC_RESEND", g_stream_resend);
                if (host) {
                    datagrams_host(pdp, other);
                    parcel_host(pdp, other, env_int("TS_ADHOC_KB", 600));
                    stream_host(me, env_int("TS_ADHOC_KB", 600));
                } else {
                    datagrams_guest(pdp, other);
                    parcel_guest(pdp, other);
                    stream_guest(me, other);
                }
            }
            if (pdp > 0)
                say("datagram socket closed %08x", unsigned(sceNetAdhocPdpDelete(pdp, 0)));
        }
    }
    const int ctl_term = sceNetAdhocctlTerm();
    const int adhoc_term = sceNetAdhocTerm();
    const int module_out = sceSysmoduleUnloadModule(SCE_SYSMODULE_PSPNET_ADHOC);
    say("adhocctl term %08x, adhoc term %08x, module out %08x; the whole experiment %.1f s", unsigned(ctl_term),
        unsigned(adhoc_term), unsigned(module_out), seconds_since(start));
    // Does the Vita go back to its Wi-Fi by itself? (0 disconnected, 1 connecting, 2 finalizing, 3 connected)
    int last = -2;
    const uint64_t after = now_us();
    while (seconds_since(after) < env_int("TS_ADHOC_AFTER", 30)) {
        int state = -1;
        const int got = sceNetCtlInetGetState(&state);
        if (state != last) {
            say("after: the internet connection's state %d (%08x) at %.1f s", state, unsigned(got), seconds_since(after));
            last = state;
        }
        nap(250);
    }
    g_over.store(true);
    // The Vita stays off its Wi-Fi after ad hoc (the internet connection's state 0 above) until the
    // user picks the network again in Settings > Network > Wi-Fi ("sometimes you need to select the
    // network ... and click connect", 2026-11-11). Opening the Settings from here
    // (sceAppMgrLaunchAppByUri "settings_dlg:", then leaving) answered 0 and opened nothing.
    if (env_int("TS_ADHOC_EXIT", 0)) {
        say("leaving the program (TS_ADHOC_EXIT)");
        sceKernelExitProcess(0);
    }
}

}   // namespace adhoc_test
#endif

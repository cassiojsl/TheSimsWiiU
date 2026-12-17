#include "ambience.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>

#include "audio.h"
#include "audio/sound.h"
#include "files/content.h"
#include "files/far.h"
#include "files/install.h"

namespace ts {

namespace {

// The choice's odds (the original's table): a cell of prob 1-19 passes when rand() (0-32767)
// is under T[prob] / (cells in the window); 20 always.
constexpr int kOdds[21] = { 0,     600,   1500,  3000,   7500,   12000,  15000,    18000,    21000, 25500, 32767,
                            36000, 45000, 58000, 67500,  90000,  120000, 210000,   300000, 40000000, 40000000 };
// The hour's column (the original's table), scaled to the grid's columns as (cols * (H * 1000 / 13)) / 1000.
constexpr int kHourColumn[24] = { 12, 12, 12, 12, 12, 1, 2, 3, 4, 4, 5, 6, 6, 7, 8, 9, 10, 11, 11, 11, 12, 12, 12, 12 };
// The player's volume at the exe's default Sound FX setting (slider 8 of 10: 895 of 1024);
// ours then scales the whole by the Ambience slider (the voices' group, 3).
constexpr int kPlayerVol = 895;
constexpr int kPollMs = 100;   // the exe's timer calls the players every 100 ms

std::vector<std::string> words(const std::string &line)
{
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string w;
    while (in >> w)
        out.push_back(w);
    return out;
}

} // namespace

Ambience::Ambience(AudioOut &audio, SoundLibrary &lib, Content &content, std::function<void(const std::string &)> request)
    : audio_(audio), lib_(lib), content_(content), request_(std::move(request))
{
    load(kBackyard, "sim_amb.fsc");
    load(kBeach, "beach.fsc");
    load(kPark, "hotdatepark_amb.fsc");
    load(kMagicTown, "magic_amb.fsc");
}

Ambience::~Ambience()
{
    hard_stop();
}

// The script's text (as the original's parser reads it): "version 7", a header line (vol pri min max rows cols
// tempo BPB SelX SelY QuanX QuanY DifX DifY), then rows x cols cell lines, row-major (vol rand LR FB
// rand fin fout dly rand loop loop? quant prob pitchL pitchH fast groupID stereo filename [exclusions]);
// "#" lines are its column headings. The fields the exe never reads are skipped; the fades, loops,
// exclusions and `pri`, `fast` and DifX/DifY are 0 in all four scripts.
void Ambience::load(Script s, const std::string &file)
{
    Grid &g = grids_[size_t(s)];
    // The scripts aren't in the install's index (only the files the engine reads by name are: adding
    // a kind would re-index every card, minutes on a Vita): read from their archives' manifests.
    std::vector<uint8_t> bytes;
    bool found = false;
    if (const FileRef *ref = content_.file(file))
        found = read_ref(*ref, bytes);
    for (const char *archive : { "SoundData/SoundData.far", "ExpansionShared/Sound/Sound.far" }) {
        if (found)
            break;
        const std::string path = (std::filesystem::u8path(content_.root()) / archive).u8string();
        FarArchive far;
        std::string err;
        if (!read_far_manifest(path, far, err))
            continue;
        for (const FarEntry &e : far.entries) {
            std::string name = e.name;
            for (char &ch : name)
                ch = char(std::tolower(static_cast<unsigned char>(ch)));
            const size_t cut = name.find_last_of("/\\");
            if ((cut == std::string::npos ? name : name.substr(cut + 1)) == file) {
                found = read_ref(FileRef{ path, e.offset, e.size }, bytes);
                break;
            }
        }
    }
    if (!found) {
        std::printf("ambience: %s not found\n", file.c_str());
        return;
    }
    std::istringstream in(std::string(bytes.begin(), bytes.end()));
    std::string line;
    bool header = false;
    while (std::getline(in, line)) {
        const std::vector<std::string> w = words(line);
        if (w.empty() || w[0][0] == '#' || w[0] == "version")
            continue;
        if (!header) {
            if (w.size() < 14)
                return;
            g.vol = std::atoi(w[0].c_str());
            g.min = std::atoi(w[2].c_str());
            g.max = std::atoi(w[3].c_str());
            g.rows = std::atoi(w[4].c_str());
            g.cols = std::atoi(w[5].c_str());
            g.tempo = std::max(1, std::atoi(w[6].c_str()));
            g.bpb = std::max(1, std::atoi(w[7].c_str()));
            g.sel_x = std::atoi(w[8].c_str());
            g.sel_y = std::atoi(w[9].c_str());
            header = true;
            continue;
        }
        if (w.size() < 19)
            continue;
        Cell c;
        c.file = w[18];
        for (char &ch : c.file)
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        c.none = c.file == "none";
        c.vol = std::atoi(w[0].c_str());
        c.lr = std::atoi(w[2].c_str());
        c.fb = std::atoi(w[3].c_str());
        c.rand_pan = std::atoi(w[4].c_str());
        c.prob = std::atoi(w[12].c_str());
        c.pitch_lo = std::atoi(w[13].c_str());
        c.pitch_hi = std::atoi(w[14].c_str());
        c.group = std::atoi(w[16].c_str());
        g.cells.push_back(std::move(c));
    }
    g.loaded = header && g.rows > 0 && g.cols > 0 && int(g.cells.size()) >= g.rows * g.cols;
    if (g.loaded)
        g.cells.resize(size_t(g.rows * g.cols));
    std::printf("ambience: %s %s (%d x %d, tempo %d, %d beats a bar)\n", file.c_str(), g.loaded ? "read" : "unreadable", g.rows,
                g.cols, g.tempo, g.bpb);
}

Ambience::Script Ambience::script_for_lot(int house)
{
    if (house == 28 || house == 29 || (house > 45 && house < 49))
        return kBeach;
    if ((house >= 21 && house <= 30) || (house >= 43 && house <= 45))
        return kPark;
    if (house >= 90 && house <= 92)
        return kMagicTown;
    return kBackyard;
}

void Ambience::clamp_cursor()
{
    Grid &g = grid();
    row_ = std::clamp(row_, g.sel_y, std::max(g.sel_y, g.rows - g.sel_y - 1));
    col_ = std::clamp(col_, g.sel_x, std::max(g.sel_x, g.cols - g.sel_x - 1));
}

void Ambience::set_script(Script s)
{
    if (s == current_)
        return;
    hard_stop();
    running_ = false;
    current_ = s;
    start();
}

void Ambience::start()
{
    if (running_ || !grid().loaded)
        return;
    // (The exe's start: the cursor back to its first corner, the beat counting afresh.)
    row_ = col_ = 0;
    clamp_cursor();
    const Grid &g = grid();
    beat_ = g.bpb > 2 ? g.bpb - 1 : g.bpb;
    beats_done_ = 0;
    started_ = last_poll_ = std::chrono::steady_clock::now();
    running_ = true;
}

void Ambience::stop()
{
    hard_stop();
    running_ = false;
}

void Ambience::hard_stop()
{
    for (Grid &g : grids_)
        for (Cell &c : g.cells) {
            if (c.state == 2 && c.handle)
                audio_.stop_handle(c.handle);
            c.state = 0;
            c.handle = 0;
        }
}

void Ambience::set_cursor(int hour, int outdoor_percent)
{
    const Grid &g = grid();
    if (!g.loaded)
        return;
    const int pct = outdoor_percent < 30 ? 0 : std::min(100, outdoor_percent);
    row_ = g.rows * (pct * 10) / 1000;
    col_ = g.cols * ((kHourColumn[std::clamp(hour, 0, 23)] * 1000) / 13) / 1000;
    clamp_cursor();
}

void Ambience::start_neighbourhood()
{
    if (current_ != kBackyard) {
        hard_stop();
        running_ = false;
        current_ = kBackyard;
    }
    // The exe's music mode 3: the row setter with 1000 and the column setter with 500, then
    // start. Both setters take thousandths of the grid (rows * n / 1000, as the
    // live cursor's "percent outdoors * 10" and "hour column * 1000 / 13"), so that is the last rows (all
    // outdoors) and the MIDDLE column (midday: the birds). Ours took them as cell numbers, and 500 clamped to
    // the last column, night: coming to the map from a home (the script still running, so start leaves the
    // cursor where it was put) the neighbourhood played the night's crickets and owls at any hour ("i think
    // the wrong ambient sounds are playing on the neighbourhood", the user, 2026-11-18). Started afresh (the
    // game's first map), start puts the cursor at the script's own first corner, in the exe as here.
    const Grid &g = grid();
    row_ = g.rows * 1000 / 1000;
    col_ = g.cols * 500 / 1000;
    clamp_cursor();
    start();
}

// A cell in the window round the cursor (as the original's choice): from a random place in it,
// row by row and round, the first that's free (its voice idle, its group silent) and passes its odds.
Ambience::Cell *Ambience::choose()
{
    Grid &g = grid();
    const int r0 = row_ - g.sel_y, c0 = col_ - g.sel_x, h = 2 * g.sel_y + 1, w = 2 * g.sel_x + 1;
    int n = 0;
    for (int r = r0; r < r0 + h; r++)
        for (int c = c0; c < c0 + w; c++)
            if (r >= 0 && c >= 0 && r < g.rows && c < g.cols && !g.cells[size_t(r * g.cols + c)].none)
                n++;
    if (n == 0)
        return nullptr;
    const int sr = ((rand15() >> 8) & 255) % h, sc = (rand15() & 255) % w;
    for (int i = 0; i < h * w; i++) {
        const int k = (sr * w + sc + i) % (h * w);
        const int r = r0 + k / w, c = c0 + k % w;
        if (r < 0 || c < 0 || r >= g.rows || c >= g.cols)
            continue;
        Cell &cell = g.cells[size_t(r * g.cols + c)];
        if (cell.none || cell.state != 0 || cell.prob <= 0)
            continue;
        if (cell.group > 0) {
            bool busy = false;
            for (const Cell &o : g.cells)
                busy = busy || (o.group == cell.group && o.state != 0);
            if (busy)
                continue;
        }
        if (cell.prob >= 20 || rand15() < kOdds[std::min(cell.prob, 20)] / n)
            return &cell;
    }
    return nullptr;
}

// Once a bar (as the original's tick): up to two new voices, below the script's most; a second try for one if
// fewer than its least play. ("Playing" counted once, before both, as the exe's.)
void Ambience::spawn()
{
    Grid &g = grid();
    int slots = 0;
    for (int r = row_ - g.sel_y; r <= row_ + g.sel_y; r++)
        for (int c = col_ - g.sel_x; c <= col_ + g.sel_x; c++)
            if (r >= 0 && c >= 0 && r < g.rows && c < g.cols && !g.cells[size_t(r * g.cols + c)].none)
                slots++;
    const int min_v = std::min(g.min, slots), max_v = g.max;
    int active = 0;
    for (const Cell &c : g.cells)
        active += c.state != 0;
    for (int k = 0; k < 2; k++) {
        if (active >= max_v)
            break;
        Cell *c = choose();
        if (!c && active < min_v)
            c = choose();
        if (!c)
            continue;
        c->state = 1;
        c->chosen_beat = beats_done_;
        bool known = false;
        if (!lib_.cached(c->file, known) && known && request_)
            request_(c->file);   // (read and decoded off the frame; it starts with the next bar)
    }
}

// The voices on a beat (as the original's): a chosen one starts on the next bar's first beat, at a pitch
// in its range and from its side, once; a finished one is free again.
void Ambience::step_voices(int beat)
{
    Grid &g = grid();
    for (Cell &c : g.cells) {
        if (c.state == 2 && !audio_.playing(c.handle)) {
            c.state = 0;
            c.handle = 0;
        }
        if (c.state != 1 || beat != 1 || c.chosen_beat >= beats_done_)
            continue;
        bool known = false;
        std::shared_ptr<const Pcm> pcm = lib_.cached(c.file, known);
        if (!pcm) {
            if (!known || beats_done_ - c.chosen_beat > uint64_t(4 * g.bpb))
                c.state = 0;   // (no such sample, or it never came: let the cell go)
            continue;          // (still on its way: the next bar)
        }
        // Pitch: p semitones in [lo, hi], the sample's rate times 2^(p/12) (as the exe's table).
        if ((c.pitch_lo != 0 || c.pitch_hi != 0) && c.pitch_lo <= c.pitch_hi) {
            const int p = c.pitch_lo + rand15() % (c.pitch_hi - c.pitch_lo + 1);
            if (p != 0) {
                auto shifted = std::make_shared<Pcm>(*pcm);
                shifted->rate = std::max(1, int(std::lround(double(pcm->rate) * std::pow(2.0, double(p) / 12.0))));
                pcm = std::move(shifted);
            }
        }
        // Side: a 3D sound at (x, 0, z) * 100 round the listener, no fall-off with distance; for two
        // speakers, left and right only. A random one of the four sides when the cell asks for it.
        float x = float(c.lr - 512) / 512.0f;
        if (c.rand_pan) {
            if (c.lr == 512 && c.fb == 512) {
                const int side = rand15() & 3;   // front, back, left, right
                x = side == 2 ? -1.0f : side == 3 ? 1.0f : 0.0f;
            } else if (c.lr == 512) {
                x = (rand15() & 1) ? 1.0f : -1.0f;
            }
        }
        const float volume = float(((int64_t(c.vol) * kPlayerVol) >> 10) * g.vol >> 10) / 1024.0f;
        c.handle = audio_.play(pcm, 0, false, volume, std::clamp(x, -1.0f, 1.0f), 3);
        c.state = c.handle ? 2 : 0;
    }
}

void Ambience::update()
{
    if (!running_)
        return;
    const auto now = std::chrono::steady_clock::now();
    if (now - last_poll_ < std::chrono::milliseconds(kPollMs))
        return;
    last_poll_ = now;
    Grid &g = grid();
    if (paused_) {   // (no beats: what plays finishes; the clock runs on and catches up a beat a poll)
        for (Cell &c : g.cells)
            if (c.state == 2 && !audio_.playing(c.handle)) {
                c.state = 0;
                c.handle = 0;
            }
        return;
    }
    const double beat_ms = 60000.0 / double(g.tempo);
    const double since = std::chrono::duration<double, std::milli>(now - started_).count();
    if (since < double(beats_done_) * beat_ms)
        return;
    if (beat_ == g.bpb - 1 || beat_ == g.bpb - 6)
        spawn();
    step_voices(beat_);
    beat_ = beat_ + 1 > g.bpb ? 1 : beat_ + 1;
    beats_done_++;
}

std::string Ambience::describe() const
{
    static const char *const kNames[kScripts] = { "backyard", "beach", "park", "magic town" };
    int chosen = 0, playing = 0;
    for (const Cell &c : grids_[size_t(current_)].cells) {
        chosen += c.state == 1;
        playing += c.state == 2;
    }
    char buf[160];
    std::snprintf(buf, sizeof buf, "ambience: %s %s%s, cursor row %d col %d, %d chosen, %d playing", kNames[current_],
                  running_ ? "running" : "stopped", paused_ ? " (paused)" : "", row_, col_, chosen, playing);
    return buf;
}

} // namespace ts

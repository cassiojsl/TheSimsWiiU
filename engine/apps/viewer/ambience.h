// The outdoor ambience (birds, insects, dogs, wind, waves): the exe's FSC matrix player, as read
// from its code (2026-11-14; the report in docs/TEST_NOTES.md "the ambience").
//
// An ambience script (SoundData/Outdoors/sim_amb.fsc on home lots, hotdatepark_amb.fsc on Downtown's
// and Vacation's park lots, beach.fsc, magic_amb.fsc) is a grid of cells, one sample each: its
// columns follow the hour, its rows the share of the screen's lot that's outdoors (the top rows'
// "...i" samples muffled, as heard from inside). A real-time beat (the script's tempo); once a bar
// up to two new cells are chosen in a window round the cursor, each passing its probability test,
// and start on the next bar, once, at a random pitch in the cell's range and from a random side.
//
// The exe's objects: four players, each with its tick, its choice,
// its cursor and its voices, as here.
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace ts {

class AudioOut;
class Content;
class SoundLibrary;
struct Pcm;

class Ambience {
public:
    // Its scripts by number: kSetAmbienceMode's (the HIT tables' setambience_*).
    enum Script { kBackyard = 0, kBeach = 1, kPark = 2, kMagicTown = 3, kScripts };
    // `request`: a sample wanted, to be decoded off the frame (it then turns up in the library).
    Ambience(AudioOut &audio, SoundLibrary &lib, Content &content, std::function<void(const std::string &)> request);
    ~Ambience();

    // The script for a lot, by its number (as the exe's lot load picks it): beach 28-29 and
    // 46-48, park 21-30 and 43-45, Magic Town 90-92, the backyard otherwise.
    static Script script_for_lot(int house);
    // kSetAmbienceMode: another script stops the one playing (hard) and starts; the same one, nothing.
    void set_script(Script s);
    Script script() const { return current_; }
    // The music mode's start (live mode, a neighbourhood map) or stop (buy, build, loading...).
    void start();
    void stop();
    bool running() const { return running_; }
    // The game paused (or a box waiting): no beats; what plays finishes.
    void set_paused(bool paused) { paused_ = paused; }
    // The cursor (command 0x21): the hour (0-23) and the visible lot's outdoor share (0-100; under 30
    // counts as 0). Sent on the hour, a zoom, a rotation and a lot's start.
    void set_cursor(int hour, int outdoor_percent);
    // The neighbourhood map's (music mode 3): the cursor at the grid's far corner, then start (a
    // player that was stopped starts at its first corner instead, as the exe's start resets it).
    void start_neighbourhood();
    // Each frame: the beat (polled every 100 ms, as the exe's timer) and the voices.
    void update();
    // Debug: the log's line.
    std::string describe() const;

private:
    struct Cell {
        bool none = true;
        int vol = 0, lr = 512, fb = 512, rand_pan = 0, prob = 0, pitch_lo = 0, pitch_hi = 0, group = 0;
        std::string file;
        // The voice: 0 idle, 1 chosen (its sample asked for; starts at the next bar's first beat), 2 playing.
        int state = 0;
        uint64_t chosen_beat = 0;
        uint32_t handle = 0;
    };
    struct Grid {
        bool loaded = false;
        int vol = 1024, min = 0, max = 0, rows = 0, cols = 0, tempo = 60, bpb = 4, sel_x = 0, sel_y = 0;
        std::vector<Cell> cells;   // row-major
    };
    void load(Script s, const std::string &file);
    Grid &grid() { return grids_[size_t(current_)]; }
    Cell *choose();
    void spawn();
    void step_voices(int beat);
    void hard_stop();
    void clamp_cursor();
    int rand15() { return int(rng_() & 0x7fff); }   // (as the exe's rand(): 0-32767)

    AudioOut &audio_;
    SoundLibrary &lib_;
    Content &content_;
    std::function<void(const std::string &)> request_;
    std::array<Grid, kScripts> grids_;
    Script current_ = kBackyard;
    bool running_ = false, paused_ = false;
    int row_ = 0, col_ = 0;   // the cursor
    int beat_ = 1;
    uint64_t beats_done_ = 0;   // since the start (the beats' clock: start + n beat lengths)
    std::chrono::steady_clock::time_point started_, last_poll_;
    std::mt19937 rng_{ 0x5eed };
};

} // namespace ts

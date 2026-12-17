// The game's sound output: voices mixed in software and played through SDL
// (the same on the Vita). Each voice belongs to the object that made it, so
// it follows that object on screen (volume and pan) and stops with it;
// source 0 is no object (the background music). Music streams (MP3) decode
// as they play.
#pragma once

#include <SDL.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "audio/sound.h"

namespace ts {

class AudioOut {
public:
    ~AudioOut();
    bool open();
    // Stops everything and lets the device go (open() may be called again).
    void close();
    // No device: sounds are mixed only when asked (render), for recording a run to a file.
    void open_offline(int rate = 44100);
    void render(int16_t *out, int frames) { mix(out, frames); }
    int rate() const { return rate_; }
    // Samples the mixer had to clamp since this was last asked (the output too loud).
    size_t clipped();
    // A sample; its handle (0 if nothing plays).
    uint32_t play(std::shared_ptr<const Pcm> pcm, uint16_t source, bool loop, float volume, float pan, int group = 0);
    // A stream, played once.
    uint32_t play(std::unique_ptr<Stream> stream, uint16_t source, float volume, int group = 1);
    // A voice whose sound is still on its way (read from the card meanwhile): silent and
    // playing until attach() gives it the sound, or stopped as any other.
    uint32_t play_pending(uint16_t source, float volume, int group = 1, bool loop = false);
    // Its sound arrived: false if the voice was stopped meanwhile (or the sound is empty).
    bool attach(uint32_t handle, std::unique_ptr<Stream> stream);
    bool attach(uint32_t handle, std::shared_ptr<const Pcm> pcm);
    bool playing(uint32_t handle) const;
    void stop_handle(uint32_t handle);
    void set_volume(uint32_t handle, float volume);
    void stop(uint16_t source);
    void stop_all();
    int voices_of(uint16_t source) const;   // how many voices of this source the mixer holds (0: the interface's)
    // Where the sources are now: volume and pan per source (unlisted sources keep theirs).
    void place(uint16_t source, float volume, float pan);
    // A voice's sound level class and whether its track is played unplaced (hit.h note_class); the
    // classes sounding from each source; and a place for one class of a source's voices.
    void set_class(uint32_t handle, int spl, bool unplaced);
    std::vector<std::pair<uint16_t, int>> source_classes() const;
    void place(uint16_t source, int spl, float volume, float pan);
    // The exe's loudness: a volume (0-1: placement x the track's x the slider's) is a straight line over
    // 40 dB (v x 4000 / 1024 - 4000 hundredths of a decibel), the pan up to 100 dB off the
    // far channel. Off (TS_SOUND_LAW_OLD=1): the samples times the volume, as before.
    static bool exe_law();
    // The neighbourhood map's own sounds (its river): a source that is no object's, and not held when paused.
    static constexpr uint16_t kMapSource = 0xfffe;
    // Paused, the objects' sounds hold; music (source 0) plays on. With a message up
    // (keep_new), what was playing holds but a sound started with the message (its sting,
    // within a second of it) plays.
    void pause(bool paused, bool keep_new = false);
    // A volume group's level (0 sound effects, 1 music, 2 voices, 3 ambience).
    void set_group_volume(int group, float volume);
    // For the log: callbacks and the loudest sample since the last report, voices playing.
    std::string report();
    std::vector<uint16_t> sources() const;
    // Debug (TS_MIX_LOCK_WHOLE=1): the lock held through the whole of a callback's mixing, as it was.
    std::atomic<bool> hold_through_mix{ false };

private:
    struct Voice {
        uint32_t handle = 0;
        std::shared_ptr<const Pcm> pcm;
        // A stream and its frames read ahead: the mixer's alone once the voice is made, and shared with it so
        // that a voice stopped while its callback is being mixed leaves them standing until that is done.
        struct Reading {
            std::unique_ptr<Stream> stream;
            std::vector<int16_t> buffer;
        };
        std::shared_ptr<Reading> stream;
        size_t buffered = 0;
        bool ended = false;
        uint16_t source = 0;
        int group = 0;
        double pos = 0, step = 1;
        bool loop = false;
        bool pending = false;   // its sound not here yet
        float volume = 1, pan = 0, gain = 1;
        int spl = 20;            // its track's sound level class
        bool unplaced = false;   // its track is heard full and centred wherever its object is
        uint64_t born = 0;      // frames mixed when it started
    };
    static void callback(void *self, Uint8 *stream, int len);
    void mix(int16_t *out, int frames);
    bool finished(const Voice &v) const;
    // A voice as a callback's mixing took it (under the lock), mixed without the lock, and where it got to
    // written back under it: the mixing of some thirty voices and a song's decoding held the lock for the whole
    // callback before, and whoever asked for it meanwhile (the frame's sounds, from the main thread: the pause,
    // each source's place) waited for the callback's end.
    struct Mixing {
        uint32_t handle = 0;
        std::shared_ptr<const Pcm> pcm;
        std::shared_ptr<Voice::Reading> stream;
        size_t buffered = 0;
        bool ended = false, loop = false;
        double pos = 0, step = 1;
        float left = 0, right = 0;
    };
    std::vector<Mixing> mixing_;   // (kept between callbacks)
    // The lock for everyone but the mixer: taken at once if free, else waited for, the wait counted.
    class Hold {
    public:
        explicit Hold(const AudioOut &a);

    private:
        std::unique_lock<std::mutex> lock_;
    };
    // Since the last report(): the mixing's time and the lock's part of it (us), the longest callback, and the
    // waits of others for the lock.
    mutable std::atomic<uint32_t> mix_us_{ 0 }, held_us_{ 0 }, mix_longest_us_{ 0 }, held_longest_us_{ 0 };
    mutable std::atomic<uint32_t> waits_{ 0 }, waited_us_{ 0 }, waited_longest_us_{ 0 };
    mutable std::atomic<uint32_t> mixed_voices_{ 0 }, silent_voices_{ 0 };   // voices taken by the callbacks; of them stepped only
    // Debug (TS_MIX_SILENT=1): voices at no volume mixed like the others, as before.
public:
    std::atomic<bool> mix_silent{ false };

private:

    SDL_AudioDeviceID device_ = 0;
    bool offline_ = false;
    size_t clipped_ = 0;
    int made_way_ = 0, made_way_silent_ = 0, not_played_ = 0;   // since the last report(): the voices full (play())
    std::atomic<int> callbacks_{ 0 }, peak_{ 0 };   // since the last report()
    int rate_ = 44100;
    mutable std::mutex mutex_;
    std::vector<Voice> voices_;
    // The voices' handles as the last mixing left them, read without the lock by playing(): HIT asks
    // for each of its threads 60 times a second, and behind the callback's mixing those asks waited
    // ~46 us each, 2.3 ms a frame downtown (2026-11-05). Valid for handles made before the last
    // mixing (refreshed_handles_); a newer one is asked under the lock.
    static constexpr size_t kLiveSlots = 64;
    std::atomic<uint32_t> live_[kLiveSlots]{};
    std::atomic<uint32_t> refreshed_handles_{ 0 };
    void refresh_live();   // (under the lock)
    std::vector<float> mix_;   // the mixing buffer, kept between callbacks
    uint32_t next_handle_ = 1;
    bool paused_ = false, keep_new_ = false;
    uint64_t mixed_ = 0, paused_at_ = 0;   // frames mixed in all; when the pause began
    float groups_[4] = { 1, 0.7f, 1, 1 };
};

} // namespace ts

#include "audio.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ts {

namespace {

constexpr size_t kMaxVoices = 32;

using MixClock = std::chrono::steady_clock;
uint32_t us_since(MixClock::time_point t)
{
    return uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(MixClock::now() - t).count());
}
void note_longest(std::atomic<uint32_t> &longest, uint32_t us)
{
    if (us > longest.load(std::memory_order_relaxed))
        longest.store(us, std::memory_order_relaxed);
}

} // namespace

AudioOut::Hold::Hold(const AudioOut &a) : lock_(a.mutex_, std::try_to_lock)
{
    if (lock_.owns_lock())
        return;
    const auto t = MixClock::now();
    lock_.lock();
    const uint32_t us = us_since(t);
    a.waits_++;
    a.waited_us_ += us;
    note_longest(a.waited_longest_us_, us);
}

AudioOut::~AudioOut()
{
    close();
}

void AudioOut::close()
{
    if (device_)
        SDL_CloseAudioDevice(device_);   // waits for the callback: the voices are then safe to drop
    device_ = 0;
    std::lock_guard<std::mutex> lock(mutex_);
    voices_.clear();
}

bool AudioOut::open()
{
    if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
        return false;
    SDL_AudioSpec want{}, have{};
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = &AudioOut::callback;
    want.userdata = this;
    device_ = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!device_)
        return false;
    rate_ = have.freq;
    std::printf("audio device: %d Hz, format 0x%x, %d channels, %d samples a callback\n", have.freq,
                unsigned(have.format), int(have.channels), int(have.samples));
    SDL_PauseAudioDevice(device_, 0);
    return true;
}

void AudioOut::open_offline(int rate)
{
    offline_ = true;
    rate_ = rate;
}

size_t AudioOut::clipped()
{
    Hold lock(*this);
    const size_t n = clipped_;
    clipped_ = 0;
    return n;
}

uint32_t AudioOut::play(std::shared_ptr<const Pcm> pcm, uint16_t source, bool loop, float volume, float pan, int group)
{
    if ((!device_ && !offline_) || !pcm || pcm->samples.empty())
        return 0;
    Voice v;
    v.step = double(pcm->rate) / rate_;
    v.pcm = std::move(pcm);
    v.source = source;
    v.loop = loop;
    v.volume = volume;
    v.pan = pan;
    v.group = std::clamp(group, 0, 3);
    Hold lock(*this);
    v.handle = next_handle_++;
    v.born = mixed_;
    if (voices_.size() >= kMaxVoices) {
        // Full: a short sound makes way, never what fills the room. The oldest object sound went before, whatever
        // it was, and the oldest is the jukebox's song or a fountain's loop: the music stopped for a footstep
        // (the user at the diner, 2026-11-17: "the juke box is on but no music is playing ... there are some
        // sounds that should stick or take priority"). Now the oldest one-shot effect, else the oldest one-shot
        // voice; songs, loops and sounds still waiting for their sample stay. With none to spare a new one-shot
        // is not played, and a new loop is added over the count.
        // Of those, the one heard least goes first: one out of earshot (a screen's width off: placed at no
        // volume, and still holding a voice) before any that can be heard (the user: "sounds that can't be
        // heard that are at a distance, are these not cut before these?"), then the quieter, an effect before
        // a voice, the older.
        auto one_shot = [](const Voice &o) { return o.source != 0 && !o.loop && !o.stream && !o.pending; };
        auto heard = [&](const Voice &o) {   // in tenths of full, a voice counted a step louder than an effect
            const float g = o.volume * o.gain * groups_[o.group];
            return (g <= 0.004f ? 0 : 1 + int(std::min(g, 1.0f) * 10.0f)) * 2 + (g > 0.004f && o.group != 0 ? 1 : 0);
        };
        auto old = voices_.end();
        for (auto it = voices_.begin(); it != voices_.end(); ++it)
            if (one_shot(*it) && (old == voices_.end() || heard(*it) < heard(*old)))
                old = it;
        if (old != voices_.end()) {
            if (heard(*old) == 0)
                made_way_silent_++;
            voices_.erase(old);
            made_way_++;
        } else if (!loop) {
            not_played_++;
            return 0;
        }
    }
    voices_.push_back(std::move(v));
    return voices_.back().handle;
}

uint32_t AudioOut::play(std::unique_ptr<Stream> stream, uint16_t source, float volume, int group)
{
    if ((!device_ && !offline_) || !stream || stream->rate() <= 0)
        return 0;
    Voice v;
    v.step = double(stream->rate()) / rate_;
    v.stream = std::make_shared<Voice::Reading>();
    v.stream->stream = std::move(stream);
    v.source = source;
    v.volume = volume;
    v.group = std::clamp(group, 0, 3);
    Hold lock(*this);
    v.handle = next_handle_++;
    v.born = mixed_;
    voices_.push_back(std::move(v));
    return voices_.back().handle;
}

uint32_t AudioOut::play_pending(uint16_t source, float volume, int group, bool loop)
{
    if (!device_ && !offline_)
        return 0;
    Voice v;
    v.pending = true;
    v.loop = loop;   // (kept when its sample is attached)
    v.source = source;
    v.volume = volume;
    v.group = std::clamp(group, 0, 3);
    Hold lock(*this);
    v.handle = next_handle_++;
    v.born = mixed_;
    voices_.push_back(std::move(v));
    return voices_.back().handle;
}

bool AudioOut::attach(uint32_t handle, std::unique_ptr<Stream> stream)
{
    Hold lock(*this);
    for (auto it = voices_.begin(); it != voices_.end(); ++it)
        if (it->handle == handle && it->pending) {
            if (!stream || stream->rate() <= 0) {
                voices_.erase(it);
                return false;
            }
            it->step = double(stream->rate()) / rate_;
            it->stream = std::make_shared<Voice::Reading>();
            it->stream->stream = std::move(stream);
            it->pending = false;
            return true;
        }
    return false;
}

bool AudioOut::attach(uint32_t handle, std::shared_ptr<const Pcm> pcm)
{
    Hold lock(*this);
    for (auto it = voices_.begin(); it != voices_.end(); ++it)
        if (it->handle == handle && it->pending) {
            if (!pcm || pcm->samples.empty()) {
                voices_.erase(it);
                return false;
            }
            it->step = double(pcm->rate) / rate_;
            it->pcm = std::move(pcm);
            it->pending = false;
            return true;
        }
    return false;
}

bool AudioOut::playing(uint32_t handle) const
{
    if (handle == 0)
        return false;
    if (handle < refreshed_handles_.load(std::memory_order_acquire)) {   // mixed since it was made: the mirror says
        for (size_t i = 0; i < kLiveSlots; i++) {
            const uint32_t h = live_[i].load(std::memory_order_relaxed);
            if (h == handle)
                return true;
            if (h == 0)
                return false;
        }
        return false;
    }
    Hold lock(*this);
    for (const Voice &v : voices_)
        if (v.handle == handle)
            return !finished(v);
    return false;
}

void AudioOut::refresh_live()
{
    size_t n = 0;
    for (const Voice &v : voices_)
        if (n < kLiveSlots && !finished(v))
            live_[n++].store(v.handle, std::memory_order_relaxed);
    for (; n < kLiveSlots; n++)
        live_[n].store(0, std::memory_order_relaxed);
    refreshed_handles_.store(next_handle_, std::memory_order_release);
}

void AudioOut::stop_handle(uint32_t handle)
{
    Hold lock(*this);
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [&](const Voice &v) { return v.handle == handle; }),
                  voices_.end());
}

void AudioOut::set_volume(uint32_t handle, float volume)
{
    Hold lock(*this);
    for (Voice &v : voices_)
        if (v.handle == handle)
            v.volume = volume;
}

void AudioOut::stop(uint16_t source)
{
    Hold lock(*this);
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [&](const Voice &v) { return v.source == source; }),
                  voices_.end());
}

void AudioOut::stop_all()
{
    Hold lock(*this);
    voices_.clear();
}

void AudioOut::place(uint16_t source, float volume, float pan)
{
    Hold lock(*this);
    for (Voice &v : voices_)
        if (v.source == source) {
            v.gain = volume;
            v.pan = pan;
        }
}

bool AudioOut::exe_law()
{
    static const bool old = std::getenv("TS_SOUND_LAW_OLD") != nullptr;
    return !old;
}

void AudioOut::set_class(uint32_t handle, int spl, bool unplaced)
{
    Hold lock(*this);
    for (Voice &v : voices_)
        if (v.handle == handle) {
            v.spl = spl;
            v.unplaced = unplaced;
            if (unplaced && exe_law()) {
                v.gain = 1;
                v.pan = 0;
            }
        }
}

std::vector<std::pair<uint16_t, int>> AudioOut::source_classes() const
{
    Hold lock(*this);
    std::vector<std::pair<uint16_t, int>> out;
    for (const Voice &v : voices_)
        if (v.source && !v.unplaced && std::find(out.begin(), out.end(), std::make_pair(v.source, v.spl)) == out.end())
            out.emplace_back(v.source, v.spl);
    return out;
}

void AudioOut::place(uint16_t source, int spl, float volume, float pan)
{
    Hold lock(*this);
    for (Voice &v : voices_)
        if (v.source == source && v.spl == spl && !v.unplaced) {
            v.gain = volume;
            v.pan = pan;
        }
}

void AudioOut::pause(bool paused, bool keep_new)
{
    Hold lock(*this);
    if (paused && !paused_)
        paused_at_ = mixed_;
    paused_ = paused;
    keep_new_ = paused && keep_new;
}

void AudioOut::set_group_volume(int group, float volume)
{
    Hold lock(*this);
    if (group >= 0 && group < 4)
        groups_[group] = std::clamp(volume, 0.0f, 1.0f);
}

int AudioOut::voices_of(uint16_t source) const
{
    Hold lock(*this);
    int n = 0;
    for (const Voice &v : voices_)
        n += v.source == source;
    return n;
}

std::vector<uint16_t> AudioOut::sources() const
{
    Hold lock(*this);
    std::vector<uint16_t> out;
    for (const Voice &v : voices_)
        if (v.source && std::find(out.begin(), out.end(), v.source) == out.end())
            out.push_back(v.source);
    return out;
}

bool AudioOut::finished(const Voice &v) const
{
    if (v.pending)
        return false;
    if (v.stream)
        return v.ended && v.pos >= double(v.buffered);
    return !v.loop && size_t(v.pos) >= v.pcm->samples.size() / size_t(v.pcm->channels);
}

void AudioOut::callback(void *self, Uint8 *stream, int len)
{
    AudioOut &a = *static_cast<AudioOut *>(self);
    int16_t *out = reinterpret_cast<int16_t *>(stream);
    a.mix(out, len / 4);
    // For the log: that the device asks, and how loud what it gets is.
    int peak = 0;
    for (int i = 0; i < len / 2; i++)
        peak = std::max(peak, std::abs(int(out[i])));
    a.callbacks_++;
    a.peak_ = std::max(a.peak_.load(), peak);
}

std::string AudioOut::report()
{
    Hold lock(*this);
    char buf[520];
    const int callbacks_seen = callbacks_.exchange(0);
    int n = std::snprintf(buf, sizeof buf, "audio: %d callbacks, peak %d, %d voices%s", callbacks_seen,
                          peak_.exchange(0), int(voices_.size()), paused_ ? ", paused" : "");
    if ((made_way_ || not_played_) && n > 0 && n < int(sizeof buf))   // (full: see play())
        std::snprintf(buf + n, sizeof buf - size_t(n), "; full: %d short sounds made way (%d of them out of earshot), %d not played",
                      made_way_, made_way_silent_, not_played_);
    made_way_ = made_way_silent_ = not_played_ = 0;
    // The mixing's time, the lock's part of it, and what others waited for the lock.
    const int calls = std::max(1, callbacks_seen);
    n = int(std::strlen(buf));
    if (n < int(sizeof buf))
        std::snprintf(buf + n, sizeof buf - size_t(n),
                      "; mixing %.2f ms a callback (longest %.2f), %.1f voices of them %.1f at no volume, its lock held %.3f (longest %.2f); "
                      "waits for the lock %u, %.2f ms in all (longest %.2f)",
                      mix_us_.exchange(0) / 1000.0 / calls, mix_longest_us_.exchange(0) / 1000.0, double(mixed_voices_.exchange(0)) / calls,
                      double(silent_voices_.exchange(0)) / calls, held_us_.exchange(0) / 1000.0 / calls,
                      held_longest_us_.exchange(0) / 1000.0, unsigned(waits_.exchange(0)), waited_us_.exchange(0) / 1000.0,
                      waited_longest_us_.exchange(0) / 1000.0);
    return buf;
}

void AudioOut::mix(int16_t *out, int frames)
{
    const auto t_mix = MixClock::now();
    std::vector<float> &acc = mix_;
    acc.assign(size_t(frames) * 2, 0.0f);
    std::vector<Mixing> &now = mixing_;
    now.clear();
    uint32_t held_us = 0;
    std::unique_lock<std::mutex> lock(mutex_);
    const bool whole = hold_through_mix.load(std::memory_order_relaxed);
    // What plays, as it stands now.
    for (Voice &v : voices_) {
        if (v.pending)
            continue;   // its sound still on its way
        if (paused_ && v.source != 0 && v.source != kMapSource) {
            // The game waits: its objects' sounds hold, but for a message's own sting
            // (started just before it came up, or within a second of it).
            const uint64_t early = uint64_t(rate_) / 4, late = uint64_t(rate_);
            // (Never a loop: one started just before the box came up went on for as long as it was
            // open, "the sound of the slot machine plays forever", the user, 2026-11-18.)
            if (!keep_new_ || v.loop || v.born + early < paused_at_ || v.born > paused_at_ + late)
                continue;
        }
        float g = v.volume * v.gain * groups_[v.group];
        const bool law = exe_law();
        if (law)   // 0-1 as a straight line over 40 dB
            g = g <= 0.0f ? 0.0f : g >= 1.0f ? 1.0f : std::pow(10.0f, -2.0f * (1.0f - g));
        Mixing m;
        m.handle = v.handle;
        m.pcm = v.pcm;
        m.stream = v.stream;
        m.buffered = v.buffered;
        m.ended = v.ended;
        m.loop = v.loop;
        m.pos = v.pos;
        m.step = v.step;
        if (law) {   // the far channel down by up to 100 dB at the pan's end
            const float far = std::pow(10.0f, -5.0f * std::min(1.0f, std::fabs(v.pan)));
            m.left = v.pan > 0 ? g * far : g;
            m.right = v.pan < 0 ? g * far : g;
        } else {
            m.left = g * std::min(1.0f, 1.0f - v.pan);
            m.right = g * std::min(1.0f, 1.0f + v.pan);
        }
        now.push_back(std::move(m));
    }
    if (!whole) {
        held_us += us_since(t_mix);
        lock.unlock();
    }
    // Mixed: a change made meanwhile (a voice stopped or placed, the pause) is heard from the next callback,
    // as when its maker waited for this one's end.
    const bool mix_all = mix_silent.load(std::memory_order_relaxed);
    uint32_t silent = 0;
    for (Mixing &v : now) {
        const float left = v.left, right = v.right;
        if (v.stream) {
            // Decoded as needed: enough frames for this callback at its rate, plus one.
            Stream &stream = *v.stream->stream;
            std::vector<int16_t> &buffer = v.stream->buffer;
            const int ch = stream.channels();
            const size_t need = size_t(std::ceil(double(frames) * v.step)) + 2;
            const size_t read_at = std::min(size_t(v.pos), v.buffered);
            if (!v.ended && v.buffered - read_at < need) {
                const size_t keep = v.buffered - read_at;   // unread frames move to the front
                if (keep)
                    std::memmove(buffer.data(), buffer.data() + read_at * size_t(ch), keep * size_t(ch) * 2);
                v.pos -= double(read_at);
                v.buffered = keep;
                buffer.resize((keep + need * 2) * size_t(ch));
                const size_t got = stream.read(buffer.data() + keep * size_t(ch), need * 2);
                v.buffered += got;
                if (got == 0)
                    v.ended = true;
            }
            for (int i = 0; i < frames; i++) {
                const size_t at = size_t(v.pos);
                if (at >= v.buffered)
                    break;
                const float l = buffer[at * size_t(ch)], r = ch == 2 ? buffer[at * size_t(ch) + 1] : l;
                acc[size_t(i) * 2] += l * left;
                acc[size_t(i) * 2 + 1] += r * right;
                v.pos += v.step;
            }
            continue;
        }
        const Pcm &p = *v.pcm;
        const size_t count = p.samples.size() / size_t(p.channels);
        if (left == 0.0f && right == 0.0f && !mix_all) {
            // Not heard (out of earshot: placed at no volume, and still a voice): stepped through the callback
            // as the mixing below steps it, the same sums in the same order, nothing read and nothing added
            // (what it would add is zero). A diner's thirty voices are mostly these.
            const double limit = double(count);
            for (int i = 0; i < frames; i++) {
                if (v.pos >= limit) {
                    if (!v.loop)
                        break;
                    v.pos -= limit;
                }
                v.pos += v.step;
            }
            silent++;
            continue;
        }
        for (int i = 0; i < frames; i++) {
            size_t at = size_t(v.pos);
            if (at >= count) {
                if (!v.loop)
                    break;
                v.pos -= double(count);
                at = size_t(v.pos);
            }
            float l, r;
            if (p.channels == 2) {
                l = p.samples[at * 2];
                r = p.samples[at * 2 + 1];
            } else {
                l = r = p.samples[at];
            }
            acc[size_t(i) * 2] += l * left;
            acc[size_t(i) * 2 + 1] += r * right;
            v.pos += v.step;
        }
    }
    size_t clipped = 0;
    for (size_t i = 0; i < acc.size(); i++) {
        const float s = acc[i] * 0.7f;
        clipped += s > 32767.0f || s < -32768.0f;
        out[i] = int16_t(std::clamp(s, -32768.0f, 32767.0f));
    }
    // Where each voice got to (one stopped meanwhile is not there), the finished ones gone.
    const auto t_back = MixClock::now();
    if (!whole)
        lock.lock();
    for (const Mixing &m : now)
        for (Voice &v : voices_)
            if (v.handle == m.handle) {
                v.pos = m.pos;
                v.buffered = m.buffered;
                v.ended = m.ended;
                break;
            }
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [&](const Voice &v) { return finished(v); }),
                  voices_.end());
    refresh_live();
    mixed_ += uint64_t(frames);
    clipped_ += clipped;
    lock.unlock();
    mixed_voices_ += uint32_t(now.size());
    silent_voices_ += silent;
    now.clear();   // (the last holder of a stopped voice's sound lets it go here, the lock not held)
    const uint32_t mix_us = us_since(t_mix);
    held_us = whole ? mix_us : held_us + us_since(t_back);
    mix_us_ += mix_us;
    held_us_ += held_us;
    note_longest(mix_longest_us_, mix_us);
    note_longest(held_longest_us_, held_us);
}

} // namespace ts

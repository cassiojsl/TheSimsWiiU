// MP3 music, decoded a frame at a time as it plays (a song whole would be
// tens of megabytes of samples), with minimp3 (CC0, third_party/minimp3).
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
#include "files/install.h"

#include "audio/sound.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ts {

namespace {

class Mp3Stream : public Stream {
public:
    explicit Mp3Stream(std::vector<uint8_t> bytes) : bytes_(std::move(bytes))
    {
        mp3dec_init(&dec_);
        decode_frame();   // the first frame tells the rate and channels
    }

    int rate() const override { return rate_; }
    int channels() const override { return channels_; }

    size_t read(int16_t *out, size_t frames) override
    {
        size_t done = 0;
        while (done < frames) {
            if (at_ >= have_ && !decode_frame())
                break;
            const size_t n = std::min(frames - done, have_ - at_);
            std::memcpy(out + done * size_t(channels_), pcm_ + at_ * size_t(channels_), n * size_t(channels_) * 2);
            at_ += n;
            done += n;
        }
        return done;
    }

private:
    bool decode_frame()
    {
        at_ = have_ = 0;
        while (pos_ < bytes_.size()) {
            mp3dec_frame_info_t info{};
            const int samples = mp3dec_decode_frame(&dec_, bytes_.data() + pos_, int(bytes_.size() - pos_), pcm_, &info);
            if (info.frame_bytes == 0)
                return false;   // nothing more to find
            pos_ += size_t(info.frame_bytes);
            if (samples > 0) {
                if (info.channels != channels_ && have_any_)
                    continue;   // a change of channels mid-song: skip such frames
                channels_ = info.channels;
                rate_ = info.hz;
                have_any_ = true;
                have_ = size_t(samples);
                return true;
            }
        }
        return false;
    }

    std::vector<uint8_t> bytes_;
    mp3dec_t dec_{};
    int16_t pcm_[MINIMP3_MAX_SAMPLES_PER_FRAME];
    size_t pos_ = 0, at_ = 0, have_ = 0;
    int rate_ = 44100, channels_ = 2;
    bool have_any_ = false;
};

// From a file: a window of it kept, topped up as the decoder reaches its end.
class Mp3FileStream : public Stream {
public:
    explicit Mp3FileStream(std::FILE *f) : file_(f), buf_(kWindow)
    {
        mp3dec_init(&dec_);
        fill();
        decode_frame();
    }
    ~Mp3FileStream() override
    {
        if (file_)
            {
                std::lock_guard<std::mutex> card(card_mutex());
                std::fclose(file_);
            }
    }
    int rate() const override { return rate_; }
    int channels() const override { return channels_; }
    size_t read(int16_t *out, size_t frames) override
    {
        size_t done = 0;
        while (done < frames) {
            if (at_ >= have_ && !decode_frame())
                break;
            const size_t n = std::min(frames - done, have_ - at_);
            std::memcpy(out + done * size_t(channels_), pcm_ + at_ * size_t(channels_), n * size_t(channels_) * 2);
            at_ += n;
            done += n;
        }
        return done;
    }
    bool ok() const { return have_any_; }

private:
    static constexpr size_t kWindow = 64 * 1024, kLow = 16 * 1024;   // a frame is under 2 KB
    void fill()
    {
        if (pos_ > 0) {   // what's left to the front, then read after it
            std::memmove(buf_.data(), buf_.data() + pos_, len_ - pos_);
            len_ -= pos_;
            pos_ = 0;
        }
        if (file_ && len_ < buf_.size()) {
            const size_t got = std::fread(buf_.data() + len_, 1, buf_.size() - len_, file_);
            len_ += got;
            if (got == 0) {
                {
                std::lock_guard<std::mutex> card(card_mutex());
                std::fclose(file_);
            }
                file_ = nullptr;
            }
        }
    }
    bool decode_frame()
    {
        at_ = have_ = 0;
        for (;;) {
            if (len_ - pos_ < kLow && file_)
                fill();
            if (pos_ >= len_)
                return false;
            mp3dec_frame_info_t info{};
            const int samples = mp3dec_decode_frame(&dec_, buf_.data() + pos_, int(len_ - pos_), pcm_, &info);
            if (info.frame_bytes == 0)
                return false;
            pos_ += size_t(info.frame_bytes);
            if (samples > 0) {
                if (info.channels != channels_ && have_any_)
                    continue;
                channels_ = info.channels;
                rate_ = info.hz;
                have_any_ = true;
                have_ = size_t(samples);
                return true;
            }
        }
    }

    std::FILE *file_;
    std::vector<uint8_t> buf_;
    size_t len_ = 0, pos_ = 0;
    mp3dec_t dec_{};
    int16_t pcm_[MINIMP3_MAX_SAMPLES_PER_FRAME];
    size_t at_ = 0, have_ = 0;
    int rate_ = 44100, channels_ = 2;
    bool have_any_ = false;
};

} // namespace

std::unique_ptr<Stream> open_mp3_file(const std::string &path)
{
    std::FILE *f = nullptr;
    {
        std::lock_guard<std::mutex> card(card_mutex());   // (the card's one lock: files/install.h)
        f = std::fopen(path.c_str(), "rb");
    }
    if (!f)
        return nullptr;
    auto s = std::make_unique<Mp3FileStream>(f);
    if (!s->ok())
        return nullptr;
    return s;
}

std::unique_ptr<Stream> open_mp3(std::vector<uint8_t> bytes)
{
    auto s = std::make_unique<Mp3Stream>(std::move(bytes));
    if (s->rate() <= 0)
        return nullptr;
    return s;
}

} // namespace ts

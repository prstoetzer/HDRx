#include "audio/sdl_audio.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "util/applog.h"

namespace hdrx {

std::vector<std::string> SdlAudioOut::devices()
{
    std::vector<std::string> out;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return out;
    int n = SDL_GetNumAudioDevices(0);
    for (int i = 0; i < n; i++) {
        const char *name = SDL_GetAudioDeviceName(i, 0);
        if (name) out.push_back(name);
    }
    return out;
}

bool SdlAudioOut::open(std::string &err, const std::string &device, double target_s)
{
    close();
    if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        err = std::string("SDL audio: ") + SDL_GetError();
        return false;
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = 44100;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = &SdlAudioOut::callback;
    want.userdata = this;
    target_frames_ = target_s * 44100;
    // a near-unity resampler for drift control: 0..20 kHz flat
    rs_.init(44100, 44100 * (1 + 1e-7), 19000, 21500, 70, 64);
    in_.clear();
    out_.clear();
    out_pos_ = 0;
    priming_ = true;
    integ_ = 0;
    ring_.reset_capacity(1 << 18);
    dev_ = SDL_OpenAudioDevice(device.empty() ? nullptr : device.c_str(), 0, &want, &have, 0);
    if (dev_ == 0) {
        err = std::string("cannot open audio output: ") + SDL_GetError();
        return false;
    }
    device_name_ = device.empty() ? "default output" : device;
    device_rate_ = have.freq;
    SDL_PauseAudioDevice(dev_, 0);
    log_info("audio", "output %s (%d Hz, %s)", device_name_.c_str(), have.freq, SDL_GetCurrentAudioDriver());
    return true;
}

void SdlAudioOut::close()
{
    if (dev_) {
        SDL_CloseAudioDevice(dev_);
        dev_ = 0;
    }
}

void SdlAudioOut::write(const float *lr, size_t frames)
{
    if (!dev_) return;
    size_t w = ring_.write(lr, frames * 2);
    if (w < frames * 2) overruns_++;
}

void SdlAudioOut::flush() { flush_ = true; }

SdlAudioOut::Stats SdlAudioOut::stats() const
{
    Stats s;
    s.open = dev_ != 0;
    s.device = device_name_;
    s.device_rate = device_rate_;
    s.fill_s = fill_s_;
    s.target_s = target_frames_ / 44100;
    s.ratio_ppm = ratio_ppm_;
    s.underruns = underruns_;
    s.overruns = overruns_;
    s.priming = priming_flag_;
    return s;
}

void SdlAudioOut::callback(void *ud, uint8_t *stream, int len)
{
    static_cast<SdlAudioOut *>(ud)->fill(reinterpret_cast<float *>(stream), len / (int)(2 * sizeof(float)));
}

void SdlAudioOut::fill(float *out, int frames)
{
    if (flush_) {
        flush_ = false;
        ring_.discard_all();
        rs_.reset();
        out_.clear();
        out_pos_ = 0;
        priming_ = true;
        integ_ = 0;
    }
    double avail = ring_.available() / 2.0 + (out_.size() - out_pos_) / 2.0;
    fill_s_ = avail / 44100;
    if (priming_) {
        if (avail < target_frames_) {
            memset(out, 0, sizeof(float) * 2 * frames);
            priming_flag_ = true;
            return;
        }
        priming_ = false;
        priming_flag_ = false;
    }
    if (avail > target_frames_ * 4) {   // far too much queued: drop to the target
        ring_.skip((size_t)((avail - target_frames_) * 2) & ~(size_t)1);
        avail = ring_.available() / 2.0;
    }
    double e = (avail - target_frames_) / target_frames_;
    integ_ += 4e-6 * e * frames / 44100.0 * 100;
    integ_ = std::max(-0.001, std::min(0.001, integ_));
    double adj = std::max(-0.003, std::min(0.003, 0.002 * e + integ_));
    ratio_ppm_ = adj * 1e6;
    rs_.set_step_scale(1 + adj);

    int done = 0;
    while (done < frames) {
        size_t have = (out_.size() - out_pos_) / 2;
        if (have > 0) {
            size_t k = std::min<size_t>(have, (size_t)(frames - done));
            memcpy(out + 2 * done, out_.data() + out_pos_, sizeof(float) * 2 * k);
            out_pos_ += 2 * k;
            done += (int)k;
            continue;
        }
        out_.clear();
        out_pos_ = 0;
        size_t need = rs_.input_needed((size_t)(frames - done)) + 8;
        size_t got_frames = std::min(need, ring_.available() / 2);
        if (got_frames == 0) {
            memset(out + 2 * done, 0, sizeof(float) * 2 * (frames - done));
            underruns_++;
            priming_ = true;
            priming_flag_ = true;
            return;
        }
        in_.resize(got_frames * 2);
        ring_.read(in_.data(), got_frames * 2);
        rs_.process(in_.data(), got_frames, out_);
    }
}

}  // namespace hdrx

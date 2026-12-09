// Audio output through SDL2 (Core Audio on macOS), with a small adaptive
// resampler that keeps the buffer level steady even though the sound card's
// clock and the receiver's clock differ by a few ppm.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "dsp/resampler.h"
#include "util/ring.h"

namespace hdrx {

class SdlAudioOut {
public:
    struct Stats {
        bool open = false;
        std::string device;
        int device_rate = 0;
        double fill_s = 0, target_s = 0;
        double ratio_ppm = 0;
        uint64_t underruns = 0, overruns = 0;
        bool priming = true;
    };

    ~SdlAudioOut() { close(); }
    bool open(std::string &err, const std::string &device = "", double target_s = 0.25);
    void close();
    bool is_open() const { return dev_ != 0; }
    void write(const float *lr, size_t frames);   // from the receiver thread
    void flush();                                  // drop what is queued (on tuning)
    Stats stats() const;
    static std::vector<std::string> devices();

private:
    static void callback(void *ud, uint8_t *stream, int len);
    void fill(float *out, int frames);

    uint32_t dev_ = 0;
    SpscRing<float> ring_{1 << 18};
    dsp::ResamplerC rs_;
    std::vector<float> in_, out_;
    size_t out_pos_ = 0;
    std::atomic<bool> flush_{false};
    bool priming_ = true;
    double integ_ = 0;
    double target_frames_ = 11025;
    std::atomic<double> fill_s_{0}, ratio_ppm_{0};
    std::atomic<uint64_t> underruns_{0}, overruns_{0};
    std::atomic<bool> priming_flag_{true};
    std::string device_name_;
    int device_rate_ = 0;
};

}  // namespace hdrx

// The audio mixer: puts analog audio and nrsc5's digital audio on one timeline,
// delays HD1 to line up with the analog (as an HD Radio receiver does), blends
// between them, and hands finished 44.1 kHz stereo to the outputs.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "dsp/aligner.h"

namespace hdrx {

enum class BlendMode { Auto = 0, DigitalOnly = 1, AnalogOnly = 2 };
enum class AudioSource { None = 0, Analog = 1, Digital = 2 };
const char *blend_mode_name(BlendMode m);
const char *audio_source_name(AudioSource s);

struct MixerConfig {
    BlendMode blend = BlendMode::Auto;
    bool auto_align = true;
    double align_trim_s = 0;     // added to the measured or default lag
    bool auto_level = true;
    float volume = 0.8f;
    bool mute = false;
};

struct MixerStatus {
    AudioSource source = AudioSource::None;
    float fade = 0;               // 0 analog .. 1 digital
    bool analog_ok = false;
    bool digital_ok = false;      // selected program's audio is available
    bool lag_used = false;        // HD1 is being delayed to match the analog
    double lag_s = 0;             // lag in use
    double lag_default_s = 0;
    bool lag_measured = false;
    double lag_measured_s = 0;
    float align_score = 0, align_fine = 0;
    int align_count = 0;
    float level_db = 0;           // digital minus analog, measured
    float analog_gain_db = 0;     // applied to the analog
    uint64_t to_digital = 0, to_analog = 0;
    uint64_t reanchors = 0;
    double buffered_digital_s = 0;  // how far ahead of the output HD1 audio is available
    double latency_s = 0;         // timeline delay of the output
    int program = 0;
    float out_peak_l = 0, out_peak_r = 0;  // dBFS-ish, last ~100 ms
};

class Mixer {
public:
    Mixer();
    void reset(bool am);
    void set_program(int p);
    int program() const { return sel_; }
    void set_config(const MixerConfig &c);
    MixerConfig config() const;
    void set_analog_present(bool present) { analog_present_ = present; }
    // Lag to use until a measurement is available (from the station's common delay).
    void set_default_lag(double s);

    void push_analog(const float *lr, size_t frames);
    void push_digital(int program, const int16_t *lr, size_t frames, bool available);
    // After each pass of samples through nrsc5 and the analog demodulator.
    void flush();

    void set_output(std::function<void(const float *, size_t)> f) { out_ = std::move(f); }
    MixerStatus status() const;
    int64_t timeline() const { return T_; }

private:
    struct Timeline {
        std::vector<float> lr;
        std::vector<uint32_t> lap;
        std::vector<uint8_t> ok;
        size_t cap = 0;
        void init(size_t c);
        void clear();
        void write(int64_t n, float l, float r, bool good)
        {
            size_t i = (size_t)(n & (int64_t)(cap - 1));
            lr[2 * i] = l;
            lr[2 * i + 1] = r;
            lap[i] = (uint32_t)(n / (int64_t)cap) + 1;
            ok[i] = good;
        }
        bool get(int64_t n, float &l, float &r) const
        {
            if (n < 0) return false;
            size_t i = (size_t)(n & (int64_t)(cap - 1));
            if (lap[i] != (uint32_t)(n / (int64_t)cap) + 1 || !ok[i]) return false;
            l = lr[2 * i];
            r = lr[2 * i + 1];
            return true;
        }
        bool has(int64_t n) const
        {
            if (n < 0) return false;
            size_t i = (size_t)(n & (int64_t)(cap - 1));
            return lap[i] == (uint32_t)(n / (int64_t)cap) + 1 && ok[i];
        }
    };

    void render(int64_t n0, int count);
    int64_t lag_frames() const;
    double wanted_lag_s() const;
    void update_lag();

    mutable std::mutex mu_;   // guards config_ and status_
    MixerConfig config_;
    MixerStatus status_;

    const double rate_ = 44100;
    bool am_ = false;
    bool analog_present_ = true;
    int sel_ = 0;
    Timeline A_, D0_, DS_;
    int64_t T_ = 0;           // analog frames written (timeline head)
    int64_t O_ = 0;           // next output position
    int64_t J_ = 0;           // output delay behind the head
    int64_t dig_wr_[8];
    bool anchored_[8];
    std::vector<int16_t> pend_[8];
    std::vector<uint8_t> pend_ok_[8];   // one flag per frame
    double default_lag_s_ = 3.0;
    double lag_in_use_s_ = -1;     // the lag rendering uses (changes only off digital)
    bool lag_pending_ = false;
    double lag_pending_s_ = 0;
    bool have_measured_ = false;
    double measured_lag_s_ = 0;
    int agree_ = 0;
    double candidate_lag_s_ = 0;
    dsp::Aligner aligner_;
    dsp::Aligner::Result last_align_;
    float fade_ = 0;          // 0 analog .. 1 digital
    float mute_gain_ = 0;     // fades in/out on loss of all audio
    AudioSource src_ = AudioSource::None;
    int64_t dig_good_run_ = 0;
    float analog_gain_ = 1.0f;
    float level_offset_db_ = 0;
    std::vector<float> out_buf_, mono_a_, mono_d_;
    float peak_l_ = 0, peak_r_ = 0;
    int peak_n_ = 0;
    std::function<void(const float *, size_t)> out_;
};

}  // namespace hdrx

// Polyphase resampling for interleaved float frames (CH = 1 mono, 2 for complex
// I/Q or stereo). One class covers arbitrary ratios, integer decimation (exact
// ratios take a single-phase fast path) and slowly varying ratios (audio drift
// control).
#pragma once

#include <complex>
#include <string>
#include <vector>

namespace hdrx {
namespace dsp {

template <int CH>
class Resampler {
public:
    // pass_hz/stop_hz describe the band to keep, in Hz of the input signal.
    // They must lie below min(in_rate, out_rate) / 2.
    void init(double in_rate, double out_rate, double pass_hz, double stop_hz, double atten_db = 80,
              int phases = 128, int max_taps = 2047);
    void reset();
    // Multiplies the nominal input/output step (drift control). 1.0 = nominal.
    void set_step_scale(double s) { step_ = nominal_step_ * s; }
    double nominal_step() const { return nominal_step_; }

    // Appends the produced frames to `out`. `in` holds `frames` interleaved frames.
    void process(const float *in, size_t frames, std::vector<float> &out);
    // Frames that `process` would need to make `out_frames` more output frames.
    size_t input_needed(size_t out_frames) const;

    int taps() const { return K_; }
    double in_rate() const { return in_rate_; }
    double out_rate() const { return out_rate_; }
    double delay_out_frames() const { return (K_ / 2.0) / nominal_step_; }

private:
    void dot(const float *x, const float *row, float *acc) const;
    int K_ = 0;          // taps per phase, padded to a multiple of 8/CH (leading zeros)
    int P_ = 128;        // phases
    std::vector<float> rows_;   // (P_+1) rows of K_*CH coefficients (duplicated per channel)
    std::vector<float> buf_;    // history + new input, interleaved
    size_t buf_frames_ = 0;
    double pos_ = 0;            // position of the next output's newest input frame
    double step_ = 1, nominal_step_ = 1;
    double in_rate_ = 1, out_rate_ = 1;
    bool integer_step_ = false;
};

using ResamplerC = Resampler<2>;  // complex I/Q, also stereo audio
using ResamplerR = Resampler<1>;  // mono

// A chain of decimate-by-2 stages followed by one fractional stage, for complex I/Q.
class ResampleChain {
public:
    void init(double in_rate, double out_rate, double pass_hz, double stop_hz, double atten_db = 80);
    void reset();
    void process(const std::complex<float> *in, size_t n, std::vector<std::complex<float>> &out);
    double in_rate() const { return in_rate_; }
    double out_rate() const { return out_rate_; }
    std::string describe() const;
    int total_taps() const;

private:
    std::vector<ResamplerC> stages_;
    std::vector<float> a_, b_;
    double in_rate_ = 0, out_rate_ = 0;
    bool passthrough_ = false;
};

}  // namespace dsp
}  // namespace hdrx

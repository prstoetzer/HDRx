// Averaged power spectrum for displays.
#pragma once

#include <complex>
#include <mutex>
#include <vector>

#include "dsp/fft.h"

namespace hdrx {
namespace dsp {

class SpectrumAnalyzer {
public:
    // fft_size: points; rate: sample rate; updates_per_s: FFTs computed per second
    void init(int fft_size, double rate, double updates_per_s = 25, float avg = 0.35f);
    void reset();
    void push(const std::complex<float> *x, size_t n);
    // Latest averaged spectrum in dBFS, DC in the middle (index size/2). Returns
    // false if nothing has been computed since reset.
    bool get(std::vector<float> &db, uint64_t *serial = nullptr) const;
    int size() const { return n_; }
    double rate() const { return rate_; }

private:
    int n_ = 0;
    double rate_ = 0;
    Fft fft_;
    std::vector<float> win_;
    float win_power_ = 1;
    std::vector<std::complex<float>> frame_;
    std::vector<std::complex<float>> work_;
    std::vector<float> avg_;
    size_t fill_ = 0;
    size_t skip_ = 0;     // samples to skip between frames
    size_t skipped_ = 0;
    float alpha_ = 0.35f;
    bool have_ = false;
    uint64_t serial_ = 0;
    mutable std::mutex mu_;
    std::vector<float> out_db_;
};

}  // namespace dsp
}  // namespace hdrx

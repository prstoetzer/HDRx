// Numerically controlled oscillator for frequency shifting complex samples.
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>

namespace hdrx {
namespace dsp {

class Nco {
public:
    void set(double freq_hz, double rate)
    {
        inc_ = 2 * M_PI * freq_hz / rate;
    }
    double increment() const { return inc_; }
    void reset() { phase_ = 0; }

    // x[i] *= exp(j * phase), phase advancing by the increment.
    void mix(std::complex<float> *x, size_t n)
    {
        if (inc_ == 0) return;
        size_t i = 0;
        while (i < n) {
            size_t blk = std::min<size_t>(n - i, 1024);
            std::complex<double> z(std::cos(phase_), std::sin(phase_));
            std::complex<double> w(std::cos(inc_), std::sin(inc_));
            for (size_t k = 0; k < blk; k++) {
                x[i + k] *= std::complex<float>((float)z.real(), (float)z.imag());
                z *= w;
            }
            phase_ = std::fmod(phase_ + inc_ * (double)blk, 2 * M_PI);
            i += blk;
        }
    }

private:
    double inc_ = 0;
    double phase_ = 0;
};

}  // namespace dsp
}  // namespace hdrx

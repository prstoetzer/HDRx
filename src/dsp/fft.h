// Small radix-2 complex FFT (for displays; nrsc5 uses FFTW internally).
#pragma once

#include <complex>
#include <vector>

namespace hdrx {
namespace dsp {

class Fft {
public:
    explicit Fft(int n = 1024) { init(n); }
    void init(int n);
    int size() const { return n_; }
    // In place, forward (e^-j). Result in natural order (DC at index 0).
    void forward(std::complex<float> *x) const;

private:
    int n_ = 0;
    std::vector<std::complex<float>> tw_;
    std::vector<int> rev_;
};

// Window functions (normalized to peak 1)
std::vector<float> blackman_harris(int n);

}  // namespace dsp
}  // namespace hdrx

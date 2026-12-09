#include "dsp/fft.h"

#include <cmath>

namespace hdrx {
namespace dsp {

void Fft::init(int n)
{
    int p = 1;
    while (p < n) p <<= 1;
    n_ = p;
    tw_.resize(n_ / 2);
    for (int i = 0; i < n_ / 2; i++) {
        double a = -2 * M_PI * i / n_;
        tw_[i] = std::complex<float>((float)std::cos(a), (float)std::sin(a));
    }
    rev_.resize(n_);
    int bits = 0;
    while ((1 << bits) < n_) bits++;
    for (int i = 0; i < n_; i++) {
        int r = 0;
        for (int b = 0; b < bits; b++)
            if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        rev_[i] = r;
    }
}

void Fft::forward(std::complex<float> *x) const
{
    for (int i = 0; i < n_; i++)
        if (i < rev_[i]) std::swap(x[i], x[rev_[i]]);
    for (int len = 2; len <= n_; len <<= 1) {
        int half = len >> 1;
        int step = n_ / len;
        for (int i = 0; i < n_; i += len) {
            for (int j = 0; j < half; j++) {
                std::complex<float> w = tw_[j * step];
                std::complex<float> &a = x[i + j];
                std::complex<float> &b = x[i + j + half];
                std::complex<float> t(w.real() * b.real() - w.imag() * b.imag(),
                                      w.real() * b.imag() + w.imag() * b.real());
                b = a - t;
                a = a + t;
            }
        }
    }
}

std::vector<float> blackman_harris(int n)
{
    std::vector<float> w(n);
    const double a0 = 0.35875, a1 = 0.48829, a2 = 0.14128, a3 = 0.01168;
    for (int i = 0; i < n; i++) {
        double x = 2 * M_PI * i / (n - 1);
        w[i] = (float)(a0 - a1 * std::cos(x) + a2 * std::cos(2 * x) - a3 * std::cos(3 * x));
    }
    return w;
}

}  // namespace dsp
}  // namespace hdrx

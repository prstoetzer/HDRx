#include "dsp/firdes.h"

#include <algorithm>
#include <cmath>

namespace hdrx {
namespace dsp {

double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0, q = x * x / 4.0;
    for (int k = 1; k < 200; k++) {
        term *= q / ((double)k * k);
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

double kaiser_beta(double a)
{
    if (a > 50) return 0.1102 * (a - 8.7);
    if (a >= 21) return 0.5842 * std::pow(a - 21, 0.4) + 0.07886 * (a - 21);
    return 0.0;
}

int kaiser_taps(double atten_db, double transition)
{
    if (transition <= 0) transition = 1e-4;
    int n = (int)std::ceil((atten_db - 7.95) / (14.36 * transition)) + 1;
    return std::max(n, 3);
}

std::vector<float> lowpass(int ntaps, double cutoff, double beta)
{
    std::vector<double> h(ntaps);
    double c = (ntaps - 1) / 2.0;
    double i0b = bessel_i0(beta);
    double sum = 0;
    for (int i = 0; i < ntaps; i++) {
        double t = i - c;
        double x = 2 * cutoff * t;
        double s = (std::fabs(x) < 1e-12) ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
        double r = c > 0 ? t / c : 0;
        double w = bessel_i0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / i0b;
        h[i] = 2 * cutoff * s * w;
        sum += h[i];
    }
    std::vector<float> out(ntaps);
    for (int i = 0; i < ntaps; i++) out[i] = (float)(h[i] / sum);
    return out;
}

std::vector<float> design_lowpass(double fs, double pass_hz, double stop_hz, double atten_db, int max_taps)
{
    double tw = (stop_hz - pass_hz) / fs;
    int n = std::min(kaiser_taps(atten_db, tw), max_taps);
    if ((n & 1) == 0) n++;
    return lowpass(n, (pass_hz + stop_hz) / 2 / fs, kaiser_beta(atten_db));
}

}  // namespace dsp
}  // namespace hdrx

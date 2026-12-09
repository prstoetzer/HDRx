// FIR filter design (Kaiser-windowed sinc).
#pragma once

#include <vector>

namespace hdrx {
namespace dsp {

double bessel_i0(double x);
double kaiser_beta(double atten_db);
// Taps for a Kaiser lowpass with the given attenuation and transition width
// (in cycles per sample).
int kaiser_taps(double atten_db, double transition);
// Lowpass with the cutoff in cycles per sample (0..0.5), unit DC gain.
std::vector<float> lowpass(int ntaps, double cutoff, double beta);
// Lowpass from pass/stop edges in Hz at sample rate fs, at least `atten_db` down.
std::vector<float> design_lowpass(double fs, double pass_hz, double stop_hz, double atten_db, int max_taps = 4095);

}  // namespace dsp
}  // namespace hdrx

// Analog demodulators for the host signal of hybrid HD Radio stations (and for
// stations without HD): FM stereo and synchronous AM. Both take complex samples
// at nrsc5's native rate and produce 44.1 kHz stereo.
#pragma once

#include <complex>
#include <vector>

#include "dsp/resampler.h"

namespace hdrx {
namespace dsp {

struct AnalogStatus {
    bool fm = true;
    // FM
    float pilot = 0;            // pilot injection, fraction of 75 kHz deviation (~0.09 when present)
    bool pilot_locked = false;
    float stereo_blend = 0;     // 0 mono .. 1 full stereo
    float peak_dev_khz = 0;     // peak deviation over the last ~0.5 s
    float noise_db = 0;         // MPX noise above 80 kHz relative to full deviation (lower is better)
    float channel_dbfs = -200;  // power in the +-100 kHz analog channel (excludes the HD sidebands and neighbours)
    float offset_khz = 0;       // mean discriminator output ("IF counter"): tuning error, or the centroid of interference
    // AM
    float carrier_dbfs = -200;
    bool carrier_locked = false;
    float carrier_offset_hz = 0;
    float modulation = 0;       // peak modulation over the last ~0.5 s (1 = 100 %)
};

class FmStereoDemod {
public:
    void init(double in_rate, double out_rate = 44100);
    void reset();
    void set_stereo(bool on) { stereo_enabled_ = on; }
    void set_deemphasis_us(double us);
    // Appends interleaved L/R at out_rate.
    void process(const std::complex<float> *in, size_t n, std::vector<float> &out);
    AnalogStatus status() const { return st_; }

private:
    double in_rate_ = 0, out_rate_ = 44100, mpx_rate_ = 0, mpx2_rate_ = 0;
    ResamplerC chan_;              // native -> /3 channel filter (+-100 kHz)
    ResamplerR mpx_dec_;           // MPX /2 (keep 0..53 kHz)
    ResamplerC audio_;             // (sum, diff) -> 44.1 kHz, 15 kHz lowpass
    std::vector<float> a_, b_, c_, d_;
    std::complex<float> prev_{1, 0};
    double gain_ = 1;              // rad/sample -> deviation fraction
    double diff_gain_ = 1;         // L-R droop correction
    // pilot PLL
    double theta_ = 0, omega_ = 0, omega0_ = 0, alpha_ = 0, beta_ = 0;
    double pi_ = 0, pq_ = 0, plp_ = 0;   // pilot I/Q lowpass state, coefficient
    float pilot_amp_ = 0;
    int lock_count_ = 0;
    bool locked_ = false;
    // stereo blend and de-emphasis
    bool stereo_enabled_ = true;
    float blend_ = 0, blend_rate_ = 0;
    double deemph_a_ = 0;
    float dl_ = 0, dr_ = 0;
    // stats
    float peak_dev_ = 0, peak_hold_ = 0;
    int peak_count_ = 0;
    int noise_blocks_ = 0;
    double dc_ = 0;
    double chan_acc_ = 0;
    size_t chan_n_ = 0;
    float chan_db_ = -200;
    std::vector<float> hp_taps_, hp_hist_;
    size_t hp_pos_ = 0;
    double noise_pow_ = 0;
    AnalogStatus st_;
};

class AmSyncDemod {
public:
    void init(double in_rate, double out_rate = 44100, double bandwidth_hz = 5000);
    void reset();
    void set_bandwidth(double hz);
    double bandwidth() const { return bw_; }
    void process(const std::complex<float> *in, size_t n, std::vector<float> &out);
    AnalogStatus status() const { return st_; }

private:
    double in_rate_ = 0, out_rate_ = 44100, bw_ = 5000;
    ResamplerR audio_;
    std::vector<float> a_, b_;
    double theta_ = 0, omega_ = 0, alpha_ = 0, beta_ = 0;
    std::complex<double> clp_{0, 0};
    double clp_k_ = 0;
    double car_ = 0, car_k_ = 0;
    double dc_ = 0, dc_k_ = 0;
    int lock_count_ = 0;
    bool locked_ = false;
    float peak_mod_ = 0, peak_hold_ = 0;
    int peak_count_ = 0;
    AnalogStatus st_;
};

}  // namespace dsp
}  // namespace hdrx

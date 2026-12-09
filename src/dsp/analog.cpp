#include "dsp/analog.h"

#include "dsp/firdes.h"

#include <algorithm>
#include <cmath>

namespace hdrx {
namespace dsp {

// ------------------------------------------------------------------ FM stereo

void FmStereoDemod::init(double in_rate, double out_rate)
{
    in_rate_ = in_rate;
    out_rate_ = out_rate;
    mpx_rate_ = in_rate / 3;
    mpx2_rate_ = mpx_rate_ / 2;
    // +-100 kHz channel: the hybrid digital sidebands start at 129 kHz.
    chan_.init(in_rate, mpx_rate_, 100e3, 128e3, 75, 1);
    mpx_dec_.init(mpx_rate_, mpx2_rate_, 55e3, mpx2_rate_ - 55e3, 75, 1);
    audio_.init(mpx2_rate_, out_rate, 15e3, 18.6e3, 80, 128);
    gain_ = mpx_rate_ / (2 * M_PI * 75e3);
    // noise probe: MPX above ~80 kHz holds no programme (stereo ends at 53 kHz, RDS at 59 kHz)
    {
        std::vector<float> lp = design_lowpass(mpx_rate_, 68e3, 88e3, 45);
        hp_taps_.assign(lp.size(), 0.0f);
        for (size_t i = 0; i < lp.size(); i++) hp_taps_[i] = -lp[i];
        hp_taps_[lp.size() / 2] += 1.0f;
        hp_hist_.assign(hp_taps_.size(), 0.0f);
    }
    double T = 1.0 / mpx2_rate_;
    double wn = 2 * M_PI * 12.0, zeta = 0.707;
    alpha_ = 2 * zeta * wn * T;
    beta_ = (wn * T) * (wn * T);
    omega0_ = 2 * M_PI * 19000.0 / mpx2_rate_;
    {
        double u = M_PI * 38000.0 / mpx_rate_;
        diff_gain_ = u / std::sin(u);
    }
    plp_ = 1 - std::exp(-2 * M_PI * 80.0 / mpx2_rate_);
    blend_rate_ = (float)(1.0 / (0.4 * out_rate));
    set_deemphasis_us(75);
    reset();
}

void FmStereoDemod::set_deemphasis_us(double us)
{
    deemph_a_ = us > 0 ? std::exp(-1.0 / (out_rate_ * us * 1e-6)) : 0;
}

void FmStereoDemod::reset()
{
    chan_.reset();
    mpx_dec_.reset();
    audio_.reset();
    prev_ = {1, 0};
    std::fill(hp_hist_.begin(), hp_hist_.end(), 0.0f);
    hp_pos_ = 0;
    noise_pow_ = 1;
    noise_blocks_ = 0;
    dc_ = 0;
    chan_acc_ = 0;
    chan_n_ = 0;
    chan_db_ = -200;
    theta_ = 0;
    omega_ = omega0_;
    pi_ = pq_ = 0;
    pilot_amp_ = 0;
    lock_count_ = 0;
    locked_ = false;
    blend_ = 0;
    dl_ = dr_ = 0;
    peak_dev_ = peak_hold_ = 0;
    peak_count_ = 0;
    st_ = AnalogStatus();
    st_.fm = true;
}

void FmStereoDemod::process(const std::complex<float> *in, size_t n, std::vector<float> &out)
{
    // channel filter, /3
    a_.clear();
    chan_.process(reinterpret_cast<const float *>(in), n, a_);
    size_t m = a_.size() / 2;
    // discriminator
    b_.resize(m);
    const std::complex<float> *c = reinterpret_cast<const std::complex<float> *>(a_.data());
    double cacc = 0, vacc = 0;
    for (size_t i = 0; i < m; i++) {
        std::complex<float> d = c[i] * std::conj(prev_);
        prev_ = c[i];
        cacc += std::norm(c[i]);
        float v = (float)(std::atan2(d.imag(), d.real()) * gain_);
        b_[i] = v;
        vacc += v;
        float av = std::fabs(v);
        if (av > peak_dev_) peak_dev_ = av;
    }
    chan_acc_ += cacc;
    chan_n_ += m;
    if (chan_n_ >= (size_t)(0.1 * mpx_rate_)) {
        chan_db_ = (float)(10 * std::log10(chan_acc_ / chan_n_ + 1e-20));
        chan_acc_ = 0;
        chan_n_ = 0;
    }
    // noise probe
    if (!hp_taps_.empty() && m > 0) {
        const size_t L = hp_taps_.size();
        double acc = 0;
        for (size_t i = 0; i < m; i++) {
            hp_hist_[hp_pos_] = b_[i];
            hp_pos_ = (hp_pos_ + 1) % L;
            if ((i & 3) != 0) continue;   // a quarter of the outputs is plenty for a power estimate
            float y = 0;
            size_t k = hp_pos_;
            for (size_t j = 0; j < L; j++) {
                y += hp_taps_[j] * hp_hist_[k];
                if (++k == L) k = 0;
            }
            acc += (double)y * y;
        }
        double p = acc / std::max<size_t>(1, (m + 3) / 4);
        const double mean = vacc / m;
        if (noise_blocks_ < 2) {
            // skip the filter start-up, then seed the averages so a scan can read them after a few hundred ms
            if (++noise_blocks_ == 2) {
                noise_pow_ = p;
                dc_ = mean;
            }
        } else {
            double a = std::min(1.0, m / (0.2 * mpx_rate_));
            noise_pow_ += a * (p - noise_pow_);
            dc_ += a * (mean - dc_);
        }
    }
    peak_count_ += (int)m;
    if (peak_count_ > mpx_rate_ / 2) {
        peak_hold_ = peak_dev_;
        peak_dev_ = 0;
        peak_count_ = 0;
    }
    // MPX /2
    c_.clear();
    mpx_dec_.process(b_.data(), m, c_);
    size_t k = c_.size();
    // pilot PLL and stereo product, interleaved (sum, diff)
    d_.resize(k * 2);
    double err = 0;
    for (size_t i = 0; i < k; i++) {
        double x = c_[i];
        double cs = std::cos(theta_), sn = std::sin(theta_);
        pi_ += plp_ * (x * cs - pi_);
        pq_ += plp_ * (-x * sn - pq_);
        err = std::atan2(pq_, pi_);
        theta_ += omega_ + alpha_ * err;
        omega_ += beta_ * err;
        double lim = 2 * M_PI * 30.0 / mpx2_rate_;
        omega_ = std::max(omega0_ - lim, std::min(omega0_ + lim, omega_));
        if (theta_ > 2 * M_PI) theta_ -= 2 * M_PI;
        // 38 kHz reference for a pilot locked as cos(theta): -sin(2 theta). The
        // discriminator's one-sample difference loses sinc(38k/fs) at 38 kHz: put it back.
        double s2 = 2 * sn * cs;
        d_[2 * i] = (float)x;
        d_[2 * i + 1] = (float)(-2.0 * diff_gain_ * s2 * x);
    }
    pilot_amp_ = (float)(2 * std::sqrt(pi_ * pi_ + pq_ * pq_));
    bool good = pilot_amp_ > 0.025f && std::fabs(err) < 0.35;
    if (good) lock_count_ = std::min(lock_count_ + (int)k, (int)(mpx2_rate_));
    else lock_count_ = std::max(lock_count_ - 2 * (int)k, 0);
    if (!locked_ && lock_count_ > mpx2_rate_ * 0.25) locked_ = true;
    if (locked_ && (lock_count_ == 0 || pilot_amp_ < 0.015f)) locked_ = false;

    // to 44.1 kHz, 15 kHz lowpass on both
    a_.clear();
    audio_.process(d_.data(), k, a_);
    size_t f = a_.size() / 2;
    size_t base = out.size();
    out.resize(base + f * 2);
    float target = (stereo_enabled_ && locked_) ? 1.0f : 0.0f;
    const float g = 0.85f;
    const float da = (float)deemph_a_;
    for (size_t i = 0; i < f; i++) {
        float s = a_[2 * i], dif = a_[2 * i + 1];
        if (blend_ < target) blend_ = std::min(target, blend_ + blend_rate_);
        else if (blend_ > target) blend_ = std::max(target, blend_ - blend_rate_);
        float l = s + blend_ * dif, r = s - blend_ * dif;
        dl_ = da * dl_ + (1 - da) * l;
        dr_ = da * dr_ + (1 - da) * r;
        out[base + 2 * i] = dl_ * g;
        out[base + 2 * i + 1] = dr_ * g;
    }
    st_.fm = true;
    st_.pilot = pilot_amp_;
    st_.pilot_locked = locked_;
    st_.stereo_blend = blend_;
    st_.peak_dev_khz = peak_hold_ * 75.0f;
    st_.noise_db = (float)(10 * std::log10(noise_pow_ + 1e-12));
    st_.channel_dbfs = chan_db_;
    st_.offset_khz = (float)(dc_ * 75.0);
}

// ------------------------------------------------------------------ AM synchronous

void AmSyncDemod::init(double in_rate, double out_rate, double bandwidth_hz)
{
    in_rate_ = in_rate;
    out_rate_ = out_rate;
    double T = 1.0 / in_rate;
    double wn = 2 * M_PI * 6.0, zeta = 0.8;
    alpha_ = 2 * zeta * wn * T;
    beta_ = (wn * T) * (wn * T);
    clp_k_ = 1 - std::exp(-2 * M_PI * 40.0 * T);
    car_k_ = 1 - std::exp(-T / 0.25);
    dc_k_ = 1 - std::exp(-2 * M_PI * 25.0 * T);
    set_bandwidth(bandwidth_hz);
}

void AmSyncDemod::set_bandwidth(double hz)
{
    bw_ = std::max(2000.0, std::min(hz, 10000.0));
    audio_.init(in_rate_, out_rate_, bw_, std::min(bw_ + 900, in_rate_ / 2 - 100), 75, 128);
    reset();
}

void AmSyncDemod::reset()
{
    audio_.reset();
    theta_ = 0;
    omega_ = 0;
    clp_ = {0, 0};
    car_ = 0;
    dc_ = 0;
    lock_count_ = 0;
    locked_ = false;
    peak_mod_ = peak_hold_ = 0;
    peak_count_ = 0;
    st_ = AnalogStatus();
    st_.fm = false;
}

void AmSyncDemod::process(const std::complex<float> *in, size_t n, std::vector<float> &out)
{
    a_.resize(n);
    double lim = 2 * M_PI * 250.0 / in_rate_;
    double err = 0;
    for (size_t i = 0; i < n; i++) {
        std::complex<double> x(in[i].real(), in[i].imag());
        std::complex<double> z = x * std::complex<double>(std::cos(theta_), -std::sin(theta_));
        clp_ += clp_k_ * (z - clp_);
        double mag = std::abs(clp_);
        err = mag > 1e-12 ? std::atan2(clp_.imag(), clp_.real()) : 0;
        theta_ += omega_ + alpha_ * err;
        omega_ += beta_ * err;
        omega_ = std::max(-lim, std::min(lim, omega_));
        if (theta_ > M_PI) theta_ -= 2 * M_PI;
        if (theta_ < -M_PI) theta_ += 2 * M_PI;
        car_ += car_k_ * (mag - car_);
        double v = locked_ ? z.real() : std::abs(z);
        double a = car_ > 1e-12 ? v / car_ : 0;
        dc_ += dc_k_ * (a - dc_);
        float s = (float)(a - dc_);
        a_[i] = s;
        float as = std::fabs(s);
        if (as > peak_mod_) peak_mod_ = as;
    }
    bool good = car_ > 1e-7 && std::fabs(err) < 0.2;
    if (good) lock_count_ = std::min(lock_count_ + (int)n, (int)in_rate_);
    else lock_count_ = std::max(lock_count_ - 2 * (int)n, 0);
    if (!locked_ && lock_count_ > in_rate_ * 0.2) locked_ = true;
    if (locked_ && lock_count_ == 0) locked_ = false;
    peak_count_ += (int)n;
    if (peak_count_ > in_rate_ / 2) {
        peak_hold_ = peak_mod_;
        peak_mod_ = 0;
        peak_count_ = 0;
    }
    b_.clear();
    audio_.process(a_.data(), n, b_);
    size_t base = out.size();
    out.resize(base + b_.size() * 2);
    const float g = 0.8f;
    for (size_t i = 0; i < b_.size(); i++) {
        out[base + 2 * i] = b_[i] * g;
        out[base + 2 * i + 1] = b_[i] * g;
    }
    st_.fm = false;
    st_.carrier_dbfs = car_ > 0 ? (float)(20 * std::log10(car_)) : -200.0f;
    st_.carrier_locked = locked_;
    st_.carrier_offset_hz = (float)(omega_ * in_rate_ / (2 * M_PI));
    st_.modulation = peak_hold_;
}

}  // namespace dsp
}  // namespace hdrx

#include "dsp/resampler.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "dsp/firdes.h"
#include "util/applog.h"

namespace hdrx {
namespace dsp {

template <int CH>
void Resampler<CH>::init(double in_rate, double out_rate, double pass_hz, double stop_hz, double atten_db,
                         int phases, int max_taps)
{
    in_rate_ = in_rate;
    out_rate_ = out_rate;
    nominal_step_ = step_ = in_rate / out_rate;
    double rs = std::round(nominal_step_);
    integer_step_ = rs >= 1 && std::fabs(nominal_step_ - rs) < 1e-12;
    P_ = integer_step_ ? 1 : std::max(phases, 1);

    if (stop_hz <= pass_hz) stop_hz = pass_hz * 1.1 + 1;
    double tw = (stop_hz - pass_hz) / in_rate;
    int K = std::min(kaiser_taps(atten_db, tw), max_taps);
    double fc = (pass_hz + stop_hz) / 2 / in_rate;  // cycles per input sample
    double beta = kaiser_beta(atten_db);
    const int m = 8 / CH;
    K_ = ((K + m - 1) / m) * m;

    rows_.assign((size_t)(P_ + 1) * K_ * CH, 0.0f);
    double c = K / 2.0;
    double i0b = bessel_i0(beta);
    std::vector<double> v(K);
    for (int p = 0; p <= P_; p++) {
        double frac = (double)p / P_;
        double sum = 0;
        for (int k = 0; k < K; k++) {
            double t = k + frac;
            double x = 2 * fc * (t - c);
            double s = std::fabs(x) < 1e-12 ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
            double r = (t - c) / c;
            double w = std::fabs(r) <= 1 ? bessel_i0(beta * std::sqrt(1 - r * r)) / i0b : 0;
            v[k] = 2 * fc * s * w;
            sum += v[k];
        }
        float *row = &rows_[(size_t)p * K_ * CH];
        for (int k = 0; k < K; k++) {
            int j = K_ - 1 - k;  // row index that multiplies x[n - k]
            for (int ch = 0; ch < CH; ch++) row[j * CH + ch] = (float)(v[k] / sum);
        }
    }
    reset();
}

template <int CH>
void Resampler<CH>::reset()
{
    buf_.assign((size_t)(K_ - 1) * CH, 0.0f);
    buf_frames_ = K_ - 1;
    pos_ = K_ - 1;
    step_ = nominal_step_;
}

template <int CH>
inline void Resampler<CH>::dot(const float *x, const float *row, float *acc) const
{
    float a[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    const int n = K_ * CH;
    for (int i = 0; i < n; i += 8)
        for (int l = 0; l < 8; l++) a[l] += x[i + l] * row[i + l];
    if (CH == 1) {
        acc[0] = ((a[0] + a[1]) + (a[2] + a[3])) + ((a[4] + a[5]) + (a[6] + a[7]));
    } else {
        acc[0] = (a[0] + a[2]) + (a[4] + a[6]);
        acc[1] = (a[1] + a[3]) + (a[5] + a[7]);
    }
}

template <int CH>
void Resampler<CH>::process(const float *in, size_t frames, std::vector<float> &out)
{
    if (K_ == 0) return;
    buf_.insert(buf_.end(), in, in + frames * CH);
    buf_frames_ += frames;
    const size_t row_len = (size_t)K_ * CH;
    float y[CH], y2[CH];
    for (;;) {
        size_t n = (size_t)pos_;
        if (n >= buf_frames_) break;
        const float *x = &buf_[(n + 1 - K_) * CH];
        if (P_ == 1) {
            dot(x, rows_.data(), y);
        } else {
            double phi = (pos_ - (double)n) * P_;
            int p = (int)phi;
            if (p >= P_) p = P_ - 1;
            float mu = (float)(phi - p);
            dot(x, &rows_[p * row_len], y);
            if (mu > 1e-6f) {
                dot(x, &rows_[(p + 1) * row_len], y2);
                for (int c = 0; c < CH; c++) y[c] += mu * (y2[c] - y[c]);
            }
        }
        for (int c = 0; c < CH; c++) out.push_back(y[c]);
        pos_ += step_;
    }
    long keep_from = (long)pos_ - (K_ - 1);
    if (keep_from > 0) {
        size_t drop = std::min<size_t>((size_t)keep_from, buf_frames_);
        buf_.erase(buf_.begin(), buf_.begin() + drop * CH);
        buf_frames_ -= drop;
        pos_ -= (double)drop;
    }
}

template <int CH>
size_t Resampler<CH>::input_needed(size_t out_frames) const
{
    if (out_frames == 0) return 0;
    double last = pos_ + (double)(out_frames - 1) * step_;
    long need = (long)last + 1 - (long)buf_frames_;
    return need > 0 ? (size_t)need : 0;
}

template class Resampler<1>;
template class Resampler<2>;

// ------------------------------------------------------------------ chain

void ResampleChain::init(double in_rate, double out_rate, double pass_hz, double stop_hz, double atten_db)
{
    in_rate_ = in_rate;
    out_rate_ = out_rate;
    stages_.clear();
    passthrough_ = std::fabs(in_rate - out_rate) < 1e-9 * in_rate;
    if (passthrough_) return;
    double rate = in_rate;
    while (rate / out_rate >= 2.0 - 1e-12 && rate > 4 * pass_hz) {
        ResamplerC s;
        s.init(rate, rate / 2, pass_hz, rate / 2 - pass_hz, atten_db, 1);
        stages_.push_back(std::move(s));
        rate /= 2;
    }
    if (std::fabs(rate - out_rate) > 1e-9 * rate) {
        double stop = std::min(stop_hz, out_rate - pass_hz);
        stop = std::min(stop, std::min(rate, out_rate) / 2);
        ResamplerC s;
        s.init(rate, out_rate, pass_hz, stop, atten_db, 128);
        stages_.push_back(std::move(s));
    }
}

void ResampleChain::reset()
{
    for (auto &s : stages_) s.reset();
}

void ResampleChain::process(const std::complex<float> *in, size_t n, std::vector<std::complex<float>> &out)
{
    if (passthrough_) {
        out.insert(out.end(), in, in + n);
        return;
    }
    const float *src = reinterpret_cast<const float *>(in);
    size_t frames = n;
    for (size_t i = 0; i < stages_.size(); i++) {
        std::vector<float> &dst = (i & 1) ? b_ : a_;
        dst.clear();
        stages_[i].process(src, frames, dst);
        src = dst.data();
        frames = dst.size() / 2;
    }
    const std::complex<float> *c = reinterpret_cast<const std::complex<float> *>(src);
    out.insert(out.end(), c, c + frames);
}

std::string ResampleChain::describe() const
{
    if (passthrough_) return strprintf("%.0f S/s (no resampling)", in_rate_);
    std::string s = strprintf("%.0f", in_rate_);
    for (auto &st : stages_)
        s += strprintf(" -> %s%.2f (%d taps)", st.nominal_step() == 2.0 ? "/2 " : "", st.out_rate(), st.taps());
    return s;
}

int ResampleChain::total_taps() const
{
    int t = 0;
    for (auto &s : stages_) t += s.taps();
    return t;
}

}  // namespace dsp
}  // namespace hdrx

#include "dsp/aligner.h"

#include <algorithm>
#include <cmath>

namespace hdrx {
namespace dsp {

void Aligner::init(double rate, double min_lag_s, double max_lag_s, double window_s)
{
    rate_ = rate;
    blk_ = 256;
    double erate = rate / blk_;
    kmin_ = (int)std::floor(min_lag_s * erate);
    kmax_ = (int)std::ceil(max_lag_s * erate);
    win_ = (int)(window_s * erate);
    ecap_ = (size_t)(kmax_ - std::min(kmin_, 0) + win_ + 64);
    ea_.assign(ecap_, 0);
    ed_.assign(ecap_, 0);
    va_.assign(ecap_, 0);
    vd_.assign(ecap_, 0);
    wcap_ = (size_t)((max_lag_s - std::min(min_lag_s, 0.0) + window_s + 2) * rate / 4);
    wa_.assign(wcap_, 0);
    wd_.assign(wcap_, 0);
    reset();
}

void Aligner::reset()
{
    eblocks_ = 0;
    acc_a_ = acc_d_ = 0;
    acc_n_ = 0;
    acc_ok_a_ = acc_ok_d_ = true;
    wn_ = 0;
    da_ = dd_ = 0;
    dn_ = 0;
    last_update_block_ = 0;
    std::fill(va_.begin(), va_.end(), 0);
    std::fill(vd_.begin(), vd_.end(), 0);
}

double Aligner::seconds_buffered() const
{
    return (double)std::min<int64_t>(eblocks_, (int64_t)ecap_) * blk_ / rate_;
}

void Aligner::push(const float *a, const float *d, size_t n, bool analog_ok, bool digital_ok)
{
    for (size_t i = 0; i < n; i++) {
        float x = analog_ok ? a[i] : 0.0f;
        float y = digital_ok ? d[i] : 0.0f;
        acc_a_ += (double)x * x;
        acc_d_ += (double)y * y;
        acc_ok_a_ = acc_ok_a_ && analog_ok;
        acc_ok_d_ = acc_ok_d_ && digital_ok;
        if (++acc_n_ == blk_) {
            size_t e = (size_t)(eblocks_ % (int64_t)ecap_);
            ea_[e] = (float)std::log(std::sqrt(acc_a_ / blk_) + 1e-4);
            ed_[e] = (float)std::log(std::sqrt(acc_d_ / blk_) + 1e-4);
            va_[e] = acc_ok_a_;
            vd_[e] = acc_ok_d_;
            eblocks_++;
            acc_a_ = acc_d_ = 0;
            acc_n_ = 0;
            acc_ok_a_ = acc_ok_d_ = true;
        }
        da_ += x;
        dd_ += y;
        if (++dn_ == 4) {
            size_t w = (size_t)(wn_ % (int64_t)wcap_);
            wa_[w] = da_ * 0.25f;
            wd_[w] = dd_ * 0.25f;
            wn_++;
            da_ = dd_ = 0;
            dn_ = 0;
        }
    }
}

bool Aligner::update(Result &r, double every_s)
{
    int64_t every = (int64_t)(every_s * rate_ / blk_);
    if (eblocks_ - last_update_block_ < every) return false;
    int64_t need = (int64_t)win_ + std::max(kmax_, 0) + 4;
    if (eblocks_ < (int64_t)win_ + 8) return false;
    last_update_block_ = eblocks_;

    const int64_t newest = eblocks_ - 1;
    const int64_t oldest = std::max<int64_t>(0, eblocks_ - (int64_t)ecap_);
    auto E = [&](const std::vector<float> &v, int64_t i) { return v[(size_t)(i % (int64_t)ecap_)]; };
    auto V = [&](const std::vector<uint8_t> &v, int64_t i) { return v[(size_t)(i % (int64_t)ecap_)] != 0; };

    double best = -2;
    int bestk = 0;
    int kmax = (int)std::min<int64_t>(kmax_, newest - oldest - win_);
    if (kmax < kmin_) return false;
    std::vector<double> score((size_t)(kmax - kmin_ + 1), -2.0);
    for (int k = kmin_; k <= kmax; k++) {
        // digital block i matches analog block i + k
        int64_t i1 = newest - std::max(k, 0);
        int64_t i0 = i1 - win_ + 1;
        if (i0 + std::min(k, 0) < oldest) continue;
        double sa = 0, sd = 0, saa = 0, sdd = 0, sad = 0;
        int cnt = 0;
        for (int64_t i = i0; i <= i1; i++) {
            int64_t ia = i + k;
            if (!V(vd_, i) || !V(va_, ia)) continue;
            double x = E(ea_, ia), y = E(ed_, i);
            sa += x; sd += y; saa += x * x; sdd += y * y; sad += x * y;
            cnt++;
        }
        if (cnt < win_ / 2) continue;
        double ma = sa / cnt, md = sd / cnt;
        double va = saa / cnt - ma * ma, vd = sdd / cnt - md * md;
        if (va < 1e-6 || vd < 1e-6) continue;
        double c = (sad / cnt - ma * md) / std::sqrt(va * vd);
        score[(size_t)(k - kmin_)] = c;
        if (c > best) { best = c; bestk = k; }
    }
    (void)need;
    if (best < -1) return false;

    // waveform refinement around the envelope peak, on the /4 decimated audio
    double lag_frames = (double)bestk * blk_;
    float fine = 0;
    bool refined = false;
    {
        const double wrate = rate_ / 4;
        int64_t center = (int64_t)std::llround(lag_frames / 4);
        int span = blk_ / 4 + 8;
        int len = (int)(0.8 * wrate);
        int64_t w_new = wn_ - 1;
        int64_t w_old = std::max<int64_t>(0, wn_ - (int64_t)wcap_);
        auto WA = [&](int64_t i) { return wa_[(size_t)(i % (int64_t)wcap_)]; };
        auto WD = [&](int64_t i) { return wd_[(size_t)(i % (int64_t)wcap_)]; };
        // digital window [j0, j0+len) against analog [j0+lag, ...)
        int64_t j1 = w_new - (center + span) - 1;
        int64_t j0 = j1 - len;
        if (j0 + center - span >= w_old && j0 >= w_old) {
            double bestc = -2;
            int bestd = 0;
            std::vector<double> cs(2 * span + 1, 0);
            double sdd = 0;
            for (int64_t j = j0; j < j0 + len; j++) sdd += (double)WD(j) * WD(j);
            for (int dl = -span; dl <= span; dl++) {
                double sad = 0, saa = 0;
                for (int64_t j = j0; j < j0 + len; j++) {
                    double x = WA(j + center + dl), y = WD(j);
                    sad += x * y;
                    saa += x * x;
                }
                double c = (saa > 0 && sdd > 0) ? sad / std::sqrt(saa * sdd) : 0;
                cs[dl + span] = c;
                if (c > bestc) { bestc = c; bestd = dl; }
            }
            if (bestc > 0.3) {
                double frac = 0;
                int idx = bestd + span;
                if (idx > 0 && idx < 2 * span) {
                    double y0 = cs[idx - 1], y1 = cs[idx], y2 = cs[idx + 1];
                    double den = y0 - 2 * y1 + y2;
                    if (std::fabs(den) > 1e-12) frac = 0.5 * (y0 - y2) / den;
                }
                lag_frames = ((double)center + bestd + frac) * 4.0;
                refined = true;
            }
            fine = (float)bestc;
        }
    }

    // level difference over the aligned window
    double pa = 0, pd = 0;
    int cnt = 0;
    int k = (int)std::llround(lag_frames / blk_);
    for (int64_t i = newest - std::max(k, 0) - win_ + 1; i <= newest - std::max(k, 0); i++) {
        if (i < oldest || i + k < oldest || i + k > newest) continue;
        if (!V(vd_, i) || !V(va_, i + k)) continue;
        pa += std::exp(2.0 * E(ea_, i + k));
        pd += std::exp(2.0 * E(ed_, i));
        cnt++;
    }
    r.valid = true;
    r.lag_s = lag_frames / rate_;
    r.score = (float)best;
    r.fine_score = fine;
    r.refined = refined;
    r.level_db = (cnt > 0 && pa > 0 && pd > 0) ? (float)(10 * std::log10(pd / pa)) : 0.0f;
    return true;
}

}  // namespace dsp
}  // namespace hdrx

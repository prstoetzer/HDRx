#include "dsp/spectrum.h"

#include <algorithm>
#include <cmath>

namespace hdrx {
namespace dsp {

void SpectrumAnalyzer::init(int fft_size, double rate, double updates_per_s, float avg)
{
    fft_.init(fft_size);
    n_ = fft_.size();
    rate_ = rate;
    win_ = blackman_harris(n_);
    double s = 0;
    for (float w : win_) s += w;
    win_power_ = (float)(s * s);
    frame_.assign(n_, {});
    work_.assign(n_, {});
    avg_.assign(n_, 0.0f);
    double per = rate / std::max(updates_per_s, 0.1);
    skip_ = per > n_ ? (size_t)(per - n_) : 0;
    alpha_ = avg;
    reset();
}

void SpectrumAnalyzer::reset()
{
    fill_ = 0;
    skipped_ = 0;
    have_ = false;
    std::fill(avg_.begin(), avg_.end(), 0.0f);
    std::lock_guard<std::mutex> lk(mu_);
    out_db_.clear();
}

void SpectrumAnalyzer::push(const std::complex<float> *x, size_t n)
{
    if (n_ == 0) return;
    size_t i = 0;
    while (i < n) {
        if (skipped_ < skip_) {
            size_t k = std::min(n - i, skip_ - skipped_);
            skipped_ += k;
            i += k;
            continue;
        }
        size_t k = std::min(n - i, (size_t)n_ - fill_);
        std::copy(x + i, x + i + k, frame_.begin() + fill_);
        fill_ += k;
        i += k;
        if (fill_ == (size_t)n_) {
            for (int j = 0; j < n_; j++) work_[j] = frame_[j] * win_[j];
            fft_.forward(work_.data());
            float a = have_ ? alpha_ : 1.0f;
            for (int j = 0; j < n_; j++) {
                float p = std::norm(work_[j]) / win_power_;
                avg_[j] += a * (p - avg_[j]);
            }
            have_ = true;
            fill_ = 0;
            skipped_ = 0;
            std::lock_guard<std::mutex> lk(mu_);
            out_db_.resize(n_);
            int half = n_ / 2;
            for (int j = 0; j < n_; j++) {
                int src = (j + half) % n_;
                out_db_[j] = 10.0f * std::log10(avg_[src] + 1e-20f);
            }
            serial_++;
        }
    }
}

bool SpectrumAnalyzer::get(std::vector<float> &db, uint64_t *serial) const
{
    std::lock_guard<std::mutex> lk(mu_);
    if (out_db_.empty()) return false;
    db = out_db_;
    if (serial) *serial = serial_;
    return true;
}

}  // namespace dsp
}  // namespace hdrx

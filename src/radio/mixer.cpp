#include "radio/mixer.h"

#include <algorithm>
#include <cmath>

#include "util/applog.h"

namespace hdrx {

const char *blend_mode_name(BlendMode m)
{
    switch (m) {
    case BlendMode::Auto: return "auto";
    case BlendMode::DigitalOnly: return "digital";
    case BlendMode::AnalogOnly: return "analog";
    }
    return "?";
}

const char *audio_source_name(AudioSource s)
{
    switch (s) {
    case AudioSource::None: return "none";
    case AudioSource::Analog: return "analog";
    case AudioSource::Digital: return "digital";
    }
    return "?";
}

void Mixer::Timeline::init(size_t c)
{
    cap = c;
    lr.assign(2 * c, 0.0f);
    lap.assign(c, 0);
    ok.assign(c, 0);
}

void Mixer::Timeline::clear()
{
    std::fill(lap.begin(), lap.end(), 0);
}

Mixer::Mixer()
{
    A_.init(1 << 19);
    D0_.init(1 << 19);
    DS_.init(1 << 19);
    aligner_.init(rate_, -2, 10, 6);
    reset(false);
}

void Mixer::reset(bool am)
{
    am_ = am;
    T_ = 0;
    O_ = 0;
    J_ = (int64_t)(0.35 * rate_);
    A_.clear();
    D0_.clear();
    DS_.clear();
    for (int p = 0; p < 8; p++) {
        anchored_[p] = false;
        dig_wr_[p] = 0;
        pend_[p].clear();
        pend_ok_[p].clear();
    }
    have_measured_ = false;
    measured_lag_s_ = 0;
    lag_in_use_s_ = -1;
    lag_pending_ = false;
    agree_ = 0;
    candidate_lag_s_ = 0;
    aligner_.reset();
    last_align_ = dsp::Aligner::Result();
    fade_ = 0;
    mute_gain_ = 0;
    src_ = AudioSource::None;
    dig_good_run_ = 0;
    level_offset_db_ = 0;
    analog_gain_ = 1;
    analog_present_ = true;
    std::lock_guard<std::mutex> lk(mu_);
    uint64_t td = status_.to_digital, ta = status_.to_analog;
    status_ = MixerStatus();
    status_.to_digital = td;
    status_.to_analog = ta;
    status_.program = sel_;
}

void Mixer::set_program(int p)
{
    if (p < 0 || p > 7 || p == sel_) return;
    sel_ = p;
    DS_.clear();
    if (p != 0) anchored_[p] = false;
    pend_[p].clear();
    pend_ok_[p].clear();
    dig_good_run_ = 0;
    mute_gain_ = 0;
    fade_ = 1;   // a program switch goes straight to the new program's audio
}

void Mixer::set_config(const MixerConfig &c)
{
    std::lock_guard<std::mutex> lk(mu_);
    config_ = c;
}

MixerConfig Mixer::config() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return config_;
}

void Mixer::set_default_lag(double s)
{
    default_lag_s_ = std::max(-5.0, std::min(9.5, s));
}

MixerStatus Mixer::status() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return status_;
}

double Mixer::wanted_lag_s() const
{
    double s = (config_.auto_align && have_measured_) ? measured_lag_s_ : default_lag_s_;
    s += config_.align_trim_s;
    return std::max(-5.0, std::min(10.0, s));
}

int64_t Mixer::lag_frames() const
{
    double s = lag_in_use_s_ >= 0 ? lag_in_use_s_ : wanted_lag_s();
    return (int64_t)std::llround(s * rate_);
}

// A new lag takes effect straight away unless HD1 is playing; then the mixer
// dips to the analog, moves, and comes back, instead of jumping in the audio.
void Mixer::update_lag()
{
    double want = wanted_lag_s();
    if (lag_in_use_s_ < 0) {
        lag_in_use_s_ = want;
        return;
    }
    if (std::fabs(want - lag_in_use_s_) < 0.004) return;
    bool audible = mute_gain_ > 0.0f && sel_ == 0;
    bool analog_moves = want < 0 || lag_in_use_s_ < 0;     // a negative lag delays the analog
    if (!audible || (!analog_moves && fade_ <= 0.0f)) {
        lag_in_use_s_ = want;
        lag_pending_ = false;
    } else {
        lag_pending_ = true;
        lag_pending_s_ = want;
    }
}

void Mixer::push_analog(const float *lr, size_t frames)
{
    for (size_t i = 0; i < frames; i++) A_.write(T_ + (int64_t)i, lr[2 * i], lr[2 * i + 1], true);
    T_ += (int64_t)frames;
}

void Mixer::push_digital(int program, const int16_t *lr, size_t frames, bool available)
{
    if (program < 0 || program > 7) return;
    if (program != 0 && program != sel_) return;
    pend_[program].insert(pend_[program].end(), lr, lr + 2 * frames);
    pend_ok_[program].insert(pend_ok_[program].end(), frames, available ? 1 : 0);
}

void Mixer::flush()
{
    MixerConfig cfg;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cfg = config_;
    }
    uint64_t reanchors = 0;
    for (int p = 0; p < 8; p++) {
        size_t len = pend_ok_[p].size();
        if (len == 0) continue;
        int64_t expected = T_ - (int64_t)len;
        if (!anchored_[p]) {
            dig_wr_[p] = expected;
            anchored_[p] = true;
        } else if (std::llabs(dig_wr_[p] - expected) > 2048) {
            log_debug("audio", "program %d re-anchored by %lld frames", p + 1, (long long)(expected - dig_wr_[p]));
            dig_wr_[p] = expected;
            reanchors++;
        }
        const int16_t *s = pend_[p].data();
        for (size_t i = 0; i < len; i++) {
            float l = s[2 * i] * (1.0f / 32768.0f), r = s[2 * i + 1] * (1.0f / 32768.0f);
            bool ok = pend_ok_[p][i] != 0;
            if (p == 0) D0_.write(dig_wr_[p] + (int64_t)i, l, r, ok);
            if (p == sel_ && p != 0) DS_.write(dig_wr_[p] + (int64_t)i, l, r, ok);
        }
        dig_wr_[p] += (int64_t)len;
        pend_[p].clear();
        pend_ok_[p].clear();
    }

    out_buf_.clear();
    update_lag();
    const int B = 256;
    if (T_ - J_ - O_ > (int64_t)(2 * rate_)) O_ = T_ - J_ - B;  // fell far behind: skip ahead
    while (O_ + B <= T_ - J_) {
        render(O_, B);
        O_ += B;
    }

    dsp::Aligner::Result r;
    bool got = aligner_.update(r, 4.0);
    if (got) {
        log_debug("audio", "alignment estimate %.3f s (envelope %.2f, waveform %.2f%s, level %+.1f dB)", r.lag_s, r.score,
                  r.fine_score, r.refined ? "" : ", not refined", r.level_db);
        last_align_ = r;
        if (r.score > 0.6f) {
            if (std::fabs(r.lag_s - candidate_lag_s_) < 0.02) agree_++;
            else { candidate_lag_s_ = r.lag_s; agree_ = 1; }
            if ((agree_ >= 2 || r.score > 0.85f) && r.lag_s > -4.0) {
                double prev = measured_lag_s_;
                bool had = have_measured_;
                measured_lag_s_ = agree_ >= 2 ? 0.5 * (candidate_lag_s_ + r.lag_s) : r.lag_s;
                candidate_lag_s_ = measured_lag_s_;
                have_measured_ = true;
                if (!had || std::fabs(prev - measured_lag_s_) > 0.01)
                    log_info("audio", "HD1 is %.3f s %s the analog (envelope %.2f, waveform %.2f, level %+.1f dB)",
                             std::fabs(measured_lag_s_), measured_lag_s_ >= 0 ? "ahead of" : "behind", r.score,
                             r.fine_score, r.level_db);
            }
            if (cfg.auto_level && std::fabs(r.level_db) < 20) {
                level_offset_db_ += 0.5f * (r.level_db - level_offset_db_);
                level_offset_db_ = std::max(-12.0f, std::min(12.0f, level_offset_db_));
            }
        }
    }
    analog_gain_ = cfg.auto_level ? std::pow(10.0f, level_offset_db_ / 20.0f) : 1.0f;
    update_lag();

    {
        std::lock_guard<std::mutex> lk(mu_);
        status_.source = src_;
        status_.fade = fade_;
        status_.lag_default_s = default_lag_s_;
        status_.lag_measured = have_measured_;
        status_.lag_measured_s = measured_lag_s_;
        status_.lag_s = lag_frames() / rate_;
        status_.lag_default_s = default_lag_s_;
        status_.lag_used = sel_ == 0 && cfg.blend == BlendMode::Auto && analog_present_;
        status_.align_score = last_align_.score;
        status_.align_fine = last_align_.fine_score;
        status_.align_count += got ? 1 : 0;
        status_.level_db = last_align_.level_db;
        status_.analog_gain_db = 20 * std::log10(analog_gain_);
        status_.reanchors += reanchors;
        status_.latency_s = J_ / rate_;
        status_.program = sel_;
        int64_t lagf = status_.lag_used ? std::max<int64_t>(lag_frames(), 0) : 0;
        const Timeline &D = sel_ == 0 ? D0_ : DS_;
        int64_t ahead = 0;
        if (anchored_[sel_]) ahead = (dig_wr_[sel_] - (O_ - lagf));
        status_.buffered_digital_s = std::max<int64_t>(0, ahead) / rate_;
        (void)D;
    }

    if (out_ && !out_buf_.empty()) out_(out_buf_.data(), out_buf_.size() / 2);
}

void Mixer::render(int64_t n0, int count)
{
    MixerConfig cfg;
    {
        std::lock_guard<std::mutex> lk(mu_);
        cfg = config_;
    }
    const bool mps = sel_ == 0;
    const bool use_lag = mps && cfg.blend == BlendMode::Auto && analog_present_;
    const int64_t lag = use_lag ? lag_frames() : 0;
    // A positive lag delays HD1 behind the analog, a negative one delays the analog.
    const int64_t L = std::max<int64_t>(lag, 0), LA = std::max<int64_t>(-lag, 0);
    bool analog_ok = analog_present_;
    for (int i = 0; i < count && analog_ok; i += 32)
        if (!A_.has(n0 + i - LA)) analog_ok = false;
    const Timeline &D = mps ? D0_ : DS_;
    bool dig_ok = true;
    for (int i = 0; i < count; i += 16)
        if (!D.has(n0 + i - L)) { dig_ok = false; break; }
    dig_ok = dig_ok && D.has(n0 + count - 1 - L);
    const int fade_out = (int)(0.08 * rate_);
    bool dig_ahead = true;
    for (int k = 0; k < fade_out; k += 64)
        if (!D.has(n0 + count + k - L)) { dig_ahead = false; break; }
    dig_good_run_ = dig_ok ? dig_good_run_ + count : 0;

    AudioSource target;
    if (lag_pending_ && use_lag) {
        bool analog_moves = lag_pending_s_ < 0 || lag_in_use_s_ < 0;
        if (!analog_moves && analog_ok) {
            target = AudioSource::Analog;          // dip to the analog while HD1 moves
            if (fade_ <= 0.0f) {
                lag_in_use_s_ = lag_pending_s_;
                lag_pending_ = false;
                dig_good_run_ = (int64_t)(0.5 * rate_);
            }
        } else {
            target = AudioSource::None;            // short mute while the analog moves
            if (mute_gain_ <= 0.0f) {
                lag_in_use_s_ = lag_pending_s_;
                lag_pending_ = false;
                if (src_ == AudioSource::Digital || fade_ > 0.5f) dig_good_run_ = (int64_t)(0.5 * rate_);
            }
        }
    } else if (cfg.blend == BlendMode::AnalogOnly) {
        target = analog_ok ? AudioSource::Analog : AudioSource::None;
    } else if (cfg.blend == BlendMode::DigitalOnly || !mps || !analog_present_) {
        target = dig_ok ? AudioSource::Digital : AudioSource::None;
    } else {
        bool stay = src_ == AudioSource::Digital && dig_ok && dig_ahead;
        bool go = dig_ok && dig_ahead && dig_good_run_ >= (int64_t)(0.5 * rate_);
        if (stay || go) target = AudioSource::Digital;
        else target = analog_ok ? AudioSource::Analog : AudioSource::None;
    }
    if (target != src_) {
        log_debug("audio", "source %s -> %s at %.2f s (lag %.3f s, digital run %.2f s)", audio_source_name(src_),
                  audio_source_name(target), n0 / rate_, lag / rate_, dig_good_run_ / rate_);
        std::lock_guard<std::mutex> lk(mu_);
        if (target == AudioSource::Digital) status_.to_digital++;
        if (target == AudioSource::Analog && src_ == AudioSource::Digital) status_.to_analog++;
    }
    src_ = target;

    const float up = (float)(1.0 / (0.25 * rate_)), down = (float)(1.0 / (0.06 * rate_));
    const float mstep = (float)(1.0 / (0.05 * rate_));
    const float tf = target == AudioSource::Digital ? 1.0f : (target == AudioSource::Analog ? 0.0f : fade_);
    const float tm = target == AudioSource::None ? 0.0f : 1.0f;

    size_t base = out_buf_.size();
    out_buf_.resize(base + 2 * count);
    mono_a_.resize(count);
    mono_d_.resize(count);
    bool d0_ok = true, a0_ok = analog_present_;
    for (int i = 0; i < count; i++) {
        int64_t n = n0 + i;
        float al = 0, ar = 0, dl = 0, dr = 0;
        A_.get(n - LA, al, ar);
        D.get(n - L, dl, dr);
        if (fade_ < tf) fade_ = std::min(tf, fade_ + up);
        else if (fade_ > tf) fade_ = std::max(tf, fade_ - down);
        if (mute_gain_ < tm) mute_gain_ = std::min(tm, mute_gain_ + mstep);
        else if (mute_gain_ > tm) mute_gain_ = std::max(tm, mute_gain_ - mstep);
        float g = analog_gain_;
        // volume is applied by the receiver on the way to the speakers (recordings stay at full level)
        float l = (fade_ * dl + (1 - fade_) * al * g) * mute_gain_;
        float r = (fade_ * dr + (1 - fade_) * ar * g) * mute_gain_;
        out_buf_[base + 2 * i] = l;
        out_buf_[base + 2 * i + 1] = r;
        peak_l_ = std::max(peak_l_, std::fabs(l));
        peak_r_ = std::max(peak_r_, std::fabs(r));
        // aligner input: analog and unlagged HD1 at the same position
        float zl = 0, zr = 0, yl = 0, yr = 0;
        if (!D0_.get(n, zl, zr)) d0_ok = false;
        if (LA == 0) { yl = al; yr = ar; }
        else if (!A_.get(n, yl, yr)) a0_ok = false;
        mono_a_[i] = 0.5f * (yl + yr);
        mono_d_[i] = 0.5f * (zl + zr);
    }
    peak_n_ += count;
    if (peak_n_ > (int)(0.1 * rate_)) {
        peak_n_ = 0;
        std::lock_guard<std::mutex> lk(mu_);
        status_.out_peak_l = peak_l_ > 0 ? 20 * std::log10(peak_l_) : -100;
        status_.out_peak_r = peak_r_ > 0 ? 20 * std::log10(peak_r_) : -100;
        peak_l_ = peak_r_ = 0;
    }
    if (analog_present_) aligner_.push(mono_a_.data(), mono_d_.data(), count, LA == 0 ? analog_ok : a0_ok, d0_ok);
    {
        std::lock_guard<std::mutex> lk(mu_);
        status_.analog_ok = analog_ok;
        status_.digital_ok = dig_ok;
    }
}

}  // namespace hdrx

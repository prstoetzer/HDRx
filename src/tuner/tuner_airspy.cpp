// Airspy Mini and Airspy R2 through libairspy.
#include "tuner/tuner.h"

#include <algorithm>
#include <cmath>
#include <mutex>

#include "util/applog.h"

#if defined(HDRX_HAVE_AIRSPY)
#if __has_include(<airspy.h>)
#include <airspy.h>
#else
#include <libairspy/airspy.h>
#endif

namespace hdrx {

namespace {

class AirspyTuner : public Tuner {
public:
    AirspyTuner(struct airspy_device *dev, uint64_t serial) : dev_(dev), serial_(serial)
    {
        char ver[128] = {0};
        if (airspy_version_string_read(dev_, ver, sizeof ver - 1) == AIRSPY_SUCCESS) version_ = ver;
        std::string up = version_;
        for (auto &c : up) c = (char)toupper((unsigned char)c);
        model_ = up.find("MINI") != std::string::npos ? "Airspy Mini" : "Airspy R2";
        uint8_t bid = 0;
        if (airspy_board_id_read(dev_, &bid) == AIRSPY_SUCCESS) board_ = airspy_board_id_name((enum airspy_board_id)bid);
        uint32_t n = 0;
        airspy_get_samplerates(dev_, &n, 0);
        if (n > 0 && n < 32) {
            std::vector<uint32_t> r(n);
            airspy_get_samplerates(dev_, r.data(), n);
            for (auto x : r) rates_.push_back(x);
            std::sort(rates_.begin(), rates_.end());
        }
        if (rates_.empty()) rates_ = {3e6, 6e6};
        airspy_set_sample_type(dev_, AIRSPY_SAMPLE_FLOAT32_IQ);
        rate_ = rates_.front();
        airspy_set_samplerate(dev_, (uint32_t)rate_);
        airspy_set_packing(dev_, 0);
        log_info("tuner", "%s (serial %016llx), %s, sample rates %s", model_.c_str(), (unsigned long long)serial_,
                 version_.c_str(), rates_text().c_str());
    }

    ~AirspyTuner() override
    {
        stop();
        airspy_close(dev_);
    }

    std::string driver() const override { return "airspy"; }
    std::string name() const override { return model_; }
    std::string serial() const override { return strprintf("%016llx", (unsigned long long)serial_); }
    std::string details() const override
    {
        airspy_lib_version_t lv;
        airspy_lib_version(&lv);
        return strprintf("%s; firmware %s; board %s; libairspy %u.%u.%u", model_.c_str(), version_.c_str(),
                         board_.c_str(), lv.major_version, lv.minor_version, lv.revision);
    }

    bool start(Callback cb, std::string &err) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (streaming_) return true;
        cb_ = std::move(cb);
        int r = airspy_start_rx(dev_, &AirspyTuner::rx, this);
        if (r != AIRSPY_SUCCESS) {
            err = std::string("airspy_start_rx: ") + airspy_error_name((enum airspy_error)r);
            return false;
        }
        streaming_ = true;
        return true;
    }

    void stop() override
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!streaming_) return;
        airspy_stop_rx(dev_);
        streaming_ = false;
    }

    bool streaming() const override { return streaming_ && airspy_is_streaming(dev_) == AIRSPY_TRUE; }

    bool set_frequency(double hz) override
    {
        double f = hz / (1.0 + ppm_ * 1e-6);
        int r = airspy_set_freq(dev_, (uint32_t)std::llround(f));
        if (r != AIRSPY_SUCCESS) {
            log_warn("tuner", "airspy_set_freq(%.0f): %s", f, airspy_error_name((enum airspy_error)r));
            return false;
        }
        freq_ = hz;
        return true;
    }
    double frequency() const override { return freq_; }
    bool covers(double hz) const override { return hz >= 24e6 && hz <= 1800e6; }

    double sample_rate() const override { return rate_; }
    std::vector<double> sample_rates() const override { return rates_; }
    bool set_sample_rate(double r) override
    {
        if (std::fabs(r - rate_) < 1) return true;
        bool was = streaming_;
        Callback cb = cb_;
        if (was) stop();
        int e = airspy_set_samplerate(dev_, (uint32_t)std::llround(r));
        if (e != AIRSPY_SUCCESS) {
            log_warn("tuner", "airspy_set_samplerate(%.0f): %s", r, airspy_error_name((enum airspy_error)e));
        } else {
            rate_ = r;
        }
        if (was) {
            std::string err;
            start(cb, err);
        }
        return e == AIRSPY_SUCCESS;
    }
    double preferred_rate(double hz, bool am, const TunerSettings &s) const override
    {
        (void)hz;
        (void)am;
        if (s.airspy_rate > 0)
            for (double r : rates_)
                if (std::fabs(r - s.airspy_rate) < 1) return r;
        for (double r : rates_)
            if (r >= 2.4e6) return r;   // Mini: 3 MS/s, R2: 2.5 MS/s
        return rates_.back();
    }

    void apply(const TunerSettings &s) override
    {
        ppm_ = s.ppm;
        if (freq_ > 0) set_frequency(freq_);
        airspy_set_rf_bias(dev_, s.bias_tee ? 1 : 0);
        mode_ = s.airspy_gain_mode;
        switch (s.airspy_gain_mode) {
        case 0:
            airspy_set_linearity_gain(dev_, (uint8_t)std::clamp(s.airspy_gain, 0, 21));
            gain_ = strprintf("linearity %d", s.airspy_gain);
            break;
        case 1:
            airspy_set_sensitivity_gain(dev_, (uint8_t)std::clamp(s.airspy_gain, 0, 21));
            gain_ = strprintf("sensitivity %d", s.airspy_gain);
            break;
        case 2:
            airspy_set_lna_agc(dev_, s.airspy_lna_agc ? 1 : 0);
            airspy_set_mixer_agc(dev_, s.airspy_mixer_agc ? 1 : 0);
            if (!s.airspy_lna_agc) airspy_set_lna_gain(dev_, (uint8_t)std::clamp(s.airspy_lna, 0, 14));
            if (!s.airspy_mixer_agc) airspy_set_mixer_gain(dev_, (uint8_t)std::clamp(s.airspy_mixer, 0, 15));
            airspy_set_vga_gain(dev_, (uint8_t)std::clamp(s.airspy_vga, 0, 15));
            gain_ = strprintf("LNA %s, mixer %s, VGA %d", s.airspy_lna_agc ? "AGC" : std::to_string(s.airspy_lna).c_str(),
                              s.airspy_mixer_agc ? "AGC" : std::to_string(s.airspy_mixer).c_str(), s.airspy_vga);
            break;
        default:
            set_gain_step(step_ < 0 ? s.airspy_gain : step_);
            break;
        }
    }
    bool supports_gain_steps() const override { return true; }
    void set_gain_step(int step) override
    {
        step_ = std::clamp(step, 0, 21);
        airspy_set_linearity_gain(dev_, (uint8_t)step_);
        gain_ = strprintf("auto, linearity %d", step_);
    }
    std::string gain_text() const override { return gain_; }
    uint64_t dropped() const override { return dropped_.load(); }

private:
    static int rx(airspy_transfer_t *t)
    {
        auto *self = static_cast<AirspyTuner *>(t->ctx);
        auto *s = reinterpret_cast<const std::complex<float> *>(t->samples);
        size_t n = (size_t)t->sample_count;
        if (t->dropped_samples) self->dropped_ += t->dropped_samples;
        size_t got = self->cb_ ? self->cb_(s, n) : n;
        if (got < n) self->dropped_ += n - got;
        return 0;
    }

    std::string rates_text() const
    {
        std::string s;
        for (double r : rates_) s += (s.empty() ? "" : ", ") + strprintf("%.1f M", r / 1e6);
        return s;
    }

    struct airspy_device *dev_;
    uint64_t serial_;
    std::string version_, model_, board_, gain_;
    std::vector<double> rates_;
    double rate_ = 3e6, freq_ = 0, ppm_ = 0;
    int mode_ = 3, step_ = -1;
    Callback cb_;
    std::mutex mu_;
    std::atomic<bool> streaming_{false};
    std::atomic<uint64_t> dropped_{0};
};

}  // namespace

void list_airspy(std::vector<TunerInfo> &out)
{
    uint64_t serials[16];
    int n = airspy_list_devices(serials, 16);
    for (int i = 0; i < n && i < 16; i++) {
        TunerInfo t;
        t.driver = "airspy";
        t.serial = strprintf("%016llx", (unsigned long long)serials[i]);
        t.label = "Airspy Mini / R2 (" + t.serial + ")";
        out.push_back(t);
    }
}

std::unique_ptr<Tuner> open_airspy(const std::string &serial, std::string &err)
{
    struct airspy_device *dev = nullptr;
    uint64_t sn = 0;
    int r;
    if (!serial.empty()) {
        sn = strtoull(serial.c_str(), nullptr, 16);
        r = airspy_open_sn(&dev, sn);
    } else {
        r = airspy_open(&dev);
    }
    if (r != AIRSPY_SUCCESS || !dev) {
        err = std::string("cannot open Airspy: ") + airspy_error_name((enum airspy_error)r);
        return nullptr;
    }
    if (sn == 0) {
        airspy_read_partid_serialno_t ps;
        if (airspy_board_partid_serialno_read(dev, &ps) == AIRSPY_SUCCESS)
            sn = ((uint64_t)ps.serial_no[2] << 32) | ps.serial_no[3];
    }
    return std::unique_ptr<Tuner>(new AirspyTuner(dev, sn));
}

std::string airspy_library_version()
{
    airspy_lib_version_t v;
    airspy_lib_version(&v);
    return strprintf("libairspy %u.%u.%u", v.major_version, v.minor_version, v.revision);
}

}  // namespace hdrx

#else  // no libairspy

namespace hdrx {
std::string airspy_library_version() { return ""; }
void list_airspy(std::vector<TunerInfo> &) {}
std::unique_ptr<Tuner> open_airspy(const std::string &, std::string &err)
{
    err = "this build has no Airspy Mini / R2 support (libairspy was not found)";
    return nullptr;
}
}  // namespace hdrx

#endif

// Airspy HF+ Discovery (and HF+ Dual Port / Ranger) through libairspyhf.
// Uses only calls present in libairspyhf 1.6.8, the version Homebrew ships.
#include "tuner/tuner.h"

#include <algorithm>
#include <cmath>
#include <mutex>

#include "util/applog.h"

#if defined(HDRX_HAVE_AIRSPYHF)
#if __has_include(<airspyhf.h>)
#include <airspyhf.h>
#else
#include <libairspyhf/airspyhf.h>
#endif

namespace hdrx {

namespace {

class AirspyHfTuner : public Tuner {
public:
    AirspyHfTuner(airspyhf_device_t *dev, uint64_t serial) : dev_(dev), serial_(serial)
    {
        char ver[128] = {0};
        if (airspyhf_version_string_read(dev_, ver, sizeof ver - 1) == AIRSPYHF_SUCCESS) version_ = ver;
        airspyhf_read_partid_serialno_t ps;
        if (airspyhf_board_partid_serialno_read(dev_, &ps) == AIRSPYHF_SUCCESS) {
            part_id_ = ps.part_id;
            if (serial_ == 0) serial_ = ((uint64_t)ps.serial_no[0] << 32) | ps.serial_no[1];
        }
        std::string up = version_;
        for (auto &c : up) c = (char)toupper((unsigned char)c);
        if (up.find("DISCOVERY") != std::string::npos || up.find("DSC") != std::string::npos)
            model_ = "Airspy HF+ Discovery";
        else if (up.find("RANGER") != std::string::npos)
            model_ = "Airspy HF+ Ranger";
        else
            model_ = "Airspy HF+";
        uint32_t n = 0;
        airspyhf_get_samplerates(dev_, &n, 0);
        if (n > 0 && n < 64) {
            std::vector<uint32_t> r(n);
            airspyhf_get_samplerates(dev_, r.data(), n);
            for (auto x : r) rates_.push_back(x);
            std::sort(rates_.begin(), rates_.end());
        }
        if (rates_.empty()) rates_ = {768000};
        rate_ = rates_.back();
        airspyhf_set_samplerate(dev_, (uint32_t)rate_);
        airspyhf_set_lib_dsp(dev_, 1);
        log_info("tuner", "%s (serial %016llx), firmware %s, sample rates %s", model_.c_str(),
                 (unsigned long long)serial_, version_.c_str(), rates_text().c_str());
    }

    ~AirspyHfTuner() override
    {
        stop();
        airspyhf_close(dev_);
    }

    std::string driver() const override { return "airspyhf"; }
    std::string name() const override { return model_; }
    std::string serial() const override { return strprintf("%016llx", (unsigned long long)serial_); }
    std::string details() const override
    {
        airspyhf_lib_version_t lv;
        airspyhf_lib_version(&lv);
        int32_t ppb = 0;
        airspyhf_get_calibration(dev_, &ppb);
        return strprintf("%s; firmware %s; libairspyhf %u.%u.%u; flash calibration %d ppb; %s IF", model_.c_str(),
                         version_.c_str(), lv.major_version, lv.minor_version, lv.revision, ppb,
                         airspyhf_is_low_if(dev_) ? "low" : "zero");
    }

    bool start(Callback cb, std::string &err) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (streaming_) return true;
        cb_ = std::move(cb);
        if (airspyhf_start(dev_, &AirspyHfTuner::rx, this) != AIRSPYHF_SUCCESS) {
            err = "airspyhf_start failed";
            return false;
        }
        streaming_ = true;
        return true;
    }

    void stop() override
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!streaming_) return;
        airspyhf_stop(dev_);
        streaming_ = false;
    }

    bool streaming() const override { return streaming_ && airspyhf_is_streaming(dev_); }

    bool set_frequency(double hz) override
    {
        if (airspyhf_set_freq(dev_, (uint32_t)std::llround(hz)) != AIRSPYHF_SUCCESS) {
            log_warn("tuner", "airspyhf_set_freq(%.0f) failed", hz);
            return false;
        }
        freq_ = hz;
        return true;
    }
    double frequency() const override { return freq_; }
    bool covers(double hz) const override { return (hz >= 500 && hz <= 31e6) || (hz >= 60e6 && hz <= 260e6); }
    bool covers_hf() const override { return true; }

    double sample_rate() const override { return rate_; }
    std::vector<double> sample_rates() const override { return rates_; }
    bool set_sample_rate(double r) override
    {
        if (std::fabs(r - rate_) < 1) return true;
        bool was = streaming_;
        Callback cb = cb_;
        if (was) stop();
        bool ok = airspyhf_set_samplerate(dev_, (uint32_t)std::llround(r)) == AIRSPYHF_SUCCESS;
        if (ok) rate_ = r;
        else log_warn("tuner", "airspyhf_set_samplerate(%.0f) failed", r);
        if (freq_ > 0) set_frequency(freq_);
        if (was) {
            std::string err;
            start(cb, err);
        }
        return ok;
    }
    double preferred_rate(double hz, bool am, const TunerSettings &s) const override
    {
        (void)hz;
        double want = am ? s.hf_rate_am : s.hf_rate_fm;
        if (want > 0)
            for (double r : rates_)
                if (std::fabs(r - want) < 1) return r;
        if (am) {
            for (double r : rates_)
                if (r >= 150e3) return r;   // 192 kS/s: the whole signal and some neighbours
            return rates_.back();
        }
        double best = 0;
        for (double r : rates_)
            if (r >= 600e3 && r <= 1.0e6) best = std::max(best, r);   // 912 kS/s
        return best > 0 ? best : rates_.back();
    }

    void apply(const TunerSettings &s) override
    {
        airspyhf_set_calibration(dev_, (int32_t)std::llround(s.ppm * 1000.0));
        if (s.hf_agc > 0) {
            airspyhf_set_hf_agc(dev_, 1);
            airspyhf_set_hf_agc_threshold(dev_, s.hf_agc == 2 ? 1 : 0);
        } else {
            airspyhf_set_hf_agc(dev_, 0);
            airspyhf_set_hf_att(dev_, (uint8_t)std::clamp(s.hf_att, 0, 8));
        }
        airspyhf_set_hf_lna(dev_, s.hf_lna ? 1 : 0);
        if (s.hf_agc > 0)
            gain_ = strprintf("AGC %s threshold%s", s.hf_agc == 2 ? "high" : "low", s.hf_lna ? ", preamp" : "");
        else
            gain_ = strprintf("attenuator %d dB%s", 6 * std::clamp(s.hf_att, 0, 8), s.hf_lna ? ", preamp" : "");
    }
    std::string gain_text() const override { return gain_; }
    uint64_t dropped() const override { return dropped_.load(); }

private:
    static int rx(airspyhf_transfer_t *t)
    {
        auto *self = static_cast<AirspyHfTuner *>(t->ctx);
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
        for (double r : rates_) s += (s.empty() ? "" : ", ") + strprintf("%.0f k", r / 1e3);
        return s;
    }

    airspyhf_device_t *dev_;
    uint64_t serial_;
    uint32_t part_id_ = 0;
    std::string version_, model_, gain_;
    std::vector<double> rates_;
    double rate_ = 768000, freq_ = 0;
    Callback cb_;
    std::mutex mu_;
    std::atomic<bool> streaming_{false};
    std::atomic<uint64_t> dropped_{0};
};

}  // namespace

void list_airspyhf(std::vector<TunerInfo> &out)
{
    uint64_t serials[16];
    int n = airspyhf_list_devices(serials, 16);
    for (int i = 0; i < n && i < 16; i++) {
        TunerInfo t;
        t.driver = "airspyhf";
        t.serial = strprintf("%016llx", (unsigned long long)serials[i]);
        t.label = "Airspy HF+ (" + t.serial + ")";
        out.push_back(t);
    }
}

std::unique_ptr<Tuner> open_airspyhf(const std::string &serial, std::string &err)
{
    airspyhf_device_t *dev = nullptr;
    uint64_t sn = 0;
    int r;
    if (!serial.empty()) {
        sn = strtoull(serial.c_str(), nullptr, 16);
        r = airspyhf_open_sn(&dev, sn);
    } else {
        r = airspyhf_open(&dev);
    }
    if (r != AIRSPYHF_SUCCESS || !dev) {
        err = "cannot open the Airspy HF+";
        return nullptr;
    }
    return std::unique_ptr<Tuner>(new AirspyHfTuner(dev, sn));
}

std::string airspyhf_library_version()
{
    airspyhf_lib_version_t v;
    airspyhf_lib_version(&v);
    return strprintf("libairspyhf %u.%u.%u", v.major_version, v.minor_version, v.revision);
}

}  // namespace hdrx

#else

namespace hdrx {
std::string airspyhf_library_version() { return ""; }
void list_airspyhf(std::vector<TunerInfo> &) {}
std::unique_ptr<Tuner> open_airspyhf(const std::string &, std::string &err)
{
    err = "this build has no Airspy HF+ support (libairspyhf was not found)";
    return nullptr;
}
}  // namespace hdrx

#endif

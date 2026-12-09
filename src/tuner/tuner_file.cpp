// IQ file playback and the virtual tuner (a directory of band recordings that
// behaves like a receiver: tuning picks the recording that covers the
// frequency and shifts it to the centre).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <random>
#include <thread>

#include "dsp/nco.h"
#include "tuner/iqfile.h"
#include "tuner/tuner.h"
#include "util/applog.h"
#include "util/json.h"
#include "util/paths.h"

#include <dirent.h>

namespace hdrx {

namespace {

// Runs produce() on a thread, paced to the sample rate (or as fast as the
// receiver takes samples), and hands blocks to the callback.
class ThreadedSource : public Tuner {
public:
    ~ThreadedSource() override { stop_thread(); }

    bool start(Callback cb, std::string &err) override
    {
        (void)err;
        if (running_) return true;
        cb_ = std::move(cb);
        running_ = true;
        th_ = std::thread([this] { loop(); });
        return true;
    }
    void stop() override { stop_thread(); }
    bool streaming() const override { return running_; }
    uint64_t dropped() const override { return dropped_; }
    bool finished() const override { return finished_; }

protected:
    // Fills up to n samples at the current rate; returns 0 at the end of the data.
    virtual size_t produce(std::complex<float> *out, size_t n) = 0;
    virtual double rate_now() const = 0;
    bool realtime_ = true;
    std::mutex mu_;   // guards the state produce() reads

    void stop_thread()
    {
        running_ = false;
        if (th_.joinable()) th_.join();
    }

private:
    void loop()
    {
        using clock = std::chrono::steady_clock;
        std::vector<std::complex<float>> buf;
        auto t0 = clock::now();
        double sent = 0;
        double last_rate = rate_now();
        while (running_) {
            double rate = rate_now();
            if (rate != last_rate) {
                t0 = clock::now();
                sent = 0;
                last_rate = rate;
            }
            size_t n = (size_t)std::max(256.0, rate / 200);   // 5 ms blocks
            buf.resize(n);
            size_t got;
            {
                std::lock_guard<std::mutex> lk(mu_);
                got = produce(buf.data(), n);
            }
            if (got == 0) {
                finished_ = true;
                break;
            }
            size_t off = 0;
            while (off < got && running_) {
                size_t acc = cb_(buf.data() + off, got - off);
                off += acc;
                if (off < got) {
                    if (realtime_) {
                        dropped_ += got - off;
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::microseconds(500));
                }
            }
            sent += (double)got;
            if (realtime_) {
                auto due = t0 + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(sent / rate));
                auto now = clock::now();
                if (due > now) std::this_thread::sleep_until(due);
                else if (now - due > std::chrono::milliseconds(500)) {   // fell behind: resync
                    t0 = now;
                    sent = 0;
                }
            }
        }
        running_ = false;
    }

    Callback cb_;
    std::thread th_;
    std::atomic<bool> running_{false};
    std::atomic<bool> finished_{false};
    std::atomic<uint64_t> dropped_{0};
};

// ------------------------------------------------------------------ one file

class FileTuner : public ThreadedSource {
public:
    FileTuner(const IqFileInfo &info, bool realtime, bool loop) : info_(info), loop_(loop)
    {
        realtime_ = realtime;
    }
    ~FileTuner() override { stop_thread(); }
    bool init(std::string &err) { return reader_.open(info_, err); }

    std::string driver() const override { return "file"; }
    std::string name() const override { return "IQ file " + basename_of(info_.path); }
    std::string details() const override
    {
        return strprintf("%s, %s, %.1f S/s, %s, %.1f s. %s", info_.path.c_str(), info_.format.c_str(), info_.rate,
                         info_.center > 0 ? strprintf("centre %.6f MHz", info_.center / 1e6).c_str() : "centre unknown",
                         info_.duration(), info_.notes.c_str());
    }
    bool set_frequency(double hz) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        freq_ = hz;
        double shift = 0;
        in_band_ = true;
        if (info_.center > 0) {
            shift = info_.center - hz;
            if (std::fabs(shift) > info_.rate * 0.48) in_band_ = false;
        }
        nco_.set(shift, info_.rate);
        return true;
    }
    double frequency() const override { return freq_; }
    bool covers(double) const override { return true; }
    bool covers_hf() const override { return true; }
    double sample_rate() const override { return info_.rate; }
    std::vector<double> sample_rates() const override { return {info_.rate}; }
    bool set_sample_rate(double) override { return true; }
    double preferred_rate(double, bool, const TunerSettings &) const override { return info_.rate; }
    void apply(const TunerSettings &) override {}
    bool is_file() const override { return true; }
    double file_position() const override { return (double)reader_.position() / info_.rate; }
    double file_duration() const override { return info_.duration(); }
    const IqFileInfo &info() const { return info_; }

protected:
    size_t produce(std::complex<float> *out, size_t n) override
    {
        size_t got = reader_.read(out, n, loop_);
        if (!in_band_) {
            for (size_t i = 0; i < got; i++) out[i] = {noise_(rng_) * 1e-4f, noise_(rng_) * 1e-4f};
        } else {
            nco_.mix(out, got);
        }
        return got;
    }
    double rate_now() const override { return info_.rate; }

private:
    IqFileInfo info_;
    IqFileReader reader_;
    bool loop_;
    double freq_ = 0;
    bool in_band_ = true;
    dsp::Nco nco_;
    std::mt19937 rng_{1};
    std::normal_distribution<float> noise_{0.0f, 1.0f};
};

// ------------------------------------------------------------------ virtual tuner

struct BandFile {
    IqFileInfo info;
    std::unique_ptr<IqFileReader> reader;
    std::string label;
};

class VirtualTuner : public ThreadedSource {
public:
    explicit VirtualTuner(bool realtime) { realtime_ = realtime; }
    ~VirtualTuner() override { stop_thread(); }

    bool load(const std::string &dir, std::string &err)
    {
        dir_ = dir;
        Json conf = Json::parse_file(path_join(dir, "virtual.json"));
        emulate_ = conf.at("device").str_or("airspyhf");
        noise_ = (float)std::pow(10.0, conf.at("noise_dbfs").num(-95) / 20.0);
        DIR *d = opendir(dir.c_str());
        if (!d) {
            err = "cannot open " + dir;
            return false;
        }
        std::vector<std::string> names;
        while (struct dirent *e = readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 5 && n.substr(n.size() - 5) == ".json" && n != "virtual.json") names.push_back(n);
        }
        closedir(d);
        std::sort(names.begin(), names.end());
        for (auto &n : names) {
            Json j = Json::parse_file(path_join(dir, n));
            if (!j.is_object() || !j.has("center_hz")) continue;
            std::string data = j.has("file") ? path_join(dir, j.at("file").str()) : path_join(dir, n.substr(0, n.size() - 5));
            BandFile bf;
            std::string e;
            if (!probe_iq_file(data, j.at("format").str_or(""), j.at("sample_rate").num(0), j.at("center_hz").num(-1),
                               bf.info, e))
                continue;
            bf.reader.reset(new IqFileReader);
            if (!bf.reader->open(bf.info, e)) continue;
            bf.label = j.at("label").str_or(basename_of(data));
            files_.push_back(std::move(bf));
        }
        if (files_.empty()) {
            err = "no band recordings (*.json sidecars with center_hz) in " + dir;
            return false;
        }
        for (auto &f : files_) {
            if (std::find(rates_.begin(), rates_.end(), f.info.rate) == rates_.end()) rates_.push_back(f.info.rate);
            log_info("tuner", "virtual band %s: %.3f MHz +-%.0f kHz at %.0f S/s, %.0f s", f.label.c_str(),
                     f.info.center / 1e6, f.info.rate / 2e3, f.info.rate, f.info.duration());
        }
        std::sort(rates_.begin(), rates_.end());
        rate_ = rates_.back();
        return true;
    }

    std::string driver() const override { return "virtual"; }
    std::string name() const override
    {
        return emulate_ == "airspy" ? "Virtual Airspy Mini" : "Virtual Airspy HF+";
    }
    std::string details() const override
    {
        std::string s = "recordings in " + dir_ + ":";
        for (auto &f : files_)
            s += strprintf(" [%s %.3f MHz %.0f S/s]", f.label.c_str(), f.info.center / 1e6, f.info.rate);
        return s;
    }
    bool set_frequency(double hz) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        freq_ = hz;
        pick();
        return true;
    }
    double frequency() const override { return freq_; }
    bool covers(double hz) const override
    {
        if (emulate_ == "airspy") return hz >= 24e6 && hz <= 1800e6;
        return (hz >= 500 && hz <= 31e6) || (hz >= 60e6 && hz <= 260e6);
    }
    bool covers_hf() const override { return emulate_ != "airspy"; }
    double sample_rate() const override { return rate_; }
    std::vector<double> sample_rates() const override { return rates_; }
    bool set_sample_rate(double r) override
    {
        std::lock_guard<std::mutex> lk(mu_);
        rate_ = r;
        pick();
        return true;
    }
    double preferred_rate(double hz, bool, const TunerSettings &) const override
    {
        const BandFile *best = nullptr;
        for (auto &f : files_)
            if (std::fabs(f.info.center - hz) <= f.info.rate * 0.45)
                if (!best || std::fabs(f.info.center - hz) < std::fabs(best->info.center - hz)) best = &f;
        return best ? best->info.rate : rate_;
    }
    void apply(const TunerSettings &) override {}
    bool supports_gain_steps() const override { return emulate_ == "airspy"; }
    void set_gain_step(int step) override { gain_ = strprintf("auto, linearity %d (virtual)", step); }
    std::string gain_text() const override { return gain_; }

protected:
    size_t produce(std::complex<float> *out, size_t n) override
    {
        if (active_) {
            uint64_t len = active_->reader->length();
            uint64_t want_pos = len ? (uint64_t)(clock_ % len) : 0;
            if (active_->reader->position() != want_pos) active_->reader->seek_sample(want_pos);
            size_t got = active_->reader->read(out, n, true);
            for (size_t i = got; i < n; i++) out[i] = {0, 0};
            nco_.mix(out, n);
        } else {
            // an empty part of the band: noise only (sum of uniforms, about Gaussian)
            for (size_t i = 0; i < n; i++) out[i] = {fast_noise() * noise_ * 3, fast_noise() * noise_ * 3};
        }
        clock_ += n;
        return n;
    }
    double rate_now() const override { return rate_; }

private:
    void pick()
    {
        active_ = nullptr;
        for (auto &f : files_) {
            if (std::fabs(f.info.rate - rate_) > 1) continue;
            if (std::fabs(f.info.center - freq_) > f.info.rate * 0.45) continue;
            if (!active_ || std::fabs(f.info.center - freq_) < std::fabs(active_->info.center - freq_)) active_ = &f;
        }
        nco_.set(active_ ? active_->info.center - freq_ : 0, rate_);
    }

    std::string dir_, emulate_, gain_;
    std::vector<BandFile> files_;
    std::vector<double> rates_;
    BandFile *active_ = nullptr;
    double rate_ = 0, freq_ = 0;
    float noise_ = 1e-5f;
    uint64_t clock_ = 0;
    dsp::Nco nco_;
    float fast_noise()
    {
        float acc = 0;
        for (int k = 0; k < 4; k++) {
            seed_ ^= seed_ << 13;
            seed_ ^= seed_ >> 17;
            seed_ ^= seed_ << 5;
            acc += (float)(seed_ & 0xFFFFFF) * (1.0f / 16777216.0f) - 0.5f;
        }
        return acc * 0.866f;   // ~unit variance / sqrt(2) per component
    }
    uint32_t seed_ = 2463534242u;
};

}  // namespace

std::unique_ptr<Tuner> open_file_tuner(const TunerSpec &spec, std::string &err)
{
    IqFileInfo info;
    if (!probe_iq_file(spec.path, spec.format, spec.rate, spec.center, info, err)) return nullptr;
    auto t = std::unique_ptr<FileTuner>(new FileTuner(info, spec.realtime, spec.loop));
    if (!t->init(err)) return nullptr;
    log_info("tuner", "IQ file %s: %s, %.1f S/s, %s, %.1f s", basename_of(info.path).c_str(), info.format.c_str(),
             info.rate, info.center > 0 ? strprintf("centre %.6f MHz", info.center / 1e6).c_str() : "station at the centre",
             info.duration());
    return t;
}

std::unique_ptr<Tuner> open_virtual_tuner(const std::string &dir, bool realtime, std::string &err)
{
    auto t = std::unique_ptr<VirtualTuner>(new VirtualTuner(realtime));
    if (!t->load(dir, err)) return nullptr;
    return t;
}

std::string tuner_library_versions()
{
    std::string s = airspy_library_version(), h = airspyhf_library_version();
    if (!h.empty()) s += s.empty() ? h : ", " + h;
    return s.empty() ? "no receiver libraries" : s;
}

}  // namespace hdrx

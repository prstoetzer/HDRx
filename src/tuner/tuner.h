// Receivers: Airspy Mini / R2 (libairspy), Airspy HF+ Discovery / Dual Port /
// Ranger (libairspyhf), IQ file playback and a virtual tuner for testing.
#pragma once

#include <atomic>
#include <complex>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hdrx {

struct TunerSettings {
    // Airspy Mini / R2
    int airspy_gain_mode = 3;      // 0 linearity, 1 sensitivity, 2 manual, 3 automatic (HDRx's AGC)
    int airspy_gain = 14;          // 0..21 for linearity / sensitivity
    int airspy_lna = 10, airspy_mixer = 8, airspy_vga = 9;   // 0..15, manual mode
    bool airspy_lna_agc = false, airspy_mixer_agc = false;   // manual mode
    double airspy_rate = 0;        // 0 = automatic
    bool bias_tee = false;
    // Airspy HF+
    int hf_agc = 1;                // 0 off, 1 on (low threshold), 2 on (high threshold)
    int hf_att = 0;                // 0..8 in 6 dB steps (AGC off)
    bool hf_lna = false;
    double hf_rate_fm = 0, hf_rate_am = 0;   // 0 = automatic
    // all receivers
    double ppm = 0;                // frequency correction
    bool upconverter = false;      // for AM on the Airspy Mini / R2
    double upconverter_hz = 120e6; // SpyVerter: 120 MHz
};

struct TunerInfo {
    std::string driver;   // "airspy", "airspyhf", "virtual", "file"
    std::string serial;   // hex serial for hardware, path for files
    std::string label;    // "Airspy Mini 0x1234..."
};

// Where samples come from
struct TunerSpec {
    std::string driver;          // "", "airspy", "airspyhf", "file", "virtual"
    std::string serial;          // hardware serial (hex), empty = first
    std::string path;            // IQ file or virtual-tuner directory
    std::string format;          // file: cu8, cs8, cs16, cf32, wav ("" = from the file)
    double rate = 0;             // file: sample rate (0 = from the file)
    double center = -1;          // file: center frequency (-1 = from the file, 0 = "the station is at the center")
    bool realtime = true;        // file: play at the file's rate, else as fast as possible
    bool loop = true;            // file: start again at the end
};

class Tuner {
public:
    // Returns how many samples were accepted. Hardware drops the rest; files wait and retry.
    using Callback = std::function<size_t(const std::complex<float> *, size_t)>;

    virtual ~Tuner() = default;
    virtual std::string driver() const = 0;
    virtual std::string name() const = 0;             // "Airspy Mini"
    virtual std::string serial() const { return ""; }
    virtual std::string details() const { return ""; }   // firmware, library, board
    virtual bool start(Callback cb, std::string &err) = 0;
    virtual void stop() = 0;
    virtual bool streaming() const = 0;

    // Device (LO) frequency; covers() tells whether it can be tuned at all.
    virtual bool set_frequency(double hz) = 0;
    virtual double frequency() const = 0;
    virtual bool covers(double hz) const = 0;
    virtual bool covers_hf() const { return false; }   // can tune 0.5-30 MHz directly

    virtual double sample_rate() const = 0;
    virtual std::vector<double> sample_rates() const = 0;
    virtual bool set_sample_rate(double r) = 0;      // restarts streaming if needed
    // The rate HDRx should use to receive at `hz` (FM or AM).
    virtual double preferred_rate(double hz, bool am, const TunerSettings &s) const = 0;

    virtual void apply(const TunerSettings &s) = 0;
    // Automatic gain (Airspy Mini / R2): set a linearity gain step 0..21.
    virtual bool supports_gain_steps() const { return false; }
    virtual void set_gain_step(int step) { (void)step; }
    virtual std::string gain_text() const { return ""; }

    virtual uint64_t dropped() const { return 0; }
    virtual bool is_file() const { return false; }
    virtual bool finished() const { return false; }   // a file reached its end without looping
    virtual double file_position() const { return 0; }  // seconds into the file
    virtual double file_duration() const { return 0; }
};

std::vector<TunerInfo> list_tuners();
std::unique_ptr<Tuner> open_tuner(const TunerSpec &spec, std::string &err);
std::string tuner_library_versions();
std::string airspy_library_version();     // "" when built without libairspy
std::string airspyhf_library_version();   // "" when built without libairspyhf

// Internal constructors
std::unique_ptr<Tuner> open_airspy(const std::string &serial, std::string &err);
std::unique_ptr<Tuner> open_airspyhf(const std::string &serial, std::string &err);
std::unique_ptr<Tuner> open_file_tuner(const TunerSpec &spec, std::string &err);
std::unique_ptr<Tuner> open_virtual_tuner(const std::string &dir, bool realtime, std::string &err);
void list_airspy(std::vector<TunerInfo> &out);
void list_airspyhf(std::vector<TunerInfo> &out);

}  // namespace hdrx

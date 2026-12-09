// The receiver: runs the tuner, resamples to nrsc5's native rate, feeds nrsc5
// and the analog demodulator, mixes the audio, and keeps the station state.
// All public methods are safe to call from the UI thread.
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "dsp/analog.h"
#include "dsp/resampler.h"
#include "dsp/spectrum.h"
#include "radio/band.h"
#include "radio/mixer.h"
#include "radio/station.h"
#include "tuner/tuner.h"
#include "util/ring.h"
#include "util/wav.h"

struct nrsc5_t;
struct nrsc5_event_t;

namespace hdrx {

struct ReceiverOptions {
    MixerConfig mixer;
    bool fm_stereo = true;
    double deemphasis_us = 75;
    double am_bandwidth_hz = 5000;
    // How long the decoder takes from air to audio, used for the default HD1
    // delay before a measurement exists (seconds).
    // FM: measured on a real station (KUT, Austin): HD1 2.58 s ahead of the analog.
    // AM: measured on gr-nrsc5's hybrid AM model (analog delayed 5.5 s): HD1 1.12 s behind.
    double fm_decoder_latency_s = 1.88;
    double am_decoder_latency_s = 5.58;
};

struct ScanResult {
    Band band = Band::FM;
    double freq = 0;
    float level_db = -200;     // channel power, dBFS
    float quality_db = 0;      // FM: quieting (noise drop) in dB; AM: carrier above floor
    bool hd = false;
    std::string name, slogan;
    int programs = 0;
    std::vector<std::string> program_types;
    float mer = 0;
    double sync_s = -1;        // time to HD sync
};

struct ReceiverStatus {
    bool open = false;
    std::string tuner_driver, tuner_name, tuner_serial, tuner_details, gain_text;
    bool streaming = false;
    bool is_file = false;
    bool finished = false;
    double file_pos = 0, file_dur = 0;
    double device_rate = 0, native_rate = 0, device_freq = 0;
    std::string chain;
    uint64_t samples = 0, dropped = 0, overflows = 0;
    float dsp_load = 0;               // fraction of real time spent processing
    float level_dbfs = -200, peak_dbfs = -200;   // receiver input
    float channel_dbfs = -200;        // after the channel filter
    uint64_t hd_restarts = 0;         // nrsc5 restarted after a long loss of sync
    int agc_step = -1;
    bool agc = false;
    Band band = Band::FM;
    double freq = 0;
    int program = 0;
    double signal_time = 0;           // seconds of signal since tuning
    dsp::AnalogStatus analog;
    MixerStatus mixer;
    bool scanning = false, seeking = false;
    int scan_index = 0, scan_total = 0;
    double scan_freq = 0;
    bool rec_audio = false, rec_iq = false;
    std::string rec_audio_path, rec_iq_path;
    double rec_audio_s = 0, rec_iq_s = 0;
    double tuned_wall = 0;
};

class Receiver {
public:
    Receiver();
    ~Receiver();

    bool open(const TunerSpec &spec, std::string &err);
    void close();
    bool is_open() const { return open_; }

    void set_tuner_settings(const TunerSettings &s);
    TunerSettings tuner_settings() const;
    // Whether the open receiver can tune this (with the upconverter setting).
    bool can_tune(Band band, double hz, std::string *why = nullptr) const;
    bool tune(Band band, double hz, std::string *why = nullptr);
    Band band() const { return band_; }
    double frequency() const { return freq_; }
    void set_program(int p);
    int program() const { return program_; }

    void set_options(const ReceiverOptions &o);
    ReceiverOptions options() const;

    // Playback: called on the receiver thread with 44.1 kHz stereo after volume.
    void set_audio_sink(std::function<void(const float *, size_t)> sink);
    void set_audio_flush(std::function<void()> flush);
    // Every nrsc5 event, on the receiver thread (the command line uses this).
    void set_event_hook(std::function<void(const nrsc5_event_t *)> hook);

    bool start_audio_recording(const std::string &path, std::string &err);
    void stop_audio_recording();
    bool start_iq_recording(const std::string &path, std::string &err);
    void stop_iq_recording();

    // Scan the channels and come back; with seek, stop on the first station found.
    void start_scan(Band band, const std::vector<double> &freqs, bool seek = false);
    void stop_scan();
    std::vector<ScanResult> scan_results() const;
    uint64_t scan_serial() const { return scan_serial_; }

    void copy_station(StationState &out) const { station_.copy(out); }
    uint64_t station_version() const { return station_.version(); }
    ReceiverStatus status() const;
    bool wide_spectrum(std::vector<float> &db, double &rate, double &center, uint64_t *serial = nullptr) const;
    bool channel_spectrum(std::vector<float> &db, double &rate, uint64_t *serial = nullptr) const;

    // File input: true once the file has ended (no loop) and everything is processed.
    bool finished() const { return finished_; }
    static double native_rate(Band b);

private:
    struct Request {
        bool tune = false;
        Band band = Band::FM;
        double hz = 0;
        bool program = false;
        int prog = 0;
        bool settings = false;
        bool options = false;
        bool scan_start = false, scan_stop = false;
        Band scan_band = Band::FM;
        std::vector<double> scan_freqs;
        bool scan_seek = false;
    };

    void dsp_loop();
    void handle_requests();
    void do_tune(Band band, double hz);
    void configure_chain(double rate, bool am);
    void process(const std::complex<float> *x, size_t n);
    void on_nrsc5(const nrsc5_event_t *evt);
    static void nrsc5_cb(const nrsc5_event_t *evt, void *opaque);
    void on_mixer_out(const float *lr, size_t frames);
    void agc_step();
    void scan_step();
    void scan_next();
    void scan_found();
    void update_status(bool force);
    void measure_channel(float &level_db, float &quality_db);
    bool channel_occupied(float quality_db) const;
    void close_iq_recording();

    // receiver thread
    std::unique_ptr<Tuner> tuner_;
    std::thread th_;
    std::atomic<bool> running_{false};
    std::atomic<bool> open_{false};
    std::atomic<bool> finished_{false};
    SpscRing<std::complex<float>> ring_;
    std::mutex wake_mu_;
    std::condition_variable wake_;
    std::atomic<uint64_t> overflows_{0};

    mutable std::mutex req_mu_;
    Request req_;
    TunerSettings settings_;     // guarded by req_mu_
    ReceiverOptions options_;    // guarded by req_mu_
    TunerSettings live_settings_;
    ReceiverOptions live_options_;

    nrsc5_t *nr_ = nullptr;
    dsp::ResampleChain chain_;
    dsp::FmStereoDemod fm_;
    dsp::AmSyncDemod am_;
    Mixer mixer_;
    Station station_;
    dsp::SpectrumAnalyzer wide_spec_, chan_spec_;
    std::vector<std::complex<float>> in_, native_;
    std::vector<float> analog_out_, vol_buf_;
    double chain_rate_ = 0;
    bool cur_am_ = false;
    bool configured_ = false;
    std::atomic<Band> band_{Band::FM};
    std::atomic<double> freq_{0};
    std::atomic<int> program_{0};
    double native_rate_ = 744187.5;
    uint64_t native_count_ = 0;
    double signal_time_ = 0;
    uint64_t samples_ = 0;
    size_t settle_ = 0;
    // input level
    double lvl_acc_ = 0, lvl_peak_ = 0;
    size_t lvl_n_ = 0;
    float level_dbfs_ = -200, peak_dbfs_ = -200;
    double ch_acc_ = 0;
    size_t ch_n_ = 0;
    float channel_dbfs_ = -200;
    double lost_at_ = -1;         // signal time nrsc5 lost sync, -1 while in sync or never synced
    uint64_t hd_restarts_ = 0;
    // automatic gain
    int agc_step_ = 14;
    double agc_next_ = 0;
    float agc_peak_ = -200, agc_level_ = -200;
    // load
    double busy_ = 0, busy_signal_ = 0;
    float load_ = 0;
    double last_status_ = 0;

    // scan (receiver thread)
    struct Scan {
        bool active = false;
        bool seek = false;
        Band band = Band::FM;
        std::vector<double> freqs;
        size_t idx = 0;
        int phase = 0;
        double t_sync = 0;
        ScanResult cur;
        Band ret_band = Band::FM;
        double ret_freq = 0;
        int ret_program = 0;
    } scan_;
    mutable std::mutex scan_mu_;
    std::vector<ScanResult> scan_results_;
    std::atomic<uint64_t> scan_serial_{0};

    // outputs
    std::mutex out_mu_;
    std::function<void(const float *, size_t)> sink_;
    std::function<void()> flush_;
    std::function<void(const nrsc5_event_t *)> hook_;
    WavWriter rec_wav_;
    std::string rec_wav_path_;
    FILE *iq_file_ = nullptr;
    std::string iq_path_;
    uint64_t iq_samples_ = 0;
    double iq_freq_ = 0;
    Band iq_band_ = Band::FM;
    std::vector<int16_t> iq_buf_;

    mutable std::mutex status_mu_;
    ReceiverStatus status_;
};

}  // namespace hdrx

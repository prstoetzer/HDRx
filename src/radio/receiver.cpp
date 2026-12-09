#include "radio/receiver.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "radio/nrsc5_api.h"

#include "util/applog.h"
#include "util/json.h"
#include "util/paths.h"

namespace hdrx {

namespace {
double steady_s()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
constexpr double kFmPass = 210e3, kFmStop = 290e3;
constexpr double kAmPass = 15.5e3, kAmStop = 21e3;
}  // namespace

double Receiver::native_rate(Band b) { return b == Band::AM ? NRSC5_SAMPLE_RATE_NATIVE_AM : NRSC5_SAMPLE_RATE_NATIVE_FM; }

Receiver::Receiver()
{
    nrsc5_open_pipe(&nr_);
    nrsc5_set_callback(nr_, &Receiver::nrsc5_cb, this);
    nrsc5_set_mode(nr_, NRSC5_MODE_FM);
    mixer_.set_output([this](const float *lr, size_t n) { on_mixer_out(lr, n); });
    MixerConfig mc;
    mixer_.set_config(mc);
}

Receiver::~Receiver()
{
    close();
    nrsc5_close(nr_);
}

bool Receiver::open(const TunerSpec &spec, std::string &err)
{
    close();
    tuner_ = open_tuner(spec, err);
    if (!tuner_) return false;
    double maxr = 0;
    for (double r : tuner_->sample_rates()) maxr = std::max(maxr, r);
    ring_.reset_capacity((size_t)std::max(65536.0, maxr * 0.5));
    {
        std::lock_guard<std::mutex> lk(req_mu_);
        live_settings_ = settings_;
        live_options_ = options_;
        req_ = Request();
    }
    tuner_->apply(live_settings_);
    configured_ = false;
    finished_ = false;
    overflows_ = 0;
    running_ = true;
    th_ = std::thread([this] { dsp_loop(); });
    auto cb = [this](const std::complex<float> *s, size_t n) -> size_t {
        size_t w = ring_.write(s, n);
        if (w < n && !tuner_->is_file()) overflows_++;
        wake_.notify_one();
        return w;
    };
    if (!tuner_->start(cb, err)) {
        running_ = false;
        wake_.notify_all();
        th_.join();
        tuner_.reset();
        return false;
    }
    open_ = true;
    log_info("receiver", "opened %s", tuner_->name().c_str());
    return true;
}

void Receiver::close()
{
    if (tuner_) tuner_->stop();
    if (running_) {
        running_ = false;
        wake_.notify_all();
    }
    if (th_.joinable()) th_.join();
    stop_audio_recording();
    close_iq_recording();
    if (tuner_) log_info("receiver", "closed %s", tuner_->name().c_str());
    tuner_.reset();
    open_ = false;
    configured_ = false;
    std::lock_guard<std::mutex> lk(status_mu_);
    status_ = ReceiverStatus();
}

void Receiver::set_tuner_settings(const TunerSettings &s)
{
    std::lock_guard<std::mutex> lk(req_mu_);
    settings_ = s;
    req_.settings = true;
}

TunerSettings Receiver::tuner_settings() const
{
    std::lock_guard<std::mutex> lk(req_mu_);
    return settings_;
}

void Receiver::set_options(const ReceiverOptions &o)
{
    std::lock_guard<std::mutex> lk(req_mu_);
    options_ = o;
    req_.options = true;
}

ReceiverOptions Receiver::options() const
{
    std::lock_guard<std::mutex> lk(req_mu_);
    return options_;
}

bool Receiver::can_tune(Band band, double hz, std::string *why) const
{
    if (!tuner_) {
        if (why) *why = "no receiver is open";
        return false;
    }
    TunerSettings s = tuner_settings();
    double dev = hz;
    if (band == Band::AM && !tuner_->covers_hf()) {
        if (!s.upconverter) {
            if (why) *why = tuner_->name() + " starts at 24 MHz: AM needs an upconverter (Settings > Receiver)";
            return false;
        }
        dev += s.upconverter_hz;
    }
    if (!tuner_->covers(dev)) {
        if (why) *why = strprintf("%s cannot tune %.3f MHz", tuner_->name().c_str(), dev / 1e6);
        return false;
    }
    return true;
}

bool Receiver::tune(Band band, double hz, std::string *why)
{
    if (!can_tune(band, hz, why)) return false;
    std::lock_guard<std::mutex> lk(req_mu_);
    req_.tune = true;
    req_.band = band;
    req_.hz = hz;
    // a new station starts on HD1; a preset recall calls set_program() right after
    req_.program = true;
    req_.prog = 0;
    program_ = 0;
    band_ = band;
    freq_ = hz;
    wake_.notify_one();
    return true;
}

void Receiver::set_program(int p)
{
    if (p < 0 || p > 7) return;
    std::lock_guard<std::mutex> lk(req_mu_);
    req_.program = true;
    req_.prog = p;
    program_ = p;
}

void Receiver::set_audio_sink(std::function<void(const float *, size_t)> sink)
{
    std::lock_guard<std::mutex> lk(out_mu_);
    sink_ = std::move(sink);
}

void Receiver::set_audio_flush(std::function<void()> flush)
{
    std::lock_guard<std::mutex> lk(out_mu_);
    flush_ = std::move(flush);
}

void Receiver::set_event_hook(std::function<void(const nrsc5_event_t *)> hook)
{
    std::lock_guard<std::mutex> lk(out_mu_);
    hook_ = std::move(hook);
}

void Receiver::start_scan(Band band, const std::vector<double> &freqs, bool seek)
{
    std::lock_guard<std::mutex> lk(req_mu_);
    req_.scan_start = true;
    req_.scan_stop = false;
    req_.scan_band = band;
    req_.scan_freqs = freqs;
    req_.scan_seek = seek;
}

void Receiver::stop_scan()
{
    std::lock_guard<std::mutex> lk(req_mu_);
    req_.scan_stop = true;
    req_.scan_start = false;
}

std::vector<ScanResult> Receiver::scan_results() const
{
    std::lock_guard<std::mutex> lk(scan_mu_);
    return scan_results_;
}

ReceiverStatus Receiver::status() const
{
    std::lock_guard<std::mutex> lk(status_mu_);
    return status_;
}

bool Receiver::wide_spectrum(std::vector<float> &db, double &rate, double &center, uint64_t *serial) const
{
    if (!wide_spec_.get(db, serial)) return false;
    rate = wide_spec_.rate();
    center = freq_;
    return true;
}

bool Receiver::channel_spectrum(std::vector<float> &db, double &rate, uint64_t *serial) const
{
    if (!chan_spec_.get(db, serial)) return false;
    rate = chan_spec_.rate();
    return true;
}

// ------------------------------------------------------------------ recordings

bool Receiver::start_audio_recording(const std::string &path, std::string &err)
{
    std::lock_guard<std::mutex> lk(out_mu_);
    if (rec_wav_.is_open()) rec_wav_.close();
    make_dirs(dirname_of(path));
    if (!rec_wav_.open(path, 44100, 2, 16)) {
        err = "cannot write " + path;
        return false;
    }
    rec_wav_path_ = path;
    log_info("receiver", "recording audio to %s", path.c_str());
    return true;
}

void Receiver::stop_audio_recording()
{
    std::lock_guard<std::mutex> lk(out_mu_);
    if (!rec_wav_.is_open()) return;
    double s = rec_wav_.frames() / 44100.0;
    rec_wav_.close();
    log_info("receiver", "audio recording stopped (%.1f s): %s", s, rec_wav_path_.c_str());
}

bool Receiver::start_iq_recording(const std::string &path, std::string &err)
{
    std::lock_guard<std::mutex> lk(out_mu_);
    if (iq_file_) {
        err = "already recording I/Q";
        return false;
    }
    make_dirs(dirname_of(path));
    iq_file_ = fopen(path.c_str(), "wb");
    if (!iq_file_) {
        err = "cannot write " + path;
        return false;
    }
    iq_path_ = path;
    iq_samples_ = 0;
    iq_freq_ = freq_;
    iq_band_ = band_;
    log_info("receiver", "recording I/Q (cs16 at %.2f S/s) to %s", native_rate(band_), path.c_str());
    return true;
}

void Receiver::close_iq_recording()
{
    std::lock_guard<std::mutex> lk(out_mu_);
    if (!iq_file_) return;
    fclose(iq_file_);
    iq_file_ = nullptr;
    Json j = Json::object();
    j["format"] = "cs16";
    j["sample_rate"] = native_rate(iq_band_);
    j["center_hz"] = iq_freq_;
    j["mode"] = iq_band_ == Band::AM ? "am" : "fm";
    j["seconds"] = iq_samples_ / native_rate(iq_band_);
    j["recorded_by"] = std::string("HDRx ") + HDRX_VERSION;
    j["label"] = station_.name();
    std::string js = j.dump(1);
    write_file(iq_path_ + ".json", js.data(), js.size());
    log_info("receiver", "I/Q recording stopped (%.1f s): %s", iq_samples_ / native_rate(iq_band_), iq_path_.c_str());
}

void Receiver::stop_iq_recording() { close_iq_recording(); }

// ------------------------------------------------------------------ receiver thread

void Receiver::dsp_loop()
{
    const size_t chunk = 16384;
    in_.resize(chunk);
    while (running_) {
        handle_requests();
        if (!configured_) {
            std::unique_lock<std::mutex> lk(wake_mu_);
            wake_.wait_for(lk, std::chrono::milliseconds(20));
            // a file waits for the first tune (it is played from its first sample); live input is dropped
            if (!(tuner_ && tuner_->is_file())) ring_.discard_all();
            update_status(false);
            continue;
        }
        size_t n = ring_.read(in_.data(), chunk);
        if (n == 0) {
            if (tuner_ && tuner_->finished() && ring_.available() == 0) {
                if (!finished_) log_info("receiver", "end of the I/Q file");
                finished_ = true;
            }
            std::unique_lock<std::mutex> lk(wake_mu_);
            wake_.wait_for(lk, std::chrono::milliseconds(5));
            update_status(false);
            continue;
        }
        size_t off = 0;
        if (settle_ > 0) {
            off = std::min(n, settle_);
            settle_ -= off;
        }
        if (off < n) {
            double t0 = steady_s();
            process(in_.data() + off, n - off);
            busy_ += steady_s() - t0;
            busy_signal_ += (n - off) / chain_rate_;
            if (busy_signal_ > 0.5) {
                load_ = (float)(busy_ / busy_signal_);
                busy_ = busy_signal_ = 0;
            }
        }
        update_status(false);
    }
}

void Receiver::handle_requests()
{
    Request r;
    TunerSettings prev = live_settings_;
    {
        std::lock_guard<std::mutex> lk(req_mu_);
        r = std::move(req_);
        req_ = Request();
        if (r.settings) live_settings_ = settings_;
        if (r.options) live_options_ = options_;
    }
    if (r.settings && tuner_) {
        tuner_->apply(live_settings_);
        if (configured_ && (live_settings_.airspy_gain_mode != 3 || !tuner_->supports_gain_steps())) agc_step_ = -1;
        if (configured_ && live_settings_.airspy_gain_mode == 3 && tuner_->supports_gain_steps() && agc_step_ < 0) {
            agc_step_ = live_settings_.airspy_gain;
            tuner_->set_gain_step(agc_step_);
        }
        // the upconverter or sample-rate settings move the receiver: tune again
        const TunerSettings &n = live_settings_;
        bool moved = n.upconverter != prev.upconverter || n.upconverter_hz != prev.upconverter_hz ||
                     n.airspy_rate != prev.airspy_rate || n.hf_rate_fm != prev.hf_rate_fm || n.hf_rate_am != prev.hf_rate_am;
        if (configured_ && !r.tune && moved) {
            r.tune = true;
            r.band = band_;
            r.hz = freq_;
        }
    }
    if (r.options) {
        mixer_.set_config(live_options_.mixer);
        fm_.set_stereo(live_options_.fm_stereo);
        fm_.set_deemphasis_us(live_options_.deemphasis_us);
        if (cur_am_ && std::fabs(am_.bandwidth() - live_options_.am_bandwidth_hz) > 1)
            am_.set_bandwidth(live_options_.am_bandwidth_hz);
    }
    if (r.scan_stop && scan_.active) {
        scan_.active = false;
        log_info("scan", "stopped");
        do_tune(scan_.ret_band, scan_.ret_freq);
        mixer_.set_program(scan_.ret_program);
        r.tune = false;
    }
    if (r.scan_start && tuner_) {
        scan_ = Scan();
        scan_.active = true;
        scan_.seek = r.scan_seek;
        scan_.band = r.scan_band;
        scan_.freqs = r.scan_freqs;
        scan_.ret_band = band_;
        scan_.ret_freq = freq_;
        scan_.ret_program = program_;
        if (!scan_.seek) {
            std::lock_guard<std::mutex> lk(scan_mu_);
            scan_results_.clear();
        }
        scan_serial_++;
        if (scan_.seek) log_info("scan", "seeking over %zu %s channels", scan_.freqs.size(), band_name(scan_.band));
        else log_info("scan", "scanning %zu %s channels", scan_.freqs.size(), band_name(scan_.band));
        if (!scan_.freqs.empty()) do_tune(scan_.band, scan_.freqs[0]);
        else scan_.active = false;
        r.tune = false;
    }
    if (r.tune) do_tune(r.band, r.hz);
    if (r.program) {
        mixer_.set_program(r.prog);
        log_info("receiver", "program HD%d", r.prog + 1);
    }
}

void Receiver::configure_chain(double rate, bool am)
{
    native_rate_ = am ? NRSC5_SAMPLE_RATE_NATIVE_AM : NRSC5_SAMPLE_RATE_NATIVE_FM;
    if (am) chain_.init(rate, native_rate_, kAmPass, kAmStop, 80);
    else chain_.init(rate, native_rate_, kFmPass, kFmStop, 80);
    chain_rate_ = rate;
    int wn = rate >= 2e6 ? 8192 : (rate >= 500e3 ? 4096 : 2048);
    wide_spec_.init(wn, rate, 20);
    chan_spec_.init(am ? 1024 : 2048, native_rate_, 20);
    if (am) am_.init(native_rate_, 44100, live_options_.am_bandwidth_hz);
    else {
        fm_.init(native_rate_, 44100);
        fm_.set_stereo(live_options_.fm_stereo);
        fm_.set_deemphasis_us(live_options_.deemphasis_us);
    }
    log_info("receiver", "%s chain: %s", am ? "AM" : "FM", chain_.describe().c_str());
}

void Receiver::do_tune(Band band, double hz)
{
    if (!tuner_) return;
    bool am = band == Band::AM;
    double dev = hz;
    if (am && !tuner_->covers_hf() && live_settings_.upconverter) dev += live_settings_.upconverter_hz;
    if (!tuner_->covers(dev)) {
        log_warn("receiver", "%s cannot tune %.3f MHz", tuner_->name().c_str(), dev / 1e6);
        return;
    }
    double rate = tuner_->preferred_rate(dev, am, live_settings_);
    if (std::fabs(rate - tuner_->sample_rate()) > 1) tuner_->set_sample_rate(rate);
    rate = tuner_->sample_rate();
    tuner_->set_frequency(dev);
    if (!tuner_->is_file() || configured_) {
        ring_.discard_all();
        settle_ = (size_t)(rate * 0.02);
    } else {
        settle_ = 0;   // the first tune on a file starts at its first sample
    }
    if (!configured_ || std::fabs(rate - chain_rate_) > 1 || am != cur_am_) {
        configure_chain(rate, am);
    } else {
        chain_.reset();
        if (am) am_.reset();
        else fm_.reset();
    }
    wide_spec_.reset();
    chan_spec_.reset();
    // nrsc5_set_mode only resets the input side; nrsc5_reset also empties the audio elastic buffers
    // and closes the decoders, so nothing from the previous station is played on the new one.
    if (!configured_ || am != cur_am_) nrsc5_set_mode(nr_, am ? NRSC5_MODE_AM : NRSC5_MODE_FM);
    nrsc5_reset(nr_);
    cur_am_ = am;
    configured_ = true;
    band_ = band;
    freq_ = hz;
    mixer_.reset(am);
    mixer_.set_config(live_options_.mixer);
    double lat = am ? live_options_.am_decoder_latency_s : live_options_.fm_decoder_latency_s;
    mixer_.set_default_lag(96 * 2048 / 44100.0 - lat);
    mixer_.set_program(program_);
    station_.reset(band, hz);
    lost_at_ = -1;
    native_count_ = 0;
    signal_time_ = 0;
    lvl_acc_ = lvl_peak_ = 0;
    lvl_n_ = 0;
    ch_acc_ = 0;
    ch_n_ = 0;
    agc_next_ = 0.3;
    agc_peak_ = agc_level_ = -200;
    finished_ = false;
    if (live_settings_.airspy_gain_mode == 3 && tuner_->supports_gain_steps()) {
        if (agc_step_ < 0) agc_step_ = live_settings_.airspy_gain;
        tuner_->set_gain_step(agc_step_);
    }
    {
        std::lock_guard<std::mutex> lk(out_mu_);
        if (flush_) flush_();
    }
    if (iq_file_) close_iq_recording();
    log_info("receiver", "tuned to %s%s", format_frequency(band, hz).c_str(),
             dev != hz ? strprintf(" (receiver at %.3f MHz)", dev / 1e6).c_str() : "");
    update_status(true);
}

void Receiver::process(const std::complex<float> *x, size_t n)
{
    samples_ += n;
    for (size_t i = 0; i < n; i++) {
        float p = std::norm(x[i]);
        lvl_acc_ += p;
        if (p > lvl_peak_) lvl_peak_ = p;
    }
    lvl_n_ += n;
    if (lvl_n_ >= (size_t)(chain_rate_ * 0.1)) {
        level_dbfs_ = (float)(10 * std::log10(lvl_acc_ / lvl_n_ + 1e-20));
        peak_dbfs_ = (float)(10 * std::log10(lvl_peak_ + 1e-20));
        agc_level_ = std::max(agc_level_, level_dbfs_);
        agc_peak_ = std::max(agc_peak_, peak_dbfs_);
        lvl_acc_ = lvl_peak_ = 0;
        lvl_n_ = 0;
    }
    wide_spec_.push(x, n);

    native_.clear();
    chain_.process(x, n, native_);
    const size_t sub = cur_am_ ? 270 : 2160;   // one OFDM symbol per pass keeps bursts aligned
    for (size_t i = 0; i < native_.size(); i += sub) {
        size_t m = std::min(sub, native_.size() - i);
        const std::complex<float> *s = &native_[i];
        nrsc5_pipe_samples_cf32(nr_, reinterpret_cast<const float *>(s), (unsigned)(2 * m));
        analog_out_.clear();
        if (cur_am_) am_.process(s, m, analog_out_);
        else fm_.process(s, m, analog_out_);
        mixer_.push_analog(analog_out_.data(), analog_out_.size() / 2);
        mixer_.flush();
        native_count_ += m;
        signal_time_ = native_count_ / native_rate_;
        // After losing sync nrsc5 goes back to acquisition but keeps the rest of its state, and
        // on AM it may then never lock again (a jump in the signal does it). Start it afresh
        // when it has had longer than a normal acquisition takes.
        if (lost_at_ >= 0 && signal_time_ - lost_at_ > (cur_am_ ? 9.0 : 3.0)) {
            log_info("receiver", "no HD sync for %.0f s: restarting the HD decoder", signal_time_ - lost_at_);
            nrsc5_reset(nr_);
            lost_at_ = signal_time_;
            hd_restarts_++;
        }
    }
    for (auto &c : native_) ch_acc_ += std::norm(c);
    ch_n_ += native_.size();
    if (ch_n_ >= (size_t)(native_rate_ * 0.1)) {
        channel_dbfs_ = (float)(10 * std::log10(ch_acc_ / ch_n_ + 1e-20));
        ch_acc_ = 0;
        ch_n_ = 0;
    }
    chan_spec_.push(native_.data(), native_.size());

    {
        std::lock_guard<std::mutex> lk(out_mu_);
        if (iq_file_ && !native_.empty()) {
            iq_buf_.resize(native_.size() * 2);
            for (size_t i = 0; i < native_.size(); i++) {
                float re = std::max(-1.0f, std::min(1.0f, native_[i].real()));
                float im = std::max(-1.0f, std::min(1.0f, native_[i].imag()));
                iq_buf_[2 * i] = (int16_t)lrintf(re * 32767.0f);
                iq_buf_[2 * i + 1] = (int16_t)lrintf(im * 32767.0f);
            }
            fwrite(iq_buf_.data(), sizeof(int16_t), iq_buf_.size(), iq_file_);
            iq_samples_ += native_.size();
        }
    }
    agc_step();
    scan_step();
}

void Receiver::nrsc5_cb(const nrsc5_event_t *evt, void *opaque)
{
    static_cast<Receiver *>(opaque)->on_nrsc5(evt);
}

void Receiver::on_nrsc5(const nrsc5_event_t *evt)
{
    station_.on_event(evt, signal_time_);
    switch (evt->event) {
    case NRSC5_EVENT_AUDIO: {
        bool ok = !(evt->audio.flags & (NRSC5_AUDIO_FLAGS_UNAVAILABLE | NRSC5_AUDIO_FLAGS_DECODING_ERROR));
        mixer_.push_digital((int)evt->audio.program, evt->audio.data, evt->audio.count / 2, ok);
        break;
    }
    case NRSC5_EVENT_AUDIO_SERVICE:
        if (evt->audio_service.program == 0) {
            double lat = cur_am_ ? live_options_.am_decoder_latency_s : live_options_.fm_decoder_latency_s;
            mixer_.set_default_lag(evt->audio_service.common_delay * 2048 / 44100.0 - lat);
        }
        break;
    case NRSC5_EVENT_SYNC:
        // all-digital AM (MA3) has no analog host to fall back on
        mixer_.set_analog_present(!(cur_am_ && evt->sync.psmi == 2));
        lost_at_ = -1;
        break;
    case NRSC5_EVENT_LOST_SYNC:
        lost_at_ = signal_time_;
        break;
    default:
        break;
    }
    std::function<void(const nrsc5_event_t *)> hook;
    {
        std::lock_guard<std::mutex> lk(out_mu_);
        hook = hook_;
    }
    if (hook) hook(evt);
}

void Receiver::on_mixer_out(const float *lr, size_t frames)
{
    std::lock_guard<std::mutex> lk(out_mu_);
    if (rec_wav_.is_open()) rec_wav_.write_float(lr, frames);
    if (!sink_) return;
    float vol = live_options_.mixer.mute ? 0.0f : live_options_.mixer.volume;
    vol_buf_.resize(frames * 2);
    for (size_t i = 0; i < frames * 2; i++) vol_buf_[i] = lr[i] * vol;
    sink_(vol_buf_.data(), frames);
}

void Receiver::agc_step()
{
    if (!tuner_ || live_settings_.airspy_gain_mode != 3 || !tuner_->supports_gain_steps()) return;
    if (signal_time_ < agc_next_) return;
    agc_next_ = signal_time_ + 0.3;
    if (agc_level_ < -150) return;
    int step = agc_step_;
    if (agc_peak_ > -1.0f) step -= 2;              // clipping
    else if (agc_level_ > -16.0f) step -= 1;
    else if (agc_level_ < -30.0f && agc_peak_ < -10.0f) step += 1;
    step = std::max(0, std::min(21, step));
    if (step != agc_step_) {
        agc_step_ = step;
        tuner_->set_gain_step(step);
        log_debug("tuner", "gain step %d (level %.1f dBFS, peak %.1f dBFS)", step, agc_level_, agc_peak_);
    }
    agc_level_ = agc_peak_ = -200;
}

bool Receiver::channel_occupied(float quality_db) const
{
    if (cur_am_) return quality_db >= 14.0f;
    // An FM station is centred: a first-adjacent neighbour's digital sideband in an empty channel
    // gives a few dB of apparent quieting, but its energy sits off to one side ("IF counter").
    return quality_db >= 8.0f && std::fabs(fm_.status().offset_khz) <= 12.0f;
}

void Receiver::measure_channel(float &level_db, float &quality_db)
{
    level_db = channel_dbfs_;
    quality_db = 0;
    if (!cur_am_) {
        // FM quieting: noise above 80 kHz in the MPX, relative to an empty channel (about -5 dB).
        // The level is the +-100 kHz analog channel: the nrsc5 channel is +-210 kHz wide and
        // would count first-adjacent stations.
        const dsp::AnalogStatus fs = fm_.status();
        if (fs.channel_dbfs > -199) level_db = fs.channel_dbfs;
        quality_db = -5.0f - fs.noise_db;
        return;
    }
    std::vector<float> db;
    if (!chan_spec_.get(db) || db.empty()) return;
    int n = (int)db.size(), c = n / 2;
    float car = -200;
    for (int i = c - 2; i <= c + 2; i++) car = std::max(car, db[i]);
    std::vector<float> rest(db.begin() + n / 8, db.end() - n / 8);
    std::nth_element(rest.begin(), rest.begin() + rest.size() / 2, rest.end());
    quality_db = car - rest[rest.size() / 2];
}

void Receiver::scan_step()
{
    if (!scan_.active) return;
    double t = signal_time_;
    const bool am = scan_.band == Band::AM;
    StationState st;
    switch (scan_.phase) {
    case 0:   // measure
        if (t < (am ? 0.6 : 0.4)) return;
        scan_.cur = ScanResult();
        scan_.cur.band = scan_.band;
        scan_.cur.freq = scan_.freqs[scan_.idx];
        measure_channel(scan_.cur.level_db, scan_.cur.quality_db);
        log_debug("scan", "%s: level %.1f dBFS, quality %.1f dB, offset %.1f kHz", format_frequency(scan_.band, scan_.cur.freq).c_str(),
                  scan_.cur.level_db, scan_.cur.quality_db, am ? am_.status().carrier_offset_hz / 1000 : fm_.status().offset_khz);
        if (!channel_occupied(scan_.cur.quality_db)) {
            scan_next();
            return;
        }
        scan_.phase = 1;
        return;
    case 1:   // wait for HD sync
        if (station_.synced()) {
            scan_.phase = 2;
            scan_.t_sync = t;
            scan_.cur.sync_s = t;
            return;
        }
        if (t > (am ? 6.0 : 3.0)) {
            // no HD: confirm the analog signal with the longer average before reporting it
            float q;
            measure_channel(scan_.cur.level_db, q);
            if (!channel_occupied(q)) {
                log_debug("scan", "%s: not confirmed (%.1f dB)", format_frequency(scan_.band, scan_.cur.freq).c_str(), q);
                scan_next();
                return;
            }
            scan_.cur.quality_db = q;
            log_info("scan", "%s: analog (%.0f dB)", format_frequency(scan_.band, scan_.cur.freq).c_str(),
                     scan_.cur.quality_db);
            scan_found();
        }
        return;
    case 2:   // wait for the name and programs
    default:
        station_.copy(st);
        if ((!st.name.empty() && program_count(st) > 0 && t - scan_.t_sync > 1.0) ||
            t - scan_.t_sync > (am ? 8.0 : 4.5)) {
            scan_.cur.hd = true;
            scan_.cur.name = st.name;
            scan_.cur.slogan = st.slogan;
            scan_.cur.programs = std::max(1, program_count(st));
            for (int p = 0; p < scan_.cur.programs; p++) scan_.cur.program_types.push_back(program_type_name(st.programs[p].type));
            scan_.cur.mer = st.have_mer ? std::min(st.mer_lower, st.mer_upper) : 0;
            log_info("scan", "%s: HD %s, %d program%s", format_frequency(scan_.band, scan_.cur.freq).c_str(),
                     st.name.empty() ? "(no name yet)" : st.name.c_str(), scan_.cur.programs,
                     scan_.cur.programs == 1 ? "" : "s");
            scan_found();
        }
        return;
    }
}

void Receiver::scan_found()
{
    if (scan_.seek) {
        // stay on the station; keep the receiver state that was just built up
        scan_.active = false;
        program_ = 0;
        mixer_.set_program(0);
        log_info("scan", "seek stopped at %s", format_frequency(scan_.band, scan_.cur.freq).c_str());
        scan_serial_++;
        return;
    }
    {
        std::lock_guard<std::mutex> lk(scan_mu_);
        scan_results_.push_back(scan_.cur);
    }
    scan_serial_++;
    scan_next();
}

void Receiver::scan_next()
{
    scan_.idx++;
    scan_.phase = 0;
    if (scan_.idx >= scan_.freqs.size()) {
        scan_.active = false;
        size_t found;
        {
            std::lock_guard<std::mutex> lk(scan_mu_);
            found = scan_results_.size();
        }
        log_info("scan", "finished: %zu stations", found);
        scan_serial_++;
        do_tune(scan_.ret_band, scan_.ret_freq);
        return;
    }
    do_tune(scan_.band, scan_.freqs[scan_.idx]);
}

void Receiver::update_status(bool force)
{
    double now = steady_s();
    if (!force && now - last_status_ < 0.05) return;
    last_status_ = now;
    ReceiverStatus s;
    s.open = tuner_ != nullptr;
    if (tuner_) {
        s.tuner_driver = tuner_->driver();
        s.tuner_name = tuner_->name();
        s.tuner_serial = tuner_->serial();
        s.streaming = tuner_->streaming();
        s.is_file = tuner_->is_file();
        s.file_pos = tuner_->file_position();
        s.file_dur = tuner_->file_duration();
        s.device_rate = tuner_->sample_rate();
        s.device_freq = tuner_->frequency();
        s.dropped = tuner_->dropped();
        s.gain_text = tuner_->gain_text();
        s.agc = live_settings_.airspy_gain_mode == 3 && tuner_->supports_gain_steps();
        s.agc_step = s.agc ? agc_step_ : -1;
    }
    {
        std::lock_guard<std::mutex> lk(status_mu_);
        if (!status_.tuner_details.empty() && status_.tuner_name == s.tuner_name) s.tuner_details = status_.tuner_details;
    }
    if (s.tuner_details.empty() && tuner_) s.tuner_details = tuner_->details();
    s.finished = finished_;
    s.native_rate = native_rate_;
    s.chain = chain_.describe();
    s.samples = samples_;
    s.overflows = overflows_;
    s.dsp_load = load_;
    s.level_dbfs = level_dbfs_;
    s.peak_dbfs = peak_dbfs_;
    s.channel_dbfs = channel_dbfs_;
    s.hd_restarts = hd_restarts_;
    s.band = band_;
    s.freq = freq_;
    s.program = program_;
    s.signal_time = signal_time_;
    s.analog = cur_am_ ? am_.status() : fm_.status();
    s.mixer = mixer_.status();
    s.scanning = scan_.active;
    s.seeking = scan_.active && scan_.seek;
    s.scan_index = (int)scan_.idx;
    s.scan_total = (int)scan_.freqs.size();
    s.scan_freq = scan_.active && scan_.idx < scan_.freqs.size() ? scan_.freqs[scan_.idx] : 0;
    {
        std::lock_guard<std::mutex> lk(out_mu_);
        s.rec_audio = rec_wav_.is_open();
        s.rec_audio_path = rec_wav_path_;
        s.rec_audio_s = rec_wav_.frames() / 44100.0;
        s.rec_iq = iq_file_ != nullptr;
        s.rec_iq_path = iq_path_;
        s.rec_iq_s = iq_samples_ / native_rate_;
    }
    std::lock_guard<std::mutex> lk(status_mu_);
    status_ = std::move(s);
}

}  // namespace hdrx

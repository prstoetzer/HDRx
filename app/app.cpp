// App state and actions: opening the receiver, tuning, presets, scans,
// recordings, settings, keyboard shortcuts and the scripted UI test.
#include "app.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#include "radio/nrsc5_api.h"
#include "tuner/iqfile.h"
#include "util/applog.h"
#include "util/paths.h"

namespace hdrx {

bool App::init(SDL_Window *win, SDL_Renderer *ren, const AppOptions &opt, const Fonts &fonts)
{
    win_ = win;
    ren_ = ren;
    opt_ = opt;
    fonts_ = fonts;
    tex_.init(ren);
    cfg_path_ = path_join(config_dir(), "settings.ini");
    if (cfg_.load(cfg_path_)) log_info("app", "settings from %s", cfg_path_.c_str());
    snprintf(rec_dir_buf_, sizeof rec_dir_buf_, "%s", cfg_.record_dir.empty() ? data_dir().c_str() : cfg_.record_dir.c_str());
    show_diag_ = cfg_.diag_open;

    if (!opt_.null_audio) {
        std::string err;
        if (!audio_.open(err, cfg_.audio_device) && !(cfg_.audio_device.size() && audio_.open(err, ""))) {
            log_warn("audio", "%s", err.c_str());
            toast("No audio output: " + err, true);
        }
    }
    rx_.set_audio_sink([this](const float *lr, size_t n) { audio_.write(lr, n); });
    rx_.set_audio_flush([this] { audio_.flush(); });
    rx_.set_tuner_settings(cfg_.tuner);
    rx_.set_options(cfg_.rx);

    if (!opt_.virtual_dir.empty()) {
        TunerSpec s;
        s.driver = "virtual";
        s.path = opt_.virtual_dir;
        open_receiver(s);
    } else if (!opt_.iq_file.empty()) {
        TunerSpec s;
        s.driver = "file";
        s.path = opt_.iq_file;
        s.format = opt_.iq_format;
        s.rate = opt_.iq_rate;
        s.center = opt_.iq_center;
        open_receiver(s);
    } else {
        open_saved_receiver();
    }

    if (!opt_.autotest.empty()) {
        std::ifstream f(opt_.autotest);
        std::string line;
        while (std::getline(f, line)) {
            size_t a = line.find_first_not_of(" \t");
            if (a == std::string::npos || line[a] == '#') continue;
            script_.push_back(line.substr(a));
        }
        log_info("app", "autotest: %zu commands from %s", script_.size(), opt_.autotest.c_str());
    }
    return true;
}

void App::shutdown()
{
    rx_.close();
    audio_.close();
    if (win_) {
        int w, h, x, y;
        SDL_GetWindowSize(win_, &w, &h);
        SDL_GetWindowPosition(win_, &x, &y);
        if (!(SDL_GetWindowFlags(win_) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
            cfg_.win_w = w;
            cfg_.win_h = h;
            cfg_.win_x = x;
            cfg_.win_y = y;
        }
    }
    cfg_.diag_open = show_diag_;
    save_settings();
    tex_.clear();
}

void App::toast(const std::string &msg, bool error)
{
    toasts_.push_back(Toast{msg, now_seconds() + (error ? 6.0 : 3.0), error});
    if (toasts_.size() > 4) toasts_.erase(toasts_.begin());
}

void App::save_settings()
{
    cfg_.record_dir = rec_dir_buf_;
    if (!cfg_.save(cfg_path_)) log_warn("app", "cannot save settings to %s", cfg_path_.c_str());
    dirty_ = false;
    last_save_ = now_seconds();
}

// ------------------------------------------------------------------ receiver

bool App::open_receiver(const TunerSpec &spec, bool quiet)
{
    std::string err;
    rx_.set_tuner_settings(cfg_.tuner);
    if (!rx_.open(spec, err)) {
        open_error_ = err;
        if (!quiet) log_warn("app", "%s", err.c_str());
        return false;
    }
    open_error_.clear();
    using_file_ = spec.driver == "file" || spec.driver == "virtual";
    rs_ = rx_.status();
    // tune the last station, or something this receiver can tune
    Band b = cfg_.band;
    double f = b == Band::AM ? cfg_.am_freq : cfg_.fm_freq;
    if (spec.driver == "file") {
        // the file's centre, or 0: "the station is at the centre"
        IqFileInfo info;
        std::string e;
        f = 0;
        b = Band::FM;
        if (probe_iq_file(spec.path, spec.format, spec.rate, spec.center, info, e)) {
            if (info.center > 0) {
                f = info.center;
                b = band_for_frequency(f);
            } else if (info.rate < 300e3) {
                b = Band::AM;
            }
        }
    }
    std::string why;
    if (!rx_.can_tune(b, f, &why)) {
        b = Band::FM;
        f = cfg_.fm_freq;
    }
    const int prog = cfg_.program;   // tune() starts on HD1; a receiver comes back to the last program
    tune(b, f);
    set_program(spec.driver == "file" ? 0 : prog);
    return true;
}

void App::open_saved_receiver()
{
    TunerSpec s;
    s.driver = cfg_.driver;
    s.serial = cfg_.serial;
    if (!s.driver.empty() && open_receiver(s, true)) return;
    s.driver.clear();
    s.serial.clear();
    open_receiver(s, true);
}

void App::tune(Band band, double hz)
{
    BandPlan p = band_plan(band, band == Band::AM ? cfg_.am_step : cfg_.fm_step);
    if (hz <= 0 && !using_file_) hz = band == Band::AM ? cfg_.am_freq : cfg_.fm_freq;
    std::string why;
    if (!rx_.tune(band, hz, &why)) {
        toast(why, true);
        return;
    }
    cfg_.program = 0;
    if (hz > 0 && in_band(p, hz)) {
        cfg_.band = band;
        if (band == Band::AM) cfg_.am_freq = hz;
        else cfg_.fm_freq = hz;
        dirty_ = true;
    }
    wide_fall_.clear();
    chan_fall_.clear();
    selected_lot_ = -1;
}

void App::tune_step(int dir)
{
    Band b = rx_.band();
    BandPlan p = band_plan(b, b == Band::AM ? cfg_.am_step : cfg_.fm_step);
    tune(b, step_channel(p, rx_.frequency(), dir));
}

void App::seek(int dir)
{
    if (rs_.scanning) {
        rx_.stop_scan();
        return;
    }
    Band b = rx_.band();
    BandPlan p = band_plan(b, b == Band::AM ? cfg_.am_step : cfg_.fm_step);
    std::vector<double> list;
    double f = rx_.frequency();
    for (int i = 0; i < (int)band_channels(p).size(); i++) {
        f = step_channel(p, f, dir);
        list.push_back(f);
    }
    rx_.start_scan(b, list, true);
    cfg_.program = 0;
    toast(dir > 0 ? "Seeking up" : "Seeking down");
}

void App::set_band(Band b)
{
    if (b == rx_.band()) return;
    std::string why;
    double f = b == Band::AM ? cfg_.am_freq : cfg_.fm_freq;
    if (!rx_.can_tune(b, f, &why)) {
        toast(why, true);
        return;
    }
    tune(b, f);
}

void App::set_program(int p)
{
    if (p < 0 || p > 7) return;
    rx_.set_program(p);
    cfg_.program = p;
    dirty_ = true;
}

void App::start_scan()
{
    if (rs_.scanning) {
        rx_.stop_scan();
        return;
    }
    Band b = rx_.band();
    BandPlan p = band_plan(b, b == Band::AM ? cfg_.am_step : cfg_.fm_step);
    rx_.start_scan(b, band_channels(p), false);
    show_scan_ = true;
    scan_was_running_ = true;
}

void App::add_preset()
{
    Preset p;
    p.band = rx_.band();
    p.freq = rx_.frequency();
    p.program = rx_.program();
    p.name = st_.name.empty() ? format_frequency(p.band, p.freq) : st_.name;
    if (program_count(st_) > 1) p.name += strprintf(" HD%d", p.program + 1);
    for (auto &x : cfg_.presets)
        if (x.band == p.band && std::fabs(x.freq - p.freq) < 1 && x.program == p.program) {
            toast("Already a preset");
            return;
        }
    cfg_.presets.push_back(p);
    toast("Preset added: " + p.name);
    save_settings();
}

void App::apply_settings()
{
    rx_.set_tuner_settings(cfg_.tuner);
    rx_.set_options(cfg_.rx);
    dirty_ = true;
}

void App::toggle_record()
{
    if (rs_.rec_audio) {
        rx_.stop_audio_recording();
        toast("Recording saved: " + basename_of(rs_.rec_audio_path));
        return;
    }
    std::string name = st_.name.empty() ? format_frequency(rx_.band(), rx_.frequency(), false) : st_.name;
    if (program_count(st_) > 1) name += strprintf("-HD%d", rx_.program() + 1);
    std::string path = path_join(rec_dir_buf_, sanitize_filename(name + "_" + timestamp_for_filename() + ".wav"));
    std::string err;
    if (!rx_.start_audio_recording(path, err)) toast(err, true);
    else toast("Recording to " + path);
}

void App::toggle_iq_record()
{
    if (rs_.rec_iq) {
        rx_.stop_iq_recording();
        toast("I/Q recording saved: " + basename_of(rs_.rec_iq_path));
        return;
    }
    std::string name = format_frequency(rx_.band(), rx_.frequency(), false);
    if (!st_.name.empty()) name += "_" + st_.name;
    std::string path = path_join(rec_dir_buf_, sanitize_filename(name + "_" + timestamp_for_filename() + ".cs16"));
    std::string err;
    if (!rx_.start_iq_recording(path, err)) toast(err, true);
    else toast("I/Q recording to " + path);
}

// ------------------------------------------------------------------ per-frame polling

void App::poll()
{
    rs_ = rx_.status();
    as_ = audio_.stats();
    uint64_t v = rx_.station_version();
    if (v != st_version_) {
        rx_.copy_station(st_);
        st_version_ = v;
    }
    if (!rx_.is_open()) {
        double now = now_seconds();
        if (now - devices_time_ > 2.0) {
            devices_time_ = now;
            devices_ = list_tuners();
            if (!devices_.empty() && opt_.virtual_dir.empty() && opt_.iq_file.empty() && !using_file_) open_saved_receiver();
        }
    }
    // scan results into the station list
    if (rx_.scan_serial() != scan_serial_seen_) {
        scan_serial_seen_ = rx_.scan_serial();
        if (scan_was_running_ && !rs_.scanning) {
            scan_was_running_ = false;
            auto res = rx_.scan_results();
            Band b = rx_.band();
            if (!res.empty()) b = res.front().band;
            cfg_.stations.erase(std::remove_if(cfg_.stations.begin(), cfg_.stations.end(),
                                               [&](const StationEntry &s) { return s.band == b; }),
                                cfg_.stations.end());
            for (auto &r : res) {
                StationEntry s;
                s.band = r.band;
                s.freq = r.freq;
                s.hd = r.hd;
                s.programs = r.programs;
                s.name = r.name;
                s.quality = r.quality_db;
                cfg_.stations.push_back(s);
            }
            std::sort(cfg_.stations.begin(), cfg_.stations.end(), [](const StationEntry &a, const StationEntry &b) {
                return a.band != b.band ? a.band < b.band : a.freq < b.freq;
            });
            int hd = 0;
            for (auto &r : res) hd += r.hd;
            toast(strprintf("Scan finished: %zu stations, %d with HD", res.size(), hd));
            save_settings();
        }
    }
    if (rs_.scanning && !rs_.seeking) scan_was_running_ = true;
    // histories
    double t = now_seconds();
    if (st_.tuned_wall != hist_station_) {
        // signal histories belong to one station; the receiver-level ones (input, buffer, CPU) run on
        hist_station_ = st_.tuned_wall;
        for (History *h : {&h_mer_l_, &h_mer_u_, &h_ber_, &h_noise_, &h_channel_}) h->v.clear();
    }
    if (t >= hist_next_) {
        hist_next_ = t + 0.5;
        h_level_.add(rs_.level_dbfs);
        h_channel_.add(rs_.channel_dbfs);
        h_buffer_.add((float)(as_.fill_s * 1000));
        h_load_.add(rs_.dsp_load * 100);
        h_mer_l_.add(st_.have_mer && st_.sync ? st_.mer_lower : NAN);
        h_mer_u_.add(st_.have_mer && st_.sync ? st_.mer_upper : NAN);
        h_ber_.add(st_.have_ber && st_.sync ? std::max(st_.ber, 1e-6f) : NAN);
        h_noise_.add(rs_.analog.fm ? rs_.analog.noise_db : rs_.analog.carrier_dbfs);
    }
    if (dirty_ && t - last_save_ > 5) save_settings();
}

void App::update_spectrum()
{
    if (spectrum_frozen_) return;
    uint64_t s = 0;
    std::vector<float> db;
    double rate, center;
    if (rx_.wide_spectrum(db, rate, center, &s) && s != wide_serial_) {
        wide_serial_ = s;
        wide_db_ = db;
        wide_rate_ = rate;
        wide_center_ = center;
        wide_fall_.push_front(db);
        while (wide_fall_.size() > 200) wide_fall_.pop_back();
    }
    if (rx_.channel_spectrum(db, rate, &s) && s != chan_serial_) {
        chan_serial_ = s;
        chan_db_ = db;
        chan_rate_ = rate;
        chan_fall_.push_front(db);
        while (chan_fall_.size() > 200) chan_fall_.pop_back();
    }
}

// ------------------------------------------------------------------ events and keys

void App::handle_event(const SDL_Event &e)
{
    if (e.type == SDL_QUIT) quit_ = true;
    if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE) quit_ = true;
    if (e.type == SDL_DROPFILE) {
        std::string path = e.drop.file;
        SDL_free(e.drop.file);
        TunerSpec s;
        s.driver = is_dir(path) ? "virtual" : "file";
        s.path = path;
        if (open_receiver(s)) toast("Playing " + basename_of(path));
        else toast(open_error_, true);
    }
}

void App::handle_keys()
{
    ImGuiIO &io = ImGui::GetIO();
    if (io.WantTextInput) return;
    bool ctrl = io.KeyCtrl || io.KeySuper;
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    if (!ctrl) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) tune_step(io.KeyShift ? -5 : -1);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) tune_step(io.KeyShift ? 5 : 1);
        if (pressed(ImGuiKey_UpArrow)) seek(1);
        if (pressed(ImGuiKey_DownArrow)) seek(-1);
        for (int i = 0; i < 8; i++)
            if (pressed((ImGuiKey)(ImGuiKey_1 + i)) || pressed((ImGuiKey)(ImGuiKey_Keypad1 + i))) set_program(i);
        if (pressed(ImGuiKey_F)) set_band(Band::FM);
        if (pressed(ImGuiKey_A)) set_band(Band::AM);
        if (pressed(ImGuiKey_B)) set_band(rx_.band() == Band::FM ? Band::AM : Band::FM);
        if (pressed(ImGuiKey_G) || pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter)) {
            freq_entry_ = true;
            focus_freq_ = true;
            freq_buf_[0] = 0;
        }
        if (pressed(ImGuiKey_Space)) {
            cfg_.rx.mixer.mute = !cfg_.rx.mixer.mute;
            apply_settings();
        }
        if (pressed(ImGuiKey_Equal) || pressed(ImGuiKey_KeypadAdd)) {
            cfg_.rx.mixer.volume = std::min(1.0f, cfg_.rx.mixer.volume + 0.05f);
            apply_settings();
        }
        if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract)) {
            cfg_.rx.mixer.volume = std::max(0.0f, cfg_.rx.mixer.volume - 0.05f);
            apply_settings();
        }
        if (pressed(ImGuiKey_S)) start_scan();
        if (pressed(ImGuiKey_P)) add_preset();
        if (pressed(ImGuiKey_D)) show_diag_ = !show_diag_;
        if (pressed(ImGuiKey_M)) show_maps_ = !show_maps_;
        if (pressed(ImGuiKey_R)) toggle_record();
        if (pressed(ImGuiKey_Comma)) show_settings_ = !show_settings_;
        if (pressed(ImGuiKey_H) || pressed(ImGuiKey_Slash) || pressed(ImGuiKey_F1)) show_help_ = !show_help_;
        if (pressed(ImGuiKey_L)) {
            cfg_.show_sidebar = !cfg_.show_sidebar;
            dirty_ = true;
        }
        if (pressed(ImGuiKey_Escape)) {
            if (freq_entry_) freq_entry_ = false;
            else if (show_help_) show_help_ = false;
            else if (show_settings_) show_settings_ = false;
            else if (show_maps_) show_maps_ = false;
            else if (show_scan_) show_scan_ = false;
            else if (show_diag_) show_diag_ = false;
            else if (rs_.scanning) rx_.stop_scan();
        }
    } else {
        for (int i = 0; i < 9; i++)
            if (pressed((ImGuiKey)(ImGuiKey_1 + i)) && i < (int)cfg_.presets.size()) {
                const Preset &p = cfg_.presets[i];
                tune(p.band, p.freq);
                set_program(p.program);
            }
        if (pressed(ImGuiKey_Comma)) show_settings_ = !show_settings_;
        if (pressed(ImGuiKey_Q)) quit_ = true;
        // Cmd-plus, Cmd-minus, Cmd-0: larger, smaller, normal size (as in a browser)
        if (pressed(ImGuiKey_Equal) || pressed(ImGuiKey_KeypadAdd)) set_ui_scale(cfg_.ui_scale + 0.1f);
        if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract)) set_ui_scale(cfg_.ui_scale - 0.1f);
        if (pressed(ImGuiKey_0) || pressed(ImGuiKey_Keypad0)) set_ui_scale(1.0f);
    }
}

void App::set_ui_scale(float s)
{
    s = std::round(std::min(1.6f, std::max(0.8f, s)) * 20.0f) / 20.0f;
    if (s == cfg_.ui_scale) return;
    cfg_.ui_scale = s;
    ui::apply_style(s);
    ImGui::GetStyle().FontScaleMain = s;
    dirty_ = true;
    toast(strprintf("Size %.0f %%", s * 100));
}

// ------------------------------------------------------------------ report

std::string App::report_text()
{
    std::ostringstream o;
    o << "HDRx " << HDRX_VERSION << " report, " << timestamp_for_filename() << "\n";
    const char *nv = nullptr;
    nrsc5_get_version(&nv);
    o << "nrsc5 " << (nv ? nv : "?") << ", " << tuner_library_versions() << "\n\n";
    o << "Receiver: " << rs_.tuner_name << (rs_.tuner_serial.empty() ? "" : " " + rs_.tuner_serial) << "\n  "
      << rs_.tuner_details << "\n";
    o << strprintf("  device %.6f MHz at %.0f S/s%s%s, level %.1f dBFS (peak %.1f), channel %.1f dBFS\n",
                   rs_.device_freq / 1e6, rs_.device_rate, rs_.gain_text.empty() ? "" : ", gain ", rs_.gain_text.c_str(),
                   rs_.level_dbfs, rs_.peak_dbfs, rs_.channel_dbfs);
    o << "  chain " << rs_.chain << "\n";
    o << strprintf("  samples %llu, dropped %llu, overflows %llu, DSP load %.1f %%\n", (unsigned long long)rs_.samples,
                   (unsigned long long)rs_.dropped, (unsigned long long)rs_.overflows, rs_.dsp_load * 100);
    o << "\nTuned: " << format_frequency(rs_.band, rs_.freq) << ", program HD" << rs_.program + 1
      << strprintf(", %.1f s of signal\n", rs_.signal_time);
    o << "Station: " << (st_.name.empty() ? "-" : st_.name) << (st_.slogan.empty() ? "" : " / " + st_.slogan) << "\n";
    if (!st_.message.empty()) o << "  message: " << st_.message << "\n";
    o << strprintf("  country %s, facility %d", st_.country.c_str(), st_.facility_id);
    if (st_.have_location) o << strprintf(", location %.4f, %.4f, %d m", st_.latitude, st_.longitude, st_.altitude);
    o << "\n";
    o << strprintf("Layer 1: %s, %s, sync %d, lost %d, first sync %.2f s, offset %.0f Hz\n", st_.sync ? "in sync" : "no sync",
                   service_mode_name(st_.band, st_.psmi).c_str(), st_.sync_count, st_.lost_count, st_.first_sync_time,
                   st_.freq_offset_hz);
    if (st_.have_mer) o << strprintf("  MER lower %.1f dB, upper %.1f dB\n", st_.mer_lower, st_.mer_upper);
    if (st_.have_ber) o << strprintf("  BER %.2e (min %.2e, max %.2e)\n", st_.ber, st_.ber_min, st_.ber_max);
    for (int p = 0; p < 8; p++) {
        const ProgramState &ps = st_.programs[p];
        if (!ps.present) continue;
        o << strprintf("HD%d %s %s", p + 1, ps.sig_name.c_str(), program_type_name(ps.type).c_str());
        if (!ps.title.empty() || !ps.artist.empty())
            o << strprintf(": \"%s\" / \"%s\"%s", ps.title.c_str(), ps.artist.c_str(),
                           ps.album.empty() ? "" : strprintf(" / \"%s\"", ps.album.c_str()).c_str());
        o << "\n";
        o << strprintf("  frames ok %llu, errors %llu, missing %llu, %.1f kbit/s, codec %d, blend %s, delay %d, latency %d, gain %d dB\n",
                       (unsigned long long)ps.frames_ok, (unsigned long long)ps.frames_error,
                       (unsigned long long)ps.frames_missing, ps.bitrate_kbps, ps.codec_mode,
                       blend_control_name(ps.blend_control), ps.common_delay, ps.latency, ps.digital_gain_db);
    }
    const MixerStatus &m = rs_.mixer;
    o << strprintf("Audio: %s, HD1 lag %.3f s (default %.3f, %s %.3f, envelope %.2f, waveform %.2f), level %+.1f dB, analog gain %+.1f dB\n",
                   audio_source_name(m.source), m.lag_s, m.lag_default_s, m.lag_measured ? "measured" : "not measured",
                   m.lag_measured_s, m.align_score, m.align_fine, m.level_db, m.analog_gain_db);
    o << strprintf("  to digital %llu, to analog %llu, re-anchors %llu; output %s %d Hz, buffer %.0f ms, drift %+.0f ppm, underruns %llu\n",
                   (unsigned long long)m.to_digital, (unsigned long long)m.to_analog, (unsigned long long)m.reanchors,
                   as_.device.empty() ? "none" : as_.device.c_str(), as_.device_rate, as_.fill_s * 1000, as_.ratio_ppm,
                   (unsigned long long)as_.underruns);
    if (rs_.analog.fm)
        o << strprintf("Analog FM: pilot %.3f%s, stereo %.0f %%, peak deviation %.1f kHz, noise %.1f dB\n", rs_.analog.pilot,
                       rs_.analog.pilot_locked ? " (locked)" : "", rs_.analog.stereo_blend * 100, rs_.analog.peak_dev_khz,
                       rs_.analog.noise_db);
    else
        o << strprintf("Analog AM: carrier %.1f dBFS%s, offset %.1f Hz, modulation %.0f %%\n", rs_.analog.carrier_dbfs,
                       rs_.analog.carrier_locked ? " (locked)" : "", rs_.analog.carrier_offset_hz, rs_.analog.modulation * 100);
    o << "\nSIG:\n";
    for (auto &s : st_.sig) {
        o << strprintf("  %s service %d %s (program %d)\n", s.type == 0 ? "audio" : "data", s.number, s.name.c_str(), s.program + 1);
        for (auto &c : s.components)
            o << strprintf("    %s component %d port %04X %s %s\n", c.type == 0 ? "audio" : "data", c.id, c.port,
                           mime_name(c.mime), c.type ? service_data_type_name(c.service_data_type).c_str() : "");
    }
    o << "Files:\n";
    for (auto &f : st_.lots)
        o << strprintf("  %s port %04X LOT %u %s %zu bytes %s\n", f.name.c_str(), f.port, f.lot, mime_name(f.mime),
                       f.data ? f.data->size() : (size_t)0, f.kind == 1 ? "album art" : (f.kind == 2 ? "logo" : ""));
    if (st_.exciter.have)
        o << strprintf("Exciter %s %d.%d.%d.%d, importer %s\n", st_.exciter.manufacturer.c_str(), st_.exciter.core[0],
                       st_.exciter.core[1], st_.exciter.core[2], st_.exciter.core[3],
                       st_.exciter.importer_connected ? "connected" : "not connected");
    o << "\nLog:\n";
    for (auto &e : AppLog::get().since(0, 300))
        o << strprintf("%9.3f %-5s %-8s %s\n", e.time, level_name(e.level), e.source.c_str(), e.text.c_str());
    return o.str();
}

// ------------------------------------------------------------------ autotest

void App::autotest_step()
{
    if (script_pos_ >= script_.size() || !pending_shot_.empty()) {
        if (script_pos_ >= script_.size() && !script_.empty() && !script_done_) {
            script_done_ = true;
            log_info("autotest", "script finished");
        }
        return;
    }
    double now = now_seconds();
    if (now < script_wait_until_) return;
    std::string line = script_[script_pos_++];
    std::istringstream is(line);
    std::string cmd;
    is >> cmd;
    if (retry_since_ < 0) log_info("autotest", "%s", line.c_str());
    if (cmd == "wait") {
        double s = 1;
        is >> s;
        script_wait_until_ = now + s;
    } else if (cmd == "waitsync" || cmd == "waitname" || cmd == "waitart" || cmd == "waitdigital") {
        double s = 20;
        is >> s;
        if (retry_since_ < 0) retry_since_ = now;
        bool done = cmd == "waitsync" ? st_.sync
                  : cmd == "waitname" ? !st_.name.empty()
                  : cmd == "waitart" ? album_art_for(st_, rx_.program()) != nullptr
                  : rs_.mixer.source == AudioSource::Digital;
        if (!done && now - retry_since_ < s) {
            script_pos_--;   // try again next frame
            return;
        }
        if (!done) log_warn("autotest", "%s timed out", cmd.c_str());
        retry_since_ = -1;
    } else if (cmd == "tune") {
        std::string b, f;
        is >> b >> f;
        Band band;
        double hz;
        if (parse_frequency(f, band, hz)) tune(b == "am" || b == "AM" ? Band::AM : Band::FM, hz);
    } else if (cmd == "program") {
        int p = 1;
        is >> p;
        set_program(p - 1);
    } else if (cmd == "band") {
        std::string b;
        is >> b;
        set_band(b == "am" || b == "AM" ? Band::AM : Band::FM);
    } else if (cmd == "open") {
        std::string w;
        is >> w;
        if (w == "diag") {
            show_diag_ = true;
            std::string tab;
            is >> tab;
            const char *tabs[] = {"overview", "rf", "signal", "audio", "services", "data", "log"};
            for (int i = 0; i < 7; i++)
                if (tab == tabs[i]) cfg_.diag_tab = forced_tab_ = i;
        } else if (w == "settings") {
            show_settings_ = true;
            is >> settings_tab_;
        } else if (w == "maps") show_maps_ = true;
        else if (w == "help") show_help_ = true;
        else if (w == "scan") show_scan_ = true;
    } else if (cmd == "close") {
        std::string w;
        is >> w;
        if (w == "diag") show_diag_ = false;
        else if (w == "settings") show_settings_ = false;
        else if (w == "maps") show_maps_ = false;
        else if (w == "help") show_help_ = false;
        else if (w == "scan") show_scan_ = false;
        else if (w == "all") show_diag_ = show_settings_ = show_maps_ = show_help_ = show_scan_ = false;
    } else if (cmd == "scan") {
        start_scan();
    } else if (cmd == "waitscan") {
        double s = 300;
        is >> s;
        if (retry_since_ < 0) retry_since_ = now;
        if ((rs_.scanning || scan_was_running_) && now - retry_since_ < s) {
            script_pos_--;
            return;
        }
        retry_since_ = -1;
    } else if (cmd == "seek") {
        int d = 1;
        is >> d;
        seek(d);
    } else if (cmd == "preset") {
        add_preset();
    } else if (cmd == "record") {
        toggle_record();
    } else if (cmd == "blend") {
        std::string m;
        is >> m;
        cfg_.rx.mixer.blend = m == "digital" ? BlendMode::DigitalOnly : (m == "analog" ? BlendMode::AnalogOnly : BlendMode::Auto);
        apply_settings();
    } else if (cmd == "upconverter") {
        int on = 1;
        is >> on;
        cfg_.tuner.upconverter = on != 0;
        apply_settings();
    } else if (cmd == "sidebar") {
        int on = 1;
        is >> on;
        cfg_.show_sidebar = on != 0;
    } else if (cmd == "click") {
        // click X Y: a left click at window coordinates (points), as the window system sends one
        int x = 0, y = 0;
        is >> x >> y;
        const Uint32 id = SDL_GetWindowID(win_);
        SDL_Event e = {};
        e.type = SDL_MOUSEMOTION;
        e.motion.windowID = id;
        e.motion.x = x;
        e.motion.y = y;
        SDL_PushEvent(&e);
        e = {};
        e.type = SDL_MOUSEBUTTONDOWN;
        e.button.windowID = id;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.state = SDL_PRESSED;
        e.button.clicks = 1;
        e.button.x = x;
        e.button.y = y;
        SDL_PushEvent(&e);
        e.type = SDL_MOUSEBUTTONUP;
        e.button.state = SDL_RELEASED;
        SDL_PushEvent(&e);
    } else if (cmd == "shot") {
        is >> pending_shot_;
    } else if (cmd == "report") {
        std::string path;
        is >> path;
        std::string r = report_text();
        write_file(path, r.data(), r.size());
    } else if (cmd == "expect") {
        // expect name WXYZ-FM | expect sync | expect source digital | expect art
        std::string what, val;
        is >> what;
        std::getline(is, val);
        if (!val.empty() && val[0] == ' ') val.erase(0, 1);
        bool ok = true;
        if (what == "name") ok = st_.name == val;
        else if (what == "sync") ok = st_.sync;
        else if (what == "source") ok = val == audio_source_name(rs_.mixer.source);
        else if (what == "art") ok = album_art_for(st_, rx_.program()) != nullptr;
        else if (what == "logo") ok = logo_for(st_, rx_.program()) != nullptr;
        else if (what == "programs") ok = program_count(st_) == atoi(val.c_str());
        else if (what == "stations") ok = (int)cfg_.stations.size() >= atoi(val.c_str());
        else if (what == "band") ok = val == (rx_.band() == Band::AM ? "am" : "fm");
        else if (what == "diag") ok = show_diag_ == (val == "open");
        log_info("autotest", "EXPECT %s %s: %s", what.c_str(), val.c_str(), ok ? "ok" : "FAILED");
    } else if (cmd == "quit") {
        quit_ = true;
    }
}

void App::after_render()
{
    if (pending_shot_.empty()) return;
    int w = 0, h = 0;
    // read the whole framebuffer, in pixels: drop the Retina scale and the viewport the ImGui
    // backend restored in scaled units (the next frame sets the scale again)
    SDL_RenderSetScale(ren_, 1.0f, 1.0f);
    SDL_RenderSetViewport(ren_, nullptr);
    SDL_GetRendererOutputSize(ren_, &w, &h);
    std::vector<uint8_t> px((size_t)w * h * 4);
    if (SDL_RenderReadPixels(ren_, nullptr, SDL_PIXELFORMAT_ABGR8888, px.data(), w * 4) == 0) {
        make_dirs(dirname_of(pending_shot_));
        if (write_png(pending_shot_, px.data(), w, h)) log_info("autotest", "screenshot %s (%dx%d)", pending_shot_.c_str(), w, h);
    } else {
        log_warn("autotest", "SDL_RenderReadPixels: %s", SDL_GetError());
    }
    pending_shot_.clear();
}

// ------------------------------------------------------------------ frame

void App::check_display()
{
    // what the window system, the renderer and ImGui each think the window is: on a Retina
    // display the renderer has twice the pixels of the window, and ImGui must know that
    int ww = 0, wh = 0, rw = 0, rh = 0, pw = 0, ph = 0;
    SDL_GetWindowSize(win_, &ww, &wh);
    SDL_GetRendererOutputSize(ren_, &rw, &rh);
    SDL_GetWindowSizeInPixels(win_, &pw, &ph);
    const ImGuiIO &io = ImGui::GetIO();
    std::string g = strprintf("window %dx%d, window pixels %dx%d, renderer %dx%d, ImGui %.0fx%.0f at framebuffer scale %.2f",
                              ww, wh, pw, ph, rw, rh, io.DisplaySize.x, io.DisplaySize.y, io.DisplayFramebufferScale.x);
    if (g != display_geom_) {
        display_geom_ = g;
        log_info("display", "%s", g.c_str());
    }
}

void App::frame()
{
    check_display();
    poll();
    update_spectrum();
    tex_.frame();
    autotest_step();
    handle_keys();
    draw_main();
    if (show_settings_) draw_settings();
    if (show_diag_) draw_diag();
    if (show_maps_) draw_maps();
    if (show_help_) draw_help();
    if (show_scan_) draw_scan_window();
    if (freq_entry_) draw_freq_entry();
    draw_toasts();
}

}  // namespace hdrx

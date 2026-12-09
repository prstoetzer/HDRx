// The diagnostics window: the receiver layer by layer.
#include <algorithm>
#include <cmath>

#include "app.h"
#include "radio/nrsc5_api.h"
#include "util/applog.h"
#include "util/paths.h"

namespace hdrx {

using namespace ui;

namespace {

void row(const char *k, const char *fmt, ...) IM_FMTARGS(2);
void row(const char *k, const char *fmt, ...)
{
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextColored(kTextDim, "%s", k);
    ImGui::TableSetColumnIndex(1);
    va_list ap;
    va_start(ap, fmt);
    ImGui::TextV(fmt, ap);
    va_end(ap);
}

bool kv_begin(const char *id, float w0 = 190)
{
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) return false;
    ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, w0);
    ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

}  // namespace

void App::draw_diag()
{
    const float S = cfg_.ui_scale;
    ImGui::SetNextWindowSize(ImVec2(880 * S, 640 * S), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(160 * S, 90 * S), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Diagnostics", &show_diag_)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button(spectrum_frozen_ ? "Unfreeze" : "Freeze")) spectrum_frozen_ = !spectrum_frozen_;
    ImGui::SameLine();
    if (ImGui::Button("Copy report")) {
        std::string r = report_text();
        ImGui::SetClipboardText(r.c_str());
        toast("Report copied");
    }
    ImGui::SameLine();
    if (ImGui::Button("Save report")) {
        // next to the recordings: the Desktop is a protected folder on macOS and would ask for permission
        make_dirs(rec_dir_buf_);
        std::string path = path_join(rec_dir_buf_, "HDRx-report-" + timestamp_for_filename() + ".txt");
        std::string r = report_text();
        if (write_file(path, r.data(), r.size())) toast("Saved " + path);
        else toast("Cannot write " + path, true);
    }
    ImGui::SameLine();
    if (ImGui::Button(rs_.rec_iq ? "Stop I/Q recording" : "Record I/Q")) toggle_iq_record();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Records what nrsc5 sees (cs16 at %.0f S/s) with a .json sidecar.\nPlay it back by dropping it on the window.",
                          Receiver::native_rate(rx_.band()));
    ImGui::Separator();
    const char *tabs[] = {"Overview", "RF", "Signal", "Audio", "Services", "Data", "Log"};
    if (ImGui::BeginTabBar("##diagtabs")) {
        for (int i = 0; i < 7; i++) {
            ImGuiTabItemFlags fl = 0;
            if (cfg_.diag_tab == i && ImGui::GetFrameCount() < 3) fl = ImGuiTabItemFlags_SetSelected;
            if (forced_tab_ == i) fl = ImGuiTabItemFlags_SetSelected;
            if (ImGui::BeginTabItem(tabs[i], nullptr, fl)) {
                if (forced_tab_ < 0) cfg_.diag_tab = i;
                ImGui::BeginChild("##tab", ImVec2(0, 0));
                switch (i) {
                case 0: diag_overview(); break;
                case 1: diag_rf(); break;
                case 2: diag_signal(); break;
                case 3: diag_audio(); break;
                case 4: diag_services(); break;
                case 5: diag_data(); break;
                case 6: diag_log(); break;
                }
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
        }
        forced_tab_ = -1;
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void App::diag_overview()
{
    const float S = cfg_.ui_scale;
    const StationState &st = st_;
    const int prog = rx_.program();
    const ProgramState &ps = st.programs[prog];
    // stage lights
    int s_rx = !rx_.is_open() ? 3 : (rs_.streaming || rs_.is_file ? (rs_.overflows || rs_.dropped ? 2 : 1) : 3);
    int s_in = rs_.level_dbfs < -150 ? 0 : (rs_.peak_dbfs > -1 ? 3 : (rs_.level_dbfs < -45 || rs_.level_dbfs > -8 ? 2 : 1));
    float quality = rs_.analog.fm ? -5 - rs_.analog.noise_db : rs_.analog.carrier_dbfs + 90;
    int s_ch = rs_.analog.fm ? (quality > 20 ? 1 : (quality > 8 ? 2 : 3)) : (rs_.analog.carrier_locked ? 1 : 3);
    int s_sync = st.sync ? 1 : (st.first_sync_time >= 0 ? 2 : (rs_.signal_time > 4 ? 3 : 0));
    int s_dec = !st.have_ber || !st.sync ? 0 : (st.ber < 1e-3 ? 1 : (st.ber < 2e-2 ? 2 : 3));
    int s_aud = ps.audio_ok ? 1 : (ps.frames_ok > 0 ? 2 : 0);
    int s_out = !as_.open ? (opt_.null_audio ? 0 : 3) : (as_.priming ? 2 : (as_.underruns > 10 ? 2 : 1));
    lamp("Receiver", s_rx, rs_.tuner_details.c_str());
    ImGui::SameLine(0, 18 * S);
    lamp("Input level", s_in, strprintf("%.1f dBFS average, %.1f dBFS peak.\nAim for -35 to -12 dBFS; a peak near 0 is clipping.",
                                         rs_.level_dbfs, rs_.peak_dbfs).c_str());
    ImGui::SameLine(0, 18 * S);
    lamp("Channel", s_ch, rs_.analog.fm ? strprintf("FM quieting %.0f dB (noise above 80 kHz in the MPX)", quality).c_str()
                                        : strprintf("AM carrier %.1f dBFS, %s", rs_.analog.carrier_dbfs,
                                                    rs_.analog.carrier_locked ? "locked" : "not locked").c_str());
    ImGui::SameLine(0, 18 * S);
    lamp("HD sync", s_sync, st.sync ? service_mode_name(st.band, st.psmi).c_str() : "No HD Radio signal found (yet)");
    ImGui::SameLine(0, 18 * S);
    lamp("Decoding", s_dec, st.have_ber ? strprintf("BER %.2e", st.ber).c_str() : "-");
    ImGui::SameLine(0, 18 * S);
    lamp("HD audio", s_aud, strprintf("HD%d: %llu frames ok, %llu errors, %llu missing", prog + 1,
                                      (unsigned long long)ps.frames_ok, (unsigned long long)ps.frames_error,
                                      (unsigned long long)ps.frames_missing).c_str());
    ImGui::SameLine(0, 18 * S);
    lamp("Output", s_out, strprintf("%s, buffer %.0f ms", as_.device.c_str(), as_.fill_s * 1000).c_str());
    ImGui::Spacing();

    float cw = ImGui::GetContentRegionAvail().x;
    if (kv_begin("##ov")) {
        row("Station", "%s  %s  %s", format_frequency(st.band, st.frequency).c_str(), st.name.c_str(), st.slogan.c_str());
        row("HD", "%s%s", st.sync ? "in sync, " : "no sync", st.sync ? service_mode_name(st.band, st.psmi).c_str() : "");
        if (st.have_mer) row("MER lower / upper", "%.1f / %.1f dB", st.mer_lower, st.mer_upper);
        if (st.have_ber) row("BER", "%.2e (min %.2e, max %.2e)", st.ber, st.ber_min, st.ber_max);
        row("Audio", "%s, HD%d, %.1f kbit/s", audio_source_name(rs_.mixer.source), prog + 1, ps.bitrate_kbps);
        row("Signal time", "%.1f s since tuning; first sync %s, name %s", rs_.signal_time,
            st.first_sync_time >= 0 ? strprintf("%.2f s", st.first_sync_time).c_str() : "-",
            st.name_time >= 0 ? strprintf("%.2f s", st.name_time).c_str() : "-");
        row("Receiver", "%s, %.0f S/s%s%s", rs_.tuner_name.c_str(), rs_.device_rate, rs_.gain_text.empty() ? "" : ", ",
            rs_.gain_text.c_str());
        row("CPU", "%.1f %% of one core (resampling, nrsc5, analog demodulator)", rs_.dsp_load * 100);
        ImGui::EndTable();
    }
    ImGui::Spacing();
    float gw = (cw - 10 * S) / 2, gh = 86 * S;
    if (st.band == Band::FM) {
        graph("MER lower dB", h_mer_l_.v, 0, 25, gw, gh, col(kDigital));
        ImGui::SameLine();
        graph("MER upper dB", h_mer_u_.v, 0, 25, gw, gh, col(kDigital));
    } else {
        // nrsc5 reports MER on FM only
        graph("AM carrier dBFS", h_noise_.v, -90, 0, gw, gh, col(kAnalog));
        ImGui::SameLine();
        graph("Channel dBFS (+-15.5 kHz)", h_channel_.v, -90, 0, gw, gh, col(kAccent));
    }
    graph("BER", h_ber_.v, -6, 0, gw, gh, col(kWarn), "%.1e", true);
    ImGui::SameLine();
    graph("Input dBFS", h_level_.v, -70, 0, gw, gh, col(kAccent));
    if (st.band == Band::FM) graph("FM noise dB (MPX > 80 kHz)", h_noise_.v, -60, 10, gw, gh, col(kAnalog));
    else graph("CPU % of one core", h_load_.v, 0, 100, gw, gh, col(kAccent), "%.0f");
    ImGui::SameLine();
    graph("Audio buffer ms", h_buffer_.v, 0, 600, gw, gh, col(kAccent), "%.0f");
}

void App::diag_rf()
{
    const float S = cfg_.ui_scale;
    float w = ImGui::GetContentRegionAvail().x;
    {
        std::string where = rx_.band() == Band::AM && rs_.device_freq > 30e6
                                ? strprintf("%.3f MHz (%s through the upconverter)", rs_.device_freq / 1e6,
                                            format_frequency(Band::AM, rx_.frequency()).c_str())
                                : strprintf("%.3f MHz", rs_.device_freq / 1e6);
        ImGui::TextColored(kTextDim, "Receiver input: %s, %.0f S/s%s%s; axis in %s", where.c_str(), wide_rate_,
                           rs_.gain_text.empty() ? "" : ", ", rs_.gain_text.c_str(), rx_.band() == Band::AM ? "kHz" : "MHz");
    }
    if (!wide_db_.empty()) {
        draw_spectrum("##wide", wide_db_, wide_rate_, wide_center_, w, 150 * S, false, rx_.band() == Band::AM, -120, -10);
        draw_waterfall("wide_fall", wide_fall_, w, 90 * S, -110, -30);
    }
    ImGui::Spacing();
    ImGui::TextColored(kTextDim, "Channel (what nrsc5 sees): %.2f S/s; shaded: digital sidebands", chan_rate_);
    if (!chan_db_.empty()) {
        bool am = rx_.band() == Band::AM;
        draw_spectrum("##chan", chan_db_, chan_rate_, 0, w, 150 * S, true, am, -120, -10);
        draw_waterfall("chan_fall", chan_fall_, w, 90 * S, -110, -30);
    }
    if (kv_begin("##rf")) {
        row("Resampling", "%s", rs_.chain.c_str());
        row("Input level", "%.1f dBFS (peak %.1f dBFS)", rs_.level_dbfs, rs_.peak_dbfs);
        row("Channel power", "%.1f dBFS (+-%.0f kHz, as nrsc5 sees it)", rs_.channel_dbfs, rx_.band() == Band::AM ? 15.5 : 210.0);
        if (rs_.analog.fm && rs_.analog.channel_dbfs > -199)
            row("Analog channel power", "%.1f dBFS (+-100 kHz)", rs_.analog.channel_dbfs);
        row("Samples", "%llu, dropped %llu, ring overflows %llu", (unsigned long long)rs_.samples,
            (unsigned long long)rs_.dropped, (unsigned long long)rs_.overflows);
        if (rs_.agc) row("Automatic gain", "linearity step %d", rs_.agc_step);
        ImGui::EndTable();
    }
}

void App::diag_signal()
{
    const StationState &st = st_;
    if (kv_begin("##sig")) {
        row("Synchronized", "%s (synced %d times, lost %d%s)", st.sync ? "yes" : "no", st.sync_count, st.lost_count,
            rs_.hd_restarts ? strprintf(", decoder restarted %llu times", (unsigned long long)rs_.hd_restarts).c_str() : "");
        row("Service mode", "%s (PSMI %d)", service_mode_name(st.band, st.psmi).c_str(), st.psmi);
        row("Frequency offset", "%.0f Hz", st.freq_offset_hz);
        if (st.band == Band::AM && st.pli >= 0) {
            row("Digital bandwidth", "%s", st.rdbi ? "reduced" : "full");
            row("Analog bandwidth", "%s", st.aabi ? "8 kHz" : "5 kHz");
            row("Secondary/tertiary power", "%s", st.pli ? "high" : "low");
            row("PIDS power", "%s", st.hppi ? "high" : "low");
        }
        row("First sync", "%.2f s after tuning", st.first_sync_time);
        if (st.have_mer) row("MER", "lower %.1f dB, upper %.1f dB", st.mer_lower, st.mer_upper);
        if (st.have_ber) row("BER", "%.3e (min %.3e, max %.3e)", st.ber, st.ber_min, st.ber_max);
        const dsp::AnalogStatus &a = rs_.analog;
        if (a.fm) {
            row("FM pilot", "%.1f %% of deviation%s", a.pilot * 100, a.pilot_locked ? ", locked" : "");
            row("FM stereo", "%.0f %%%s", a.stereo_blend * 100, cfg_.rx.fm_stereo ? "" : " (mono selected)");
            row("FM peak deviation", "%.1f kHz", a.peak_dev_khz);
            row("FM noise (MPX > 80 kHz)", "%.1f dB (quieting %.0f dB)", a.noise_db, -5 - a.noise_db);
        } else {
            row("AM carrier", "%.1f dBFS, %s", a.carrier_dbfs, a.carrier_locked ? "locked (synchronous detection)" : "not locked (envelope)");
            row("AM carrier offset", "%.1f Hz", a.carrier_offset_hz);
            row("AM modulation", "%.0f %% peak", a.modulation * 100);
        }
        ImGui::EndTable();
    }
    float w = ImGui::GetContentRegionAvail().x;
    // MER history from the station (one point per MER event)
    std::vector<float> l, u;
    for (auto &m : st.mer_history) {
        l.push_back(m.a);
        u.push_back(m.b);
    }
    graph("MER lower (per report)", l, 0, 25, w, 90, col(kDigital));
    graph("MER upper (per report)", u, 0, 25, w, 90, col(kDigital));
    std::vector<float> b;
    for (auto &m : st.ber_history) b.push_back(std::max(m.a, 1e-7f));
    graph("BER (per report)", b, -7, 0, w, 90, col(kWarn), "%.1e", true);
}

void App::diag_audio()
{
    const StationState &st = st_;
    if (ImGui::BeginTable("##progs", 10, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Borders)) {
        for (const char *h : {"Program", "Type", "kbit/s", "OK", "Errors", "Missing", "Codec", "Blend", "Delay", "Latency"})
            ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        for (int p = 0; p < 8; p++) {
            const ProgramState &ps = st.programs[p];
            if (!ps.present) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("HD%d %s", p + 1, ps.sig_name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(program_type_name(ps.type).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.1f", ps.bitrate_kbps);
            ImGui::TableNextColumn();
            ImGui::Text("%llu", (unsigned long long)ps.frames_ok);
            ImGui::TableNextColumn();
            ImGui::Text("%llu", (unsigned long long)ps.frames_error);
            ImGui::TableNextColumn();
            ImGui::Text("%llu", (unsigned long long)ps.frames_missing);
            ImGui::TableNextColumn();
            ImGui::Text("%d", ps.codec_mode);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(ps.blend_control >= 0 ? blend_control_name(ps.blend_control) : "");
            ImGui::TableNextColumn();
            ImGui::Text(ps.common_delay >= 0 ? "%d (%.2f s)" : "-", ps.common_delay, ps.common_delay * 2048 / 44100.0);
            ImGui::TableNextColumn();
            ImGui::Text("%d", ps.latency);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    const MixerStatus &m = rs_.mixer;
    if (kv_begin("##mix", 230)) {
        row("Playing", "%s (fade %.2f), HD%d", audio_source_name(m.source), m.fade, m.program + 1);
        row("Blend mode", "%s", blend_mode_name(cfg_.rx.mixer.blend));
        row("HD1 / analog alignment", "%s%.3f s %s (%s)", m.lag_used ? "" : "not used: ", std::fabs(m.lag_s),
            m.lag_s >= 0 ? "HD1 delayed" : "analog delayed", m.lag_measured ? "measured" : "default");
        row("Measured", "%s %.3f s, envelope %.2f, waveform %.2f, %d estimates", m.lag_measured ? "yes," : "not yet,",
            m.lag_measured_s, m.align_score, m.align_fine, m.align_count);
        row("Default", "%.3f s (station's common delay minus decoder latency)", m.lag_default_s);
        row("Level", "HD1 %+.1f dB against the analog; analog gain %+.1f dB", m.level_db, m.analog_gain_db);
        row("Switches", "to digital %llu, to analog %llu, re-anchors %llu", (unsigned long long)m.to_digital,
            (unsigned long long)m.to_analog, (unsigned long long)m.reanchors);
        row("Digital audio ahead of the output", "%.2f s", m.buffered_digital_s);
        if (as_.open)
            row("Output", "%s, %d Hz, buffer %.0f ms (target %.0f), drift %+.0f ppm", as_.device.c_str(), as_.device_rate,
                as_.fill_s * 1000, as_.target_s * 1000, as_.ratio_ppm);
        else
            row("Output", "none%s", opt_.null_audio ? " (--null-audio)" : "");
        row("Underruns / overruns", "%llu / %llu", (unsigned long long)as_.underruns, (unsigned long long)as_.overruns);
        row("Output peak", "L %.1f dBFS, R %.1f dBFS", m.out_peak_l, m.out_peak_r);
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextColored(kTextDim, "Alignment trim (moves HD1 against the analog):");
    float trim = (float)(cfg_.rx.mixer.align_trim_s * 1000);
    ImGui::SetNextItemWidth(300);
    if (ImGui::SliderFloat("##trim", &trim, -500, 500, "%+.0f ms")) {
        cfg_.rx.mixer.align_trim_s = trim / 1000.0;
        apply_settings();
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset")) {
        cfg_.rx.mixer.align_trim_s = 0;
        apply_settings();
    }
}

void App::diag_services()
{
    const StationState &st = st_;
    ImGui::SeparatorText("Station information (SIS)");
    if (kv_begin("##sis")) {
        row("Name", "%s", st.name.c_str());
        row("Slogan", "%s", st.slogan.c_str());
        row("Message", "%s", st.message.c_str());
        row("Country / facility ID", "%s / %d", st.country.c_str(), st.facility_id);
        if (st.have_location) row("Location", "%.4f, %.4f, %d m", st.latitude, st.longitude, st.altitude);
        if (st.have_local_time)
            row("Local time", "UTC%+d:%02d, DST %s locally, %s now", st.utc_offset_min / 60, std::abs(st.utc_offset_min % 60),
                st.dst_local ? "observed" : "not observed", st.dst_regional ? "in effect" : "not in effect");
        if (st.have_leap) row("Leap seconds", "GPS-UTC %d s (pending %d)", st.leap_current, st.leap_pending);
        if (st.exciter.have)
            row("Exciter", "%s %d.%d.%d.%d (mfr %d.%d.%d.%d), importer %s", st.exciter.manufacturer.c_str(), st.exciter.core[0],
                st.exciter.core[1], st.exciter.core[2], st.exciter.core[3], st.exciter.mfr[0], st.exciter.mfr[1],
                st.exciter.mfr[2], st.exciter.mfr[3], st.exciter.importer_connected ? "connected" : "not connected");
        if (st.importer.have)
            row("Importer", "%s %d.%d.%d.%d", st.importer.manufacturer.c_str(), st.importer.core[0], st.importer.core[1],
                st.importer.core[2], st.importer.core[3]);
        if (st.alert.active || st.alert.received > 0)
            row("Emergency alert", "%s: %s", st.alert.active ? "active" : "ended", st.alert.message.c_str());
        ImGui::EndTable();
    }
    ImGui::SeparatorText("Programs and data services");
    for (int p = 0; p < 8; p++) {
        const ProgramState &ps = st.programs[p];
        if (!ps.present) continue;
        ImGui::BulletText("HD%d: %s, %s%s, sound %d, art port %s, logo port %s", p + 1, program_type_name(ps.type).c_str(),
                          ps.access ? "restricted" : "public", ps.sig_name.empty() ? "" : (" (" + ps.sig_name + ")").c_str(),
                          ps.sound_exp, ps.art_port >= 0 ? strprintf("%04X", ps.art_port).c_str() : "-",
                          ps.logo_port >= 0 ? strprintf("%04X", ps.logo_port).c_str() : "-");
    }
    for (auto &d : st.data_services)
        ImGui::BulletText("Data: %s, %s, MIME %08X (%s)", service_data_type_name(d.type).c_str(), d.access ? "restricted" : "public",
                          d.mime, mime_name(d.mime));
    ImGui::SeparatorText("Service information guide (SIG)");
    if (ImGui::BeginTable("##sigt", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit)) {
        for (const char *h : {"Service", "Component", "Port", "Content", "Type", "Transport"}) ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        for (auto &s : st.sig) {
            for (auto &c : s.components) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%s %d %s", s.type == 0 ? "audio" : "data", s.number, s.name.c_str());
                ImGui::TableNextColumn();
                ImGui::Text("%s %d", c.type == 0 ? "audio" : "data", c.id);
                ImGui::TableNextColumn();
                ImGui::Text("%04X", c.port);
                ImGui::TableNextColumn();
                ImGui::Text("%s", mime_name(c.mime));
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(c.type == 0 ? program_type_name(c.audio_type).c_str() : service_data_type_name(c.service_data_type).c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(c.type == 0 ? "" : (c.aas_type == 0 ? "stream" : (c.aas_type == 1 ? "packet" : "LOT")));
            }
        }
        ImGui::EndTable();
    }
}

void App::diag_data()
{
    const StationState &st = st_;
    const float S = cfg_.ui_scale;
    ImGui::Text("%zu files (%.1f kB), %llu LOT fragments, %zu traffic/weather images", st.lots.size(), st.lot_bytes / 1024.0,
                (unsigned long long)st.lot_fragments, st.here.size());
    float tw = ImGui::GetContentRegionAvail().x - 230 * S;
    ImGui::BeginChild("##lots", ImVec2(tw, 0));
    if (ImGui::BeginTable("##lot", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit |
                                          ImGuiTableFlags_ScrollY)) {
        for (const char *h : {"Received", "Port", "LOT", "Name", "Type", "Size", "Use"}) ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        for (int i = (int)st.lots.size() - 1; i >= 0; i--) {
            const LotFile &f = st.lots[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(ui::ago(f.received).c_str(), selected_lot_ == (int)f.serial, ImGuiSelectableFlags_SpanAllColumns))
                selected_lot_ = (int)f.serial;
            ImGui::TableNextColumn();
            ImGui::Text("%04X", f.port);
            ImGui::TableNextColumn();
            ImGui::Text("%u", f.lot);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(f.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(mime_name(f.mime));
            ImGui::TableNextColumn();
            ImGui::Text("%zu", f.data ? f.data->size() : (size_t)0);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(f.kind == 1 ? strprintf("art HD%d", f.program + 1).c_str()
                                               : (f.kind == 2 ? strprintf("logo HD%d", f.program + 1).c_str() : mime_name(f.component_mime)));
        }
        for (int i = (int)st.here.size() - 1; i >= 0; i--) {
            const HereImage &h = st.here[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable((ui::ago(h.received) + "##h" + std::to_string(h.serial)).c_str(), selected_lot_ == (int)h.serial,
                                  ImGuiSelectableFlags_SpanAllColumns))
                selected_lot_ = (int)h.serial;
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("HERE");
            ImGui::TableNextColumn();
            ImGui::Text("%d/%d", h.n1, h.n2);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(h.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(h.type == NRSC5_HERE_IMAGE_TRAFFIC ? "traffic map" : "weather map");
            ImGui::TableNextColumn();
            ImGui::Text("%zu", h.data ? h.data->size() : (size_t)0);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(h.time_utc.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##preview", ImVec2(0, 0));
    const LotFile *sel = nullptr;
    const HereImage *selh = nullptr;
    for (auto &f : st.lots)
        if ((int)f.serial == selected_lot_) sel = &f;
    for (auto &h : st.here)
        if ((int)h.serial == selected_lot_) selh = &h;
    Bytes data = sel ? sel->data : (selh ? selh->data : nullptr);
    std::string name = sel ? sel->name : (selh ? selh->name : "");
    if (data) {
        Tex t = tex_.image(sel ? sel->serial : selh->serial, data);
        if (t) {
            float pw = 210 * S, ph = pw * t.h / std::max(1, t.w);
            ImGui::Image(ImTextureRef(t.id()), ImVec2(pw, ph));
            ImGui::Text("%d x %d", t.w, t.h);
        } else if (sel && sel->mime == NRSC5_MIME_TEXT) {
            ImGui::PushTextWrapPos(0);
            ImGui::TextUnformatted(data->substr(0, 2000).c_str());
            ImGui::PopTextWrapPos();
        }
        if (ImGui::Button("Save to the recordings folder")) {
            make_dirs(rec_dir_buf_);
            std::string path = path_join(rec_dir_buf_, sanitize_filename(name));
            if (write_file(path, data->data(), data->size())) toast("Saved " + path);
            else toast("Cannot write " + path, true);
        }
    } else {
        ImGui::TextColored(kTextDim, "Select a file to see it.");
    }
    ImGui::EndChild();
}

void App::diag_log()
{
    const char *levels[] = {"Debug", "Info", "Warnings", "Errors"};
    ImGui::SetNextItemWidth(120);
    ImGui::Combo("##lvl", &log_level_, levels, 4);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(220);
    ImGui::InputTextWithHint("##filt", "filter", log_filter_, sizeof log_filter_);
    ImGui::SameLine();
    ImGui::Checkbox("Follow", &log_follow_);
    ImGui::SameLine();
    if (ImGui::Button("Copy")) {
        std::string s;
        for (auto &e : AppLog::get().all())
            s += strprintf("%9.3f %-5s %-8s %s\n", e.time, level_name(e.level), e.source.c_str(), e.text.c_str());
        ImGui::SetClipboardText(s.c_str());
    }
    ImGui::BeginChild("##logv", ImVec2(0, 0), ImGuiChildFlags_Borders);
    auto entries = AppLog::get().since(0, 3000);
    std::string f = log_filter_;
    for (auto &e : entries) {
        if ((int)e.level < log_level_) continue;
        if (!f.empty() && e.text.find(f) == std::string::npos && e.source.find(f) == std::string::npos) continue;
        ImVec4 c = e.level == LogLevel::Error ? kBad : (e.level == LogLevel::Warn ? kWarn : (e.level == LogLevel::Debug ? kTextDim : kText));
        ImGui::TextColored(kTextDim, "%9.3f", e.time);
        ImGui::SameLine();
        ImGui::TextColored(kTextDim, "%-8s", e.source.c_str());
        ImGui::SameLine();
        ImGui::TextColored(c, "%s", e.text.c_str());
    }
    if (log_follow_ && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 40) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}

}  // namespace hdrx

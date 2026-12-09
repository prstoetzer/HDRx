// Settings, scan progress, maps, help, the frequency entry and notifications.
#include <algorithm>
#include <cmath>

#include "app.h"
#include "radio/nrsc5_api.h"
#include "util/applog.h"
#include "util/paths.h"

namespace hdrx {

using namespace ui;

void App::draw_settings()
{
    const float S = cfg_.ui_scale;
    ImGui::SetNextWindowSize(ImVec2(620 * S, 560 * S), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(220 * S, 80 * S), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Settings", &show_settings_)) {
        ImGui::End();
        return;
    }
    bool changed = false;
    TunerSettings &t = cfg_.tuner;
    ReceiverOptions &o = cfg_.rx;
    if (ImGui::BeginTabBar("##settabs")) {
        ImGuiTabItemFlags f0 = settings_tab_ == 0 ? ImGuiTabItemFlags_SetSelected : 0;
        ImGuiTabItemFlags f1 = settings_tab_ == 1 ? ImGuiTabItemFlags_SetSelected : 0;
        ImGuiTabItemFlags f2 = settings_tab_ == 2 ? ImGuiTabItemFlags_SetSelected : 0;
        ImGuiTabItemFlags f3 = settings_tab_ == 3 ? ImGuiTabItemFlags_SetSelected : 0;
        settings_tab_ = -1;
        if (ImGui::BeginTabItem("Receiver", nullptr, f0)) {
            ImGui::SeparatorText("Receiver");
            ImGui::TextColored(kTextDim, "In use: %s %s", rs_.tuner_name.c_str(), rs_.tuner_serial.c_str());
            if (ImGui::Button("Look for receivers")) {
                devices_ = list_tuners();
                devices_time_ = now_seconds();
            }
            if (devices_.empty() && ImGui::IsWindowAppearing()) devices_ = list_tuners();
            for (auto &d : devices_) {
                ImGui::PushID(d.serial.c_str());
                bool cur = d.serial == rs_.tuner_serial && d.driver == rs_.tuner_driver;
                if (ImGui::RadioButton(d.label.c_str(), cur) && !cur) {
                    TunerSpec s;
                    s.driver = d.driver;
                    s.serial = d.serial;
                    if (open_receiver(s)) {
                        cfg_.driver = d.driver;
                        cfg_.serial = d.serial;
                        changed = true;
                    } else {
                        toast(open_error_, true);
                    }
                }
                ImGui::PopID();
            }
            if (devices_.empty()) ImGui::TextColored(kTextDim, "No Airspy receivers connected (%s).", tuner_library_versions().c_str());

            bool airspy = rs_.tuner_driver == "airspy" || (rs_.tuner_driver == "virtual" && rs_.tuner_name.find("Mini") != std::string::npos);
            bool hf = rs_.tuner_driver == "airspyhf" || (rs_.tuner_driver == "virtual" && !airspy);
            if (airspy || rs_.tuner_driver.empty()) {
                ImGui::SeparatorText("Airspy Mini / R2");
                const char *modes[] = {"Linearity", "Sensitivity", "Manual", "Automatic"};
                ImGui::SetNextItemWidth(160 * S);
                changed |= ImGui::Combo("Gain mode", &t.airspy_gain_mode, modes, 4);
                if (t.airspy_gain_mode <= 1 || t.airspy_gain_mode == 3) {
                    ImGui::SetNextItemWidth(260 * S);
                    changed |= ImGui::SliderInt(t.airspy_gain_mode == 3 ? "Starting gain" : "Gain", &t.airspy_gain, 0, 21);
                    if (t.airspy_gain_mode == 3)
                        ImGui::TextColored(kTextDim, "Automatic: HDRx moves the linearity gain to keep the input\n"
                                                     "between about -30 and -16 dBFS (now step %d).", rs_.agc_step);
                } else {
                    ImGui::SetNextItemWidth(220 * S);
                    changed |= ImGui::SliderInt("LNA", &t.airspy_lna, 0, 14);
                    ImGui::SameLine();
                    changed |= ImGui::Checkbox("AGC##lna", &t.airspy_lna_agc);
                    ImGui::SetNextItemWidth(220 * S);
                    changed |= ImGui::SliderInt("Mixer", &t.airspy_mixer, 0, 15);
                    ImGui::SameLine();
                    changed |= ImGui::Checkbox("AGC##mix", &t.airspy_mixer_agc);
                    ImGui::SetNextItemWidth(220 * S);
                    changed |= ImGui::SliderInt("VGA", &t.airspy_vga, 0, 15);
                }
                changed |= ImGui::Checkbox("Bias tee (powers an LNA or upconverter through the antenna jack)", &t.bias_tee);
                ImGui::Spacing();
                changed |= ImGui::Checkbox("Upconverter for AM", &t.upconverter);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("The Airspy Mini and R2 start at 24 MHz. With an upconverter (such as the\n"
                                      "SpyVerter, 120 MHz) in front, HDRx tunes the AM band through it.\n"
                                      "The SpyVerter takes its power from the bias tee: turn that on too.");
                ImGui::SameLine();
                float mhz = (float)(t.upconverter_hz / 1e6);
                ImGui::SetNextItemWidth(110 * S);
                if (ImGui::InputFloat("MHz offset", &mhz, 0, 0, "%.3f")) {
                    t.upconverter_hz = mhz * 1e6;
                    changed = true;
                }
                std::vector<std::string> rates = {"Automatic"};
                std::vector<double> rv = {0};
                if (rs_.tuner_driver == "airspy")
                    for (double r : {2.5e6, 3e6, 6e6, 10e6}) {
                        rates.push_back(strprintf("%.1f MS/s", r / 1e6));
                        rv.push_back(r);
                    }
                int ri = 0;
                for (size_t i = 0; i < rv.size(); i++)
                    if (std::fabs(rv[i] - t.airspy_rate) < 1) ri = (int)i;
                ImGui::SetNextItemWidth(160 * S);
                if (rates.size() > 1 && ImGui::BeginCombo("Sample rate", rates[ri].c_str())) {
                    for (size_t i = 0; i < rates.size(); i++)
                        if (ImGui::Selectable(rates[i].c_str(), (int)i == ri)) {
                            t.airspy_rate = rv[i];
                            changed = true;
                        }
                    ImGui::EndCombo();
                }
            }
            if (hf || rs_.tuner_driver.empty()) {
                ImGui::SeparatorText("Airspy HF+");
                const char *agc[] = {"Off", "On, low threshold", "On, high threshold"};
                ImGui::SetNextItemWidth(200 * S);
                changed |= ImGui::Combo("AGC", &t.hf_agc, agc, 3);
                if (t.hf_agc == 0) {
                    int db = t.hf_att * 6;
                    ImGui::SetNextItemWidth(220 * S);
                    if (ImGui::SliderInt("Attenuator", &db, 0, 48, "%d dB")) {
                        t.hf_att = (db + 3) / 6;
                        changed = true;
                    }
                }
                changed |= ImGui::Checkbox("Preamp (+6 dB)", &t.hf_lna);
            }
            ImGui::SeparatorText("All receivers");
            float ppm = (float)t.ppm;
            ImGui::SetNextItemWidth(160 * S);
            if (ImGui::InputFloat("Frequency correction (ppm)", &ppm, 0.1f, 1.0f, "%.2f")) {
                t.ppm = ppm;
                changed = true;
            }
            if (st_.sync) ImGui::TextColored(kTextDim, "nrsc5 measures this station %.0f Hz off (%.2f ppm).", st_.freq_offset_hz,
                                            st_.frequency > 0 ? st_.freq_offset_hz / st_.frequency * 1e6 : 0.0);
            if (changed) rx_.set_tuner_settings(t);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Audio", nullptr, f1)) {
            bool ch = false;
            ImGui::SeparatorText("Output");
            auto devs = SdlAudioOut::devices();
            const char *curdev = cfg_.audio_device.empty() ? "System default" : cfg_.audio_device.c_str();
            ImGui::SetNextItemWidth(320 * S);
            if (ImGui::BeginCombo("Device", curdev)) {
                if (ImGui::Selectable("System default", cfg_.audio_device.empty())) {
                    cfg_.audio_device.clear();
                    std::string err;
                    if (!audio_.open(err, "")) toast(err, true);
                    changed = true;
                }
                for (auto &d : devs)
                    if (ImGui::Selectable(d.c_str(), d == cfg_.audio_device)) {
                        cfg_.audio_device = d;
                        std::string err;
                        if (!audio_.open(err, d)) toast(err, true);
                        changed = true;
                    }
                ImGui::EndCombo();
            }
            float vol = o.mixer.volume * 100;
            ImGui::SetNextItemWidth(260 * S);
            if (ImGui::SliderFloat("Volume", &vol, 0, 100, "%.0f %%")) {
                o.mixer.volume = vol / 100;
                ch = true;
            }
            ImGui::SeparatorText("HD and analog");
            int blend = (int)o.mixer.blend;
            ch |= ImGui::RadioButton("Blend: analog until HD is ready, as a radio does", &blend, 0);
            ch |= ImGui::RadioButton("HD only (no analog; HD1 plays as soon as it decodes)", &blend, 1);
            ch |= ImGui::RadioButton("Analog only", &blend, 2);
            o.mixer.blend = (BlendMode)blend;
            ch |= ImGui::Checkbox("Measure the HD1 / analog time alignment", &o.mixer.auto_align);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("HDRx compares the loudness of the two and delays one so the blend is seamless.\n"
                                  "Without it, HDRx uses the station's common delay.");
            float trim = (float)(o.mixer.align_trim_s * 1000);
            ImGui::SetNextItemWidth(260 * S);
            if (ImGui::SliderFloat("Alignment trim", &trim, -500, 500, "%+.0f ms")) {
                o.mixer.align_trim_s = trim / 1000.0;
                ch = true;
            }
            ch |= ImGui::Checkbox("Match the analog's loudness to HD1", &o.mixer.auto_level);
            ImGui::SeparatorText("Analog");
            ch |= ImGui::Checkbox("FM stereo", &o.fm_stereo);
            int de = o.deemphasis_us < 62 ? 1 : 0;
            ImGui::SetNextItemWidth(220 * S);
            const char *des[] = {"75 \xC2\xB5s (Americas, Korea)", "50 \xC2\xB5s (elsewhere)"};
            if (ImGui::Combo("FM de-emphasis", &de, des, 2)) {
                o.deemphasis_us = de ? 50 : 75;
                ch = true;
            }
            int bw = o.am_bandwidth_hz > 9000 ? 2 : (o.am_bandwidth_hz > 6000 ? 1 : 0);
            const char *bws[] = {"5 kHz (HD stations)", "8 kHz", "10 kHz"};
            ImGui::SetNextItemWidth(220 * S);
            if (ImGui::Combo("AM audio bandwidth", &bw, bws, 3)) {
                o.am_bandwidth_hz = bw == 0 ? 5000 : (bw == 1 ? 8000 : 10000);
                ch = true;
            }
            if (ch) {
                apply_settings();
                changed = true;
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Tuning", nullptr, f2)) {
            int fs = cfg_.fm_step > 150e3 ? 0 : (cfg_.fm_step > 75e3 ? 1 : 2);
            const char *fss[] = {"200 kHz (Americas: 87.9, 88.1 ... 107.9)", "100 kHz", "50 kHz"};
            ImGui::SetNextItemWidth(320 * S);
            if (ImGui::Combo("FM channel spacing", &fs, fss, 3)) {
                cfg_.fm_step = fs == 0 ? 200e3 : (fs == 1 ? 100e3 : 50e3);
                changed = true;
            }
            int as = cfg_.am_step < 9.5e3 ? 1 : 0;
            const char *ass[] = {"10 kHz (Americas: 530 ... 1700)", "9 kHz (531 ... 1602)"};
            ImGui::SetNextItemWidth(320 * S);
            if (ImGui::Combo("AM channel spacing", &as, ass, 2)) {
                cfg_.am_step = as ? 9e3 : 10e3;
                changed = true;
            }
            ImGui::Spacing();
            ImGui::TextColored(kTextDim, "Stations found by the last scans:");
            ImGui::Text("FM: %d, AM: %d", (int)std::count_if(cfg_.stations.begin(), cfg_.stations.end(), [](const StationEntry &s) { return s.band == Band::FM; }),
                        (int)std::count_if(cfg_.stations.begin(), cfg_.stations.end(), [](const StationEntry &s) { return s.band == Band::AM; }));
            if (ImGui::Button("Forget the station list")) {
                cfg_.stations.clear();
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Delete all presets")) ImGui::OpenPopup("delpresets");
            if (ImGui::BeginPopup("delpresets")) {
                ImGui::Text("Delete all %zu presets?", cfg_.presets.size());
                if (ImGui::Button("Delete")) {
                    cfg_.presets.clear();
                    changed = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Display and files", nullptr, f3)) {
            float sc = cfg_.ui_scale;
            ImGui::SetNextItemWidth(220 * S);
            if (ImGui::SliderFloat("Size", &sc, 0.8f, 1.6f, "%.2fx")) cfg_.ui_scale = sc;
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                apply_style(cfg_.ui_scale);
                ImGui::GetStyle().FontScaleMain = cfg_.ui_scale;
                changed = true;
            }
            changed |= ImGui::Checkbox("Presets and stations sidebar (L)", &cfg_.show_sidebar);
            changed |= ImGui::Checkbox("Spectrum under the station", &cfg_.show_spectrum);
            ImGui::SeparatorText("Recordings");
            ImGui::SetNextItemWidth(420 * S);
            if (ImGui::InputText("Folder", rec_dir_buf_, sizeof rec_dir_buf_)) changed = true;
            ImGui::TextColored(kTextDim, "Audio as WAV, I/Q as cs16 at nrsc5's native rate with a .json sidecar.");
            ImGui::SeparatorText("Play an I/Q recording");
            ImGui::SetNextItemWidth(420 * S);
            ImGui::InputTextWithHint("##iq", "path to a .cu8, .cs16, .cf32 or .wav file, or a folder", iq_path_buf_, sizeof iq_path_buf_);
            ImGui::SameLine();
            if (ImGui::Button("Play")) {
                TunerSpec s;
                s.path = iq_path_buf_;
                s.driver = is_dir(s.path) ? "virtual" : "file";
                if (open_receiver(s)) toast("Playing " + basename_of(s.path));
                else toast(open_error_, true);
            }
            ImGui::TextColored(kTextDim, "Or drop a file on the window. nrsc5's cu8 recordings (1488375 S/s),\n"
                                         "SDR# / SDR++ baseband WAV files and HDRx's own I/Q recordings all work.");
            if (using_file_ && ImGui::Button("Back to the receiver")) {
                using_file_ = false;
                open_saved_receiver();
            }
            ImGui::SeparatorText("About");
            const char *nv = nullptr;
            nrsc5_get_version(&nv);
            ImGui::Text("HDRx %s, nrsc5 %s, Dear ImGui %s", HDRX_VERSION, nv ? nv : "?", IMGUI_VERSION);
            ImGui::TextColored(kTextDim, "Settings: %s", cfg_path_.c_str());
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (changed) dirty_ = true;
    ImGui::End();
}

void App::draw_scan_window()
{
    const float S = cfg_.ui_scale;
    ImGui::SetNextWindowSize(ImVec2(460 * S, 420 * S), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(300 * S, 140 * S), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Scan", &show_scan_)) {
        ImGui::End();
        return;
    }
    auto res = rx_.scan_results();
    if (rs_.scanning && !rs_.seeking) {
        float frac = rs_.scan_total ? (float)rs_.scan_index / rs_.scan_total : 0;
        ImGui::Text("Scanning %s: %s", band_name(rx_.band()), format_frequency(rx_.band(), rs_.scan_freq).c_str());
        ImGui::ProgressBar(frac, ImVec2(-1, 0), strprintf("%d / %d", rs_.scan_index + 1, rs_.scan_total).c_str());
        if (ImGui::Button("Stop")) rx_.stop_scan();
    } else {
        ImGui::Text("%zu stations found.", res.size());
        if (ImGui::Button("Scan again")) start_scan();
        ImGui::SameLine();
        if (ImGui::Button("Close")) show_scan_ = false;
    }
    if (ImGui::BeginTable("##scanres", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY |
                                              ImGuiTableFlags_SizingFixedFit, ImVec2(0, 0))) {
        ImGui::TableSetupColumn("Frequency");
        ImGui::TableSetupColumn("HD");
        ImGui::TableSetupColumn("Signal");
        ImGui::TableSetupColumn("Station", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (auto &r : res) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID((int)r.freq);
            if (ImGui::Selectable(format_frequency(r.band, r.freq).c_str(), false, ImGuiSelectableFlags_SpanAllColumns) && !rs_.scanning)
                tune(r.band, r.freq);
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::TextColored(r.hd ? kDigital : kTextDim, r.hd ? "HD" : "-");
            ImGui::TableNextColumn();
            ImGui::Text("%.0f dB", r.quality_db);
            ImGui::TableNextColumn();
            std::string n = r.name;
            if (r.hd && r.programs > 1) n += strprintf(" (%d programs)", r.programs);
            ImGui::TextUnformatted(n.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void App::draw_maps()
{
    const float S = cfg_.ui_scale;
    ImGui::SetNextWindowSize(ImVec2(700 * S, 560 * S), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Traffic and weather", &show_maps_)) {
        ImGui::End();
        return;
    }
    const StationState &st = st_;
    // traffic: 3 x 3 tiles of the newest sequence
    int seq = -1;
    for (auto &h : st.here)
        if (h.type == NRSC5_HERE_IMAGE_TRAFFIC) seq = h.seq;
    const HereImage *weather = nullptr;
    for (auto &h : st.here)
        if (h.type == NRSC5_HERE_IMAGE_WEATHER) weather = &h;
    if (seq < 0 && !weather) {
        ImGui::TextWrapped("This station has sent no traffic or weather maps. Some stations send them on HD (iHeart and "
                           "others, through HERE); they show up here after a minute or two.");
        ImGui::End();
        return;
    }
    float avail = ImGui::GetContentRegionAvail().x;
    if (seq >= 0) {
        ImGui::SeparatorText("Traffic");
        float tile = std::min(avail / 3, 200 * S);
        ImVec2 p = ImGui::GetCursorScreenPos();
        int have = 0;
        std::string when;
        for (auto &h : st.here) {
            if (h.type != NRSC5_HERE_IMAGE_TRAFFIC || h.seq != seq || h.n1 < 1 || h.n1 > 9) continue;
            Tex t = tex_.image(h.serial, h.data);
            int r = (h.n1 - 1) / 3, c = (h.n1 - 1) % 3;
            if (t) ImGui::GetWindowDrawList()->AddImage(ImTextureRef(t.id()), ImVec2(p.x + c * tile, p.y + r * tile),
                                                        ImVec2(p.x + (c + 1) * tile, p.y + (r + 1) * tile));
            have++;
            when = h.time_utc;
        }
        ImGui::Dummy(ImVec2(3 * tile, 3 * tile));
        ImGui::TextColored(kTextDim, "%d of 9 tiles, %s", have, when.c_str());
    }
    if (weather) {
        ImGui::SeparatorText("Weather radar");
        Tex t = tex_.image(weather->serial, weather->data);
        if (t) {
            float w = std::min(avail, 600 * S), h = w * t.h / std::max(1, t.w);
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col(ImVec4(0.12f, 0.14f, 0.17f, 1)));
            ImGui::Image(ImTextureRef(t.id()), ImVec2(w, h));
        }
        ImGui::TextColored(kTextDim, "%s; %.3f, %.3f to %.3f, %.3f", weather->time_utc.c_str(), weather->lat1, weather->lon1,
                           weather->lat2, weather->lon2);
    }
    ImGui::End();
}

void App::draw_help()
{
    const float S = cfg_.ui_scale;
    ImGui::SetNextWindowSize(ImVec2(560 * S, 520 * S), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("HDRx help", &show_help_)) {
        ImGui::End();
        return;
    }
    struct K { const char *k, *v; };
    const K keys[] = {{"Left / Right", "previous / next channel (Shift: 5 channels)"},
                      {"Up / Down", "seek up / down to the next station"},
                      {"1 - 8", "HD1 - HD8"},
                      {"G or Enter", "type a frequency (90.9, 1070)"},
                      {"F / A / B", "FM / AM / other band"},
                      {"S", "scan the band"},
                      {"P", "save the station as a preset"},
                      {"Cmd 1 - 9", "presets 1 - 9"},
                      {"Space", "mute"},
                      {"+ / -", "volume"},
                      {"R", "record the audio"},
                      {"D", "diagnostics"},
                      {"M", "traffic and weather maps"},
                      {"L", "show or hide the sidebar"},
                      {", (comma)", "settings"},
                      {"H", "this help"},
                      {"Esc", "close the top window / stop a scan"}};
    if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 140 * S);
        for (auto &k : keys) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextColored(kAccent, "%s", k.k);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(k.v);
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextWrapped("HD Radio stations first play their analog signal; when the digital audio is ready (usually 4 to 6 "
                       "seconds on FM, longer on AM), HDRx blends to it, delayed so it lines up with the analog, as a "
                       "radio does. HD2 and up have no analog: they start as soon as they decode.");
    ImGui::Spacing();
    ImGui::TextWrapped("The Airspy Mini and R2 tune 24 MHz and up: FM works directly, AM needs an upconverter such as the "
                       "SpyVerter (Settings > Receiver). The Airspy HF+ Discovery covers both bands directly.");
    ImGui::End();
}

void App::draw_freq_entry()
{
    const float S = cfg_.ui_scale;
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetMainViewport()->Size.x / 2, 120 * S), ImGuiCond_Always, ImVec2(0.5f, 0));
    ImGui::SetNextWindowSize(ImVec2(300 * S, 0));
    if (!ImGui::Begin("Go to frequency", &freq_entry_, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    if (focus_freq_) {
        ImGui::SetKeyboardFocusHere();
        focus_freq_ = false;
    }
    ImGui::PushFont(fonts_.ui, 26 * S);
    ImGui::SetNextItemWidth(-1);
    bool enter = ImGui::InputTextWithHint("##f", "90.9 or 1070", freq_buf_, sizeof freq_buf_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopFont();
    ImGui::TextColored(kTextDim, "MHz for FM, kHz for AM. Enter to tune, Esc to cancel.");
    if (enter) {
        Band b;
        double hz;
        if (parse_frequency(freq_buf_, b, hz)) {
            tune(b, hz);
            freq_entry_ = false;
        } else {
            toast(std::string("Not a frequency: ") + freq_buf_, true);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) freq_entry_ = false;
    ImGui::End();
}

void App::draw_toasts()
{
    double now = now_seconds();
    toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(), [&](const Toast &t) { return t.until < now; }), toasts_.end());
    if (toasts_.empty()) return;
    const float S = cfg_.ui_scale;
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->Size.x / 2, vp->Size.y - 48 * S), ImGuiCond_Always, ImVec2(0.5f, 1));
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::Begin("##toasts", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                          ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                          ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
    for (auto &t : toasts_) ImGui::TextColored(t.error ? kWarn : kText, "%s", t.text.c_str());
    ImGui::End();
}

}  // namespace hdrx

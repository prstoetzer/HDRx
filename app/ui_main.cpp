// The main window: toolbar, presets and stations, the station view, status bar.
#include <algorithm>
#include <cmath>

#include "app.h"
#include "imgui_internal.h"
#include "radio/nrsc5_api.h"
#include "util/applog.h"

namespace hdrx {

using namespace ui;

namespace {

// a text pill like "DIGITAL"
void pill(const char *text, const ImVec4 &c, bool filled = true)
{
    ImVec2 ts = ImGui::CalcTextSize(text);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float px = ImGui::GetFontSize() * 0.5f, py = ImGui::GetFontSize() * 0.12f;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 b(p.x + ts.x + 2 * px, p.y + ts.y + 2 * py);
    if (filled) dl->AddRectFilled(p, b, col(c, 0.22f), (b.y - p.y) / 2);
    dl->AddRect(p, b, col(c, 0.85f), (b.y - p.y) / 2, 0, 1.2f);
    dl->AddText(ImVec2(p.x + px, p.y + py), col(c), text);
    ImGui::Dummy(ImVec2(b.x - p.x, b.y - p.y));
}

void text_font(ImFont *f, float size, const ImVec4 &c, const char *s, float wrap = 0)
{
    ImGui::PushFont(f, size);
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    if (wrap > 0) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
        ImGui::TextUnformatted(s);
        ImGui::PopTextWrapPos();
    } else {
        ImGui::TextUnformatted(s);
    }
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

// fits text into width by eliding the end
std::string fit(const std::string &s, float w)
{
    if (ImGui::CalcTextSize(s.c_str()).x <= w) return s;
    std::string t = s;
    while (!t.empty() && ImGui::CalcTextSize((t + "...").c_str()).x > w) {
        t.pop_back();
        while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back();
    }
    return t + "...";
}

ImU32 heat(float t)
{
    t = std::max(0.0f, std::min(1.0f, t));
    // dark blue -> blue -> cyan -> yellow -> red
    const float k[5][3] = {{0.02f, 0.03f, 0.10f}, {0.08f, 0.20f, 0.65f}, {0.10f, 0.75f, 0.85f}, {0.98f, 0.90f, 0.25f}, {0.95f, 0.25f, 0.15f}};
    float x = t * 4;
    int i = std::min(3, (int)x);
    float f = x - i;
    float r = k[i][0] + f * (k[i + 1][0] - k[i][0]);
    float g = k[i][1] + f * (k[i + 1][1] - k[i][1]);
    float b = k[i][2] + f * (k[i + 1][2] - k[i][2]);
    return IM_COL32((int)(r * 255), (int)(g * 255), (int)(b * 255), 255);
}

}  // namespace

void App::draw_main()
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::Begin("##main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    const float S = cfg_.ui_scale;
    float tb = 58 * S, sb = 30 * S;
    draw_toolbar(tb);
    float bh = ImGui::GetContentRegionAvail().y - sb - ImGui::GetStyle().ItemSpacing.y;
    if (!rx_.is_open()) {
        ImGui::BeginChild("##norx", ImVec2(0, bh), ImGuiChildFlags_Borders);
        draw_no_receiver();
        ImGui::EndChild();
    } else {
        if (cfg_.show_sidebar) {
            float sw = 250 * S;
            ImGui::BeginChild("##side", ImVec2(sw, bh), ImGuiChildFlags_Borders);
            draw_sidebar(sw, bh);
            ImGui::EndChild();
            ImGui::SameLine();
        }
        ImGui::BeginChild("##station", ImVec2(0, bh), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
        ImVec2 av = ImGui::GetContentRegionAvail();
        draw_station(av.x, av.y);
        ImGui::EndChild();
    }
    draw_statusbar(sb);
    ImGui::End();
}

void App::draw_toolbar(float h)
{
    const float S = cfg_.ui_scale;
    float bs = 34 * S;
    ImGui::BeginChild("##toolbar", ImVec2(0, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    float y0 = (h - bs) / 2;
    ImGui::SetCursorPosY(y0);
    // band
    Band band = rx_.band();
    std::string why_am;
    bool am_ok = rx_.is_open() && rx_.can_tune(Band::AM, cfg_.am_freq, &why_am);
    for (int i = 0; i < 2; i++) {
        Band b = i == 0 ? Band::FM : Band::AM;
        bool on = band == b;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, kAccentDim);
        bool dim = b == Band::AM && !am_ok;
        if (dim) ImGui::PushStyleColor(ImGuiCol_Text, kTextDim);
        if (ImGui::Button(i == 0 ? "FM" : "AM", ImVec2(46 * S, bs))) set_band(b);
        if (dim) {
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered() && !why_am.empty()) ImGui::SetTooltip("%s", why_am.c_str());
        }
        if (on) ImGui::PopStyleColor();
        ImGui::SameLine(0, i == 0 ? 2 : 14 * S);
    }
    ImGui::SetCursorPosY(y0);
    if (icon_button("prev", IconPrev, bs, false, "Previous channel (Left)")) tune_step(-1);
    ImGui::SameLine(0, 6 * S);
    // frequency
    {
        std::string f = rs_.is_file && rx_.frequency() <= 0 ? std::string("file") : format_frequency(band, rx_.frequency(), false);
        const char *unit = band == Band::AM ? "kHz" : "MHz";
        float fs = 40 * S;
        ImGui::PushFont(fonts_.ui, fs);
        ImVec2 ts = ImGui::CalcTextSize(f.c_str());
        ImGui::PopFont();
        ImGui::PushFont(fonts_.ui, 15 * S);
        ImVec2 us = ImGui::CalcTextSize(unit);
        ImGui::PopFont();
        float w = std::max(150 * S, ts.x + us.x + 10 * S);
        ImGui::SetCursorPosY(0);
        ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##freq", ImVec2(w, h))) {
            freq_entry_ = true;
            focus_freq_ = true;
            freq_buf_[0] = 0;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click (or press G) to type a frequency");
        ImDrawList *dl = ImGui::GetWindowDrawList();
        float x = p.x + (w - ts.x - us.x - 6 * S) / 2;
        float y = p.y + (h - ts.y) / 2;
        dl->AddText(fonts_.ui, fs, ImVec2(x, y), col(kText), f.c_str());
        dl->AddText(fonts_.ui, 15 * S, ImVec2(x + ts.x + 6 * S, y + ts.y - us.y - 7 * S), col(kTextDim), unit);
        if (rs_.scanning) {
            dl->AddText(fonts_.ui, 12 * S, ImVec2(x, p.y + 2 * S), col(kAnalog),
                        rs_.seeking ? "SEEKING" : strprintf("SCAN %d/%d", rs_.scan_index + 1, rs_.scan_total).c_str());
        }
    }
    ImGui::SameLine(0, 6 * S);
    ImGui::SetCursorPosY(y0);
    if (icon_button("next", IconNext, bs, false, "Next channel (Right)")) tune_step(1);
    ImGui::SameLine(0, 14 * S);
    ImGui::SetCursorPosY(y0);
    if (icon_button("seekdn", IconSeekPrev, bs, rs_.seeking, "Seek down (Down)")) seek(-1);
    ImGui::SameLine(0, 2);
    if (icon_button("seekup", IconSeekNext, bs, rs_.seeking, "Seek up (Up)")) seek(1);
    ImGui::SameLine(0, 14 * S);
    ImGui::SetCursorPosY(y0);
    if (rs_.scanning && !rs_.seeking) ImGui::PushStyleColor(ImGuiCol_Button, kAccentDim);
    if (ImGui::Button(rs_.scanning && !rs_.seeking ? "Stop scan" : "Scan", ImVec2(0, bs))) start_scan();
    if (rs_.scanning && !rs_.seeking) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Scan the band for stations (S)");
    ImGui::SameLine(0, 4);
    if (icon_button("preset", IconStar, bs, false, "Add this station to the presets (P)")) add_preset();

    // right side
    float right = 5 * (bs + 4) + 10 * S;
    std::string dev = rx_.is_open() ? rs_.tuner_name : "No receiver";
    ImVec2 ds = ImGui::CalcTextSize(dev.c_str());
    float devw = ds.x + 30 * S;
    ImGui::SameLine(ImGui::GetWindowWidth() - right - devw - 8 * S);
    ImGui::SetCursorPosY(y0 + (bs - ImGui::GetTextLineHeight()) / 2);
    {
        int state = !rx_.is_open() ? 3 : (rs_.streaming || rs_.is_file ? (rs_.overflows || rs_.dropped ? 2 : 1) : 3);
        lamp(dev.c_str(), state, nullptr);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(rs_.tuner_details.empty() ? open_error_.c_str() : rs_.tuner_details.c_str());
            if (rx_.is_open())
                ImGui::Text("%.6f MHz at %.0f S/s, %s", rs_.device_freq / 1e6, rs_.device_rate, rs_.gain_text.c_str());
            ImGui::EndTooltip();
        }
    }
    ImGui::SameLine(ImGui::GetWindowWidth() - right);
    ImGui::SetCursorPosY(y0);
    if (icon_button("rec", IconRecord, bs, rs_.rec_audio, rs_.rec_audio ? "Stop recording (R)" : "Record the audio (R)")) toggle_record();
    ImGui::SameLine(0, 4);
    if (icon_button("diag", IconChart, bs, show_diag_, "Diagnostics (D)")) show_diag_ = !show_diag_;
    ImGui::SameLine(0, 4);
    if (icon_button("maps", IconMap, bs, show_maps_, "Traffic and weather maps (M)")) show_maps_ = !show_maps_;
    ImGui::SameLine(0, 4);
    if (icon_button("settings", IconGear, bs, show_settings_, "Settings (,)")) show_settings_ = !show_settings_;
    ImGui::SameLine(0, 4);
    if (icon_button("help", IconHelp, bs, show_help_, "Keys and help (H)")) show_help_ = !show_help_;
    ImGui::EndChild();
}

void App::draw_no_receiver()
{
    const float S = cfg_.ui_scale;
    ImVec2 av = ImGui::GetContentRegionAvail();
    ImGui::SetCursorPos(ImVec2(av.x * 0.5f - 260 * S, av.y * 0.3f));
    ImGui::BeginGroup();
    text_font(fonts_.ui, 28 * S, kText, "No receiver");
    ImGui::Spacing();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 520 * S);
    ImGui::TextColored(kTextDim, "Connect an Airspy Mini, Airspy R2 or Airspy HF+ Discovery. HDRx looks for one every two seconds.");
    if (!open_error_.empty()) ImGui::TextColored(kWarn, "%s", open_error_.c_str());
    ImGui::TextColored(kTextDim, "You can also drop an I/Q recording (cu8, cs16, cf32 or WAV) on this window to play it.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (!devices_.empty()) {
        ImGui::TextUnformatted("Found:");
        for (auto &d : devices_) {
            ImGui::BulletText("%s", d.label.c_str());
            ImGui::SameLine();
            ImGui::PushID(d.serial.c_str());
            if (ImGui::SmallButton("Open")) {
                TunerSpec s;
                s.driver = d.driver;
                s.serial = d.serial;
                if (open_receiver(s)) {
                    cfg_.driver = d.driver;
                    cfg_.serial = d.serial;
                    save_settings();
                }
            }
            ImGui::PopID();
        }
    }
    if (ImGui::Button("Look again")) {
        devices_ = list_tuners();
        devices_time_ = now_seconds();
        open_saved_receiver();
    }
    ImGui::SameLine();
    if (ImGui::Button("Settings")) show_settings_ = true;
    ImGui::EndGroup();
}

void App::draw_sidebar(float w, float h)
{
    (void)h;
    const float S = cfg_.ui_scale;
    ImGui::TextColored(kTextDim, "PRESETS");
    ImGui::SameLine(w - 52 * S);
    if (ImGui::SmallButton("+ Add")) add_preset();
    if (cfg_.presets.empty()) ImGui::TextColored(kTextDim, "Press P to save the\ncurrent station.");
    int remove = -1, up = -1, down = -1;
    for (size_t i = 0; i < cfg_.presets.size(); i++) {
        const Preset &p = cfg_.presets[i];
        bool cur = p.band == rx_.band() && std::fabs(p.freq - rx_.frequency()) < 1 && p.program == rx_.program();
        ImGui::PushID((int)i);
        std::string label = strprintf("%-7s %s", format_frequency(p.band, p.freq, false).c_str(), p.name.c_str());
        if (ImGui::Selectable(fit(label, w - 30 * S).c_str(), cur)) {
            tune(p.band, p.freq);
            set_program(p.program);
        }
        if (i < 9 && ImGui::IsItemHovered()) ImGui::SetTooltip("%s %s, HD%d (Cmd-%zu)", band_name(p.band),
                                                               format_frequency(p.band, p.freq).c_str(), p.program + 1, i + 1);
        if (ImGui::BeginPopupContextItem("ctx")) {
            if (rename_preset_ != (int)i) {
                rename_preset_ = (int)i;
                snprintf(preset_name_buf_, sizeof preset_name_buf_, "%s", p.name.c_str());
            }
            ImGui::SetNextItemWidth(180 * S);
            if (ImGui::InputText("Name", preset_name_buf_, sizeof preset_name_buf_, ImGuiInputTextFlags_EnterReturnsTrue)) {
                cfg_.presets[i].name = preset_name_buf_;
                dirty_ = true;
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("Save name")) {
                cfg_.presets[i].name = preset_name_buf_;
                dirty_ = true;
            }
            if (ImGui::MenuItem("Move up", nullptr, false, i > 0)) up = (int)i;
            if (ImGui::MenuItem("Move down", nullptr, false, i + 1 < cfg_.presets.size())) down = (int)i;
            if (ImGui::MenuItem("Delete")) remove = (int)i;
            ImGui::EndPopup();
        } else if (rename_preset_ == (int)i) {
            rename_preset_ = -1;
        }
        ImGui::PopID();
    }
    if (remove >= 0) { cfg_.presets.erase(cfg_.presets.begin() + remove); save_settings(); }
    if (up > 0) { std::swap(cfg_.presets[up], cfg_.presets[up - 1]); save_settings(); }
    if (down >= 0) { std::swap(cfg_.presets[down], cfg_.presets[down + 1]); save_settings(); }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(kTextDim, "STATIONS");
    ImGui::SameLine(w - 52 * S);
    if (ImGui::SmallButton(rs_.scanning && !rs_.seeking ? "Stop" : "Scan")) start_scan();
    int shown = 0;
    ImGui::BeginChild("##stations", ImVec2(0, 0));
    for (size_t i = 0; i < cfg_.stations.size(); i++) {
        const StationEntry &s = cfg_.stations[i];
        if (s.band != rx_.band()) continue;
        shown++;
        bool cur = std::fabs(s.freq - rx_.frequency()) < 1;
        ImGui::PushID((int)(1000 + i));
        ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##st", cur, 0, ImVec2(0, ImGui::GetTextLineHeight()))) tune(s.band, s.freq);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->AddText(p, col(s.hd ? kText : kTextDim), format_frequency(s.band, s.freq, false).c_str());
        float x = p.x + 58 * S;
        if (s.hd) {
            dl->AddText(ImVec2(x, p.y), col(kDigital), "HD");
            x += 24 * S;
        } else {
            x += 24 * S;
        }
        std::string name = s.name.empty() ? (s.hd ? "" : "analog") : s.name;
        if (s.hd && s.programs > 1) name += strprintf(" (%d)", s.programs);
        dl->AddText(ImVec2(x, p.y), col(s.name.empty() ? kTextDim : kText), fit(name, w - (x - p.x) - 12 * S).c_str());
        ImGui::PopID();
    }
    if (!shown) ImGui::TextColored(kTextDim, "Scan (S) to list the\nstations on this band.");
    ImGui::EndChild();
}

void App::draw_station(float w, float h)
{
    const float S = cfg_.ui_scale;
    const StationState &st = st_;
    const int prog = rx_.program();
    const ProgramState &ps = st.programs[prog];
    const bool hd = st.sync || st.first_sync_time >= 0;
    ImDrawList *dl = ImGui::GetWindowDrawList();

    // emergency alert
    if (st.alert.active) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        std::string cats;
        if (st.alert.category1 > 0) cats = alert_category_name(st.alert.category1);
        if (st.alert.category2 > 0) cats += ", " + alert_category_name(st.alert.category2);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - 24 * S);
        ImVec2 ts = ImGui::CalcTextSize(st.alert.message.c_str(), nullptr, false, w - 24 * S);
        float bh = ts.y + ImGui::GetTextLineHeight() + 16 * S;
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + bh), col(kAlert, 0.85f), 6 * S);
        ImGui::SetCursorScreenPos(ImVec2(p.x + 10 * S, p.y + 6 * S));
        ImGui::TextUnformatted(("EMERGENCY ALERT" + (cats.empty() ? std::string() : "  \xC2\xB7  " + cats)).c_str());
        ImGui::SetCursorScreenPos(ImVec2(p.x + 10 * S, ImGui::GetCursorScreenPos().y));
        ImGui::TextUnformatted(st.alert.message.c_str());
        ImGui::PopTextWrapPos();
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + bh + 6 * S));
    }

    // header: logo, name, slogan, badges
    float logo_sz = 76 * S;
    ImVec2 top = ImGui::GetCursorScreenPos();
    const LotFile *logo = logo_for(st, prog);
    Tex lt = logo ? tex_.image(logo->serial, logo->data) : Tex();
    dl->AddRectFilled(top, ImVec2(top.x + logo_sz, top.y + logo_sz), col(kPanel2), 10 * S);
    if (lt) {
        float a = (float)lt.w / lt.h;
        float iw = a >= 1 ? logo_sz : logo_sz * a, ih = a >= 1 ? logo_sz / a : logo_sz;
        ImVec2 o(top.x + (logo_sz - iw) / 2, top.y + (logo_sz - ih) / 2);
        dl->AddImage(ImTextureRef(lt.id()), o, ImVec2(o.x + iw, o.y + ih));
    } else {
        const char *bn = rx_.band() == Band::AM ? "AM" : "FM";
        ImVec2 ts = fonts_.ui->CalcTextSizeA(26 * S, FLT_MAX, 0, bn);
        dl->AddText(fonts_.ui, 26 * S, ImVec2(top.x + (logo_sz - ts.x) / 2, top.y + (logo_sz - ts.y) / 2), col(kTextDim), bn);
    }
    ImGui::SetCursorScreenPos(ImVec2(top.x + logo_sz + 14 * S, top.y));
    ImGui::BeginGroup();
    {
        std::string name = st.name.empty() ? format_frequency(rx_.band(), rx_.frequency()) : st.name;
        if (rs_.is_file && rx_.frequency() <= 0 && st.name.empty()) name = "I/Q file";
        text_font(fonts_.ui, 30 * S, kText, fit(name, w * 0.55f).c_str());
        ImGui::SameLine(0, 12 * S);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6 * S);
        if (st.sync) pill("HD", kDigital);
        else if (hd) pill("HD", kTextDim, false);
        else pill(rx_.band() == Band::AM ? "AM" : (rs_.analog.pilot_locked ? "FM STEREO" : "FM"), kAnalog, false);
        std::string sub = st.slogan;
        if (sub.empty()) sub = st.name.empty() ? (rs_.scanning ? "Scanning..." : (hd ? "Receiving station information..." : "")) : "";
        ImGui::TextColored(kTextDim, "%s", fit(sub, w * 0.6f).c_str());
        std::string info = format_frequency(rx_.band(), rx_.frequency());
        if (rs_.is_file && rx_.frequency() <= 0) info = "I/Q file";
        if (st.psmi >= 0) info += "  \xC2\xB7  " + service_mode_name(st.band, st.psmi);
        if (!st.country.empty() && st.facility_id > 0) info += strprintf("  \xC2\xB7  FCC facility %d", st.facility_id);
        ImGui::TextColored(kTextDim, "%s", info.c_str());
    }
    ImGui::EndGroup();
    // right: source and signal
    {
        float rw = 230 * S;
        ImGui::SetCursorScreenPos(ImVec2(top.x + w - rw, top.y + 2 * S));
        ImGui::BeginGroup();
        const MixerStatus &m = rs_.mixer;
        const char *src = "MUTED";
        ImVec4 sc = kTextDim;
        if (m.source == AudioSource::Digital) { src = m.fade < 0.99f ? "BLENDING" : "DIGITAL"; sc = kDigital; }
        else if (m.source == AudioSource::Analog) { src = m.fade > 0.01f ? "BLENDING" : "ANALOG"; sc = kAnalog; }
        else if (cfg_.rx.mixer.mute) src = "MUTED";
        else src = "NO AUDIO";
        pill(src, sc);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::Text("Blend: %s", blend_mode_name(cfg_.rx.mixer.blend));
            if (m.lag_used)
                ImGui::Text("HD1 %s the analog by %.3f s (%s)", m.lag_s >= 0 ? "delayed to match" : "ahead; analog delayed",
                            std::fabs(m.lag_s), m.lag_measured ? "measured" : "default");
            ImGui::EndTooltip();
        }
        if (st.have_mer && st.sync) {
            float q = std::min(st.mer_lower, st.mer_upper);
            meter("MER", (q - 2) / 18, col(q > 10 ? kGood : (q > 5 ? kWarn : kBad)), strprintf("%.1f dB", q).c_str(), rw - 70 * S);
        } else if (rs_.analog.fm) {
            float q = -5 - rs_.analog.noise_db;
            meter("Signal", q / 35, col(q > 20 ? kGood : (q > 10 ? kWarn : kBad)), strprintf("%.0f dB", q).c_str(), rw - 70 * S);
        } else {
            float q = rs_.analog.carrier_dbfs + 90;
            meter("Carrier", q / 80, col(rs_.analog.carrier_locked ? kGood : kWarn),
                  strprintf("%.0f dBFS", rs_.analog.carrier_dbfs).c_str(), rw - 70 * S);
        }
        ImGui::EndGroup();
    }
    ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + logo_sz + 10 * S));

    // programs
    int np = program_count(st);
    if (np > 0) {
        float bw = std::min(160 * S, (w - 8 * S * (np - 1)) / std::max(np, 1));
        for (int p = 0; p < np; p++) {
            const ProgramState &pp = st.programs[p];
            bool on = p == prog;
            ImGui::PushID(p);
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, kAccentDim);
            std::string l1 = strprintf("HD%d", p + 1);
            std::string l2 = pp.type > 0 ? program_type_name(pp.type) : (pp.sig_name.empty() ? "" : pp.sig_name);
            ImVec2 bp = ImGui::GetCursorScreenPos();
            if (ImGui::Button("##p", ImVec2(bw, 40 * S))) set_program(p);
            if (on) ImGui::PopStyleColor();
            dl->AddText(fonts_.ui, 17 * S, ImVec2(bp.x + 10 * S, bp.y + 3 * S), col(pp.audio_ok || on ? kText : kTextDim), l1.c_str());
            dl->AddText(fonts_.ui, 12 * S, ImVec2(bp.x + 10 * S, bp.y + 22 * S), col(kTextDim), fit(l2, bw - 16 * S).c_str());
            if (pp.audio_ok) dl->AddCircleFilled(ImVec2(bp.x + bw - 10 * S, bp.y + 11 * S), 3.5f * S, col(kDigital));
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::Text("HD%d (%s) %s", p + 1, pp.sig_name.c_str(), program_type_name(pp.type).c_str());
                if (!pp.title.empty()) ImGui::Text("%s - %s", pp.title.c_str(), pp.artist.c_str());
                ImGui::Text("%.1f kbit/s, key %d", pp.bitrate_kbps, p + 1);
                ImGui::EndTooltip();
            }
            ImGui::PopID();
            if (p + 1 < np) ImGui::SameLine(0, 8 * S);
        }
        ImGui::Spacing();
    }

    // now playing
    float spec_h = cfg_.show_spectrum ? 120 * S : 0;
    ImVec2 np0 = ImGui::GetCursorScreenPos();
    float avail_h = h - (np0.y - ImGui::GetWindowPos().y) - spec_h - 16 * S;
    float art = std::max(80 * S, std::min(avail_h, std::min(300 * S, w * 0.36f)));
    const LotFile *af = album_art_for(st, prog);
    Tex at = af ? tex_.image(af->serial, af->data) : Tex();
    if (!at && lt && hd) at = lt;   // the station asks for its logo, or no art yet
    dl->AddRectFilled(np0, ImVec2(np0.x + art, np0.y + art), col(kPanel2), 12 * S);
    if (at) {
        float a = (float)at.w / at.h;
        float iw = a >= 1 ? art : art * a, ih = a >= 1 ? art / a : art;
        ImVec2 o(np0.x + (art - iw) / 2, np0.y + (art - ih) / 2);
        dl->AddImageRounded(ImTextureRef(at.id()), o, ImVec2(o.x + iw, o.y + ih), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10 * S);
    } else {
        std::string big = format_frequency(rx_.band(), rx_.frequency(), false);
        if (rs_.is_file && rx_.frequency() <= 0) big = "IQ";
        float fs = art * 0.22f;
        ImVec2 ts = fonts_.ui->CalcTextSizeA(fs, FLT_MAX, 0, big.c_str());
        dl->AddText(fonts_.ui, fs, ImVec2(np0.x + (art - ts.x) / 2, np0.y + (art - ts.y) / 2), col(kTextDim, 0.6f), big.c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(np0.x + art + 20 * S, np0.y + 4 * S));
    ImGui::BeginGroup();
    float tw = w - art - 30 * S;
    if (!ps.title.empty() || !ps.artist.empty()) {
        text_font(fonts_.ui, 28 * S, kText, ps.title.c_str(), tw);
        if (!ps.artist.empty()) text_font(fonts_.ui, 21 * S, ImVec4(0.80f, 0.86f, 0.95f, 1), ps.artist.c_str(), tw);
        std::string extra = ps.album;
        if (!ps.genre.empty()) extra += (extra.empty() ? "" : "  \xC2\xB7  ") + ps.genre;
        if (!extra.empty()) text_font(fonts_.ui, 16 * S, kTextDim, extra.c_str(), tw);
    } else if (hd && np > 0) {
        text_font(fonts_.ui, 24 * S, kText, strprintf("HD%d", prog + 1).c_str());
        if (ps.type > 0) text_font(fonts_.ui, 18 * S, kTextDim, program_type_name(ps.type).c_str());
    } else if (!hd) {
        std::string what = rx_.band() == Band::AM
                               ? (rs_.analog.carrier_locked ? "Analog AM" : "No signal")
                               : (rs_.analog.pilot_locked ? "Analog FM stereo" : (-5 - rs_.analog.noise_db > 10 ? "Analog FM" : "No signal"));
        if (rs_.scanning) what = "Scanning";
        text_font(fonts_.ui, 24 * S, kText, what.c_str());
        if (rs_.signal_time < (rx_.band() == Band::AM ? 8 : 4) && !rs_.scanning)
            text_font(fonts_.ui, 16 * S, kTextDim, "Looking for an HD signal...");
    }
    if (!ps.comment.empty()) text_font(fonts_.ui, 15 * S, kTextDim, ps.comment.c_str(), tw);
    if (!ps.commercial.empty()) text_font(fonts_.ui, 15 * S, kAnalog, ps.commercial.c_str(), tw);
    if (!st.message.empty()) {
        ImGui::Spacing();
        text_font(fonts_.ui, 15 * S, ImVec4(0.75f, 0.80f, 0.88f, 1), st.message.c_str(), tw);
    }
    if (ps.played.size() > 1) {
        ImGui::Spacing();
        ImGui::TextColored(kTextDim, "EARLIER");
        for (size_t i = 1; i < ps.played.size() && i < 6; i++) {
            const PlayedItem &it = ps.played[i];
            std::string s = it.title + (it.artist.empty() ? "" : " - " + it.artist);
            ImGui::TextColored(kTextDim, "%s", ago(it.when).c_str());
            ImGui::SameLine(70 * S + ImGui::GetCursorPosX() - ImGui::GetCursorPosX());
            ImGui::TextUnformatted(fit(s, tw - 80 * S).c_str());
        }
    }
    ImGui::EndGroup();

    if (cfg_.show_spectrum) {
        ImGui::SetCursorScreenPos(ImVec2(np0.x, ImGui::GetWindowPos().y + h - spec_h + ImGui::GetStyle().WindowPadding.y));
        draw_spectrum_strip(w, spec_h - 6 * S);
    }
}

void App::draw_spectrum_strip(float w, float h)
{
    if (chan_db_.empty()) {
        ImGui::Dummy(ImVec2(w, h));
        return;
    }
    bool am = rx_.band() == Band::AM;
    draw_spectrum("##strip", chan_db_, chan_rate_, 0, w, h, true, am, -110, -10);
}

void App::draw_spectrum(const char *id, const std::vector<float> &db, double rate, double center_offset, float w,
                        float h, bool hd_marks, bool am, float lo, float hi)
{
    const float S = cfg_.ui_scale;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, ImVec2(w, h));
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col(ImVec4(0.03f, 0.04f, 0.06f, 1)), 6 * S);
    int n = (int)db.size();
    if (n < 2) return;
    // visible span: FM +-260 kHz, AM +-20 kHz around the channel; full width otherwise
    double span = rate;
    if (hd_marks) span = am ? 40e3 : 520e3;
    span = std::min(span, rate);
    double f0 = -span / 2, f1 = span / 2;
    auto X = [&](double f) { return p.x + (float)((f - f0) / (f1 - f0)) * w; };
    auto Y = [&](float v) { return p.y + h - std::max(0.0f, std::min(1.0f, (v - lo) / (hi - lo))) * h; };
    if (hd_marks) {
        // where the digital sidebands are
        auto band = [&](double a, double b, float alpha) {
            dl->AddRectFilled(ImVec2(X(a), p.y), ImVec2(X(b), p.y + h), col(kDigital, alpha));
            dl->AddRectFilled(ImVec2(X(-b), p.y), ImVec2(X(-a), p.y + h), col(kDigital, alpha));
        };
        if (!am) {
            band(129361, 198402, 0.10f);
            if (st_.psmi > 1) band(101744, 129361, 0.07f);
        } else {
            band(10356, 14716, 0.10f);
            band(5087, 9629, 0.06f);
        }
    }
    // grid
    for (int g = 1; g < 6; g++) {
        float y = p.y + h * g / 6;
        dl->AddLine(ImVec2(p.x, y), ImVec2(p.x + w, y), col(ImVec4(1, 1, 1, 0.05f)));
    }
    // channel view: offsets from the station in kHz. Receiver view: absolute frequencies
    // (kHz on AM, MHz on FM), ticks on round frequencies.
    double tick;
    if (hd_marks) tick = am ? 5e3 : 100e3;
    else tick = span > 2e6 ? 500e3 : span > 1e6 ? 250e3 : span > 400e3 ? 100e3 : span > 150e3 ? 25e3 : 10e3;
    const double t0 = hd_marks ? std::ceil(f0 / tick) * tick : std::ceil((f0 + center_offset) / tick) * tick - center_offset;
    for (double f = t0; f <= f1; f += tick) {
        float x = X(f);
        dl->AddLine(ImVec2(x, p.y), ImVec2(x, p.y + h), col(ImVec4(1, 1, 1, 0.06f)));
        std::string l;
        if (hd_marks) {
            l = std::fabs(f) < 1 ? "0 kHz" : strprintf("%+.0f", f / 1e3);
        } else {
            double af = f + center_offset;
            if (af < 0) continue;
            l = am ? strprintf("%.0f", af / 1e3) : strprintf(tick >= 100e3 ? "%.1f" : "%.2f", af / 1e6);
        }
        // labels that would hang over either edge are left out
        if (x < p.x + 2 || x + 3 + ImGui::CalcTextSize(l.c_str()).x > p.x + w - 2) continue;
        dl->AddText(ImVec2(x + 3, p.y + h - ImGui::GetTextLineHeight() - 1), col(kTextDim, 0.8f), l.c_str());
    }
    // trace
    std::vector<ImVec2> pts;
    pts.reserve(n);
    int ix0 = (int)std::floor((f0 / rate + 0.5) * n), ix1 = (int)std::ceil((f1 / rate + 0.5) * n);
    ix0 = std::max(0, ix0);
    ix1 = std::min(n - 1, ix1);
    int step = std::max(1, (ix1 - ix0) / (int)std::max(64.0f, w));
    for (int i = ix0; i <= ix1; i += step) {
        float v = db[i];
        for (int k = 1; k < step && i + k < n; k++) v = std::max(v, db[i + k]);
        double f = ((double)i / n - 0.5) * rate;
        pts.push_back(ImVec2(X(f), Y(v)));
    }
    {
        // adjacent anti-aliased quads double up along their shared edges and stripe the fill
        const ImDrawListFlags fl = dl->Flags;
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        for (size_t i = 1; i < pts.size(); i++)
            dl->AddQuadFilled(ImVec2(pts[i - 1].x, p.y + h), pts[i - 1], pts[i], ImVec2(pts[i].x, p.y + h), col(kAccent, 0.18f));
        dl->Flags = fl;
    }
    dl->AddPolyline(pts.data(), (int)pts.size(), col(kAccent), 0, 1.4f);
    if (ImGui::IsItemHovered()) {
        float mx = ImGui::GetIO().MousePos.x;
        double f = f0 + (mx - p.x) / w * (f1 - f0);
        int i = std::max(0, std::min(n - 1, (int)((f / rate + 0.5) * n)));
        dl->AddLine(ImVec2(mx, p.y), ImVec2(mx, p.y + h), col(kText, 0.3f));
        if (hd_marks) ImGui::SetTooltip("%+.1f kHz  %.1f dB", f / 1e3, db[i]);
        else if (am) ImGui::SetTooltip("%.1f kHz  %.1f dB", (f + center_offset) / 1e3, db[i]);
        else ImGui::SetTooltip("%.4f MHz  %.1f dB", (f + center_offset) / 1e6, db[i]);
    }
}

void App::draw_waterfall(const char *id, std::deque<std::vector<float>> &rows, float w, float h, float lo, float hi)
{
    int W = std::max(64, std::min(1024, (int)w)), H = std::max(8, std::min(200, (int)rows.size()));
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(w, h));
    if (rows.empty()) return;
    std::vector<uint32_t> px((size_t)W * H, IM_COL32(5, 8, 16, 255));
    for (int y = 0; y < H && y < (int)rows.size(); y++) {
        const std::vector<float> &r = rows[y];
        int n = (int)r.size();
        if (!n) continue;
        for (int x = 0; x < W; x++) {
            int i0 = x * n / W, i1 = std::max(i0 + 1, (x + 1) * n / W);
            float v = -200;
            for (int i = i0; i < i1 && i < n; i++) v = std::max(v, r[i]);
            px[(size_t)y * W + x] = heat((v - lo) / (hi - lo));
        }
    }
    Tex t = tex_.rgba(id, px.data(), W, H);
    if (t) {
        float vh = h * std::min(1.0f, (float)rows.size() / 200);
        ImGui::GetWindowDrawList()->AddImage(ImTextureRef(t.id()), p, ImVec2(p.x + w, p.y + vh));
    }
}

void App::draw_statusbar(float h)
{
    const float S = cfg_.ui_scale;
    ImGui::BeginChild("##status", ImVec2(0, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPosY((h - ImGui::GetTextLineHeight()) / 2);
    if (rx_.is_open()) {
        std::string s = rs_.tuner_name;
        if (rs_.device_rate > 0) s += strprintf("  \xC2\xB7  %.3g MS/s", rs_.device_rate / 1e6);
        if (rx_.band() == Band::AM && rs_.device_freq > 30e6)
            s += strprintf("  \xC2\xB7  upconverter (tuned to %.3f MHz)", rs_.device_freq / 1e6);
        if (!rs_.gain_text.empty()) s += "  \xC2\xB7  " + rs_.gain_text;
        s += strprintf("  \xC2\xB7  input %.0f dBFS  \xC2\xB7  CPU %.0f %%", rs_.level_dbfs, rs_.dsp_load * 100);
        if (rs_.dropped || rs_.overflows) s += strprintf("  \xC2\xB7  dropped %llu", (unsigned long long)(rs_.dropped + rs_.overflows));
        ImGui::TextColored(kTextDim, "%s", s.c_str());
        if (rs_.is_file && rs_.file_dur > 0) {
            ImGui::SameLine(0, 12 * S);
            ImGui::SetCursorPosY((h - ImGui::GetTextLineHeight()) / 2);
            meter("", (float)(rs_.file_pos / rs_.file_dur), col(kAccent), strprintf("%.0f / %.0f s", rs_.file_pos, rs_.file_dur).c_str(), 160 * S);
        }
        if (rs_.rec_audio || rs_.rec_iq) {
            ImGui::SameLine(0, 14 * S);
            ImGui::TextColored(kAlert, "\xE2\x97\x8F REC %s%.0f s", rs_.rec_iq ? "I/Q " : "", rs_.rec_audio ? rs_.rec_audio_s : rs_.rec_iq_s);
        }
    } else {
        ImGui::TextColored(kTextDim, "No receiver");
    }
    // volume on the right
    float vw = 150 * S;
    ImGui::SameLine(ImGui::GetWindowWidth() - vw - 46 * S);
    ImGui::SetCursorPosY((h - 24 * S) / 2);
    if (icon_button("mute", cfg_.rx.mixer.mute ? IconMute : IconSpeaker, 24 * S, cfg_.rx.mixer.mute, "Mute (Space)")) {
        cfg_.rx.mixer.mute = !cfg_.rx.mixer.mute;
        apply_settings();
    }
    ImGui::SameLine(0, 6 * S);
    ImGui::SetCursorPosY((h - ImGui::GetFrameHeight()) / 2);
    ImGui::SetNextItemWidth(vw);
    float vol = cfg_.rx.mixer.volume * 100;
    if (ImGui::SliderFloat("##vol", &vol, 0, 100, "%.0f %%")) {
        cfg_.rx.mixer.volume = vol / 100;
        cfg_.rx.mixer.mute = false;
        apply_settings();
    }
    if (ImGui::IsItemHovered() && as_.open)
        ImGui::SetTooltip("Output: %s, %d Hz\nBuffer %.0f ms, drift %+.0f ppm, underruns %llu", as_.device.c_str(),
                          as_.device_rate, as_.fill_s * 1000, as_.ratio_ppm, (unsigned long long)as_.underruns);
    ImGui::EndChild();
}

}  // namespace hdrx

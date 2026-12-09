#include "settings.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "util/applog.h"
#include "util/paths.h"

namespace hdrx {

namespace {

std::vector<std::string> split(const std::string &s, char sep)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

std::string clean(const std::string &s)
{
    std::string o;
    for (char c : s)
        if (c != '|' && c != '\n' && c != '\r') o += c;
    return o;
}

}  // namespace

bool AppSettings::load(const std::string &path)
{
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    presets.clear();
    stations.clear();
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        double d = atof(v.c_str());
        int i = atoi(v.c_str());
        bool b = v == "1" || v == "true";
        if (k == "driver") driver = v;
        else if (k == "serial") serial = v;
        else if (k == "airspy.gain_mode") tuner.airspy_gain_mode = i;
        else if (k == "airspy.gain") tuner.airspy_gain = i;
        else if (k == "airspy.lna") tuner.airspy_lna = i;
        else if (k == "airspy.mixer") tuner.airspy_mixer = i;
        else if (k == "airspy.vga") tuner.airspy_vga = i;
        else if (k == "airspy.lna_agc") tuner.airspy_lna_agc = b;
        else if (k == "airspy.mixer_agc") tuner.airspy_mixer_agc = b;
        else if (k == "airspy.rate") tuner.airspy_rate = d;
        else if (k == "bias_tee") tuner.bias_tee = b;
        else if (k == "hf.agc") tuner.hf_agc = i;
        else if (k == "hf.att") tuner.hf_att = i;
        else if (k == "hf.lna") tuner.hf_lna = b;
        else if (k == "hf.rate_fm") tuner.hf_rate_fm = d;
        else if (k == "hf.rate_am") tuner.hf_rate_am = d;
        else if (k == "ppm") tuner.ppm = d;
        else if (k == "upconverter") tuner.upconverter = b;
        else if (k == "upconverter_hz") tuner.upconverter_hz = d;
        else if (k == "blend") rx.mixer.blend = (BlendMode)i;
        else if (k == "auto_align") rx.mixer.auto_align = b;
        else if (k == "align_trim") rx.mixer.align_trim_s = d;
        else if (k == "auto_level") rx.mixer.auto_level = b;
        else if (k == "volume") rx.mixer.volume = (float)d;
        else if (k == "mute") rx.mixer.mute = b;
        else if (k == "fm_stereo") rx.fm_stereo = b;
        else if (k == "deemphasis_us") rx.deemphasis_us = d;
        else if (k == "am_bandwidth") rx.am_bandwidth_hz = d;
        else if (k == "fm_step") fm_step = d;
        else if (k == "am_step") am_step = d;
        else if (k == "band") band = v == "AM" ? Band::AM : Band::FM;
        else if (k == "fm_freq") fm_freq = d;
        else if (k == "am_freq") am_freq = d;
        else if (k == "program") program = i;
        else if (k == "audio_device") audio_device = v;
        else if (k == "record_dir") record_dir = v;
        else if (k == "ui_scale") ui_scale = (float)d;
        else if (k == "show_sidebar") show_sidebar = b;
        else if (k == "show_spectrum") show_spectrum = b;
        else if (k == "diag_open") diag_open = b;
        else if (k == "diag_tab") diag_tab = i;
        else if (k == "win_w") win_w = i;
        else if (k == "win_h") win_h = i;
        else if (k == "win_x") win_x = i;
        else if (k == "win_y") win_y = i;
        else if (k == "first_run") first_run = b;
        else if (k == "preset") {
            auto p = split(v, '|');
            if (p.size() >= 4) {
                Preset pr;
                pr.band = p[0] == "AM" ? Band::AM : Band::FM;
                pr.freq = atof(p[1].c_str());
                pr.program = atoi(p[2].c_str());
                pr.name = p[3];
                presets.push_back(pr);
            }
        } else if (k == "station") {
            auto p = split(v, '|');
            if (p.size() >= 6) {
                StationEntry s;
                s.band = p[0] == "AM" ? Band::AM : Band::FM;
                s.freq = atof(p[1].c_str());
                s.hd = p[2] == "1";
                s.programs = atoi(p[3].c_str());
                s.quality = (float)atof(p[4].c_str());
                s.name = p[5];
                stations.push_back(s);
            }
        }
    }
    if (ui_scale < 0.6f || ui_scale > 2.5f) ui_scale = 1.0f;
    if (program < 0 || program > 7) program = 0;
    return true;
}

bool AppSettings::save(const std::string &path) const
{
    std::ostringstream o;
    o << "# HDRx settings\n";
    o << "driver=" << driver << "\nserial=" << serial << "\n";
    o << "airspy.gain_mode=" << tuner.airspy_gain_mode << "\nairspy.gain=" << tuner.airspy_gain << "\n";
    o << "airspy.lna=" << tuner.airspy_lna << "\nairspy.mixer=" << tuner.airspy_mixer << "\nairspy.vga=" << tuner.airspy_vga << "\n";
    o << "airspy.lna_agc=" << tuner.airspy_lna_agc << "\nairspy.mixer_agc=" << tuner.airspy_mixer_agc << "\n";
    o << "airspy.rate=" << tuner.airspy_rate << "\nbias_tee=" << tuner.bias_tee << "\n";
    o << "hf.agc=" << tuner.hf_agc << "\nhf.att=" << tuner.hf_att << "\nhf.lna=" << tuner.hf_lna << "\n";
    o << "hf.rate_fm=" << tuner.hf_rate_fm << "\nhf.rate_am=" << tuner.hf_rate_am << "\n";
    o << "ppm=" << strprintf("%.3f", tuner.ppm) << "\nupconverter=" << tuner.upconverter << "\n";
    o << "upconverter_hz=" << strprintf("%.0f", tuner.upconverter_hz) << "\n";
    o << "blend=" << (int)rx.mixer.blend << "\nauto_align=" << rx.mixer.auto_align << "\n";
    o << "align_trim=" << strprintf("%.4f", rx.mixer.align_trim_s) << "\nauto_level=" << rx.mixer.auto_level << "\n";
    o << "volume=" << strprintf("%.3f", rx.mixer.volume) << "\nmute=" << rx.mixer.mute << "\n";
    o << "fm_stereo=" << rx.fm_stereo << "\ndeemphasis_us=" << rx.deemphasis_us << "\nam_bandwidth=" << rx.am_bandwidth_hz << "\n";
    o << "fm_step=" << strprintf("%.0f", fm_step) << "\nam_step=" << strprintf("%.0f", am_step) << "\n";
    o << "band=" << band_name(band) << "\nfm_freq=" << strprintf("%.0f", fm_freq) << "\nam_freq=" << strprintf("%.0f", am_freq) << "\n";
    o << "program=" << program << "\naudio_device=" << audio_device << "\nrecord_dir=" << record_dir << "\n";
    o << "ui_scale=" << strprintf("%.2f", ui_scale) << "\nshow_sidebar=" << show_sidebar << "\nshow_spectrum=" << show_spectrum << "\n";
    o << "diag_open=" << diag_open << "\ndiag_tab=" << diag_tab << "\n";
    o << "win_w=" << win_w << "\nwin_h=" << win_h << "\nwin_x=" << win_x << "\nwin_y=" << win_y << "\n";
    o << "first_run=" << first_run << "\n";
    for (auto &p : presets)
        o << "preset=" << band_name(p.band) << "|" << strprintf("%.0f", p.freq) << "|" << p.program << "|" << clean(p.name) << "\n";
    for (auto &s : stations)
        o << "station=" << band_name(s.band) << "|" << strprintf("%.0f", s.freq) << "|" << (s.hd ? 1 : 0) << "|"
          << s.programs << "|" << strprintf("%.1f", s.quality) << "|" << clean(s.name) << "\n";
    std::string text = o.str();
    make_dirs(dirname_of(path));
    return write_file(path, text.data(), text.size());
}

}  // namespace hdrx

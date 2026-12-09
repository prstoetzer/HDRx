// hdrx: command-line HD Radio receiver for Airspy Mini / R2 and Airspy HF+.
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "radio/nrsc5_api.h"

#include "radio/band.h"
#include "radio/receiver.h"
#include "tuner/iqfile.h"
#include "util/applog.h"
#include "util/json.h"
#include "util/paths.h"
#include "util/wav.h"
#if defined(HDRX_HAVE_SDL)
#include "audio/sdl_audio.h"
#endif

using namespace hdrx;

namespace {

std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }

void usage()
{
    printf(
        "hdrx %s - HD Radio (NRSC-5) receiver for Airspy Mini / R2 and Airspy HF+\n"
        "\n"
        "usage: hdrx [options] [frequency] [program]\n"
        "  frequency     90.9 (MHz) or 1070 (kHz); AM below 30 MHz\n"
        "  program       1-8 (HD1 .. HD8), default 1\n"
        "\n"
        "receiver\n"
        "  -l, --list               list receivers\n"
        "  -d, --device TYPE        airspy (Mini/R2) or airspyhf (HF+); default: first found\n"
        "  -s, --serial SN          receiver serial number (hex)\n"
        "  -g, --gain N             Airspy linearity gain 0-21 (default: automatic)\n"
        "      --sensitivity N      Airspy sensitivity gain 0-21\n"
        "      --lna N --mixer N --vga N   Airspy manual gains (0-15)\n"
        "      --hf-agc off|low|high       HF+ AGC (default low)\n"
        "      --hf-att DB          HF+ attenuator 0-48 dB (turns the AGC off)\n"
        "      --hf-preamp          HF+ preamp on\n"
        "      --bias-tee           Airspy bias tee on\n"
        "      --ppm X              frequency correction\n"
        "      --upconverter MHZ    AM through an upconverter (SpyVerter: 120)\n"
        "      --rate SPS           receiver sample rate\n"
        "\n"
        "files\n"
        "  -r, --iq FILE            play an I/Q recording (cu8, cs8, cs16, cf32, WAV), or a\n"
        "                           directory of band recordings (virtual tuner)\n"
        "      --format F           cu8, cs8, cs16, cf32 or wav\n"
        "      --file-rate SPS      sample rate of the file\n"
        "      --center HZ          centre frequency of the file (0: station at the centre)\n"
        "      --fast               process as fast as possible (no audio playback)\n"
        "      --no-loop            stop at the end of the file\n"
        "\n"
        "audio and data\n"
        "  -o FILE.wav              write the audio to a WAV file\n"
        "  -q, --quiet              no playback\n"
        "      --blend MODE         auto (default), digital or analog\n"
        "      --mono               FM analog in mono\n"
        "      --dump DIR           save logos, album art, traffic and weather maps, other files\n"
        "      --record-iq FILE     record I/Q at nrsc5's native rate (cs16 + .json)\n"
        "  -t, --time SEC           stop after SEC seconds of signal\n"
        "      --json FILE          write a summary as JSON at the end (- for stdout)\n"
        "      --scan fm|am         scan the band and list what is found\n"
        "  -v, --verbose            debug messages\n"
        "      --version\n",
        HDRX_VERSION);
}

Json station_json(const StationState &st, const ReceiverStatus &rs)
{
    Json j = Json::object();
    j["frequency"] = st.frequency;
    j["band"] = band_name(st.band);
    j["name"] = st.name;
    j["slogan"] = st.slogan;
    j["message"] = st.message;
    j["country"] = st.country;
    j["facility_id"] = st.facility_id;
    if (st.have_location) {
        j["latitude"] = st.latitude;
        j["longitude"] = st.longitude;
        j["altitude"] = st.altitude;
    }
    j["sync"] = st.sync;
    j["sync_count"] = st.sync_count;
    j["lost_sync"] = st.lost_count;
    j["first_sync_s"] = st.first_sync_time;
    j["name_s"] = st.name_time;
    j["service_mode"] = service_mode_name(st.band, st.psmi);
    j["freq_offset_hz"] = st.freq_offset_hz;
    if (st.have_mer) {
        double sl = 0, su = 0;
        int n = 0;
        for (auto &m : st.mer_history)
            if (m.t > st.signal_time - 10) { sl += m.a; su += m.b; n++; }
        j["mer_lower"] = n ? sl / n : st.mer_lower;
        j["mer_upper"] = n ? su / n : st.mer_upper;
    }
    if (st.have_ber) j["ber"] = st.ber;
    Json progs = Json::array();
    for (int p = 0; p < 8; p++) {
        const ProgramState &ps = st.programs[p];
        if (!ps.present) continue;
        Json pj = Json::object();
        pj["program"] = p + 1;
        pj["sig_name"] = ps.sig_name;
        pj["type"] = program_type_name(ps.type);
        pj["title"] = ps.title;
        pj["artist"] = ps.artist;
        pj["album"] = ps.album;
        pj["genre"] = ps.genre;
        pj["frames_ok"] = ps.frames_ok;
        pj["frames_error"] = ps.frames_error;
        pj["frames_missing"] = ps.frames_missing;
        pj["bitrate_kbps"] = ps.bitrate_kbps;
        pj["common_delay"] = ps.common_delay;
        pj["latency"] = ps.latency;
        pj["codec_mode"] = ps.codec_mode;
        pj["blend_control"] = ps.blend_control;
        const LotFile *art = album_art_for(st, p);
        const LotFile *logo = logo_for(st, p);
        pj["album_art"] = art ? art->name : "";
        pj["logo"] = logo ? logo->name : "";
        progs.push(pj);
    }
    j["programs"] = progs;
    Json files = Json::array();
    for (auto &f : st.lots) {
        Json fj = Json::object();
        fj["name"] = f.name;
        fj["port"] = f.port;
        fj["lot"] = f.lot;
        fj["size"] = f.data ? (double)f.data->size() : 0.0;
        fj["mime"] = mime_name(f.mime);
        fj["kind"] = f.kind == 1 ? "album art" : (f.kind == 2 ? "logo" : "other");
        fj["program"] = f.program + 1;
        files.push(fj);
    }
    j["files"] = files;
    j["here_images"] = (double)st.here.size();
    if (st.alert.active) j["alert"] = st.alert.message;
    Json mix = Json::object();
    mix["source"] = audio_source_name(rs.mixer.source);
    mix["lag_measured"] = rs.mixer.lag_measured;
    mix["lag_s"] = rs.mixer.lag_measured_s;
    mix["lag_default_s"] = rs.mixer.lag_default_s;
    mix["align_score"] = rs.mixer.align_score;
    mix["align_fine"] = rs.mixer.align_fine;
    mix["level_db"] = rs.mixer.level_db;
    mix["analog_gain_db"] = rs.mixer.analog_gain_db;
    mix["to_digital"] = (double)rs.mixer.to_digital;
    mix["to_analog"] = (double)rs.mixer.to_analog;
    mix["reanchors"] = (double)rs.mixer.reanchors;
    j["mixer"] = mix;
    Json an = Json::object();
    if (rs.analog.fm) {
        an["pilot"] = rs.analog.pilot;
        an["stereo"] = rs.analog.pilot_locked;
        an["stereo_blend"] = rs.analog.stereo_blend;
        an["peak_dev_khz"] = rs.analog.peak_dev_khz;
        an["noise_db"] = rs.analog.noise_db;
        an["channel_dbfs"] = rs.analog.channel_dbfs;
    } else {
        an["carrier_dbfs"] = rs.analog.carrier_dbfs;
        an["carrier_locked"] = rs.analog.carrier_locked;
        an["carrier_offset_hz"] = rs.analog.carrier_offset_hz;
        an["modulation"] = rs.analog.modulation;
    }
    j["analog"] = an;
    Json rx = Json::object();
    rx["tuner"] = rs.tuner_name;
    rx["device_rate"] = rs.device_rate;
    rx["chain"] = rs.chain;
    rx["dsp_load"] = rs.dsp_load;
    rx["signal_s"] = rs.signal_time;
    rx["level_dbfs"] = rs.level_dbfs;
    rx["channel_dbfs"] = rs.channel_dbfs;
    rx["hd_restarts"] = (double)rs.hd_restarts;
    rx["dropped"] = (double)rs.dropped;
    rx["overflows"] = (double)rs.overflows;
    j["receiver"] = rx;
    return j;
}

}  // namespace

int main(int argc, char **argv)
{
    TunerSpec spec;
    TunerSettings ts;
    ReceiverOptions ro;
    std::string wav_out, dump_dir, rec_iq, json_out, scan_band;
    double limit = 0;
    bool quiet = false, list = false, verbose = false, fast = false, am_flag = false;
    double freq = -1;
    int program = 1;
    std::vector<std::string> pos;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&](const char *what) -> std::string {
            if (i + 1 >= argc) {
                fprintf(stderr, "hdrx: %s needs a value\n", what);
                exit(2);
            }
            return argv[++i];
        };
        if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (a == "--version") {
            const char *v = nullptr;
            nrsc5_get_version(&v);
            printf("hdrx %s\nnrsc5 %s\n%s\n", HDRX_VERSION, v ? v : "?", tuner_library_versions().c_str());
            return 0;
        }
        else if (a == "-l" || a == "--list") list = true;
        else if (a == "-d" || a == "--device") spec.driver = next("--device");
        else if (a == "-s" || a == "--serial") spec.serial = next("--serial");
        else if (a == "-g" || a == "--gain") { ts.airspy_gain_mode = 0; ts.airspy_gain = atoi(next("--gain").c_str()); }
        else if (a == "--sensitivity") { ts.airspy_gain_mode = 1; ts.airspy_gain = atoi(next(a.c_str()).c_str()); }
        else if (a == "--lna") { ts.airspy_gain_mode = 2; ts.airspy_lna = atoi(next(a.c_str()).c_str()); }
        else if (a == "--mixer") { ts.airspy_gain_mode = 2; ts.airspy_mixer = atoi(next(a.c_str()).c_str()); }
        else if (a == "--vga") { ts.airspy_gain_mode = 2; ts.airspy_vga = atoi(next(a.c_str()).c_str()); }
        else if (a == "--hf-agc") { std::string v = next(a.c_str()); ts.hf_agc = v == "off" ? 0 : (v == "high" ? 2 : 1); }
        else if (a == "--hf-att") { ts.hf_agc = 0; ts.hf_att = (int)std::lround(atof(next(a.c_str()).c_str()) / 6); }
        else if (a == "--hf-preamp") ts.hf_lna = true;
        else if (a == "--bias-tee") ts.bias_tee = true;
        else if (a == "--ppm") ts.ppm = atof(next(a.c_str()).c_str());
        else if (a == "--upconverter") { ts.upconverter = true; ts.upconverter_hz = atof(next(a.c_str()).c_str()) * 1e6; }
        else if (a == "--rate") { double r = atof(next(a.c_str()).c_str()); ts.airspy_rate = r; ts.hf_rate_fm = r; ts.hf_rate_am = r; }
        else if (a == "-r" || a == "--iq") spec.path = next("--iq");
        else if (a == "--format") spec.format = next(a.c_str());
        else if (a == "--file-rate") spec.rate = atof(next(a.c_str()).c_str());
        else if (a == "--center") spec.center = atof(next(a.c_str()).c_str());
        else if (a == "--fast") fast = true;
        else if (a == "--no-loop") spec.loop = false;
        else if (a == "-o") wav_out = next("-o");
        else if (a == "-q" || a == "--quiet") quiet = true;
        else if (a == "--blend") {
            std::string v = next(a.c_str());
            ro.mixer.blend = v == "digital" ? BlendMode::DigitalOnly : (v == "analog" ? BlendMode::AnalogOnly : BlendMode::Auto);
        }
        else if (a == "--mono") ro.fm_stereo = false;
        else if (a == "--am") am_flag = true;
        else if (a == "--dump") dump_dir = next(a.c_str());
        else if (a == "--record-iq") rec_iq = next(a.c_str());
        else if (a == "-t" || a == "--time") limit = atof(next("--time").c_str());
        else if (a == "--json") json_out = next(a.c_str());
        else if (a == "--scan") scan_band = next(a.c_str());
        else if (a == "-v" || a == "--verbose") verbose = true;
        else if (!a.empty() && a[0] == '-' && a.size() > 1 && !isdigit((unsigned char)a[1])) {
            fprintf(stderr, "hdrx: unknown option %s (see --help)\n", a.c_str());
            return 2;
        } else pos.push_back(a);
    }
    AppLog::get().set_echo(true, verbose ? LogLevel::Debug : LogLevel::Info);

    if (list) {
        auto l = list_tuners();
        if (l.empty()) printf("no Airspy or Airspy HF+ receivers found (%s)\n", tuner_library_versions().c_str());
        for (auto &t : l) printf("%-9s %s  %s\n", t.driver.c_str(), t.serial.c_str(), t.label.c_str());
        return 0;
    }

    Band band = am_flag ? Band::AM : Band::FM;
    if (!pos.empty()) {
        if (!parse_frequency(pos[0], band, freq)) {
            fprintf(stderr, "hdrx: cannot read frequency '%s'\n", pos[0].c_str());
            return 2;
        }
        if (am_flag) band = Band::AM;
    }
    if (pos.size() > 1) program = std::max(1, std::min(8, atoi(pos[1].c_str())));
    if (fast) spec.realtime = false;
    if (!spec.path.empty() && spec.driver.empty()) spec.driver = is_dir(spec.path) ? "virtual" : "file";
    if (spec.driver == "file" && !spec.loop && limit <= 0) limit = 1e9;
    if (spec.driver == "file" && spec.loop && fast && limit <= 0) spec.loop = false;

    Receiver rx;
    rx.set_tuner_settings(ts);
    rx.set_options(ro);
    std::string err;
    if (!rx.open(spec, err)) {
        fprintf(stderr, "hdrx: %s\n", err.c_str());
        return 1;
    }

    if (freq < 0) {
        // files: the recording's centre, else "the station at the centre"
        freq = 0;
        if (spec.driver == "file") {
            IqFileInfo info;
            std::string e;
            if (probe_iq_file(spec.path, spec.format, spec.rate, spec.center, info, e) && info.center > 0) freq = info.center;
            if (freq <= 0) freq = am_flag ? 1000e3 : 98.1e6;
            band = am_flag || (freq > 0 && freq < 30e6) ? Band::AM : Band::FM;
        } else if (scan_band.empty()) {
            fprintf(stderr, "hdrx: give a frequency, e.g. hdrx 90.9\n");
            return 2;
        }
    }

#if defined(HDRX_HAVE_SDL)
    SdlAudioOut audio;
    bool play = !quiet && !fast && wav_out.empty() && scan_band.empty();
    if (play) {
        if (!audio.open(err)) {
            fprintf(stderr, "hdrx: %s (continuing without audio)\n", err.c_str());
            play = false;
        }
    }
    if (play) {
        rx.set_audio_sink([&audio](const float *lr, size_t n) { audio.write(lr, n); });
        rx.set_audio_flush([&audio] { audio.flush(); });
    }
#endif
    if (!wav_out.empty() && !rx.start_audio_recording(wav_out, err)) {
        fprintf(stderr, "hdrx: %s\n", err.c_str());
        return 1;
    }
    if (!dump_dir.empty()) {
        make_dirs(dump_dir);
        rx.set_event_hook([dump_dir](const nrsc5_event_t *evt) {
            if (evt->event == NRSC5_EVENT_LOT && evt->lot.data) {
                std::string name = sanitize_filename(evt->lot.name ? evt->lot.name : "file");
                std::string p = path_join(dump_dir, strprintf("%04X_%u_%s", evt->lot.component ? evt->lot.component->data.port : evt->lot.port,
                                                              evt->lot.lot, name.c_str()));
                write_file(p, evt->lot.data, evt->lot.size);
            } else if (evt->event == NRSC5_EVENT_HERE_IMAGE && evt->here_image.data) {
                std::string p = path_join(dump_dir, sanitize_filename(evt->here_image.name ? evt->here_image.name : "here.png"));
                write_file(p, evt->here_image.data, evt->here_image.size);
            }
        });
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    if (!scan_band.empty()) {
        Band sb = scan_band == "am" ? Band::AM : Band::FM;
        if (!rx.tune(sb, sb == Band::AM ? 1000e3 : 98.1e6, &err)) {
            fprintf(stderr, "hdrx: %s\n", err.c_str());
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        rx.start_scan(sb, band_channels(band_plan(sb)));
        bool started = false;
        while (!g_stop) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            ReceiverStatus s = rx.status();
            if (s.scanning) started = true;
            if (started && !s.scanning) break;
            if (rx.finished()) break;
        }
        auto res = rx.scan_results();
        printf("%-10s %-4s %7s %7s  %s\n", "frequency", "HD", "level", "quality", "station");
        for (auto &r : res)
            printf("%-10s %-4s %7.1f %7.1f  %s%s\n", format_frequency(r.band, r.freq).c_str(), r.hd ? "HD" : "-",
                   r.level_db, r.quality_db, r.name.c_str(),
                   r.hd ? strprintf(" (%d program%s)", r.programs, r.programs == 1 ? "" : "s").c_str() : "");
        if (!json_out.empty()) {
            Json j = Json::array();
            for (auto &r : res) {
                Json o = Json::object();
                o["frequency"] = r.freq;
                o["hd"] = r.hd;
                o["name"] = r.name;
                o["programs"] = r.programs;
                o["level_db"] = r.level_db;
                o["quality_db"] = r.quality_db;
                j.push(o);
            }
            std::string s = j.dump(1);
            if (json_out == "-") printf("%s\n", s.c_str());
            else write_file(json_out, s.data(), s.size());
        }
        rx.close();
        return 0;
    }

    if (!rx.tune(band, freq, &err)) {
        fprintf(stderr, "hdrx: %s\n", err.c_str());
        return 1;
    }
    rx.set_program(program - 1);
    if (!rec_iq.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!rx.start_iq_recording(rec_iq, err)) fprintf(stderr, "hdrx: %s\n", err.c_str());
    }

    double last_print = 0;
    while (!g_stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(fast ? 20 : 100));
        ReceiverStatus s = rx.status();
        if (limit > 0 && s.signal_time >= limit) break;
        if (rx.finished()) break;
        if (!verbose && !fast && s.signal_time - last_print >= 10) {
            last_print = s.signal_time;
            StationState st;
            rx.copy_station(st);
            fprintf(stderr, "%8.1f s  %s  %s  %s  audio %s  level %.1f dBFS\n", s.signal_time,
                    format_frequency(st.band, st.frequency).c_str(), st.sync ? "HD" : "--",
                    st.have_mer ? strprintf("MER %.1f/%.1f dB", st.mer_lower, st.mer_upper).c_str() : "",
                    audio_source_name(s.mixer.source), s.level_dbfs);
        }
    }
    StationState st;
    rx.copy_station(st);
    ReceiverStatus rs = rx.status();
    rx.stop_iq_recording();
    rx.stop_audio_recording();
    if (!json_out.empty()) {
        std::string s = station_json(st, rs).dump(1);
        if (json_out == "-") printf("%s\n", s.c_str());
        else write_file(json_out, s.data(), s.size());
    }
    rx.close();
    return 0;
}

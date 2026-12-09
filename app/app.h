// HDRx app: state, actions and the user interface (Dear ImGui on SDL2).
#pragma once

#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "audio/sdl_audio.h"
#include "imgui.h"
#include "radio/receiver.h"
#include "radio/station.h"
#include "settings.h"
#include "textures.h"

struct SDL_Window;
struct SDL_Renderer;
union SDL_Event;

namespace hdrx {

struct AppOptions {
    std::string virtual_dir;     // --virtual DIR
    std::string iq_file;         // --iq FILE
    std::string iq_format;
    double iq_rate = 0, iq_center = -1;
    bool null_audio = false;
    std::string autotest;        // script
    bool demo_size = false;
};

struct Fonts {
    ImFont *ui = nullptr;
    ImFont *mono = nullptr;
};

// Rolling history of a value for the diagnostics graphs.
struct History {
    std::vector<float> v;
    size_t max = 600;
    void add(float x)
    {
        v.push_back(x);
        if (v.size() > max) v.erase(v.begin(), v.begin() + (v.size() - max));
    }
};

class App {
public:
    bool init(SDL_Window *win, SDL_Renderer *ren, const AppOptions &opt, const Fonts &fonts);
    void shutdown();
    void handle_event(const SDL_Event &e);
    void frame();
    bool quit() const { return quit_; }
    // after rendering, before presenting: screenshots for the autotest
    void after_render();

private:
    // ---- actions
    bool open_receiver(const TunerSpec &spec, bool quiet = false);
    void open_saved_receiver();
    void tune(Band band, double hz);
    void tune_step(int dir);
    void seek(int dir);
    void set_band(Band b);
    void set_program(int p);
    void start_scan();
    void add_preset();
    void apply_settings();
    void save_settings();
    void toggle_record();
    void toggle_iq_record();
    void toast(const std::string &msg, bool error = false);
    std::string report_text();
    void poll();
    void update_spectrum();

    // ---- UI
    void draw_main();
    void draw_toolbar(float h);
    void draw_sidebar(float w, float h);
    void draw_station(float w, float h);
    void draw_no_receiver();
    void draw_statusbar(float h);
    void draw_spectrum_strip(float w, float h);
    void draw_scan_window();
    void draw_settings();
    void draw_diag();
    void diag_overview();
    void diag_rf();
    void diag_signal();
    void diag_audio();
    void diag_services();
    void diag_data();
    void diag_log();
    void draw_maps();
    void draw_help();
    void draw_toasts();
    void draw_freq_entry();
    void handle_keys();
    void draw_spectrum(const char *id, const std::vector<float> &db, double rate, double center_offset,
                       float w, float h, bool hd_marks, bool am, float lo, float hi);
    void draw_waterfall(const char *id, std::deque<std::vector<float>> &rows, float w, float h, float lo, float hi);

    // ---- autotest
    void autotest_step();

    SDL_Window *win_ = nullptr;
    SDL_Renderer *ren_ = nullptr;
    AppOptions opt_;
    Fonts fonts_;
    AppSettings cfg_;
    std::string cfg_path_;
    Receiver rx_;
    SdlAudioOut audio_;
    Textures tex_;
    bool quit_ = false;

    // latest receiver state
    StationState st_;
    uint64_t st_version_ = ~0ull;
    ReceiverStatus rs_;
    SdlAudioOut::Stats as_;
    std::string open_error_;
    std::vector<TunerInfo> devices_;
    double devices_time_ = -100;
    std::string tuner_label_;
    bool using_file_ = false;

    // spectra
    std::vector<float> wide_db_, chan_db_;
    double wide_rate_ = 0, chan_rate_ = 0, wide_center_ = 0;
    uint64_t wide_serial_ = 0, chan_serial_ = 0;
    std::deque<std::vector<float>> wide_fall_, chan_fall_;
    bool spectrum_frozen_ = false;

    // histories (one point per 0.5 s)
    double hist_station_ = -1;   // station the signal histories belong to
    std::string display_geom_;   // window, renderer and ImGui sizes, logged when they change
    void check_display();
    void set_ui_scale(float s);
    History h_level_, h_channel_, h_buffer_, h_load_, h_mer_l_, h_mer_u_, h_ber_, h_noise_;
    double hist_next_ = 0;

    // UI state
    bool show_settings_ = false, show_diag_ = false, show_maps_ = false, show_help_ = false, show_scan_ = false;
    int settings_tab_ = 0;
    int forced_tab_ = -1;
    bool freq_entry_ = false;
    char freq_buf_[32] = {0};
    bool focus_freq_ = false;
    int selected_lot_ = -1;
    char iq_path_buf_[512] = {0};
    char rec_dir_buf_[512] = {0};
    char preset_name_buf_[64] = {0};
    int rename_preset_ = -1;
    char log_filter_[64] = {0};
    int log_level_ = 1;
    bool log_follow_ = true;
    uint64_t scan_serial_seen_ = 0;
    bool scan_was_running_ = false;
    struct Toast {
        std::string text;
        double until;
        bool error;
    };
    std::vector<Toast> toasts_;
    double last_save_ = 0;
    bool dirty_ = false;
    bool want_quit_ = false;

    // autotest
    std::vector<std::string> script_;
    size_t script_pos_ = 0;
    double script_wait_until_ = 0;
    double retry_since_ = -1;
    std::string pending_shot_;
    bool script_done_ = false;
};

// Look and feel
namespace ui {
extern const ImVec4 kAccent, kAccentDim, kDigital, kAnalog, kAlert, kText, kTextDim, kPanel, kPanel2, kGood, kWarn, kBad;
ImU32 col(const ImVec4 &c, float alpha = 1.0f);
void apply_style(float scale);
bool icon_button(const char *id, int icon, float size, bool active = false, const char *tip = nullptr);
void lamp(const char *label, int state, const char *tip = nullptr);   // 0 off, 1 good, 2 warn, 3 bad
void meter(const char *label, float frac, ImU32 color, const char *text, float w);
void graph(const char *label, const std::vector<float> &v, float lo, float hi, float w, float h, ImU32 color,
           const char *fmt = "%.1f", bool log10scale = false);
std::string ago(double wall);
enum Icon { IconPrev, IconNext, IconSeekPrev, IconSeekNext, IconRecord, IconStop, IconGear, IconChart, IconMap,
            IconStar, IconSpeaker, IconMute, IconSearch, IconHelp };
}  // namespace ui

}  // namespace hdrx

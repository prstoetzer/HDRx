// The app's saved settings, presets and station list (a simple key=value file).
#pragma once

#include <string>
#include <vector>

#include "radio/band.h"
#include "radio/receiver.h"
#include "tuner/tuner.h"

namespace hdrx {

struct Preset {
    Band band = Band::FM;
    double freq = 0;
    int program = 0;
    std::string name;
};

struct StationEntry {
    Band band = Band::FM;
    double freq = 0;
    bool hd = false;
    int programs = 0;
    std::string name;
    float quality = 0;
};

struct AppSettings {
    std::string driver, serial;    // receiver to open ("" = the first one found)
    TunerSettings tuner;
    ReceiverOptions rx;
    double fm_step = 200e3, am_step = 10e3;
    Band band = Band::FM;
    double fm_freq = 98.1e6, am_freq = 1000e3;
    int program = 0;
    std::vector<Preset> presets;
    std::vector<StationEntry> stations;
    std::string audio_device;
    std::string record_dir;
    float ui_scale = 1.0f;
    bool show_sidebar = true;
    bool show_spectrum = true;
    bool diag_open = false;
    int diag_tab = 0;
    int win_w = 1200, win_h = 780;
    int win_x = -1, win_y = -1;
    bool first_run = true;

    bool load(const std::string &path);
    bool save(const std::string &path) const;
};

}  // namespace hdrx

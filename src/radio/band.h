#pragma once

#include <string>
#include <vector>

namespace hdrx {

enum class Band { FM = 0, AM = 1 };

const char *band_name(Band b);

struct BandPlan {
    Band band = Band::FM;
    double min_hz = 0, max_hz = 0;
    double step_hz = 0;
    double origin_hz = 0;    // channels are origin + k * step
};

// FM spacing: 200 kHz (US/Canada: 87.9, 88.1 ... 107.9), 100 or 50 kHz.
// AM spacing: 10 kHz (Americas: 530 ... 1700) or 9 kHz (531 ... 1602).
BandPlan band_plan(Band b, double step_hz = 0);
double snap_to_channel(const BandPlan &p, double hz);
double step_channel(const BandPlan &p, double hz, int dir);
std::vector<double> band_channels(const BandPlan &p);
bool in_band(const BandPlan &p, double hz);

// "90.9 MHz" / "1070 kHz"
std::string format_frequency(Band b, double hz, bool unit = true);
// Accepts "90.9", "1070", "90.9M", "1070k", "90900000", "1.07M".
bool parse_frequency(const std::string &text, Band &band, double &hz);
Band band_for_frequency(double hz);

}  // namespace hdrx

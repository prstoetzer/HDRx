#include "radio/band.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace hdrx {

const char *band_name(Band b) { return b == Band::AM ? "AM" : "FM"; }

BandPlan band_plan(Band b, double step_hz)
{
    BandPlan p;
    p.band = b;
    if (b == Band::FM) {
        if (step_hz <= 0) step_hz = 200e3;
        p.step_hz = step_hz;
        if (std::fabs(step_hz - 200e3) < 1) {
            p.min_hz = 87.9e6;
            p.max_hz = 107.9e6;
            p.origin_hz = 87.9e6;
        } else {
            p.min_hz = 87.5e6;
            p.max_hz = 108.0e6;
            p.origin_hz = 87.5e6;
        }
    } else {
        if (step_hz <= 0) step_hz = 10e3;
        p.step_hz = step_hz;
        if (std::fabs(step_hz - 9e3) < 1) {
            p.min_hz = 531e3;
            p.max_hz = 1602e3;
            p.origin_hz = 531e3;
        } else {
            p.min_hz = 530e3;
            p.max_hz = 1700e3;
            p.origin_hz = 530e3;
        }
    }
    return p;
}

double snap_to_channel(const BandPlan &p, double hz)
{
    double k = std::round((hz - p.origin_hz) / p.step_hz);
    double f = p.origin_hz + k * p.step_hz;
    if (f < p.min_hz) f = p.min_hz;
    if (f > p.max_hz) f = p.max_hz;
    return f;
}

double step_channel(const BandPlan &p, double hz, int dir)
{
    double k = std::round((hz - p.origin_hz) / p.step_hz);
    double cur = p.origin_hz + k * p.step_hz;
    // when off-grid, the first step goes to the neighbouring channel in that direction
    if (dir > 0 && cur <= hz + 1) k += 1;
    if (dir < 0 && cur >= hz - 1) k -= 1;
    double f = p.origin_hz + k * p.step_hz;
    if (f > p.max_hz + 1) f = p.min_hz;   // wrap around
    if (f < p.min_hz - 1) f = p.max_hz;
    return snap_to_channel(p, f);
}

std::vector<double> band_channels(const BandPlan &p)
{
    std::vector<double> out;
    for (double f = p.origin_hz; f <= p.max_hz + 1; f += p.step_hz)
        if (f >= p.min_hz - 1) out.push_back(std::round(f));
    return out;
}

bool in_band(const BandPlan &p, double hz) { return hz >= p.min_hz - 1 && hz <= p.max_hz + 1; }

Band band_for_frequency(double hz) { return hz < 30e6 ? Band::AM : Band::FM; }

std::string format_frequency(Band b, double hz, bool unit)
{
    char buf[64];
    if (b == Band::AM || hz < 30e6) {
        double k = hz / 1e3;
        if (std::fabs(k - std::round(k)) < 0.05)
            snprintf(buf, sizeof buf, "%.0f%s", k, unit ? " kHz" : "");
        else
            snprintf(buf, sizeof buf, "%.1f%s", k, unit ? " kHz" : "");
    } else {
        double m = hz / 1e6;
        double tenth = std::round(m * 10) / 10;
        if (std::fabs(m - tenth) < 1e-4)
            snprintf(buf, sizeof buf, "%.1f%s", m, unit ? " MHz" : "");
        else
            snprintf(buf, sizeof buf, "%.3f%s", m, unit ? " MHz" : "");
    }
    return buf;
}

bool parse_frequency(const std::string &text, Band &band, double &hz)
{
    std::string t;
    for (char c : text)
        if (!isspace((unsigned char)c)) t += (char)tolower((unsigned char)c);
    if (t.empty()) return false;
    char *end = nullptr;
    double v = strtod(t.c_str(), &end);
    if (end == t.c_str() || v <= 0) return false;
    std::string unit(end);
    if (unit == "hz") hz = v;
    else if (unit == "k" || unit == "khz") hz = v * 1e3;
    else if (unit == "m" || unit == "mhz") hz = v * 1e6;
    else if (unit.empty()) {
        if (v >= 1e5) hz = v;                       // plain Hz
        else if (v >= 76 && v < 110) hz = v * 1e6;  // MHz
        else if (v >= 150 && v <= 30000) hz = v * 1e3;  // kHz
        else if (v > 0.1 && v < 30) hz = v * 1e6;   // "1.07" -> MHz (AM)
        else return false;
    } else {
        return false;
    }
    band = band_for_frequency(hz);
    return true;
}

}  // namespace hdrx

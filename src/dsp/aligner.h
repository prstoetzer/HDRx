// Measures how far the digital (HD1) audio runs ahead of the analog audio of a
// hybrid station, by correlating their loudness envelopes and refining on the
// waveform. Both streams are pushed at the same timeline positions.
#pragma once

#include <cstdint>
#include <vector>

namespace hdrx {
namespace dsp {

class Aligner {
public:
    struct Result {
        bool valid = false;
        double lag_s = 0;       // digital content appears in the analog this much later
        float score = 0;        // envelope correlation 0..1
        float fine_score = 0;   // waveform correlation at the chosen lag
        float level_db = 0;     // digital level minus analog level
        bool refined = false;
    };

    void init(double rate = 44100, double min_lag_s = -2, double max_lag_s = 10, double window_s = 6);
    void reset();
    // frames at consecutive timeline positions; mono samples of each stream
    void push(const float *analog, const float *digital, size_t n, bool analog_ok, bool digital_ok);
    // Computes a new estimate when enough fresh audio has been pushed (about every
    // `every_s` seconds). Returns true when `r` was updated.
    bool update(Result &r, double every_s = 4.0);
    double seconds_buffered() const;

private:
    double rate_ = 44100;
    int blk_ = 256;
    int kmin_ = 0, kmax_ = 0, win_ = 0;
    // envelopes (per block of blk_ frames), circular
    std::vector<float> ea_, ed_;
    std::vector<uint8_t> va_, vd_;
    size_t ecap_ = 0;
    int64_t eblocks_ = 0;
    // partial block
    double acc_a_ = 0, acc_d_ = 0;
    int acc_n_ = 0;
    bool acc_ok_a_ = true, acc_ok_d_ = true;
    // decimated waveforms (by 4) for refinement, circular
    std::vector<float> wa_, wd_;
    size_t wcap_ = 0;
    int64_t wn_ = 0;
    float da_ = 0, dd_ = 0;
    int dn_ = 0;
    int64_t last_update_block_ = 0;
};

}  // namespace dsp
}  // namespace hdrx

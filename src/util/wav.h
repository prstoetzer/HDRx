// WAV files: writing audio, and reading two-channel IQ recordings made by
// SDR#, SDR++, SDR Console, HDSDR, GQRX and others.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace hdrx {

class WavWriter {
public:
    ~WavWriter() { close(); }
    // bits: 16 (PCM) or 32 (IEEE float)
    bool open(const std::string &path, int rate, int channels, int bits = 16);
    void write_float(const float *interleaved, size_t frames);   // input in [-1, 1]
    void close();
    bool is_open() const { return f_ != nullptr; }
    uint64_t frames() const { return frames_; }
    const std::string &path() const { return path_; }

private:
    void write_header();
    FILE *f_ = nullptr;
    std::string path_;
    int rate_ = 0, channels_ = 0, bits_ = 16;
    uint64_t frames_ = 0;
};

struct WavInfo {
    bool ok = false;
    int channels = 0;
    int bits = 0;
    bool is_float = false;
    double sample_rate = 0;
    uint64_t data_offset = 0;
    uint64_t data_size = 0;
    double center_hz = 0;     // from an 'auxi' chunk (SDR#, SDR Console, HDSDR) if present
    std::string error;
};

WavInfo read_wav_header(const std::string &path);

// Center frequency from file names like SDR++'s "baseband_98100000Hz_12-00-00_29-11-2026.wav",
// SDR#'s "SDRSharp_20261129_120000Z_98100000Hz_IQ.wav", HDSDR's "..._98100kHz_..." etc.
double center_from_filename(const std::string &path);

}  // namespace hdrx
